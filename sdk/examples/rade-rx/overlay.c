#include "hb/app.h"
#include "hb/firmware.h"
#include "hb/input.h"
#include "overlay.h"

#define RX_FILE     "C:\\homebrew\\RADERX.BIN"      /* the app itself: its weights follow the header */
#define TX_FILE     "C:\\homebrew\\RADERX.TX"
#define RX_OFFSET   0x20u
#define PIECE       0x10000u

extern uint8_t __overlay[];             /* the linker script in build.py */

/* {bytes, sum of the words} of RADERX.BIN's part, then of RADERX.TX: build.py fills them in. The first is
 * the longer one: it also covers transmit.c's variables. */
const volatile uint32_t g_overlay_sums[4] = { 0x5355424f, 0, 0, 0 };

static enum side g_side = SIDE_RX;      /* the loader has read the app with the decoder's weights in place */

/* Reads up to `size` bytes from `offset` on. Returns how many, or -1. */
static int read_file(const char *path, uint32_t offset, uint8_t *buf, uint32_t size, bool yield)
{
    static uint32_t scratch[9];
    int h;
    int32_t got = 0;
    uint32_t total = 0;
    if (fw_rpc_wait(fw_file_open(path, 0, &h, scratch), FW_RPC_ERR_SELECT) != 0)
        return -1;
    bool ok = !offset || fw_rpc_wait(fw_file_seek(h, offset, 0, &got), FW_RPC_ERR_SELECT) == 0;
    while (ok && total < size) {
        uint32_t want = size - total < PIECE ? size - total : PIECE;
        got = 0;
        ok = fw_rpc_wait(fw_file_read(h, buf + total, want, &got), FW_RPC_ERR_SELECT) == 0 && got >= 0;
        if (!ok)
            break;
        total += (uint32_t)got;
        if ((uint32_t)got < want)
            break;
        if (yield)
            hb_yield();
    }
    fw_rpc_wait(fw_file_close(h, 0), FW_RPC_ERR_SELECT);
    return ok ? (int)total : -1;
}

bool overlay_load(enum side s)
{
    if (s == g_side)
        return true;
    uint32_t sum = 0;
    uint32_t n = g_overlay_sums[s == SIDE_RX ? 0 : 2], want = g_overlay_sums[s == SIDE_RX ? 1 : 3];
    g_side = SIDE_NONE;
    int got = s == SIDE_RX ? read_file(RX_FILE, RX_OFFSET, __overlay, n, true) : read_file(TX_FILE, 0, __overlay, n, true);
    if (got != (int)n)
        return false;
    for (const uint32_t *p = (const uint32_t *)__overlay, *end = p + n / 4; p < end; p++)
        sum += *p;
    if (sum != want)                    /* another version's file, or a bad card */
        return false;
    g_side = s;
    return true;
}

int read_text(const char *path, char *buf, int size)
{
    return read_file(path, 0, (uint8_t *)buf, (uint32_t)size, false);
}
