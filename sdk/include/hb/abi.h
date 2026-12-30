/* Homebrew loader <-> app ABI (v6).
 *
 * The loader (sdk/loader/, flashed once as part of a modified body.bin) reads APP.BIN from the
 * SD card into HB_APP_REGION, checks its header, and calls header->entry(api) on the UI thread
 * (main_idle_loop's context -- the same thread that renders the screen and processes touches).
 *
 * An app that needs to keep running after entry() returns sets api->idle_hook: the loader then
 * calls it once per main_idle_loop pass until the app clears it again. While idle_hook is set the
 * app counts as resident, and the loader refuses to load another APP.BIN over it.
 *
 * An app that wants the touchscreen and keys to itself sets api->input_grab: the loader then
 * skips the firmware's own touch/key handling (ui_input_poll_tick) while keeping its key
 * shadow in sync, so nothing the app sees reaches the screen underneath. The dials are not
 * grabbed.
 *
 * An app that wants the receiver's audio sets api->audio_hook (v4): the loader calls it with
 * every 36-sample block of DX_REC L -- the demodulated RX audio at 48 kHz, before AF gain
 * (notes/dsp-protocol.md) -- right after the firmware has queued the same block for its own
 * reader. It is called from the 250 us system-tick ISR (ssif0_rx_pump_dx_rec), 1333 times a
 * second: copy the samples and return; no firmware calls, no floating point, no waiting. The
 * loader clears it once the app is gone. hb/audio.h wraps it.
 *
 * An app that wants to transmit its own audio uses api->tx (v5): keying, the audio queue and
 * every guard that ends a transmission are the loader's (sdk/loader/tx.c), so an app that
 * returns, hangs or crashes can't leave the radio transmitting. hb/tx.h wraps it.
 *
 * An app that transmits when the operator says so sets api->ptt_claim (v6): PTT, SEND, the TRANSMIT
 * key and CI-V 1c 00 then no longer make the radio transmit the microphone, nor does VOX. They show
 * up in api->ptt instead, and the app decides. The radio gets its PTT back when the app clears the
 * claim or is gone, but not before PTT has been let go: a dead app never turns into a live microphone.
 *
 * From v6 the block audio_hook gets is followed by 36 samples of DX_REC R (samples[36..71]): the
 * microphone at 48 kHz as the DSP sends it to the recorder. hb_mic_open() in hb/audio.h wraps it.
 *
 * Apps don't normally touch any of this directly -- sdk/runtime/ builds the header and drives
 * idle_hook for them (see hb/app.h).
 */
#ifndef HB_ABI_H
#define HB_ABI_H

#define HB_ABI_VERSION      6u      /* v6: PTT, microphone, tx->end_with; v5: tx; v4: audio_hook; v3: 1 MB region, framebuffers moved, heap */
#define HB_ABI_OLDEST       4u      /* the loader still runs v4 apps: later versions only added fields */
#define HB_APP_MAGIC        0x31304248u     /* "HB01" */

/* The homebrew RAM map (v3). 0x20600000-0x207fffff is ordinary cached, executable RAM that
 * the firmware never uses: its own RAM ends with the mode stacks at 0x205dcf60, and a marker
 * sweep plus a static trace found nothing of it above that (notes/memory-map.md). The loader
 * itself sits at 0x20600000.
 *
 *   0x20610000  HB_APP_REGION   1 MB: the app image (code + data + bss + stack)
 *   0x20710000  HB_FB0          two 480x272 RGB565 framebuffers for sdk/runtime/gfx.c
 *   0x20750000  HB_FB1
 *   0x20790000  HB_HEAP         448 KB: hb_malloc() (sdk/runtime/heap.c)
 *   0x20800000  HB_HEAP_END     (above: execute-never, then firmware page tables and GPU RAM)
 *
 * A big app (sdk/tools/build_app.py --big, v5) gets everything up to 0x20800000 as one region
 * instead: no heap and no full-screen framebuffers, but hb_gfx_open_panel()'s half screen, in the
 * free RAM below the loader. The loader doesn't care which kind it loads.
 *
 *   0x205dd000  HB_PANEL_FB     480x136 RGB565
 *   0x20610000  HB_APP_REGION   1984 KB
 */
#define HB_APP_REGION       0x20610000u
#define HB_APP_MAX_SIZE     0x001f0000u     /* what the loader accepts: a big app's region */
#define HB_PANEL_FB         0x205dd000u     /* up to the loader: 140 KB */
#define HB_FB0              0x20710000u
#define HB_FB1              0x20750000u     /* each 480*272*2 = 0x3fc00 bytes */
#define HB_HEAP             0x20790000u
#define HB_HEAP_END         0x20800000u

/* Firmware build the loader was built for -- the runtime refuses to run against any other,
 * since hb/firmware.h's addresses are only valid for this one. */
#define HB_FW_142           0x0142u

#ifndef __ASSEMBLER__
#include <stdint.h>

struct hb_app_header {          /* first 16 bytes of APP.BIN, at HB_APP_REGION */
    uint32_t magic;             /* HB_APP_MAGIC */
    uint32_t abi_version;       /* HB_ABI_VERSION the app was built against */
    uint32_t entry;             /* void entry(struct hb_loader_api *) -- absolute address */
    uint32_t image_end;         /* end of the app's RAM footprint (incl. bss + stack) */
};

/* What open() returns: 0 = keying, else why not. */
enum {
    HB_TX_ERR_BUSY = 1,         /* voice memory or the previous transmission still at work */
    HB_TX_ERR_KEYED,            /* the radio is already transmitting */
    HB_TX_ERR_MODE,             /* not a voice mode with DATA off */
    HB_TX_ERR_MOD,              /* MOD INPUT doesn't include MIC */
    HB_TX_ERR_INHIBITED,        /* band edge, TX inhibit */
};

/* Why a transmission ended (hb_tx_status.end). */
enum hb_tx_end {
    HB_TX_END_NONE, HB_TX_END_DONE, HB_TX_END_ABORT, HB_TX_END_LIMIT, HB_TX_END_RADIO,
    HB_TX_END_NO_TX, HB_TX_END_STARVED, HB_TX_END_HANG, HB_TX_END_FREQ,
};

#define HB_TX_MAX_MS        360000u /* hard ceiling, whatever open() is asked for */
#define HB_TX_WARN_MS       15000u  /* the SDK warns on the screen this long before it */
#define HB_TX_QUEUE         8192u   /* samples: 1.02 s */

struct hb_tx_status {
    volatile uint32_t active;       /* nonzero from open() until released, by anyone */
    volatile uint32_t end;          /* enum hb_tx_end, once not active */
    volatile uint32_t ms;           /* time since open() */
    volatile uint32_t underruns;    /* 0.75 ms blocks sent as silence: the app was too slow */
    volatile uint32_t limit_ms;     /* the time limit in force */
};

/* Call these on the UI thread (from the app); none of them waits. */
struct hb_tx_ops {
    uint32_t (*open)(uint32_t max_ms);
    uint32_t (*write)(const int16_t *pcm, uint32_t n);  /* 8 kHz; returns how many it took */
    void (*finish)(void);                               /* play out the queue, then release */
    void (*abort)(void);                                /* release now */
    const struct hb_tx_status *status;
    /* v6: end at once but cleanly. What is queued is dropped, n samples of `pcm` follow instead, then
     * as finish(). `pcm` repeats itself every `period` samples and is sent in step with the samples
     * written before (counted from open()), wherever the cut falls. Returns 0 if it could not (not
     * transmitting, less than a period, or n too large for the queue). */
    uint32_t (*end_with)(const int16_t *pcm, uint32_t n, uint32_t period);
};

struct hb_loader_api {
    uint32_t abi_version;               /* HB_ABI_VERSION */
    uint32_t fw_build;                  /* HB_FW_142 */
    void (*volatile idle_hook)(void);   /* app-owned: called every main_idle_loop pass if set */
    volatile uint32_t input_grab;       /* app-owned: nonzero = firmware ignores touch/keys */
    /* app-owned (v4): called from the tick ISR with each 36-sample 48 kHz RX-audio block */
    void (*volatile audio_hook)(const int16_t *samples, uint32_t n);
    const struct hb_tx_ops *tx;         /* v5 */
    volatile uint32_t rx_mute;          /* app-owned (v5): nonzero = received audio off the speaker */
    volatile uint32_t ptt_claim;        /* app-owned (v6): nonzero = PTT is the app's, see above */
    volatile uint32_t ptt;              /* v6: nonzero while the operator asks to transmit */
};

typedef void (*hb_app_entry_fn)(struct hb_loader_api *api);
#endif

#endif
