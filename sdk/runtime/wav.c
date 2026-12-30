#include "hb/wav.h"

#include <stdbool.h>

#include "hb/firmware.h"

#define CHUNK       0x8000

static uint32_t g_scratch[9];

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static int read_file(const char *path, uint8_t *buf, int size)
{
    int h, total = 0;
    if (fw_rpc_wait(fw_file_open(path, 0, &h, g_scratch), FW_RPC_ERR_SELECT) != 0)
        return -1;
    while (total < size) {
        int want = size - total < CHUNK ? size - total : CHUNK;
        int32_t got = 0;
        if (fw_rpc_wait(fw_file_read(h, buf + total, (uint32_t)want, &got), FW_RPC_ERR_SELECT) != 0 ||
            got < 0) {
            total = -1;
            break;
        }
        total += got;
        if (got < want)
            break;
    }
    fw_rpc_wait(fw_file_close(h, 0), FW_RPC_ERR_SELECT);
    return total;
}

const char *hb_wav_load(const char *path, int rate, void *buf, int size,
                        const int16_t **pcm, int *samples)
{
    const uint8_t *file = buf;
    int len = read_file(path, buf, size);
    if (len < 0)
        return "CANNOT READ THE WAV FILE";
    if (len < 12 || le32(file) != 0x46464952 || le32(file + 8) != 0x45564157)
        return "NOT A WAV FILE";
    bool fmt_ok = false;
    for (uint32_t at = 12; at + 8 <= (uint32_t)len;) {
        uint32_t id = le32(file + at), n = le32(file + at + 4), left = (uint32_t)len - at - 8;
        const uint8_t *p = file + at + 8;
        if (id == 0x20746d66 && n >= 16 && n <= left)       /* PCM, mono, 16-bit */
            fmt_ok = le32(p) == 0x00010001 && le32(p + 4) == (uint32_t)rate &&
                     le32(p + 12) == 0x00100002;
        if (id == 0x61746164) {
            if (!fmt_ok || ((uintptr_t)p & 1))
                break;
            if (n > left)
                return "THE WAV FILE IS TOO LONG";
            *pcm = (const int16_t *)p;
            *samples = (int)(n / 2);
            return *samples ? 0 : "THE WAV FILE IS EMPTY";
        }
        if (n > left)
            break;
        at += 8 + n + (n & 1);
    }
    return rate == 8000 ? "NEED 8 KHZ MONO 16-BIT PCM" : "WRONG WAV FORMAT";
}
