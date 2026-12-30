/* A light vocoder for RADE features: 36 floats (18 Bark-cepstrum values, pitch, voicing) per 10 ms
 * in, 80 samples of 8 kHz speech out, 30 ms later. */
#ifndef VOCODER_H
#define VOCODER_H
#include <stdbool.h>
#include <stdint.h>
#include "vocoder_net.h"
#define NET_OUT (NET_NE + NET_NN + NET_NP + 12)

#define VOC_FRAME   80
#define VOC_FEATS   36
#define VOC_BATCH   4                   /* frames at a time, as the RADE decoder gives them */
#define VOC_HARM    76                  /* harmonics of 50 Hz up to 3.8 kHz */
#define VOC_BINS    60                  /* noise: multiples of 62.5 Hz up to 3.75 kHz */
#define VOC_LOW     19                  /* the first of them: up to 1.2 kHz */

struct voc_step {                       /* the sound at one moment, every 5 ms */
    float re[VOC_HARM], im[VOC_HARM];   /* harmonics, amplitude and phase */
    float noise[VOC_BINS];
    float swell[2][6];                  /* of the noise, below and above VOC_LOW: cosine and sine at 1, 2, 3 x the pitch */
    float f0;                           /* cycles per sample */
    int harmonics;
};

struct vocoder {
    struct voc_step step[3];            /* two of the frame being spoken, the first of the next */
    float z[NET_CTX - 1 + VOC_BATCH][20], cep[NET_CTX - 1 + VOC_BATCH][20];    /* features, the newest last; z scaled for the network */
    float h[NET_RNN];
    float tail[2][VOC_FRAME / 2];       /* of the noise: all of it, and the low part */
    float phase;                        /* of the fundamental, in turns */
    uint32_t seed;
    bool talking;
};

void voc_init(struct vocoder *v);
void voc_frames(struct vocoder *v, const float feat[VOC_BATCH * VOC_FEATS], int16_t pcm[VOC_BATCH * VOC_FRAME]);
#endif
