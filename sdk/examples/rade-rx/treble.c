#include <math.h>
#include <string.h>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif
#include "treble.h"
#define TREBLE_WEIGHTS
#include "treble_net.h"         /* made by the training: int8 rows with a scale each, biases, normalisation */

typedef float v4 __attribute__((vector_size(16)));
typedef signed char b4 __attribute__((vector_size(4)));

/* out = scale * (w * x) + bias, row by row; the columns are a multiple of 4 */
static void layer(float *out, const signed char *w, const float *scale, const float *bias, const float *x, int no, int ni)
{
    for (int r = 0; r < no; r++) {
        v4 s = { 0 }, t = { 0 };
        for (int c = 0; c + 8 <= ni; c += 8, w += 8) {
            v4 a, b;
            memcpy(&a, x + c, sizeof a);
            memcpy(&b, x + c + 4, sizeof b);
#ifdef __ARM_NEON
            int16x8_t q = vmovl_s8(vld1_s8(w));
            s += (v4)vcvtq_f32_s32(vmovl_s16(vget_low_s16(q))) * a;
            t += (v4)vcvtq_f32_s32(vmovl_s16(vget_high_s16(q))) * b;
#else
            b4 u, v;
            memcpy(&u, w, sizeof u);
            memcpy(&v, w + 4, sizeof v);
            s += __builtin_convertvector(u, v4) * a;
            t += __builtin_convertvector(v, v4) * b;
#endif
        }
        if (ni & 4) {
            for (int k = 0; k < 4; k++)
                s[k] += (float)w[k] * x[ni - 4 + k];
            w += 4;
        }
        s += t;
        out[r] = (s[0] + s[1] + s[2] + s[3]) * scale[r] + bias[r];
    }
}
static float sigmoid(float x) { return 1 / (1 + expf(-x)); }

void treble_init(struct treble *t) { memset(t, 0, sizeof *t); }

/* t->in[0..2] = the frame before, the frame itself, the frame after */
static void net(struct treble *t, float *add)
{
    float a[TREBLE_H + TREBLE_G], ig[3 * TREBLE_G], hg[3 * TREBLE_G], h[TREBLE_H];
    layer(a, w_d1, s_d1, b_d1, t->in[0], TREBLE_H, 3 * TREBLE_IN);
    for (int i = 0; i < TREBLE_H; i++)
        a[i] = tanhf(a[i]);
    layer(ig, w_ih, s_ih, b_ih, a, 3 * TREBLE_G, TREBLE_H);         /* reset, update, new: torch's order */
    layer(hg, w_hh, s_hh, b_hh, t->gru, 3 * TREBLE_G, TREBLE_G);
    for (int i = 0; i < TREBLE_G; i++) {
        float r = sigmoid(ig[i] + hg[i]), z = sigmoid(ig[TREBLE_G + i] + hg[TREBLE_G + i]);
        float n = tanhf(ig[2 * TREBLE_G + i] + r * hg[2 * TREBLE_G + i]);
        t->gru[i] = (1 - z) * n + z * t->gru[i];
    }
    memcpy(a + TREBLE_H, t->gru, sizeof t->gru);
    layer(h, w_d2, s_d2, b_d2, a, TREBLE_H, TREBLE_H + TREBLE_G);
    for (int i = 0; i < TREBLE_H; i++)
        h[i] = tanhf(h[i]);
    layer(add, w_out, s_out, b_out, h, TREBLE_OUT, TREBLE_H);
}

int treble_frame(struct treble *t, const float *in, float *out)
{
    float z[TREBLE_IN];
    for (int i = 0; i < TREBLE_IN; i++)
        z[i] = (in[i] - n_mean[i]) * n_scale[i];
    if (!t->frames) {                           /* the first frame is also the one before it */
        memcpy(t->in[1], z, sizeof z);
        memcpy(t->in[2], z, sizeof z);
        memcpy(t->raw, in, sizeof t->raw);
        t->frames = 1;
        return 0;
    }
    memcpy(t->in[0], t->in[1], sizeof z);
    memcpy(t->in[1], t->in[2], sizeof z);
    memcpy(t->in[2], z, sizeof z);
    float add[TREBLE_OUT];
    net(t, add);
    memcpy(out, t->raw, sizeof t->raw);
    for (int i = 0; i < TREBLE_OUT; i++)
        out[i] += n_out[i] * add[i];
    memcpy(t->raw, in, sizeof t->raw);
    return 1;
}
