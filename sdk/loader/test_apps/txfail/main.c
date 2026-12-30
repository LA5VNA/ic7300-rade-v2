/* TXFAIL: goes wrong while transmitting, in one of seven ways, or holds on (HOLD) until EXIT, the
 * time limit or whatever else stops it. The loader must release the
 * transmitter every time (sdk/loader/tx.c). Emulator only.
 *
 * Tap a button: the app transmits a tone, and after 1.5 s it does what the button says. */
#include "hb/app.h"
#include "hb/gfx.h"
#include "hb/input.h"
#include "hb/tx.h"

#define FAIL_MS 1500u

static const char *const g_name[8] = {
    "RETURN", "STARVE", "LOOP", "ABORT", "UNDEF", "IRQ OFF", "TRASH", "HOLD",
};
volatile uint32_t g_fault_ms;           /* hb_tx_ms() when it went wrong */
volatile uint32_t g_case;               /* 1..8 */
const char *volatile g_msg;

static void draw(void)
{
    hb_canvas *c = hb_gfx_canvas();
    hb_clear(c, HB_BLACK);
    hb_text(c, 10, 8, "TXFAIL", 3, HB_WHITE);
    if (g_msg)
        hb_text(c, 150, 12, g_msg, 2, HB_WHITE);
    for (int i = 0; i < 8; i++) {
        hb_fill_rect(c, 4 + i % 4 * 120, 50 + i / 4 * 110, 112, 100, HB_RGB(120, 30, 30));
        hb_text(c, 12 + i % 4 * 120, 90 + i / 4 * 110, g_name[i], 2, HB_WHITE);
    }
    hb_gfx_present();
}

static int button(void)
{
    hb_touch t;
    hb_touch_read(&t);
    return t.down && t.y >= 50 && t.y < 270 ? 1 + t.x / 120 + (t.y - 50) / 110 * 4 : 0;
}

/* 1 kHz-ish triangle; every call queues what there is room for */
static void feed(void)
{
    static int16_t tone[256];
    static bool made;
    for (int i = 0; !made && i < 256; i++)
        tone[i] = (int16_t)((i & 7) < 4 ? -6000 + (i & 7) * 4000 : 6000 - (i & 3) * 4000);
    made = true;
    while (hb_tx_write(tone, 256) == 256) {}
}

static void go_wrong(uint32_t how)
{
    switch (how) {
    case 2:                                         /* alive, but no more audio */
        while (hb_tx_active())
            hb_yield();
        return;
    case 3:
        for (;;) {}
    case 4:
        *(volatile uint32_t *)0xf0000000u = 1;      /* nothing there: data abort */
        return;
    case 5:
        __asm__ volatile("udf #0");
        return;
    case 6:
        __asm__ volatile("cpsid i");
        for (;;) {}
    case 7:                                         /* write over ourselves until it hurts */
        for (volatile uint32_t *p = (uint32_t *)0x20610000u; ; p++)
            *p = 0xffffffffu;
    }
}

int main(void)
{
    if (!hb_gfx_open())
        return 1;
    g_msg = "READY";
    draw();
    while (!hb_key_down(HB_KEY_EXIT)) {
        g_case = (uint32_t)button();
        if (g_case) {
            uint32_t drawn = 0;
            g_msg = hb_tx_open(HB_TX_MAX_MS);
            draw();
            while (hb_tx_active()) {
                feed();
                if (g_case == 8 && hb_key_down(HB_KEY_EXIT)) {      /* HOLD: until EXIT */
                    g_fault_ms = hb_tx_ms();
                    hb_tx_abort();
                }
                if (g_case != 8 && hb_tx_ms() >= FAIL_MS) {
                    g_fault_ms = hb_tx_ms();
                    if (g_case == 1)
                        return 0;                   /* without a word to the transmitter */
                    go_wrong(g_case);
                }
                if (g_case == 8 && hb_tx_ms() / 4000 != drawn) {
                    drawn = hb_tx_ms() / 4000;      /* the time-limit bar must survive this */
                    draw();
                }
                hb_yield();
            }
            if (!g_msg)
                g_msg = hb_tx_end_text();
            draw();
            while (hb_key_down(HB_KEY_EXIT) || button())
                hb_yield();
        }
        hb_yield();
    }
    return 0;
}
