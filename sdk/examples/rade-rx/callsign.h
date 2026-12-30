/* The call sign on RADE V2's data symbol: one bit per 40 ms, 25 a second, beside the speech.
 *
 * rade_c defines the bits, not what is in them. The format is the one FreeDV 3 uses (rade_text.cpp in
 * freedv-backend v2.0.0), so each shows the other's call sign: 8 characters a block, with a CRC-8 and an
 * LDPC(112,56) code, 4.5 seconds a block, the blocks round and round. A symbol of -1 is a one. */
#ifndef CALLSIGN_H
#define CALLSIGN_H

#define CALL_MIN    3
#define CALL_MAX    10                          /* our own */
#define CALL_BLOCK  8                           /* characters */
#define CALL_BLOCKS 4                           /* what others may send: 32 characters */
#define CALL_BITS   112                         /* in a block */
#define CALL_COPIES 3                           /* the receiver adds up this many repeats at most */
#define CALL_RING   (CALL_COPIES * 2 * CALL_BITS)

struct call_tx {
    char call[CALL_MAX + 1];                    /* "" = none */
    unsigned char bit[2][CALL_BITS];            /* as sent */
    int bits, at;
};
struct call_rx {
    float bit[CALL_RING];                       /* ring */
    unsigned n;
    unsigned got;                               /* blocks of part[] received, one bit each */
    int blocks;                                 /* in the whole text, 0 = not known yet */
    char part[CALL_BLOCKS][CALL_BLOCK];
    char call[CALL_BLOCKS * CALL_BLOCK + 1];    /* the last one received, "" = none yet */
};

/* Takes the call sign from a settings file: the line CALL=..., any case, spaces allowed. Returns 0, or what
 * is wrong, for the screen. */
const char *call_settings(struct call_tx *t, const char *file, int len);
float call_next(struct call_tx *t);             /* the next data symbol, +1 or -1 */
int call_received(struct call_rx *r, float symbol);     /* 1 when this symbol completed a call sign */

#endif
