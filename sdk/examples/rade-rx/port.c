/* What rade_c and Opus expect from a C library, for an app that has none to spare. */
#include <arm_neon.h>
#include <stddef.h>
#include <stdio.h>

/* newlib's memmove goes a word at a time, and the modem spends its time shifting sample buffers. */
void *memmove(void *d, const void *s, size_t n)
{
    unsigned char *a = d;
    const unsigned char *b = s;
    if (a <= b || a >= b + n) {
        for (; n >= 32; n -= 32, a += 32, b += 32) {
            uint8x16_t v = vld1q_u8(b), u = vld1q_u8(b + 16);
            vst1q_u8(a, v);
            vst1q_u8(a + 16, u);
        }
        while (n--) {
            *a++ = *b++;
            __asm__("");                /* or GCC turns this loop into a call to memmove */
        }
    } else {
        a += n;
        b += n;
        for (; n >= 32; n -= 32) {
            a -= 32;
            b -= 32;
            uint8x16_t v = vld1q_u8(b), u = vld1q_u8(b + 16);
            vst1q_u8(a, v);
            vst1q_u8(a + 16, u);
        }
        while (n--) {
            *--a = *--b;
            __asm__("");
        }
    }
    return d;
}

/* The decoder's and the encoder's output layers with int8 weights (build.py), row by row: out = weights * in + bias.
 * The input is a row of tanh outputs, within +-1; 13 bits of it keep the sums inside 32 bits. Rows are even in
 * number, columns a multiple of 8. */
static void output_int8(float *out, const float *in, const signed char *w, const float *scale, const float *bias, int rows, int n)
{
    static short q[1024] __attribute__((aligned(16)));
    for (int c = 0; c < n; c += 4)
        vst1_s16(q + c, vqmovn_s32(vcvtq_n_s32_f32(vmaxq_f32(vminq_f32(vld1q_f32(in + c), vdupq_n_f32(1)), vdupq_n_f32(-1)), 13)));
    for (int r = 0; r < rows; r += 2, w += 2 * n) {
        int32x4_t s0 = vdupq_n_s32(0), s1 = s0;
        for (int c = 0; c < n; c += 8) {
            int16x8_t v = vld1q_s16(q + c), a = vmovl_s8(vld1_s8(w + c)), b = vmovl_s8(vld1_s8(w + n + c));
            s0 = vmlal_s16(vmlal_s16(s0, vget_low_s16(a), vget_low_s16(v)), vget_high_s16(a), vget_high_s16(v));
            s1 = vmlal_s16(vmlal_s16(s1, vget_low_s16(b), vget_low_s16(v)), vget_high_s16(b), vget_high_s16(v));
        }
        int32x2_t t = vpadd_s32(vadd_s32(vget_low_s32(s0), vget_high_s32(s0)), vadd_s32(vget_low_s32(s1), vget_high_s32(s1)));
        float32x2_t f = vmla_f32(vld1_f32(bias + r), vcvt_n_f32_s32(t, 13), vld1_f32(scale + r));
        vst1_f32(out + r, f);
    }
}

extern const int dec_v2_output_cols, enc_v2_zdense_cols;
extern const float dec_v2_output_scale8[], dec_v2_output_bias[], enc_v2_zdense_scale8[], enc_v2_zdense_bias[];
extern const signed char dec_v2_output_w8[], enc_v2_zdense_w8[];
void dec_v2_output_int8(float *out, const float *in)
{
    output_int8(out, in, dec_v2_output_w8, dec_v2_output_scale8, dec_v2_output_bias, 84, dec_v2_output_cols);
}
void enc_v2_zdense_int8(float *out, const float *in)
{
    output_int8(out, in, enc_v2_zdense_w8, enc_v2_zdense_scale8, enc_v2_zdense_bias, 56, enc_v2_zdense_cols);
}

/* The receiver only prints when asked to be verbose. */
int fprintf(FILE *f, const char *fmt, ...) { (void)f; (void)fmt; return 0; }
size_t fwrite(const void *p, size_t s, size_t n, FILE *f) { (void)p; (void)s; (void)f; return n; }

/* A failed assertion: stop here. Nothing is transmitting, and the radio itself carries on until its UI
 * is needed; switching off and on again is the way out. */
void __assert_func(const char *file, int line, const char *func, const char *what)
{
    (void)file; (void)line; (void)func; (void)what;
    for (;;) {}
}
void celt_fatal(const char *str, const char *file, int line) { __assert_func(file, line, "", str); }
