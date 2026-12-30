/* The loader's transmitter (ABI v5 and v6, hb/abi.h struct hb_tx_ops; apps use it through hb/tx.h).
 *
 * It lives in the loader and not in the app so that nothing an app does -- returning, hanging,
 * crashing, writing over its own memory -- can leave the radio transmitting.
 *
 * Keying: the firmware's voice-memory transmitter has a state byte. Any nonzero state means
 * "voice memory is transmitting": the DSP modulates from DR_AF R. voice_tx_state_machine
 * (0x2004b8e8, once per UI pass) dispatches states 1-8 and does nothing for higher ones, but runs
 * its guards (mode change, TX inhibit, SD card, MOD input) for all of them. We use state 9.
 *
 * Audio: hb__tx_tick() runs in the tick ISR once per 0.75 ms DR_AF block and keeps the firmware's
 * txR ring full from g_ring.
 *
 * What ends a transmission, and what notices it:
 *   app calls finish()/abort(), or is gone     UI thread
 *   time limit, no audio, radio never keyed,   ISR; the firmware unkeys on its next UI pass
 *     frequency changed
 *   UI thread stands still (app in a loop)     ISR, 1 s: restarts the radio
 *   ISR stands still (abort handlers are       hardware watchdog, about 0.13 s: restarts the radio
 *     endless loops with interrupts off)
 */
#include <stdbool.h>

#include "hb/abi.h"
#include "hb/firmware.h"

/* {slot, repeat, state, ptt_request, ptt_lock, ...} */
#define vtx                 ((volatile uint8_t *)0x203902c9)
#define VTX_STATE           2
#define VTX_PTT             3
#define VTX_LOCK            4
#define VTX_STATE_APP       9
#define fw_vtx_start        FW_FN(0x2004b724, void, (int slot))
#define fw_vtx_stop         FW_FN(0x2004b74c, void, (void))
#define fw_tx_inhibited     FW_FN(0x2001344c, int, (void))
#define fw_mod_is_mic       FW_FN(0x2001fc60, int, (void))
#define fw_mode_class       FW_FN(0x200130a0, int, (int mode))      /* 0, 3, 4 = voice modes */
#define fw_mode_regs        ((volatile uint8_t *)0x203deeb8)
/* What the radio transmits on: memory channel, split and VFO taken into account. Only reads. */
#define fw_tx_freq          FW_FN(0x200623bc, uint32_t, (void))
#define fw_vfo              ((volatile uint32_t *)0x203deaac)       /* [1] receive, [3] split TX, Hz */
/* The offset RIT and dTX share (CI-V 21 00, the MULTI dial), and whether dTX applies it (21 02). RIT has
 * a flag of its own: it moves the receiver only, so it doesn't matter here. */
#define fw_dtx_on           (*(volatile uint8_t *)0x203def46)
#define fw_dtx_hz           (*(volatile int16_t *)0x203def48)
#define fw_player_busy      (*(volatile uint8_t *)0x203da3d0)
#define fw_tx_on            ((*(volatile uint8_t *)0x203902d4) & 0x80)
/* PTT requests as last collected by the firmware's combiner (0x200653c8, every UI pass) */
#define fw_ptt_from_vtx     ((*(volatile uint16_t *)0x203903fc) & 0x1000)

/* txR: 8 records of 6 samples, one per 0.75 ms block of DR_AF R */
#define TXR_BLOCK           6
#define TXR_USABLE          7
#define fw_txr_free         FW_FN(0x2005f9d4, unsigned, (void))
#define fw_txr_push         FW_FN(0x2005fa14, void, (const int16_t *six))

#define MS_TO_BLOCKS(ms)    ((ms) * 4u / 3u)
#define BLOCKS_TO_MS(b)     ((b) * 3u / 4u)
#define RING                HB_TX_QUEUE
#define LEAD_BLOCKS         MS_TO_BLOCKS(100)   /* silence once transmitting */
#define TAIL_BLOCKS         MS_TO_BLOCKS(21)    /* silence before unkeying */
#define END_WITH_TAIL       MS_TO_BLOCKS(3)     /* ... after end_with(): PTT is up, the ending repeats itself */
#define FADE                16u                 /* samples: end_with()'s ending comes in over 2 ms */
#define KEY_BLOCKS          MS_TO_BLOCKS(1000)  /* the radio must have keyed by then */
#define STARVE_BLOCKS       MS_TO_BLOCKS(500)   /* queue empty this long: the app has stopped */
#define UI_DEAD_BLOCKS      MS_TO_BLOCKS(1000)  /* no UI pass this long: the app hangs */
#define UNKEY_BLOCKS        MS_TO_BLOCKS(400)   /* released, but the radio is still keyed */
#define WDT_KICK_BLOCKS     16u                 /* 12 ms */

static _Alignas(4) int16_t g_ring[RING];
static volatile uint32_t g_w, g_r;      /* free-running; g_w written by the app, g_r by the ISR */
static volatile bool g_open;            /* we hold (or have asked for) the transmitter */
static volatile bool g_watch;           /* from keying until the radio is seen to be receiving */
static volatile bool g_ending;
static uint32_t g_tail;                 /* blocks of silence when ending */
static uint32_t g_blocks, g_max_blocks, g_on_block, g_empty, g_released;
static uint32_t g_freq[4];              /* the frequencies at open() */
static uint32_t g_ui_block;             /* when the UI thread last ran */
static volatile uint32_t g_ui_passes;
static uint32_t g_ui_seen;
static bool g_restarting;
static volatile bool g_cleanup;        /* the stock stop function still has to run (UI thread) */

struct hb_tx_status hb__tx_status;

/* ---- the watchdog ----------------------------------------------------------------------- */

#define wdt                 ((volatile uint16_t *)0xfcfe0000)
#define WDT_CSR             0
#define WDT_CNT             1
#define WDT_RCSR            2

/* Overflow after 256 counts of P0/16384 (0.126 s at 33.3 MHz) resets the chip: the firmware's own
 * restart sequence, except that it starts at 0xfe to make it immediate. */
static void wdt_start(uint8_t count)
{
    wdt[WDT_RCSR] = 0x5a5f;
    wdt[WDT_CNT] = (uint16_t)(0x5a00 | count);
    wdt[WDT_CSR] = 0xa57f;
}

static void wdt_stop(void)
{
    wdt[WDT_CSR] = 0xa518;
    wdt[WDT_CNT] = 0x5a00;
}

static void restart_radio(void)
{
    if (!g_restarting)                  /* once: writing the counter again would delay it */
        wdt_start(0xfe);
    g_restarting = true;
}

/* ---- releasing -------------------------------------------------------------------------- */

/* Any context. Silence at once; the PTT combiner sees the cleared request on its next UI pass. */
static void release(uint32_t why)
{
    if (!g_open)
        return;
    g_open = false;
    if (vtx[VTX_STATE] == VTX_STATE_APP) {
        vtx[VTX_PTT] = 0;
        vtx[VTX_STATE] = 0;
        g_cleanup = true;
    }
    g_released = g_blocks;
    hb__tx_status.end = why;
    hb__tx_status.active = 0;
}

static void read_freq(uint32_t f[4])
{
    f[0] = fw_tx_freq();
    f[1] = fw_vfo[1];
    f[2] = fw_vfo[3];
    f[3] = fw_dtx_on ? (uint32_t)(int32_t)fw_dtx_hz : 0;
}

static bool freq_changed(void)
{
    uint32_t f[4];
    read_freq(f);
    return f[0] != g_freq[0] || f[1] != g_freq[1] || f[2] != g_freq[2] || f[3] != g_freq[3];
}

/* Tick ISR, every 0.75 ms (the RX block clock, which is also the DR_AF block clock). */
void hb__tx_tick(void)
{
    if (!g_watch || g_restarting)
        return;
    uint32_t now = ++g_blocks;

    if (g_ui_seen != g_ui_passes) {
        g_ui_seen = g_ui_passes;
        g_ui_block = now;
    }
    if (now - g_ui_block > UI_DEAD_BLOCKS) {
        release(HB_TX_END_HANG);
        restart_radio();                /* only the UI thread could have unkeyed the radio */
        return;
    }
    if (now % WDT_KICK_BLOCKS == 0)
        wdt[WDT_CNT] = 0x5a00;

    if (!g_open) {                      /* released: watch until the radio really is receiving */
        if (!fw_tx_on && !fw_ptt_from_vtx) {
            g_watch = false;
            wdt_stop();
        } else if (fw_ptt_from_vtx && now - g_released > UNKEY_BLOCKS) {
            restart_radio();
        }
        return;
    }

    hb__tx_status.ms = BLOCKS_TO_MS(now);
    if (now >= g_max_blocks) {
        release(HB_TX_END_LIMIT);
        return;
    }
    if (vtx[VTX_STATE] != VTX_STATE_APP) {
        release(HB_TX_END_RADIO);       /* a firmware guard got there first */
        return;
    }
    if (freq_changed()) {
        release(HB_TX_END_FREQ);
        return;
    }
    if (!g_on_block) {
        if (fw_tx_on)
            g_on_block = now;
        else if (now > KEY_BLOCKS)
            release(HB_TX_END_NO_TX);
        return;
    }
    if (now - g_on_block < LEAD_BLOCKS)
        return;

    for (unsigned room = fw_txr_free(); room; room--) {
        uint32_t have = g_w - g_r;
        if (have < TXR_BLOCK && !(g_ending && have)) {
            if (room < TXR_USABLE)
                return;                 /* still something on its way out */
            g_empty++;
            if (g_ending) {
                if (g_empty > g_tail)
                    release(HB_TX_END_DONE);
            } else {
                if (g_r)
                    hb__tx_status.underruns++;
                if (g_empty > STARVE_BLOCKS)
                    release(HB_TX_END_STARVED);
            }
            return;
        }
        __asm__ volatile("dmb" ::: "memory");   /* index before the samples */
        _Alignas(4) int16_t six[TXR_BLOCK];
        uint32_t n = have < TXR_BLOCK ? have : TXR_BLOCK;
        for (uint32_t i = 0; i < TXR_BLOCK; i++)
            six[i] = i < n ? g_ring[(g_r + i) & (RING - 1)] : 0;
        g_r += n;
        g_empty = 0;
        fw_txr_push(six);
    }
}

/* UI thread, every main_idle_loop pass. True in the pass after a transmission has ended. */
bool hb__tx_ui_pass(bool app_resident)
{
    bool ended = g_cleanup;
    g_ui_passes++;
    if (!app_resident)
        release(HB_TX_END_ABORT);       /* the app is gone, whatever it left behind */
    if (g_cleanup) {
        g_cleanup = false;
        if (!vtx[VTX_STATE]) {
            vtx[VTX_STATE] = VTX_STATE_APP;     /* the stock stop does nothing in state 0 */
            fw_vtx_stop();
        }
    }
    return ended || g_cleanup;
}

/* ---- struct hb_tx_ops: called by the app, on the UI thread --------------------------------- */

static uint32_t tx_open(uint32_t max_ms)
{
    int cls = fw_mode_class(fw_mode_regs[11] >> 4);
    if (g_watch || g_cleanup || vtx[VTX_STATE] || fw_player_busy)
        return HB_TX_ERR_BUSY;
    if (fw_tx_on)
        return HB_TX_ERR_KEYED;
    if (cls == 1 || cls == 2 || (fw_mode_regs[12] & 3))     /* the stock T1-T8 conditions */
        return HB_TX_ERR_MODE;
    if (!fw_mod_is_mic())
        return HB_TX_ERR_MOD;
    if (fw_tx_inhibited())
        return HB_TX_ERR_INHIBITED;

    if (max_ms > HB_TX_MAX_MS)
        max_ms = HB_TX_MAX_MS;
    g_w = g_r = 0;
    g_blocks = g_on_block = g_empty = g_released = g_ui_block = 0;
    g_ui_seen = g_ui_passes;
    g_max_blocks = MS_TO_BLOCKS(max_ms);
    g_ending = false;
    g_tail = TAIL_BLOCKS;
    read_freq(g_freq);
    hb__tx_status = (struct hb_tx_status){ .active = 1, .limit_ms = max_ms };
    __asm__ volatile("dmb" ::: "memory");

    /* Stock start (it snapshots band and mode for the guards), then straight to our state. No
     * firmware UI code runs in between: we are on the UI thread. The ISR's guard starts last,
     * when there is a state for it to look at, and before the firmware can act on the request. */
    fw_vtx_start(0);
    vtx[VTX_LOCK] = 0;
    vtx[VTX_STATE] = VTX_STATE_APP;
    vtx[VTX_PTT] = 1;
    g_open = true;
    wdt_start(0);
    g_watch = true;
    return 0;
}

static uint32_t tx_write(const int16_t *pcm, uint32_t n)
{
    uint32_t w = g_w, done = 0;
    if (!g_open || g_ending)
        return 0;
    while (done < n && w - g_r < RING)
        g_ring[w++ & (RING - 1)] = pcm[done++];
    __asm__ volatile("dmb" ::: "memory");       /* samples before the index */
    g_w = w;
    return done;
}

/* The ISR plays on while this runs, so the cut is made a little ahead of where it reads. It doesn't wait for
 * the end of a period: the ending is taken up at the place in its period where the cut happens to be, from
 * the second period on, as the first may hold a filter's run-in. */
static uint32_t tx_end_with(const int16_t *pcm, uint32_t n, uint32_t period)
{
    uint32_t r = g_r, end = r + 3 * TXR_BLOCK;
    if (!g_open || g_ending || !period || n < period || n > RING / 2)
        return 0;
    if ((int32_t)(g_w - end) < 0)
        end = g_w;                      /* less than that is queued: all of it goes out */
    if (end - r + n > RING)
        return 0;
    uint32_t at = end % period + period, old = g_w - end;
    for (uint32_t i = 0; i < n; i++, at++) {
        int16_t *q = &g_ring[(end + i) & (RING - 1)];
        while (at >= n)
            at -= period;
        int32_t from = i < old ? *q : 0, in = i < FADE ? (int32_t)i : (int32_t)FADE;
        *q = (int16_t)(from + (pcm[at] - from) * in / (int32_t)FADE);
    }
    __asm__ volatile("dmb" ::: "memory");
    g_w = end + n;
    g_tail = END_WITH_TAIL;
    __asm__ volatile("dmb" ::: "memory");
    g_ending = true;
    return 1;
}

static void tx_finish(void)
{
    g_ending = true;
}

static void tx_abort(void)
{
    release(vtx[VTX_STATE] == VTX_STATE_APP ? HB_TX_END_ABORT : HB_TX_END_RADIO);
}

const struct hb_tx_ops hb__tx_ops = {
    .open = tx_open,
    .write = tx_write,
    .finish = tx_finish,
    .abort = tx_abort,
    .status = &hb__tx_status,
    .end_with = tx_end_with,
};
