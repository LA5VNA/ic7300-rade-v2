/* Microphone -> RADE V2: speech features (Opus' LPCNet analysis), the treble guess, rade_c's encoder and modem. */
#ifndef TRANSMIT_H
#define TRANSMIT_H
#include <stdint.h>
#include "callsign.h"

#define RTX_IN      160         /* 10 ms at 16 kHz */
#define RTX_FRAME   320         /* a modem frame: 40 ms at 8 kHz, two symbols */
#define RTX_SYMBOL  160
#define RTX_EOO     960

int rtx_init(void);                                             /* 0 = ready; the weights must be in place */
int rtx_audio(const int16_t *pcm, int16_t *out, struct call_tx *call);  /* RTX_IN in; RTX_FRAME or 0 out */
int rtx_eoo(int16_t *out);                                      /* the end-of-over; how many samples */
#endif
