/* Harmonics plus noise, steered by a small neural network (after DDSP, Engel et al. 2020).
 *
 * The features hold a coarse spectrum. The network has learnt from FARGAN, the large vocoder RADE is
 * made for, what belongs to it: the finer envelope of the harmonics and their phases, how much noise
 * there is in each band, and how the noise swells and fades within a pitch period, all twice per 10 ms
 * frame. The sound itself is computed, not predicted, which is why it is cheap: a sum of
 * harmonics is a polynomial in exp(i * phase), and so is a block of noise, and Horner's rule takes
 * two multiply-adds per term for four samples at a time. */
#include <math.h>
#include <string.h>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif
#include "vocoder.h"

#define FS          8000.0f
#define BANDS       18
#define STEP        (VOC_FRAME / 2)
#define F_MAX       3800.0f
#define TWO_PI      6.28318530718f
#define NOISE_FFT   128                 /* the noise repeats after this many samples; 80 are used */
#ifndef NOISE_GAIN
#define NOISE_GAIN  .1326f              /* the level the network was trained with */
#endif

typedef float v4 __attribute__((vector_size(16)));
typedef int32_t i4 __attribute__((vector_size(16)));

static v4 load(const float *p) { v4 x; memcpy(&x, p, sizeof x); return x; }
static void store(float *p, v4 x) { memcpy(p, &x, sizeof x); }

/* 2^x for |x| < 100, to 1e-6 */
static v4 exp2_v4(v4 x)
{
    i4 whole = __builtin_convertvector(x + 128.f, i4) - 128;    /* rounds down */
    v4 f = x - __builtin_convertvector(whole, v4);
    v4 y = 1.f + f * (.69315136f + f * (.24016415f + f * (.05580045f + f * (.00901669f + f * .00186718f))));
    return (v4)((i4)y + (whole << 23));
}

/* cosine and sine of x turns, |x| < 100, to 1e-6 */
static void turn_v4(v4 x, v4 *c, v4 *s)
{
    x -= __builtin_convertvector(__builtin_convertvector(x + 128.5f, i4) - 128, v4);    /* -1/2..1/2 */
    /* half the angle, then doubled */
    v4 q = x * x;
    v4 sn = x * (3.14159258f + q * (-5.16770687f + q * (2.55003119f + q * (-.59804419f + q * .07721839f))));
    v4 cs = 1.f + q * (-4.93480215f + q * (4.05870955f + q * (-1.33521561f + q * (.23495174f - q * .02441731f))));
    *c = 1.f - 2.f * sn * sn;
    *s = 2.f * sn * cs;
}

/* lower edges of the features' bands, Hz; the band energies are triangles around these */
static const float edge[BANDS] = { 0, 200, 400, 600, 800, 1000, 1200, 1400, 1600, 2000, 2400, 2800, 3200, 4000,
                                   4800, 5600, 6800, 8000 };
static const float width[BANDS] = { .8f, 1, 1, 1, 1, 1, 1, 1, .666667f, .5f, .5f, .5f, .333333f, .25f, .25f, .2f,
                                    .166667f, .173913f };
static float idct_table[BANDS][BANDS], band_offset[BANDS], window[2 * STEP], turn_re[NOISE_FFT], turn_im[NOISE_FFT];

void voc_init(struct vocoder *v)
{
    for (int i = 0; i < BANDS; i++) {
        for (int j = 0; j < BANDS; j++)
            idct_table[i][j] = cosf((i + .5f) * j * (TWO_PI / 2 / BANDS)) * (j ? 1.f : .70710678f) *
                               sqrtf(2.f / BANDS);
        /* pre-emphasis (1 - 0.85/z at 16 kHz) removed */
        band_offset[i] = log10f(width[i]) - log10f(1.7225f - 1.7f * cosf(TWO_PI * edge[i] / 16000.f)) +
                         4 * idct_table[i][0];
    }
    for (int i = 0; i < 2 * STEP; i++)
        window[i] = sinf(TWO_PI / 2 * i / (2 * STEP));     /* squares of two halves add up to 1 */
    for (int i = 0; i < NOISE_FFT; i++) {
        turn_re[i] = cosf(TWO_PI * i / NOISE_FFT);
        turn_im[i] = sinf(TWO_PI * i / NOISE_FFT);
    }
    memset(v, 0, sizeof *v);
    v->seed = 1;
}

/* y = (w * x) * scale + bias, x within +-1, an even number of rows. The weights are -7..7, two to a byte, row by row:
 * byte n of every 16 holds column n in its low half and column 16 + n in its high half. */
static void dense(float *y, const int8_t *w, const float *scale, const float *bias, int rows, int cols, const float *x)
{
    int8_t q[NET_H1 + NET_RNN + 32] __attribute__((aligned(16)));
    int n = 0;
#ifdef __ARM_NEON
    for (; n + 8 <= cols; n += 8) {
        float32x4_t half = vdupq_n_f32(.5f), a = vld1q_f32(x + n), b = vld1q_f32(x + n + 4);
        uint32x4_t sign = vdupq_n_u32(0x80000000);
        int32x4_t i = vcvtq_s32_f32(vmlaq_n_f32(vbslq_f32(sign, a, half), a, 127)), j = vcvtq_s32_f32(vmlaq_n_f32(vbslq_f32(sign, b, half), b, 127));
        vst1_s8(q + n, vmovn_s16(vcombine_s16(vmovn_s32(i), vmovn_s32(j))));
    }
#endif
    for (; n < cols; n++)
        q[n] = (int8_t)(x[n] * 127 + (x[n] < 0 ? -.5f : .5f));
    for (; n % 32; n++)
        q[n] = 0;
    for (int r = 0; r < rows; r += 2, w += n) {
#ifdef __ARM_NEON
        int32x4_t t0 = vdupq_n_s32(0), t1 = t0;
        const int8_t *pv = q, *pa = w, *pb = w + n / 2;
        for (int left = n / 32; left > 0; left -= 8) {
            int16x8_t s0 = vdupq_n_s16(0), s1 = s0;
            for (int k = left < 8 ? left : 8; k; k--) {     /* 32 products of 7 * 127 fit in 16 bits */
                int8x16_t v = vld1q_s8(pv), u = vld1q_s8(pv + 16), a = vld1q_s8(pa), b = vld1q_s8(pb);
                pv += 32, pa += 16, pb += 16;
                int8x16_t al = vshrq_n_s8(vshlq_n_s8(a, 4), 4), ah = vshrq_n_s8(a, 4);
                int8x16_t bl = vshrq_n_s8(vshlq_n_s8(b, 4), 4), bh = vshrq_n_s8(b, 4);
                s0 = vmlal_s8(vmlal_s8(s0, vget_low_s8(al), vget_low_s8(v)), vget_high_s8(al), vget_high_s8(v));
                s0 = vmlal_s8(vmlal_s8(s0, vget_low_s8(ah), vget_low_s8(u)), vget_high_s8(ah), vget_high_s8(u));
                s1 = vmlal_s8(vmlal_s8(s1, vget_low_s8(bl), vget_low_s8(v)), vget_high_s8(bl), vget_high_s8(v));
                s1 = vmlal_s8(vmlal_s8(s1, vget_low_s8(bh), vget_low_s8(u)), vget_high_s8(bh), vget_high_s8(u));
            }
            t0 = vpadalq_s16(t0, s0);
            t1 = vpadalq_s16(t1, s1);
        }
        int32x2_t t = vpadd_s32(vadd_s32(vget_low_s32(t0), vget_high_s32(t0)), vadd_s32(vget_low_s32(t1), vget_high_s32(t1)));
        int sum0 = vget_lane_s32(t, 0), sum1 = vget_lane_s32(t, 1);
#else
        int sum0 = 0, sum1 = 0;
        for (int c = 0; c < n; c++) {
            int at = c / 32 * 16 + c % 16, up = c % 32 < 16 ? 4 : 0;
            sum0 += ((int8_t)(w[at] << up) >> 4) * q[c];
            sum1 += ((int8_t)(w[n / 2 + at] << up) >> 4) * q[c];
        }
#endif
        y[r] = sum0 * scale[r] + bias[r];
        y[r + 1] = sum1 * scale[r + 1] + bias[r + 1];
    }
}

/* tanh to 1e-4 and better, four at a time */
static void tanh_all(float *x, int n)
{
    for (int i = 0; i < n; i++) {
        float a = x[i] > 4.97f ? 4.97f : x[i] < -4.97f ? -4.97f : x[i], q = a * a;
        x[i] = a * (135135 + q * (17325 + q * (378 + q))) / (135135 + q * (62370 + q * (3150 + q * 28)));
    }
}

/* VOC_BATCH frames, layer by layer: that way each layer's weights are fetched from memory once, not once per frame. */
static void network(struct vocoder *v, float out[VOC_BATCH][2 * NET_OUT])
{
    static float in[NET_CTX * 20], cat[VOC_BATCH][NET_H1 + NET_RNN], gx[VOC_BATCH][3 * NET_RNN], gh[3 * NET_RNN], mid[VOC_BATCH][NET_H2];
    for (int f = 0; f < VOC_BATCH; f++) {
        for (int i = 0; i < NET_CTX * 20; i++) {
            float x = v->z[f + i / 20][i % 20] * .25f;      /* the first layer's weights are made for a quarter */
            in[i] = x > 1 ? 1 : x < -1 ? -1 : x;
        }
        dense(cat[f], in_w, in_s, in_b, NET_H1, NET_CTX * 20, in);
        tanh_all(cat[f], NET_H1);
    }
    for (int f = 0; f < VOC_BATCH; f++)
        dense(gx[f], gx_w, gx_s, gx_b, 3 * NET_RNN, NET_H1, cat[f]);
    for (int f = 0; f < VOC_BATCH; f++) {
        float *reset = gx[f], *keep = reset + NET_RNN, *fresh = reset + 2 * NET_RNN;
        dense(gh, gh_w, gh_s, gh_b, 3 * NET_RNN, NET_RNN, v->h);
        for (int i = 0; i < 2 * NET_RNN; i++)
            reset[i] = .5f * (reset[i] + gh[i]);
        tanh_all(reset, 2 * NET_RNN);           /* the logistic function is (1 + tanh(x / 2)) / 2 */
        for (int i = 0; i < NET_RNN; i++)
            fresh[i] += (.5f + .5f * reset[i]) * gh[2 * NET_RNN + i];
        tanh_all(fresh, NET_RNN);
        for (int i = 0; i < NET_RNN; i++) {
            float k = .5f + .5f * keep[i];
            v->h[i] = (1 - k) * fresh[i] + k * v->h[i];
        }
        memcpy(cat[f] + NET_H1, v->h, sizeof v->h);
    }
    for (int f = 0; f < VOC_BATCH; f++) {
        dense(mid[f], mid_w, mid_s, mid_b, NET_H2, NET_H1 + NET_RNN, cat[f]);
        tanh_all(mid[f], NET_H2);
    }
    for (int f = 0; f < VOC_BATCH; f++)
        dense(out[f], last_w, last_s, last_b, 2 * NET_OUT, NET_H2, mid[f]);
}

static float f0_of(const float *feat)           /* cycles per sample */
{
    float f = exp2f(feat[18] + 1.5f) * (16000.f / 256);
    return (f < 50 ? 50 : f > 500 ? 500 : f) / FS;
}

/* log2 amplitude of the band spectrum at n points 0..4 kHz, plus what the network adds */
static void envelope(float *e, int n, const float *bands, const float *add)
{
    int b = 0;
    for (int i = 0; i < n; i++) {
        float f = i * (3999.f / (n - 1));
        while (f >= edge[b + 1])
            b++;
        e[i] = bands[b] + (f - edge[b]) / (edge[b + 1] - edge[b]) * (bands[b + 1] - bands[b]) + 2 * add[i];
    }
}

static void make_step(struct voc_step *s, const float *bands, const float *add, float f0)
{
    const float *phase = add + NET_NE + NET_NN;
    float e[NET_NE], g[NET_NN], root = sqrtf(f0);
    envelope(e, NET_NE, bands, add);
    envelope(g, NET_NN, bands, add + NET_NE);
    memcpy(s->swell, phase + NET_NP, sizeof s->swell);
    s->f0 = f0;
    int k = (int)(F_MAX / FS / f0);
    s->harmonics = k = k > VOC_HARM ? VOC_HARM : k;
    for (int n = 0; n < k; n += 4) {
        float la[4], dp[4];
        for (int l = 0; l < 4; l++) {           /* the last few may lie past F_MAX: computed, not used */
            float f = (n + l + 1) * f0 * FS;
            f = f < F_MAX ? f : F_MAX;
            float p = f * ((NET_NE - 1) / 4000.f), q = f * ((NET_NP - 1) / 4000.f);
            int i = (int)p, j = (int)q;
            la[l] = e[i] + (p - i) * (e[i + 1] - e[i]);
            float d = disp[j] + phase[j];
            dp[l] = (d + (q - j) * (disp[j + 1] + phase[j + 1] - d)) * (1 / TWO_PI);
        }
        v4 a = root * exp2_v4(load(la)), c, d;
        turn_v4(load(dp), &c, &d);
        store(s->re + n, a * c);
        store(s->im + n, a * d);
    }
    for (int n = 0; n < VOC_BINS; n += 4) {
        float la[4];
        for (int l = 0; l < 4; l++) {
            float p = (n + l + 1) * ((NET_NN - 1) / 64.f);
            int i = (int)p;
            la[l] = g[i] + (p - i) * (g[i + 1] - g[i]);
        }
        store(s->noise + n, exp2_v4(load(la)));
    }
}

/* the real part of sum(c[k] * u^(k + 1)) for four u at a time */
static v4 poly(const float *re, const float *im, int n, v4 ur, v4 ui)
{
    v4 a = { 0 }, b = { 0 };
    while (n--) {
        v4 x = a + re[n], y = b + im[n];
        a = x * ur - y * ui;
        b = x * ui + y * ur;
    }
    return a;
}

static float gauss_like(struct vocoder *v)      /* -1..1, uniform: a sum of 60 is normal enough */
{
    v->seed = v->seed * 1664525u + 1013904223u;
    return (float)(int32_t)v->seed * (1.f / 2147483648.f);
}

/* The n lowest noise bins as 2 * STEP windowed samples. sum(re * cos) is even in time and sum(im * sin) odd: half the
 * samples give the other half. Clenshaw's rule. */
static void noise(float *y, const float *re, const float *im, int bins)
{
    for (int n = 0; n < STEP; n += 4) {
        v4 c = load(turn_re + n), x2 = c + c, a1 = { 0 }, a2 = a1, b1 = a1, b2 = a1, even, odd;
        for (int k = bins; k--;) {
            v4 a = re[k] + x2 * a1 - a2, b = im[k] + x2 * b1 - b2;
            a2 = a1, a1 = a, b2 = b1, b1 = b;
        }
        even = c * a1 - a2;
        odd = load(turn_im + n) * b1;
        store(y + STEP + n, (even - odd) * load(window + STEP + n));
        store(y + STEP - 3 - n, __builtin_shuffle((even + odd) * load(window + STEP + n), (i4){ 3, 2, 1, 0 }));
    }
    y[0] = 0;                                   /* where the window starts */
}

/* 5 ms of sound, from one step to the next */
static void speak(struct vocoder *v, const struct voc_step *s0, const struct voc_step *s1, int16_t *pcm)
{
    float y[2][2 * STEP + 4] __attribute__((aligned(16))), re[VOC_BINS], im[VOC_BINS];
    for (int b = 0; b < VOC_BINS; b++) {
        re[b] = NOISE_GAIN * s0->noise[b] * gauss_like(v);
        im[b] = NOISE_GAIN * s0->noise[b] * gauss_like(v);
    }
    noise(y[0], re, im, VOC_BINS);
    noise(y[1], re, im, VOC_LOW);
    for (int b = 0; b < 2; b++)
        for (int n = 0; n < STEP; n++) {
            y[b][n] += v->tail[b][n];
            v->tail[b][n] = y[b][STEP + n];
        }
    for (int n = 0; n < STEP; n += 4) {
        float ph[4], w[4];
        for (int i = 0; i < 4; i++) {
            w[i] = (n + i) * (1.f / STEP);
            ph[i] = v->phase += s0->f0 + w[i] * (s1->f0 - s0->f0);
        }
        v->phase -= (int)v->phase;
        v4 ur, ui, vw = load(w), a, b;
        turn_v4(load(ph), &ur, &ui);
        a = poly(s0->re, s0->im, s0->harmonics, ur, ui);
        b = poly(s1->re, s1->im, s1->harmonics, ur, ui);
        a += vw * (b - a);
        /* the noise comes in puffs, one per pitch period, not the same at the top as at the bottom */
        v4 c = ur, s = ui, puff[2] = { { 0 } };
        for (int h = 0; h < 6; h += 2) {
            for (int k = 0; k < 2; k++) {
                const float *m0 = s0->swell[k] + h, *m1 = s1->swell[k] + h;
                puff[k] += (m0[0] + vw * (m1[0] - m0[0])) * c + (m0[1] + vw * (m1[1] - m0[1])) * s;
            }
            v4 x = c * ur - s * ui;
            s = c * ui + s * ur;
            c = x;
        }
        a += load(y[0] + n) * (1.f + puff[1]) + load(y[1] + n) * (puff[0] - puff[1]);
        for (int i = 0; i < 4; i++) {
            float x = a[i] + (a[i] < 0 ? -.5f : .5f);
            pcm[n + i] = (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
        }
    }
}

void voc_frames(struct vocoder *v, const float feat[VOC_BATCH * VOC_FEATS], int16_t pcm[VOC_BATCH * VOC_FRAME])
{
    static float out[VOC_BATCH][2 * NET_OUT];
    const int keep = NET_CTX - 1;               /* frames from last time */
    memmove(v->z[0], v->z[VOC_BATCH], keep * sizeof v->z[0]);
    memmove(v->cep[0], v->cep[VOC_BATCH], keep * sizeof v->cep[0]);
    for (int f = 0; f < VOC_BATCH; f++) {
        memcpy(v->cep[keep + f], feat + f * VOC_FEATS, sizeof v->cep[0]);
        for (int i = 0; i < 20; i++)
            v->z[keep + f][i] = (feat[f * VOC_FEATS + i] - mean[i]) * istd[i];
    }
    if (!v->talking)                            /* the first frame stands in for what came before it */
        for (int t = 0; t < keep; t++) {
            memcpy(v->z[t], v->z[keep], sizeof v->z[0]);
            memcpy(v->cep[t], v->cep[keep], sizeof v->cep[0]);
        }
    network(v, out);
    for (int f = 0; f < VOC_BATCH; f++, pcm += VOC_FRAME) {
        const float *cep = v->cep[keep - NET_LOOK + f];     /* the frame in hand; the network has seen past it */
        float bands[BANDS];
        for (int i = 0; i < BANDS; i++) {
            float s = band_offset[i];
            for (int j = 0; j < BANDS; j++)
                s += cep[j] * idct_table[i][j];
            bands[i] = 1.6609640f * s;          /* log10 of a power -> log2 of an amplitude */
        }
        float a = f0_of(cep), b = f0_of(cep + 20), r = b / a;
        make_step(&v->step[2], bands, out[f], a);
        if (v->talking) {
            speak(v, &v->step[0], &v->step[1], pcm);
            speak(v, &v->step[1], &v->step[2], pcm + STEP);
        } else {
            memset(pcm, 0, VOC_FRAME * sizeof *pcm);
        }
        v->talking = true;
        v->step[0] = v->step[2];
        make_step(&v->step[1], bands, out[f] + NET_OUT, r > 1.2311f || r < .8123f ? a : sqrtf(a * b));
    }
}
