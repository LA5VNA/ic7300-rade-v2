/* Touch and time (see hb/input.h). */
#include "hb/firmware.h"
#include "hb/input.h"
#include "runtime_internal.h"

void hb_touch_read(hb_touch *t)
{
    volatile uint8_t *r = fw_fp_regs;
    /* The SCIF3 RX path can update the register file between these reads; a torn X/Y pair
     * is at worst one sample off, the next read is whole. */
    t->x = r[FW_FP_TOUCH_X] << 8 | r[FW_FP_TOUCH_X + 1];
    t->y = r[FW_FP_TOUCH_Y] << 8 | r[FW_FP_TOUCH_Y + 1];
    /* The firmware's own reader (0x20064944) also takes 9999/9999 as "not touched". */
    t->down = r[FW_FP_TOUCH_TAG] == 0 && !(t->x == 9999 && t->y == 9999);
}

/* A key can go down and up again while the app draws (a full screen takes 30 ms and more). While the
 * app has sound open, the tick ISR looks at the keys too and notes when each was last down. */
#define KEY_BYTES   (FW_FP_KEYS_LAST - FW_FP_KEYS_FIRST + 1)
#define KEEP_MS     500u
static uint32_t g_key_ms[8 * KEY_BYTES];        /* set by the ISR, cleared by the reader; 0 = not seen */

void hb__keys_isr(void)
{
    for (int i = 0; i < KEY_BYTES; i++)
        for (unsigned now = fw_fp_regs[FW_FP_KEYS_FIRST + i], k = 8u * i; now; now >>= 1, k++)
            if (now & 1)
                __atomic_store_n(&g_key_ms[k], fw_tick_ms, __ATOMIC_RELAXED);
}

bool hb_key_down(int key)
{
    if (key < 0 || key >= 8 * KEY_BYTES)
        return false;
    uint32_t seen = __atomic_exchange_n(&g_key_ms[key], 0, __ATOMIC_RELAXED);
    return (fw_fp_regs[FW_FP_KEYS_FIRST + key / 8] >> (key % 8) & 1) || (seen && fw_tick_ms - seen < KEEP_MS);
}

uint32_t hb_millis(void)
{
    return fw_tick_ms;
}
