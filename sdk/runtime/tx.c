/* hb/tx.h: a thin layer over the loader's transmitter (sdk/loader/tx.c). */
#include "hb/tx.h"
#include "runtime_internal.h"

static volatile enum hb_tx_end g_end;           /* copies, for a debugger or a test */
static volatile uint32_t g_underruns;
static bool g_finishing;
static uint32_t g_warned;                       /* the seconds the banner shows, 0 = no banner */

static const struct hb_tx_ops *ops(void)
{
    struct hb_loader_api *api = hb__runtime_api();
    return api && api->abi_version >= 5 ? api->tx : 0;
}

const char *hb_tx_open(uint32_t max_ms)
{
    static const char *const why[] = {
        [HB_TX_ERR_BUSY] = "VOICE MEMORY IS BUSY",
        [HB_TX_ERR_KEYED] = "ALREADY TRANSMITTING",
        [HB_TX_ERR_MODE] = "SELECT A VOICE MODE, DATA OFF",
        [HB_TX_ERR_MOD] = "SET MOD INPUT TO INCLUDE MIC",
        [HB_TX_ERR_INHIBITED] = "TX INHIBITED (BAND EDGE?)",
    };
    if (!ops())
        return "NEEDS A NEWER LOADER (ABI V5)";
    uint32_t r = ops()->open(max_ms);
    if (!r) {
        g_end = HB_TX_END_NONE;
        g_finishing = false;
    }
    return r < sizeof why / sizeof *why ? why[r] : "CANNOT TRANSMIT";
}

int hb_tx_write(const int16_t *pcm, int n)
{
    return ops() && n > 0 ? (int)ops()->write(pcm, (uint32_t)n) : 0;
}

void hb_tx_finish(void)
{
    if (ops())
        ops()->finish();
    g_finishing = true;
}

void hb_tx_abort(void)
{
    if (ops())
        ops()->abort();
    hb_tx_active();
}

uint32_t hb_tx_left_ms(void)
{
    if (!ops() || !ops()->status->active || ops()->status->ms >= ops()->status->limit_ms)
        return 0;
    return ops()->status->limit_ms - ops()->status->ms;
}

/* Counts down on the screen before the time limit. Not for limits so short that it would be
 * there most of the time, nor when what is left in the queue ends by itself. */
static void warn(void)
{
    static char text[] = "TX ENDS IN 00 S";
    uint32_t left = (hb_tx_left_ms() + 999) / 1000;
    if (g_finishing || left > HB_TX_WARN_MS / 1000 ||
        ops()->status->limit_ms <= 2 * HB_TX_WARN_MS)
        left = 0;
    if (left == g_warned)
        return;
    g_warned = left;
    text[11] = (char)('0' + left / 10);
    text[12] = (char)('0' + left % 10);
    hb__gfx_banner(left ? text : 0);
}

bool hb_tx_active(void)
{
    if (!ops())
        return false;
    g_underruns = ops()->status->underruns;
    warn();
    if (ops()->status->active)
        return true;
    g_end = ops()->status->end;
    return false;
}

enum hb_tx_end hb_tx_end_reason(void)
{
    return g_end;
}

const char *hb_tx_end_text(void)
{
    static const char *const text[] = {
        [HB_TX_END_NONE] = "", [HB_TX_END_DONE] = "SENT", [HB_TX_END_ABORT] = "STOPPED",
        [HB_TX_END_LIMIT] = "STOPPED AT TIME LIMIT", [HB_TX_END_RADIO] = "STOPPED BY RADIO",
        [HB_TX_END_NO_TX] = "RADIO DID NOT START TRANSMITTING",
        [HB_TX_END_STARVED] = "STOPPED: NO AUDIO", [HB_TX_END_HANG] = "",
        [HB_TX_END_FREQ] = "STOPPED: FREQUENCY CHANGED",
    };
    return text[g_end];
}

uint32_t hb_tx_ms(void)
{
    return ops() ? ops()->status->ms : 0;
}

uint32_t hb_tx_underruns(void)
{
    return g_underruns;
}

void hb_tx_end_with(const int16_t *pcm, int n, int period)
{
    struct hb_loader_api *api = hb__runtime_api();
    if (ops() && api->abi_version >= 6 && n >= 0 && period > 0 &&
        ops()->end_with(pcm, (uint32_t)n, (uint32_t)period))
        g_finishing = true;
    else
        hb_tx_finish();
}

bool hb_ptt_claim(bool on)
{
    struct hb_loader_api *api = hb__runtime_api();
    if (!api || api->abi_version < 6)
        return false;
    api->ptt_claim = on;
    return true;
}

bool hb_ptt(void)
{
    struct hb_loader_api *api = hb__runtime_api();
    return api && api->abi_version >= 6 && api->ptt;
}

bool hb_tx_on_air(void)
{
    return hb_tx_active() && (*(volatile uint8_t *)0x203902d4 & 0x80);
}
