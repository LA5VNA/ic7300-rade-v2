/* RADERX: RADE V2 digital voice, both ways -- see README.md.
 *
 * Receiving: received audio (8 kHz) -> rade_c's modem and neural decoder -> speech features -> vocoder.c.
 * PTT (or the TRANSMIT key): microphone -> transmit.c -> the radio's transmitter, until PTT is let go.
 * The two sides' weights don't fit in memory together: overlay.c reads the side needed from the SD card.
 * Fills the lower half of the screen; the radio's frequency and S-meter stay live above it.
 * The radio must be in USB on all bands, also 160, 80 and 40 m. DATA off, filter at least 2.4 kHz.
 */
#include <string.h>
#include "hb/app.h"
#include "hb/audio.h"
#include "hb/gfx.h"
#include "hb/input.h"
#include "hb/tx.h"
#include "callsign.h"
#include "overlay.h"
#include "rade_rx_v2.h"
#include "transmit.h"
#include "vocoder.h"

#define COL_DIM     HB_RGB(150, 150, 150)
#define COL_SYNC    HB_RGB(30, 160, 60)
#define COL_IDLE    HB_RGB(70, 70, 70)
#define COL_WARN    HB_RGB(220, 120, 0)
#define COL_TX      HB_RGB(220, 30, 30)

#define SETTINGS    "C:\\homebrew\\RADERX.TXT"

/* Speech comes in bursts of 40 ms: this much silence first keeps the speaker from running dry. */
#define LEAD        (HB_SPEAKER_RATE * 60 / 1000)
#define QUEUE_MAX   (HB_SPEAKER_RATE * 250 / 1000)

#define LOST_SHOWN  3000                /* ms */
#define UI_EVERY    10                  /* ms */
#define UI_EVERY_TX 5                   /* PTT is read in these passes too: let go, and the radio is to stop soon */

/* Only for the diagnostic line: the radio's 1 ms timer, which is no clock (see hb/firmware.h) */
#define OSTM0_CNT   (*(volatile uint32_t *)0xFCFEC004u)

static rade_rx_v2_state g_rx;
static struct vocoder g_voc;
static bool g_was_sync;
static bool g_mute;
static bool g_armed;                    /* PTT has been up since the last over began: the next press counts */
static struct call_tx g_mine;
static const char *g_no_call = "NO CALL SIGN: SEE RADERX.TXT";    /* why we don't transmit, 0 = we may */
static struct call_rx g_theirs;
static const char *g_note = "";         /* shown until the next over */
static uint32_t g_busy, g_since, g_last_draw;
volatile uint32_t g_symbols, g_speech_frames, g_resyncs, g_load, g_late, g_passes;
volatile uint32_t g_overs, g_tx_frames, g_tx_late, g_tx_wait_ms, g_rx_wait_ms, g_calls, g_mic_peak;
const char *volatile g_msg;
/* The diagnostic line's own numbers, in us: the longest since it was last drawn, and the usual symbol */
static uint32_t g_sym_max, g_sym_avg, g_ui_max, g_ostm_max;
static uint32_t g_lost, g_lost_ms;      /* everything lost so far, and when it last grew */

/* Pauses we put in ourselves, in the middle of the speech, because the queue was empty */
static uint32_t g_refills;
static bool g_talking;

static void speak(const float *feat)
{
    int16_t pcm[RADE_V2_FRAMES_PER_STEP * VOC_FRAME];
    _Static_assert(RADE_V2_FRAMES_PER_STEP == VOC_BATCH && RADE_V2_NB_TOTAL_FEATURES == VOC_FEATS, "the vocoder takes what the decoder gives");
    if (hb_speaker_queued() < 6) {
        static const int16_t quiet[LEAD];
        hb_speaker_write(quiet, LEAD);
        g_refills += g_talking;
    }
    g_talking = true;
    voc_frames(&g_voc, feat, pcm);
    for (int i = 0; i < VOC_BATCH; i++) {
        if (hb_speaker_queued() < QUEUE_MAX)    /* the sender's clock is faster than ours: skip one */
            hb_speaker_write(pcm + i * VOC_FRAME, VOC_FRAME);
        g_speech_frames++;
    }
}

/* One symbol (20 ms) if it has arrived. */
static bool receive(void)
{
    static int16_t in[2 * RADE_V2_SYM_LEN];
    static RADE_COMP iq[2 * RADE_V2_SYM_LEN];
    static float feat[RADE_V2_FEATURES_OUT];
    static int have;
    int nin = rade_rx_v2_nin(&g_rx);
    have += hb_audio_read(in + have, nin - have);
    if (have < nin)
        return false;
    for (int i = 0; i < nin; i++) {
        iq[i].real = in[i] * (1.f / 32768);
        iq[i].imag = 0;
    }
    have = 0;
    int r = rade_rx_v2_process(&g_rx, feat, iq);
    g_symbols++;
#ifdef BURN                             /* measuring: this many more instructions per symbol, a slower CPU */
    uint32_t k = BURN / 2;
    __asm__ volatile("1: subs %0, %0, #1\n bne 1b\n" : "+r"(k) :: "cc");
#endif
    /* The queue also runs dry when the speech is over. That is lost sound only if more follows. */
    static uint32_t ended;
    if (r & 1) {
        g_calls += (uint32_t)call_received(&g_theirs, rade_rx_v2_get_data_symbol(&g_rx));
        if (!g_talking)                         /* the silence before was a lost sync, not lost sound */
            ended = hb_speaker_underruns() + g_refills * (LEAD / 6) - g_late;
        g_late = hb_speaker_underruns() + g_refills * (LEAD / 6) - ended;
        speak(feat);
    }
    bool sync = g_rx.state == RADE_RX_V2_SYNC;
    if (sync && !g_was_sync) {
        voc_init(&g_voc);
        memset(&g_theirs, 0, sizeof g_theirs);
        g_resyncs++;
    }
    if (!sync && hb_speaker_queued() < 6)
        hb_speaker_drop();
    if (!sync)
        ended = hb_speaker_underruns() + g_refills * (LEAD / 6) - g_late, g_talking = false;
    /* The modem's hiss is off the speaker while there is speech instead, but only as long as we have a copy
     * of the signal that the mute leaves alone: rather hiss than lose the signal. */
    bool tap = hb_audio_tap(true);
    g_mute = tap && (sync || hb_speaker_queued() > 0);
    hb_rx_mute(g_mute);
    uint32_t lost = hb_audio_overruns() + g_late;
    if (lost != g_lost) {
        g_lost = lost;
        g_lost_ms = hb_millis();
    }
    g_was_sync = sync;
    return true;
}

static char *put_int(char *p, int v)
{
    char d[8];
    int n = 0;
    if (v < 0) {
        *p++ = '-';
        v = -v;
    }
    do
        d[n++] = (char)('0' + v % 10);
    while ((v /= 10) && n < 8);
    while (n)
        *p++ = d[--n];
    return p;
}

static void field(hb_canvas *c, int x, const char *label, int v, const char *unit)
{
    char t[24];
    strcpy(put_int(t, v), unit);
    hb_fill_rect(c, x, 52, 116, 36, HB_BLACK);
    hb_text(c, x, 52, label, 2, COL_DIM);
    hb_text(c, x, 72, t, 2, HB_WHITE);
}

static void status(const char *text, hb_color color)
{
    int scale = strlen(text) > 4 ? 2 : 3;
    hb_fill_rect(hb_gfx_canvas(), 350, 8, 118, 32, color);
    hb_text(hb_gfx_canvas(), 409 - hb_text_width(text, scale) / 2, scale == 3 ? 14 : 17, text, scale, HB_WHITE);
}

static void line(int y, const char *text, hb_color color)
{
    hb_fill_rect(hb_gfx_canvas(), 0, y, 480, 16, HB_BLACK);
    hb_text(hb_gfx_canvas(), 12, y, text, 2, color);
}

/* What stays the same. Again after every over: the time limit's red bar goes across the title. */
static void draw_frame(void)
{
    hb_canvas *c = hb_gfx_canvas();
    hb_clear(c, HB_BLACK);
    hb_text(c, 12, 10, "RADE V2", 4, HB_WHITE);
    line(116, "EXIT: LEAVE   PTT: TALK", COL_DIM);
    hb_text(c, 468 - hb_text_width(g_mine.call, 2), 116, g_mine.call, 2, HB_WHITE);
}

/* One picture of this from a radio tells what goes wrong there: README.md, "The diagnostic line". */
static void draw_diag(void)
{
    char t[96], *p = t;
    const struct { const char *label; uint32_t v; } part[] = {
        { "OSTM ", g_ostm_max }, { "  TAP ", (uint32_t)hb_audio_tap_level() }, { "  MUTE ", g_mute },
        { "  SYM ", g_sym_avg }, { " MAX ", g_sym_max }, { "  UI ", g_ui_max },
        { "  OVR ", hb_audio_overruns() / 6 }, { " DRY ", g_late }, { " GAP ", hb_audio_gaps() } };
    for (unsigned i = 0; i < sizeof part / sizeof part[0]; i++) {
        strcpy(p, part[i].label);
        p = put_int(p + strlen(p), (int)part[i].v);
    }
    *p = 0;
    hb_fill_rect(hb_gfx_canvas(), 0, 43, 480, 8, HB_BLACK);
    hb_text(hb_gfx_canvas(), 12, 43, t, 1, COL_DIM);
    g_sym_max = g_ui_max = g_ostm_max = 0;
}

/* Four times a second. The canvas is on the screen all the time: only what changes is drawn. */
static void draw_rx(void)
{
    hb_canvas *c = hb_gfx_canvas();
    bool sync = g_rx.state == RADE_RX_V2_SYNC;
    status(sync ? "SYNC" : "SEARCH", sync ? COL_SYNC : COL_IDLE);
    field(c, 12, "SNR", sync ? (int)g_rx.snr_est_dB : 0, " DB");
    field(c, 132, "OFFSET", sync ? (int)g_rx.freq_offset : 0, " HZ");
    field(c, 252, "CPU", (int)g_load, " %");
    int mistune = rade_rx_v2_mistune(&g_rx);
    char heard[8 + CALL_BLOCKS * CALL_BLOCK] = "HEARD ";
    if (mistune)
        line(96, mistune > 0 ? "TUNE UP" : "TUNE DOWN", COL_WARN);
    else if (g_lost && hb_millis() - g_lost_ms < LOST_SHOWN)
        line(96, "TOO SLOW: SOUND LOST", COL_WARN);
    else if (g_theirs.call[0])
        line(96, strcat(heard, g_theirs.call), HB_WHITE);
    else
        line(96, g_note, COL_WARN);
    draw_diag();
    hb_gfx_present();
}

/* One part each time: PTT let go isn't seen while this draws. */
static void draw_tx(void)
{
    static int part;
    hb_canvas *c = hb_gfx_canvas();
    switch (part = (part + 1) % 5) {
    case 0: status("TX", COL_TX); break;
    case 1: field(c, 12, "MIC", (int)(g_mic_peak / 328), " %"); break;
    case 2: field(c, 132, "LEFT", (int)(hb_tx_left_ms() / 1000), " S"); break;
    case 3: field(c, 252, "CPU", (int)g_load, " %"); break;
    case 4: line(96, hb_tx_underruns() ? "TOO SLOW: SOUND LOST" : g_mic_peak > 32000 ? "MIC GAIN TOO HIGH" : "", COL_WARN); break;
    }
    hb_gfx_present();
}

/* What every round of either loop ends with: numbers on the screen now and then, and one pass of the radio's
 * UI. Drawing takes 10 ms: draw is 0 when there isn't time for it now.
 * Left alone that takes thousands a second, half the processor on real hardware by our estimate; a
 * hundred are plenty for a screen that shows 60 pictures a second. */
static void housekeeping(void (*draw)(void))
{
    static uint32_t ui, last_load;
    if (draw && hb_millis() - last_load >= 250) {
        last_load = hb_millis();
        uint32_t span = hb_clock() - g_since;
        g_load = g_busy / (span / 100 + 1);
        g_since += span;
        g_busy = 0;
    }
    if (draw && hb_millis() - g_last_draw >= (draw == draw_tx ? 40 : 250)) {
        g_last_draw = hb_millis();
        draw();
    }
    if (hb_millis() - ui >= (hb_tx_on_air() ? UI_EVERY_TX : UI_EVERY)) {
        ui = hb_millis();
        g_passes++;
        uint32_t t = hb_clock();
        hb_yield();
        t = (hb_clock() - t) / 32;
        g_ui_max = t > g_ui_max ? t : g_ui_max;
    } else {
        __asm__ volatile("wfi");        /* the tick comes every millisecond, the audio in between */
    }
}

/* From the weights being anywhere to listening. */
static bool start_receiving(void)
{
    uint32_t t = hb_millis();
    draw_frame();
    status("LOADING", COL_IDLE);
    if (!overlay_load(SIDE_RX) || rade_rx_v2_init(&g_rx, 1) != 0) {
        line(96, "SD CARD: CANNOT READ RADERX.BIN", COL_WARN);
        return false;
    }
    voc_init(&g_voc);
    memset(&g_theirs, 0, sizeof g_theirs);
    g_was_sync = false;
    g_late = g_lost = 0;
    hb_speaker_open();
    hb_audio_open_rate(8000);
    g_rx_wait_ms = hb_millis() - t;
    g_msg = "RUNNING";
    return true;
}

/* One over: PTT is down when this starts. Returns true if EXIT ended it. */
static bool transmit(void)
{
    static int16_t eoo[RTX_EOO], out[RTX_FRAME], in[RTX_IN];
    uint32_t pressed = hb_millis(), air = 0;
    bool ending = false, leave = false;
    int have = 0, peak = 0;
    g_note = "";
    g_armed = false;
    if (!hb_mic_while_tx()) {           /* the radio would hand us our own signal to send */
        g_note = "TALK NEEDS LOADER WITH --TX-MIC";
        return false;
    }
    if (g_no_call) {                    /* never on the air without a call sign of one's own */
        g_note = g_no_call;
        return false;
    }
    g_mute = false;
    hb_audio_tap(false);
    hb_rx_mute(false);
    hb_speaker_close();
    hb_audio_close();
    status("LOADING", COL_IDLE);
    line(96, "", COL_WARN);
    if (!overlay_load(SIDE_TX) || rtx_init() != 0) {
        g_note = "SD CARD: CANNOT READ RADERX.TX";
        return false;
    }
    if (!hb_ptt()) {                    /* let go meanwhile */
        g_armed = true;
        return false;
    }
    if (!hb_mic_open()) {
        g_note = "NEEDS A NEWER LOADER (ABI V6)";
        return false;
    }
    const char *why = hb_tx_open(HB_TX_MAX_MS);
    if (why) {
        g_note = why;
        hb_audio_close();
        return false;
    }
    g_overs++;
    g_msg = "SENDING";
    g_mine.at = 0;
    g_since = hb_clock();
    g_busy = 0;
    while (hb_tx_active()) {
        uint32_t t = hb_clock();
        if (hb_key_down(HB_KEY_EXIT))
            leave = true;
        g_armed |= !hb_ptt();
        if (!ending && (leave || !hb_ptt())) {
            hb_tx_end_with(eoo, rtx_eoo(eoo), RTX_SYMBOL);
            ending = true;
        }
        if (!air && hb_tx_on_air()) {
            air = hb_millis();
            g_tx_wait_ms = air - pressed;
        }
        /* The first frame has to be ready when the loader starts playing, 100 ms after the radio has keyed,
         * and it takes 50 ms of sound: what the microphone gave before that is thrown away. */
        if (!air || hb_millis() - air < 10) {
            hb_audio_read(in, RTX_IN);
        } else if (!ending && (have += hb_audio_read(in + have, RTX_IN - have)) == RTX_IN) {
            have = 0;
            for (int i = 0; i < RTX_IN; i++) {
                int v = in[i] < 0 ? -in[i] : in[i];
                peak = v > peak ? v : peak;
            }
            int n = rtx_audio(in, out, &g_mine);
            if (n) {
                g_tx_frames++;
                hb_tx_write(out, n);
                g_mic_peak = (uint32_t)peak;
                peak = 0;
            }
            g_busy += hb_clock() - t;
            housekeeping(n ? draw_tx : 0);      /* the next one is 40 ms away */
            continue;                   /* there may be more */
        }
        housekeeping(air ? 0 : draw_tx);
    }
    g_tx_late = hb_tx_underruns();
    hb_audio_close();
    if (hb_tx_end_reason() != HB_TX_END_DONE)
        g_note = hb_tx_end_text();
    g_msg = "ENDED";
    return leave;
}

int main(void)
{
    static char file[512];
    if (!hb_gfx_open_panel())
        return 1;
    int n = read_text(SETTINGS, file, sizeof file);
    if (n >= 0)
        g_no_call = call_settings(&g_mine, file, n);
    if (g_no_call)
        g_note = g_no_call;
    bool can_talk = hb_ptt_claim(true), on = start_receiving();
    if (!can_talk)
        g_note = "RECEIVE ONLY: OLD LOADER";
    if (!on)
        return 1;
    g_since = hb_clock();
    while (!hb_key_down(HB_KEY_EXIT)) {
        uint32_t t = hb_clock();
        if (!hb_ptt()) {
            g_armed = true;
        } else if (g_armed) {
            bool leave = transmit();
            if (leave)
                break;
            while (!(on = start_receiving()) && !hb_key_down(HB_KEY_EXIT))
                for (uint32_t w = hb_millis(); hb_millis() - w < 500;)      /* the card is out? */
                    hb_yield();
            if (!on)
                break;
            g_since = hb_clock();
            g_busy = 0;
        }
        uint32_t raw = OSTM0_CNT;
        g_ostm_max = raw > g_ostm_max ? raw : g_ostm_max;
        if (receive()) {
            t = hb_clock() - t;
            g_busy += t;
            t /= 32;
            g_sym_max = t > g_sym_max ? t : g_sym_max;
            g_sym_avg += ((int32_t)(t - g_sym_avg)) / 16;
        }
        housekeeping(draw_rx);
    }
    hb_rx_mute(false);
    hb_audio_tap(false);
    return 0;
}
