/* Guesses the treble the microphone path takes away (it ends at 3.1 kHz, RADE is made for 8), in the
 * speech features, before RADE's encoder. */
#ifndef TREBLE_GUARD
#define TREBLE_GUARD
#include "treble_net.h"         /* TREBLE_IN, _H, _G, _OUT */

struct treble {
    float in[3][TREBLE_IN];     /* the last three frames, normalised */
    float raw[TREBLE_IN];       /* the last frame as it came */
    float gru[TREBLE_G];
    int frames;
};
void treble_init(struct treble *t);
/* One 10 ms frame of features in (20 are used); the frame before it out, with the treble in it. Returns 0
 * for the first frame, when there is none before it. */
int treble_frame(struct treble *t, const float *in, float *out);
#endif
