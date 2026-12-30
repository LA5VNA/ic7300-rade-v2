/* MICTEST2: the microphone gives nothing at all in receive (first measured 30.12.2026). Whose fault is it? One run tells.
 *
 *   REC  START: receive, 10 s, the microphone opened Icom's own way (as when recording a voice memory)
 *   TX   the operator holds the ordinary PTT in SSB, dummy load: the radio's own transmission, its own microphone
 *
 * The app only listens. It never transmits and never takes PTT over: hb_ptt_claim() and hb_tx_open() are not in it.
 * The numbers on the screen are also written to C:\homebrew\MICTEST2.TXT.
 */
#include <string.h>

#include "hb/abi.h"
#include "hb/app.h"
#include "hb/audio.h"
#include "hb/firmware.h"
#include "hb/gfx.h"
#include "hb/input.h"

#define COL_DIM     HB_RGB(150, 150, 150)
#define COL_READY   HB_RGB(30, 160, 60)
#define COL_WARN    HB_RGB(220, 120, 0)
#define COL_TX      HB_RGB(220, 30, 30)
#define COL_BTN     HB_RGB(40, 70, 130)

/* The firmware's notes of the command words it last sent, and the function that sends one.
 * Only words 0x00 and 0x4a are ever sent from here, see override(). */
#define SENT(at)    (*(volatile uint32_t *)(0x20414ce8 + (at)))
#define CMD_00      0
#define CMD_01      4
#define CMD_4A      60
#define dsp_send    FW_FN(0x200b10a0, void, (uint32_t word))
#define NO_OTHER    2u                  /* 0x00 bit 1: only the microphone, not ACC or USB mixed in (DATA OFF MOD = MIC) */
#define MIC_MUTE    4u                  /* 0x00 bit 2 */
#define TRANSMIT    0x800000u           /* 0x00 bit 23 */
#define GAIN_50     0x80u               /* 0x4a byte 0 is MIC GAIN, 0-255 */

#define fw_file_write   FW_FN(0x200bc6fc, int, (int handle, const void *src, uint32_t len, int32_t *actual))
#define FW_CREATE       0x8601          /* as the firmware saves its own files: write only, create, empty */

#define SECOND      48000u
#define FULL        32768u
#define ONE_PERCENT (FULL / 100)
#define DEAD        3u                  /* a peak of three steps of 32768 is nothing but rounding */

enum { RX, MIC, CHANNELS };
enum { REC, TX, STEPS };
static const char *const row_name[STEPS][CHANNELS] = { { "REC RX", "REC MIC" }, { "TX RX", "TX MIC" } };

struct level { uint32_t peak, zeros, n; uint64_t sum; };
struct step { struct level ch[CHANNELS]; uint32_t w00, w01, w4a, done; };

struct hb_loader_api *hb__runtime_api(void);
static void (*g_next_hook)(const int16_t *, uint32_t);
static volatile int g_measure = -1;             /* the step being measured, -1 none */

/* read by the tests too */
struct step g_step[STEPS];
const char *volatile g_msg;                     /* the line under the numbers */

static bool transmitting(void)
{
    return SENT(CMD_00) & TRANSMIT;
}

/* ---- measuring: the tick interrupt, every 0.75 ms. No firmware calls, no floating point. */

static void measure_isr(const int16_t *s, uint32_t n)
{
    if (g_next_hook)
        g_next_hook(s, n);                      /* the runtime's own: keys, clock */
    int step = g_measure;
    if (n != 36 || step < 0)
        return;
    if (transmitting() != (step == TX)) {       /* PTT pressed or let go: not a sample from the other side */
        g_measure = -1;
        return;
    }
    for (int c = 0; c < CHANNELS; c++) {
        struct level *l = &g_step[step].ch[c];
        for (uint32_t i = 0; i < 36; i++) {
            int32_t v = s[36 * c + i];
            uint32_t a = (uint32_t)(v < 0 ? -v : v);
            l->peak = a > l->peak ? a : l->peak;
            l->zeros += !a;
            l->sum += a;
        }
        l->n += 36;
    }
    if (g_step[step].ch[MIC].n >= 10 * SECOND)
        g_measure = -1;
}

/* The runtime puts its own interrupt function in place each time audio is opened. */
static bool listen(void)
{
    if (!hb_mic_open())
        return false;
    struct hb_loader_api *api = hb__runtime_api();
    g_next_hook = api->audio_hook;
    api->audio_hook = measure_isr;
    return true;
}

/* What the two steps say together. In an ordinary transmission the radio itself puts the transmitted sound on RX. */
static const char *judge(void)
{
    const struct step *r = &g_step[REC], *t = &g_step[TX];
    if (r->done && r->ch[MIC].peak >= ONE_PERCENT)
        return "RESULT 4: CHANGE WORKS";
    if (!r->done)
        return "TOUCH START, THEN TALK";
    if (!t->done)
        return "HOLD PTT IN SSB AND TALK";
    if (t->w00 & MIC_MUTE)                      /* DATA, or an input other than the microphone */
        return "PTT AGAIN: SSB, NOT DATA";
    if (!(t->w00 & NO_OTHER))
        return "SET DATA OFF MOD TO MIC";
    if (t->ch[MIC].peak >= ONE_PERCENT)
        return "RESULT 2: MIC ONLY ON TX";
    if (r->ch[MIC].peak > DEAD || t->ch[MIC].peak > DEAD)
        return "TOO WEAK: TALK LOUDER";
    if (t->ch[RX].peak >= ONE_PERCENT)
        return "RESULT 1: CHANGE IS WRONG";
    return t->ch[RX].peak > DEAD ? "TOO WEAK: TALK LOUDER" : "RESULT 3: NO MIC SOUND";
}

/* ---- text */

static char *put_text(char *p, const char *s)
{
    size_t n = strlen(s);
    memcpy(p, s, n + 1);
    return p + n;
}

static char *put_int(char *p, uint32_t v, int digits)
{
    char d[10];
    int n = 0;
    do
        d[n++] = (char)('0' + v % 10);
    while ((v /= 10) || n < digits);
    while (n)
        *p++ = d[--n];
    *p = 0;
    return p;
}

static char *put_hex(char *p, uint32_t v)
{
    for (int i = 28; i >= 0; i -= 4)
        *p++ = "0123456789ABCDEF"[v >> i & 15];
    *p = 0;
    return p;
}

/* i: 0 peak, 1 average, 2 zeros. In percent, three decimals. */
static char *put_level(char *p, const struct level *l, int i)
{
    uint32_t n = l->n ? l->n : 1;
    uint32_t v = (uint32_t)(i == 2 ? (uint64_t)l->zeros * 100000 / n : (i ? l->sum / n * 100000 + l->sum % n * 100000 / n : (uint64_t)l->peak * 100000) / FULL);
    p = put_int(p, v / 1000, 1);
    *p++ = '.';
    return put_int(p, v % 1000, 3);
}

static char *put_words(char *p, const struct step *s)
{
    p = put_hex(p, s->w00);
    p = put_hex(put_text(p, " "), s->w01);
    return put_hex(put_text(p, " "), s->w4a);
}

static char *put_version(char *p)
{
    memcpy(p, (const char *)0x203def00, 4);     /* the signal processor's answer, see hb_mic_while_tx() */
    p[4] = 0;
    return p + 4;
}

/* ---- screen */

#define BTN_X 372
#define BTN_Y 102
#define BTN_W 100
#define BTN_H 32

static void draw_all(const char *state, hb_color color)
{
    static const char *const head[] = { "PEAK", "AVERAGE", "ZEROS" };
    hb_canvas *c = hb_gfx_canvas();
    char t[80];
    hb_clear(c, HB_BLACK);
    hb_text(c, 12, 9, "MICTEST2", 2, HB_WHITE);
    put_version(put_text(t, "DSP "));
    hb_text(c, 126, 9, t, 2, hb_mic_while_tx() ? HB_WHITE : COL_WARN);
    hb_fill_rect(c, 340, 4, 132, 24, color);
    hb_text(c, 406 - hb_text_width(state, 2) / 2, 9, state, 2, HB_WHITE);
    for (int i = 0; i < 3; i++)
        hb_text(c, 110 + 125 * i, 30, head[i], 1, COL_DIM);
    for (int r = 0; r < STEPS * CHANNELS; r++) {
        const struct step *s = &g_step[r / CHANNELS];
        hb_color col = r % CHANNELS == MIC ? HB_WHITE : COL_DIM;
        hb_text(c, 12, 40 + 15 * r, row_name[r / CHANNELS][r % CHANNELS], 2, col);
        for (int i = 0; i < 3 && s->done; i++) {
            put_text(put_level(t, &s->ch[r % CHANNELS], i), " %");
            hb_text(c, 110 + 125 * i, 40 + 15 * r, t, 2, col);
        }
    }
    hb_text(c, 12, 104, g_msg, 2, COL_WARN);
    char *p = put_words(put_text(t, "REC "), &g_step[REC]);
    put_words(put_text(p, " TX "), &g_step[TX]);
    hb_text(c, 2, 124, t, 1, COL_DIM);
    if (color == COL_READY) {
        hb_fill_rect(c, BTN_X, BTN_Y, BTN_W, BTN_H, COL_BTN);
        hb_text(c, BTN_X + (BTN_W - hb_text_width("START", 2)) / 2, BTN_Y + 9, "START", 2, HB_WHITE);
    }
    hb_gfx_present();
}

/* One pass of the radio's UI every few ms; the processor sleeps in between. As in RADERX. */
static void rest(void)
{
    static uint32_t ui;
    if (hb_millis() - ui >= 5) {
        ui = hb_millis();
        hb_yield();
    } else {
        __asm__ volatile("wfi");
    }
}

/* ---- the file. Only in receive: nothing here may hold up the radio while it transmits. */

static bool save(void)
{
    static char text[1024];
    char *p = put_text(put_version(put_text(text, "MICTEST2\r\nSIGNAL PROCESSOR ")), "\r\nROW PEAK% AVERAGE% ZEROS%\r\n");
    for (int i = 0; i < STEPS; i++) {
        const struct step *s = &g_step[i];
        for (int c = 0; s->done && c < CHANNELS; c++) {
            p = put_text(p, row_name[i][c]);
            for (int k = 0; k < 3; k++)
                p = put_level(put_text(p, " "), &s->ch[c], k);
            p = put_text(p, "\r\n");
        }
        if (s->done) {
            p = put_words(put_text(put_text(p, i ? "TX" : "REC"), " WORDS "), s);
            p = put_text(put_int(put_text(p, " MS "), s->ch[MIC].n / 48, 1), "\r\n");
        }
    }
    p = put_text(put_text(p, g_msg), "\r\n");
    int h;
    int32_t got = 0, n = (int32_t)(p - text);
    uint8_t scratch[36];
    if (fw_rpc_wait(fw_file_open("C:\\homebrew\\MICTEST2.TXT", FW_CREATE, &h, scratch), FW_RPC_ERR_SELECT) != 0)
        return false;
    bool ok = fw_rpc_wait(fw_file_write(h, text, (uint32_t)n, &got), FW_RPC_ERR_SELECT) == 0 && got == n;
    return fw_rpc_wait(fw_file_close(h, 0), FW_RPC_ERR_SELECT) == 0 && ok;
}

/* ---- the microphone opened in receive. What the radio's digital signal processor has in place of the firmware's own words.
 * The firmware's notes stay as they were, so it sees no difference and sends nothing; when it does send a word of its own,
 * ours goes out again, but never once the radio transmits. */

static uint32_t g_ours[2], g_theirs[2];
static bool g_over;

static void override(uint32_t w00, uint32_t w4a)
{
    uint32_t want[2] = { (w00 & 0x00ffffff), (w4a & 0x00ffffff) | 0x4a000000 };
    for (int i = 0; i < 2; i++)
        if (want[i] != g_ours[i])
            dsp_send(g_ours[i] = want[i]);
}

static void open_mic(void)
{
    uint32_t w0 = SENT(CMD_00), w4a = SENT(CMD_4A);
    if (w0 & TRANSMIT || (g_over && w0 == g_theirs[0] && w4a == g_theirs[1]))
        return;
    g_ours[0] = g_theirs[0] = w0;               /* that is what it has now */
    g_ours[1] = g_theirs[1] = w4a;
    g_over = true;
    override(w0 & ~MIC_MUTE, (w4a & ~255u) | GAIN_50);
}

static void close_mic(void)
{
    uint32_t w0 = SENT(CMD_00), w4a = SENT(CMD_4A);
    if (!g_over)
        return;
    if (w0 != g_theirs[0])                      /* the firmware has sent its own since, PTT for one: it is in place */
        g_ours[0] = w0;
    if (w4a != g_theirs[1])
        g_ours[1] = w4a;
    override(w0, w4a);
    g_over = false;
}

static bool exit_key(void)
{
    return hb_key_down(HB_KEY_EXIT);
}

/* One step. REC: until 10 s, PTT or EXIT. TX: until 10 s, PTT let go or EXIT. */
static void measure(int step)
{
    struct step *s = &g_step[step];
    memset(s, 0, sizeof *s);
    if (step == REC)
        memset(&g_step[TX], 0, sizeof g_step[TX]);      /* a new run */
    g_msg = "TALK NOW";
    draw_all(step ? "TRANSMIT" : "RECEIVE", step ? COL_TX : COL_WARN);
    uint32_t t = hb_millis();
    bool on = false;
    while (transmitting() == (step == TX) && !exit_key()) {
        if (step == REC)
            open_mic();
        if (!on && hb_millis() - t >= 300) {            /* levels glide, and what was heard before has to be gone */
            s->w00 = g_over ? g_ours[0] : SENT(CMD_00);
            s->w01 = SENT(CMD_01);
            s->w4a = g_over ? g_ours[1] : SENT(CMD_4A);
            on = true;
            g_measure = step;
        } else if (on && g_measure < 0) {
            break;
        }
        rest();
    }
    g_measure = -1;
    close_mic();
    s->done = s->ch[MIC].n >= 2 * SECOND;
    g_msg = s->done ? judge() : step ? "TOO SHORT: HOLD PTT 5 S" : "STOPPED: TOUCH START";
    if (transmitting()) {                               /* a full 10 s: the numbers now, the file when PTT is let go */
        draw_all("LET GO", COL_TX);
        while (transmitting() && !exit_key())
            rest();
    }
    if (transmitting())
        return;
    if (s->done && !save())
        g_msg = "CANNOT WRITE TO THE CARD";
    draw_all("READY", COL_READY);
}

static bool start_tapped(void)
{
    static bool was;
    hb_touch t;
    hb_touch_read(&t);
    bool fresh = t.down && !was;
    was = t.down;
    return fresh && t.x >= BTN_X && t.y >= HB_SCREEN_H - HB_PANEL_H + BTN_Y - 8;
}

int main(void)
{
    if (!hb_gfx_open_panel())
        return 1;
    bool ok = listen();
    g_msg = ok ? judge() : "NEEDS A NEWER LOADER";
    draw_all("READY", COL_READY);
    while (!exit_key()) {
        if (ok && transmitting())
            measure(TX);
        else if (start_tapped() && ok)
            measure(REC);
        rest();
    }
    return 0;
}
