/* PTTTEST: the loader's PTT, microphone and end_with, without any modem. PTT sends a 1 kHz tone in 20 ms
 * symbols, two of them queued; let go: end_with() a 90 ms 2 kHz tone. The microphone's level is measured
 * the whole time. MENU while sending: hangs. */
#include "hb/app.h"
#include "hb/audio.h"
#include "hb/gfx.h"
#include "hb/input.h"
#include "hb/tx.h"
const char *volatile g_msg;
volatile uint32_t g_ptt, g_overs, g_mic_peak, g_mic_n, g_end, g_why, g_yields;
static const int16_t s1k[8] = {0, 5657, 8000, 5657, 0, -5657, -8000, -5657}, s2k[4] = {0, 8000, 0, -8000};
int main(void)
{
    static int16_t sym[160], eoo[720], in[512];
    for (int i = 0; i < 160; i++) sym[i] = s1k[i & 7];
    for (int i = 0; i < 720; i++) eoo[i] = s2k[i & 3];
    if (!hb_gfx_open_panel() || !hb_mic_open() || !hb_ptt_claim(true)) { g_msg = "NO"; return 1; }
    hb_text(hb_gfx_canvas(), 12, 10, "PTTTEST", 4, HB_WHITE); hb_gfx_present();
    g_msg = "READY";
    bool armed = false, over = false, ending = false; uint32_t w = 0;
    while (!hb_key_down(HB_KEY_EXIT)) {
        int n = hb_audio_read(in, 512), p = 0; for (int i = 0; i < n; i++) { int a = in[i] < 0 ? -in[i] : in[i]; if (a > p) p = a; } if (n) { g_mic_peak = p; g_mic_n += n; }
        if (over && hb_key_down(HB_KEY_MENU)) for (;;) {}
        g_ptt = hb_ptt(); if (!g_ptt) armed = true;
        if (over) {
            if (!hb_tx_active()) { over = false; g_end = hb_tx_end_reason(); g_msg = hb_tx_end_text(); }
            else if (!ending) {
                if (!g_ptt) { hb_tx_end_with(eoo, 720, 160); ending = true; }
                else { uint32_t due = hb_tx_ms() * 8 + 480; while (w < due) w += hb_tx_write(sym, 160); }     /* ponytail: paced by the clock, lead included */
            }
        } else if (g_ptt && armed) {
            const char *e = hb_tx_open(180000); armed = false; ending = false; w = 0;
            if (e) { g_msg = e; g_why++; } else { over = true; g_overs++; g_msg = "SENDING"; }
        }
        g_yields++; hb_yield();
    }
    return 0;
}
