/* Transmit your own audio (loader ABI v5; end_with and PTT v6. An app needs a loader at least as new as the SDK it was built with). Full description: sdk/api/transmit.md.
 *
 *     const char *why = hb_tx_open(20000);         // NULL = keying; else why not, for the screen
 *     while (more && hb_tx_active()) {
 *         n = hb_tx_write(pcm, count);             // 8 kHz mono; takes what there is room for
 *         hb_yield();
 *     }
 *     hb_tx_finish();                              // play out the queue, then unkey
 *     while (hb_tx_active()) hb_yield();
 *
 * Nothing here waits, so the app can watch EXIT from the first moment; hb_tx_abort() unkeys at
 * once. The loader ends the transmission by itself when the app returns, stops writing audio
 * (0.5 s after the queue has run dry), hangs or crashes, when the frequency changes, and at the
 * time limit: at most 6 minutes. The last 15 seconds before it count down in a bar across the
 * top of the screen, drawn from hb_tx_active(): call that in the loop, as above.
 */
#ifndef HB_TX_H
#define HB_TX_H

#include <stdbool.h>
#include <stdint.h>

#include "hb/abi.h"             /* enum hb_tx_end, HB_TX_MAX_MS, HB_TX_QUEUE */

#define HB_TX_RATE      8000

const char *hb_tx_open(uint32_t max_ms);
int hb_tx_write(const int16_t *pcm, int n);     /* returns how many samples were queued */
void hb_tx_finish(void);
void hb_tx_abort(void);
/* End at once but cleanly (ABI v6): what is queued is dropped, n samples of pcm are sent instead, then it
 * unkeys. pcm repeats itself every `period` samples and is sent in step with the samples written before,
 * wherever the cut falls. For a modem: the end-of-over, on the symbols' grid.
 * On an older loader, or when it cannot be done, the same as hb_tx_finish(). */
void hb_tx_end_with(const int16_t *pcm, int n, int period);
bool hb_tx_active(void);                        /* false once unkeyed, by anyone */
enum hb_tx_end hb_tx_end_reason(void);
const char *hb_tx_end_text(void);               /* the same for the screen, in capitals */
bool hb_tx_on_air(void);                        /* the radio has keyed; sound follows 100 ms later */
uint32_t hb_tx_ms(void);                        /* time since hb_tx_open() */
uint32_t hb_tx_left_ms(void);                   /* until the time limit; 0 when not active */
uint32_t hb_tx_underruns(void);                 /* 0.75 ms blocks of silence: app too slow */

/* PTT for the app (ABI v6). After hb_ptt_claim(true), PTT, SEND, the TRANSMIT key (on/off) and CI-V
 * 1c 00 no longer make the radio transmit the microphone; hb_ptt() tells the app that the operator asks,
 * and hb_tx_open() is up to the app. After a transmission has ended for any other reason than PTT let go,
 * wait for hb_ptt() to be false before the next one. The radio gets its PTT back when the app returns,
 * hangs or crashes, once PTT is no longer held. Returns false on an older loader. */
bool hb_ptt_claim(bool on);
bool hb_ptt(void);

#endif
