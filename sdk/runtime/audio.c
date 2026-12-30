/* RX audio capture and speaker playback (hb/audio.h): the loader's audio_hook runs in the tick ISR and fills a
 * single-producer/single-consumer ring; the app drains it from its coroutine. */
#include <string.h>

#include "hb/audio.h"
#include "hb/firmware.h"
#include "hb/input.h"
#include "runtime_internal.h"

#define RING 16384u                     /* power of two */

/* hb_clock() counts at 32 MHz. A block
 * normally arrives every 0.75 ms = 24000 counts; the pump polls from the 250 us tick, so the
 * spacing jitters by up to 8000 counts either way. */
#define BLOCK_COUNTS    24000u
#define MAX_FILL        4u              /* longer gaps: a restart, not lost blocks */

static int16_t g_ring[RING];
static volatile uint32_t g_w, g_r;      /* free-running; g_w written only by the ISR */
static volatile uint32_t g_overruns, g_gaps;
static uint32_t g_out;                  /* samples per block: 9 at 12 kHz, 6 at 8 kHz, 12 at 16 kHz */
static uint32_t g_side;                 /* 0 = receiver (L), 36 = microphone (R) */
static uint32_t g_expect;               /* earliest time the next block can arrive */
static bool g_have_last;
static int16_t g_last_sample;

/* The 16-bit counter wraps every 2.048 ms. The ISR adds it up every 0.75 ms; the millisecond tick tells
 * how many whole turns went by when it couldn't. Each step starts afresh, so the two needn't agree for long. */
static volatile uint32_t g_clock, g_clock_ms;
static volatile uint16_t g_clock_cnt;

static uint32_t clock_step(uint16_t cnt, uint32_t ms)
{
    int32_t part = (uint16_t)(cnt - g_clock_cnt), turns = ((int32_t)((ms - g_clock_ms) * HB_CLOCK_MS) - part + 32768) >> 16;
    return (uint32_t)part + ((uint32_t)(turns > 0 ? turns : 0) << 16);
}

static void clock_isr(void)
{
    uint32_t ms = fw_tick_ms;
    uint16_t cnt = fw_tcnt3;
    g_clock += clock_step(cnt, ms);
    g_clock_cnt = cnt;
    g_clock_ms = ms;
}

uint32_t hb_clock(void)
{
    uint32_t was, t;
    do {
        was = g_clock;
        uint32_t ms = fw_tick_ms;
        t = was + clock_step(fw_tcnt3, ms);
    } while (was != g_clock);           /* the ISR came in between */
    return t;
}

static void put(uint32_t *w, int16_t v)
{
    if (*w - g_r >= RING) {             /* full: drop this sample, the reader is too slow */
        g_overruns++;
        return;
    }
    g_ring[*w & (RING - 1)] = v;
    (*w)++;
}

/* 48 -> 8 kHz: flat to 2.6 kHz (-0.1 dB), at least 50 dB down where images of that band start
 * (5.4 kHz). Q15, half of a symmetric 60-tap filter: firwin(60, 4000, fs=48000), sum 32768. */
#define TAPS 60
static const int16_t g_fir[TAPS / 2] = {
    7, 21, 33, 39, 35, 16, -20, -66, -111, -135, -120, -53, 63, 203, 326,
    383, 328, 140, -163, -519, -829, -974, -844, -370, 452, 1550, 2781, 3955, 4876, 5380,
};
static int16_t g_hist[TAPS - 6];        /* the end of the previous block */

/* 48 -> 16 kHz for the microphone: flat to 3.1 kHz, where the DSP's own filter ends, and at least 50 dB
 * down from 8.9 kHz, where the images of its 12 kHz sampling start. Half of 36 taps, Q15. */
#define MIC_TAPS 36
static const int16_t g_mic_fir[MIC_TAPS / 2] = {
    13, 12, -21, -81, -123, -74, 104, 344, 462, 253, -331, -1041, -1364, -751, 1032, 3666, 6312, 7972,
};

static void fir_block(uint32_t *w, const int16_t *s, uint32_t n, const int16_t *fir, uint32_t taps, uint32_t step)
{
    int16_t x[TAPS - 6 + 36];
    const uint32_t old = taps - step;
    if (n != 36)
        return;
    for (uint32_t i = 0; i < old; i++)
        x[i] = g_hist[i];
    for (uint32_t i = 0; i < n; i++)
        x[old + i] = s[i];
    for (uint32_t at = 0; at + taps <= old + n; at += step) {
        int32_t acc = 1 << 14;
        for (uint32_t k = 0; k < taps / 2; k++)
            acc += fir[k] * ((int32_t)x[at + k] + x[at + taps - 1 - k]);
        acc >>= 15;
        put(w, (int16_t)(acc > 32767 ? 32767 : acc < -32768 ? -32768 : acc));
    }
    for (uint32_t i = 0; i < old; i++)
        g_hist[i] = x[n + i];
}

/* 36 samples at 48 kHz -> 9 at 12 kHz, or 6 at 8 kHz. ISR context: no firmware calls, no floating
 * point.
 *
 * Blocks the firmware's pump never saw (its DMA ping-pong was overwritten before it ran;
 * the emulator loses ~0.1-0.4% this way) would shift everything after them by 9 samples.
 * So the ISR tracks when each block can arrive at the earliest: arrivals come 0..0.75 ms
 * after that (the pump polls, and interrupts can be late); a block that was never seen pushes
 * the next arrival a whole block later. Every missing block is filled with samples
 * interpolated between its neighbours, keeping the timeline intact. Comparing only with the
 * previous arrival instead gives false fills (an early pump run followed by a late one). */
static void receive_isr(const int16_t *s, uint32_t n)
{
    uint32_t w = g_w, now = hb_clock();
    int16_t first = (int16_t)(((int32_t)s[0] + s[1] + s[2] + s[3]) >> 2);
    if (!g_have_last) {
        g_expect = now;
    } else {
        g_expect += BLOCK_COUNTS;
        int32_t late = (int32_t)(now - g_expect);
        if (late < 0) {                 /* earlier than ever: that's the new lower edge */
            g_expect = now;
            late = 0;
        } else if (late >= (int32_t)BLOCK_COUNTS) {
            uint32_t missing = (uint32_t)late / BLOCK_COUNTS;
            if (missing <= MAX_FILL) {
                uint32_t fill = missing * g_out;
                for (uint32_t k = 1; k <= fill; k++)
                    put(&w, (int16_t)(g_last_sample + ((int32_t)(first - g_last_sample)
                                                       * (int32_t)k) / (int32_t)(fill + 1)));
                g_gaps += missing;
                g_expect += missing * BLOCK_COUNTS;
                late -= (int32_t)(missing * BLOCK_COUNTS);
            } else {                    /* a long stall: resynchronise, don't invent audio */
                g_expect = now;
                late = 0;
            }
        }
        g_expect += (uint32_t)(late >> 10);     /* follow slow drift between the two clocks */
    }
    g_have_last = true;
    if (g_out == 6) {
        fir_block(&w, s, n, g_fir, TAPS, 6);
    } else if (g_out == 12) {
        fir_block(&w, s, n, g_mic_fir, MIC_TAPS, 3);
    } else {
        for (uint32_t i = 0; i + 4 <= n; i += 4)
            put(&w, (int16_t)(((int32_t)s[i] + s[i + 1] + s[i + 2] + s[i + 3]) >> 2));
    }
    g_last_sample = (int16_t)(((int32_t)s[n - 4] + s[n - 3] + s[n - 2] + s[n - 1]) >> 2);
    __asm__ volatile("dmb" ::: "memory");   /* samples before the index */
    g_w = w;
}

/* ---- speaker ------------------------------------------------------------------------------ */

/* txL: 13 records of 6 samples, one per 0.75 ms block of DR_AF L; the recorder's playback uses it */
#define fw_txl_free     FW_FN(0x2005f8c0, unsigned, (void))
#define fw_txl_push     FW_FN(0x2005f900, void, (const int16_t *six))
#define fw_player_busy  (*(volatile uint8_t *)0x203da3d0)
#define SPK_BLOCK       6u
#define SPK_RING        HB_SPEAKER_QUEUE

static _Alignas(4) int16_t g_spk[SPK_RING];
static volatile uint32_t g_spk_w, g_spk_r;      /* free-running; g_spk_r written by the ISR */
static volatile uint32_t g_spk_underruns;
static volatile bool g_rx_on, g_spk_on, g_spk_running;

static void speaker_isr(void)
{
    if (fw_player_busy)                 /* the radio is playing a recording itself */
        return;
    for (unsigned room = fw_txl_free(); room; room--) {
        if (g_spk_w - g_spk_r < SPK_BLOCK) {
            if (g_spk_running && room == 12)    /* nothing left on its way out either */
                g_spk_underruns++;
            return;
        }
        __asm__ volatile("dmb" ::: "memory");   /* index before the samples */
        _Alignas(4) int16_t six[SPK_BLOCK];
        for (uint32_t i = 0; i < SPK_BLOCK; i++)
            six[i] = g_spk[(g_spk_r + i) & (SPK_RING - 1)];
        g_spk_r += SPK_BLOCK;
        g_spk_running = true;
        fw_txl_push(six);
    }
}

/* ---- the receiver before the mute (hb_audio_tap) ------------------------------------------ */

#define TAP_WAIT    100u                /* blocks after a mute or a start before levels are compared: 75 ms */
#define TAP_BLOCKS  64u
static volatile bool g_tap_on, g_tap_ok, g_muted;
static volatile uint32_t g_tap_silent;  /* blocks since the copy last had sound in it */
static volatile uint32_t g_tap_level;
static uint32_t g_tap_n, g_tap_rec, g_tap_fmt;
static uint32_t g_tap_word = ~0u, g_tap_ms;     /* the word last sent with the copy on, and when */

static uint32_t loudness(const int16_t *s)
{
    uint32_t sum = 0;
    for (int i = 0; i < 36; i += 4)
        sum += (uint32_t)(s[i] < 0 ? -s[i] : s[i]);
    return sum;
}

/* The block to use: DX_FMT L's newest once it is known to be good, else DX_REC L's. The firmware moves both
 * in the same interrupt, DX_FMT after us, so its newest is always one block behind. */
static const int16_t *tap_isr(const int16_t *rec)
{
    static int16_t fmt[36];
    const volatile int16_t *f = fw_ssif_rx1L_ring + 36u * ((fw_ssif_rx1L_ring_w + 7u) & 7u);
    if (!g_tap_on)
        return rec;
    for (int i = 0; i < 36; i++)
        fmt[i] = f[i];
    uint32_t loud = loudness(fmt);
    g_tap_silent = loud ? 0 : g_tap_silent + 1;
    if (g_muted) {
        g_tap_n = 0;
    } else if (++g_tap_n <= TAP_WAIT) {
        g_tap_rec = g_tap_fmt = 0;
    } else {
        g_tap_rec += loudness(rec);
        g_tap_fmt += loud;
        if (g_tap_n == TAP_WAIT + TAP_BLOCKS) {
            g_tap_level = g_tap_rec ? g_tap_fmt / (g_tap_rec / 100 + 1) : 0;
            g_tap_ok = g_tap_level > 50 && g_tap_level < 200;
            g_tap_n = TAP_WAIT;
            g_tap_rec = g_tap_fmt = 0;
        }
    }
    return g_tap_ok && (loud || g_muted) ? fmt : rec;
}

/* Sends the word with the copy on, but leaves the firmware's note of what it last sent without that bit. The
 * firmware builds the word anew all the time, never with the bit outside RTTY, and sends it when it differs
 * from the note: this way it sees no difference, and the copy stays on until something else changes. */
static void tap_send(uint32_t w)
{
    fw_dsp_cmd0_next = w | FW_DSP_FMT_ON;
    fw_dsp_cmd0_send();
    fw_dsp_cmd0_sent = fw_dsp_cmd0_next = g_tap_word = w;
    g_tap_ms = hb_millis();
}

bool hb_audio_tap(bool on)
{
    uint32_t w = fw_dsp_cmd0_sent;
    if (w & FW_DSP_FMT_ON) {
        g_tap_word = ~0u;                       /* RTTY: the firmware has it on itself */
    } else if (on) {
        if (w != g_tap_word || (g_tap_silent >= 27 && hb_millis() - g_tap_ms >= 100))
            tap_send(w);
    } else if (w == g_tap_word) {
        fw_dsp_cmd0_sent = w | FW_DSP_FMT_ON;   /* what the DSP really has, so that this is sent */
        fw_dsp_cmd0_next = w;
        fw_dsp_cmd0_send();
        g_tap_word = ~0u;
    }
    if (!on)
        g_tap_ok = false;
    g_tap_on = on;
    return g_tap_ok && g_tap_silent < 27;       /* 20 ms */
}

int hb_audio_tap_level(void)
{
    return (int)g_tap_level;
}


/* The loader's audio_hook: tick ISR, every 0.75 ms. */
static void audio_isr(const int16_t *s, uint32_t n)
{
    clock_isr();
    hb__keys_isr();
    if (g_rx_on)
        receive_isr(g_side ? s + g_side : tap_isr(s), n);
    if (g_spk_on)
        speaker_isr();
}

static bool hook(void)
{
    struct hb_loader_api *api = hb__runtime_api();
    if (!api || api->abi_version < 4)
        return false;
    api->audio_hook = g_rx_on || g_spk_on ? audio_isr : 0;
    return true;
}

bool hb_speaker_open(void)
{
    g_spk_on = false;
    g_spk_r = g_spk_w;
    g_spk_underruns = 0;
    g_spk_running = false;
    g_spk_on = true;
    return hook();
}

void hb_speaker_close(void)
{
    g_spk_on = false;
    hook();
}

int hb_speaker_write(const int16_t *pcm, int n)
{
    uint32_t w = g_spk_w;
    int done = 0;
    while (done < n && w - g_spk_r < SPK_RING)
        g_spk[w++ & (SPK_RING - 1)] = pcm[done++];
    __asm__ volatile("dmb" ::: "memory");       /* samples before the index */
    g_spk_w = w;
    return done;
}

int hb_speaker_queued(void)
{
    return (int)(g_spk_w - g_spk_r);
}

uint32_t hb_speaker_underruns(void)
{
    return g_spk_underruns;
}

void hb_speaker_drop(void)
{
    g_spk_on = false;
    g_spk_r = g_spk_w;
    g_spk_running = false;
    g_spk_on = true;
}

void hb_rx_mute(bool on)
{
    struct hb_loader_api *api = hb__runtime_api();
    if (api && api->abi_version >= 5) {
        api->rx_mute = on;
        /* The loader would send this without the copy, and it would be gone until the next hb_audio_tap().
         * Only when it changes: a closed squelch mutes too, and that is the firmware's business. */
        uint32_t w = fw_dsp_cmd0_sent;
        if (on != g_muted && w == g_tap_word)
            tap_send(on ? w & ~FW_DSP_RX_AUDIO : w | FW_DSP_RX_AUDIO);
        g_muted = on;
    }
}

/* ---- receiver ----------------------------------------------------------------------------- */

bool hb_audio_open(void)
{
    return hb_audio_open_rate(HB_AUDIO_RATE);
}

static bool open_side(uint32_t side, uint32_t out)
{
    g_rx_on = false;
    g_side = side;
    g_out = out;
    memset(g_hist, 0, sizeof g_hist);
    g_r = g_w;
    g_overruns = 0;
    g_gaps = 0;
    g_have_last = false;
    g_rx_on = true;
    return hook();
}

bool hb_audio_open_rate(int hz)
{
    return (hz == 12000 || hz == 8000) && open_side(0, hz == 8000 ? 6 : 9);
}

bool hb_mic_open(void)
{
    struct hb_loader_api *api = hb__runtime_api();
    return api && api->abi_version >= 6 && open_side(36, HB_MIC_RATE * 3 / 4000);
}

/* The firmware's copy of what the DSP answered at start-up, "3.11" in stock 1.42 */
bool hb_mic_while_tx(void)
{
    const volatile char *dsp = (const volatile char *)0x203def00;
    return dsp[0] == '3' && dsp[1] == '.' && dsp[2] == '1' && dsp[3] == '3';
}

void hb_audio_close(void)
{
    g_rx_on = false;
    hook();
}

int hb_audio_read(int16_t *buf, int max)
{
    uint32_t w = g_w, r = g_r;
    __asm__ volatile("dmb" ::: "memory");   /* index before the samples */
    int n = 0;
    while (r != w && n < max)
        buf[n++] = g_ring[r++ & (RING - 1)];
    g_r = r;
    return n;
}

uint32_t hb_audio_overruns(void)
{
    return g_overruns;
}

uint32_t hb_audio_gaps(void)
{
    return g_gaps;
}
