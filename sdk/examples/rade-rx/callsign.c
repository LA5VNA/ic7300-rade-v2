#include <math.h>
#include <stdint.h>
#include <string.h>
#include "callsign.h"
#include "callsign_code.h"

#define PAYLOAD     56          /* bits: CRC 8, last block 1, block number 2, characters 42, zero 3 */
#define TRIES       5           /* rounds of the decoder: a block that is really there needs few */
/* Of the 56 parity checks, noise fails 28, give or take 4. Only a block that fails fewer than this is worth
 * the decoder's time; with one bit in ten wrong about 20 fail. */
#define WORTH_IT    21

static char upper(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }
static int valid(char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/'; }
/* '0'-'9' are 1-10, 'A'-'Z' 11-36, '/' 37; 0 is no more characters */
static unsigned code(char c) { return c == '/' ? 37 : c >= 'A' ? (unsigned)(c - 'A') + 11 : (unsigned)(c - '0') + 1; }
static char letter(unsigned v) { return "\0" "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ/"[v]; }

/* CRC-8, polynomial 0x1D, over the block's number, whether it is the last one, and its characters' codes */
static unsigned crc(unsigned block, unsigned last, const unsigned char *codes)
{
    unsigned c = 0;
    for (int k = -1; k < CALL_BLOCK; k++) {
        c ^= k < 0 ? block | last << 2 : codes[k];
        for (int i = 0; i < 8; i++)
            c = c & 0x80 ? (c << 1 ^ 0x1d) & 0xff : c << 1;
    }
    return c;
}

/* The order on the air: bit i of the codeword (payload, then parity) goes out as number place(i). */
static int place(int i) { return 37 * i % CALL_BITS; }

static void encode(unsigned char *out, const char *s, int n, unsigned block, unsigned last)
{
    unsigned char c[CALL_BLOCK] = { 0 };
    uint64_t v = 0;
    for (int i = 0; i < CALL_BLOCK; i++) {
        if (i < n)
            c[i] = (unsigned char)code(s[i]);
        v = v * 38 + c[i];
    }
    v = v << 11 | block << 9 | last << 8 | crc(block, last, c);
    for (int i = 0; i < PAYLOAD; i++)
        out[place(i)] = v >> i & 1;
    for (int i = 0, p = 0; i < PAYLOAD; i++)
        out[place(PAYLOAD + i)] = (unsigned char)(p ^= __builtin_parityll(v & code_row[i]));
}

const char *call_settings(struct call_tx *t, const char *file, int len)
{
    memset(t, 0, sizeof *t);
    for (int i = 0; i < len;) {
        int end = i;
        while (end < len && file[end] != '\n' && file[end] != '\r')
            end++;
        char s[32];
        int n = 0;
        for (; i < end; i++)
            if (file[i] != ' ' && file[i] != '\t' && n < (int)sizeof s - 1)
                s[n++] = upper(file[i]);
        s[n] = 0;
        i = end + 1;
        if (strncmp(s, "CALL=", 5))
            continue;
        n -= 5;
        if (n < CALL_MIN || n > CALL_MAX)
            return "CALL SIGN: 3-10 CHARACTERS";
        int letters = 0, digits = 0;
        for (int k = 0; k < n; k++) {
            if (!valid(s[5 + k]))
                return "CALL SIGN: A-Z, 0-9 AND / ONLY";
            letters += s[5 + k] >= 'A';
            digits += s[5 + k] >= '0' && s[5 + k] <= '9';
        }
        if (strstr(s + 5, "N0CALL") || strstr(s + 5, "NOCALL"))     /* with /P and the like too */
            return "CALL SIGN: NOT N0CALL, SEE RADERX.TXT";
        if (!letters || !digits)
            return "CALL SIGN: NEEDS LETTERS AND DIGITS";
        memcpy(t->call, s + 5, (unsigned)n + 1);
        const int blocks = (n + CALL_BLOCK - 1) / CALL_BLOCK;
        for (int b = 0; b < blocks; b++)
            encode(t->bit[b], s + 5 + b * CALL_BLOCK, n - b * CALL_BLOCK, (unsigned)b, b == blocks - 1);
        t->bits = blocks * CALL_BITS;
        return 0;
    }
    return "NO CALL= LINE";
}

float call_next(struct call_tx *t)
{
    if (!t->bits)
        return 1;                       /* what FreeDV reads as no text: all zeros has a wrong CRC */
    int one = t->bit[t->at / CALL_BITS][t->at % CALL_BITS];
    t->at = (t->at + 1) % t->bits;
    return one ? -1 : 1;
}

/* x: how sure each bit is to be a zero, in the codeword's order. 1 if it is, or can be made, a codeword. */
static int decode(const float *x, uint64_t *payload)
{
    static float msg[PAYLOAD][16];      /* check to bit */
    static unsigned char col[PAYLOAD][16], deg[PAYLOAD];
    if (!deg[0])
        for (int i = 0; i < PAYLOAD; i++) {
            for (int j = 0; j < PAYLOAD; j++)
                if (code_row[i] >> j & 1)
                    col[i][deg[i]++] = (unsigned char)j;
            if (i)
                col[i][deg[i]++] = (unsigned char)(PAYLOAD + i - 1);
            col[i][deg[i]++] = (unsigned char)(PAYLOAD + i);
        }
    float sum[CALL_BITS];
    memcpy(sum, x, sizeof sum);
    memset(msg, 0, sizeof msg);
    for (int try = 0; try <= TRIES; try++) {
        int fail = 0;
        for (int i = 0; i < PAYLOAD; i++) {
            int odd = 0;
            for (int k = 0; k < deg[i]; k++)
                odd ^= sum[col[i][k]] < 0;
            fail += odd;
        }
        if (!fail) {
            *payload = 0;
            for (int j = 0; j < PAYLOAD; j++)
                *payload |= (uint64_t)(sum[j] < 0) << j;
            return 1;
        }
        if (!try && fail >= WORTH_IT)
            return 0;
        /* Min-sum: each check tells each of its bits what the others make of it, as sure as the least sure
         * of them, less a fifth. The next check uses that at once. */
        for (int i = 0; i < PAYLOAD; i++) {
            float in[16], a = 1e9f, b = 1e9f;
            int odd = 0, least = 0;
            for (int k = 0; k < deg[i]; k++) {
                in[k] = sum[col[i][k]] - msg[i][k];
                float m = fabsf(in[k]);
                odd ^= in[k] < 0;
                if (m < a) {
                    b = a;
                    a = m;
                    least = k;
                } else if (m < b) {
                    b = m;
                }
            }
            for (int k = 0; k < deg[i]; k++) {
                float m = .8f * (k == least ? b : a);
                msg[i][k] = odd ^ (in[k] < 0) ? -m : m;
                sum[col[i][k]] = in[k] + msg[i][k];
            }
        }
    }
    return 0;
}

/* on_air: one block's symbols, the first of them at `start`, going on at the front */
static int block(struct call_rx *r, const float *on_air, int start)
{
    float x[CALL_BITS];
    uint64_t v;
    for (int i = 0; i < CALL_BITS; i++)
        x[i] = on_air[(place(i) + start) % CALL_BITS];
    if (!decode(x, &v) || v >> 53)
        return 0;
    unsigned sum = v & 0xff, last = v >> 8 & 1, no = v >> 9 & 3;
    unsigned char c[CALL_BLOCK];
    v >>= 11;
    for (int i = CALL_BLOCK; i--; v /= 38)
        c[i] = (unsigned char)(v % 38);
    if (v || crc(no, last, c) != sum || !c[0])
        return 0;
    for (int i = 1; i < CALL_BLOCK; i++)
        if (c[i] && !c[i - 1])
            return 0;
    if (no == 0) {
        r->got = 0;
        r->blocks = 0;
    }
    for (int i = 0; i < CALL_BLOCK; i++)
        r->part[no][i] = letter(c[i]);
    r->got |= 1u << no;
    if (last)
        r->blocks = (int)no + 1;
    if (!r->blocks || r->got != (1u << r->blocks) - 1)
        return 0;
    memset(r->call, 0, sizeof r->call);
    memcpy(r->call, r->part, (unsigned)r->blocks * CALL_BLOCK);
    r->got = 0;
    return 1;
}

int call_received(struct call_rx *r, float symbol)
{
    if (r->n >= 2 * CALL_RING)                  /* never wraps, and stays "full" */
        r->n -= CALL_RING;
    r->bit[r->n++ % CALL_RING] = symbol;
    if (r->n < CALL_BITS)
        return 0;
    float sum[CALL_BITS] = { 0 };
    for (unsigned i = 0; i < CALL_BITS; i++)
        sum[i] = r->bit[(r->n - CALL_BITS + i) % CALL_RING];
    /* As soon as there is a block's worth: a text of one block goes round, so it is all there already. */
    for (int start = 0; r->n == CALL_BITS && start < CALL_BITS; start++)
        if (block(r, sum, start) && r->blocks == 1)
            return 1;
    if (block(r, sum, 0))
        return 1;
    /* Then together with the same block one or more rounds ago, if the text has one block, or two */
    for (unsigned round = CALL_BITS; round <= 2 * CALL_BITS; round += CALL_BITS) {
        float all[CALL_BITS];
        memcpy(all, sum, sizeof all);
        for (unsigned k = 1; k < CALL_COPIES && r->n >= round * k + CALL_BITS; k++) {
            for (unsigned i = 0; i < CALL_BITS; i++)
                all[i] += r->bit[(r->n - round * k - CALL_BITS + i) % CALL_RING];
            if (block(r, all, 0))
                return 1;
        }
    }
    return 0;
}
