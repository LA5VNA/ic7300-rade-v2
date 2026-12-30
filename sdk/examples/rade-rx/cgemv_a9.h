/* Derived from dnn/vec_neon.h of Opus 1.6.1 (changed: other inner loops, and weights of 4 bits). Opus' own notice: */
/* Copyright (c) 2018 David Rowe
                 2018 Mozilla
                 2008-2011 Octasic Inc.
                 2012-2017 Jean-Marc Valin */
/*
   Redistribution and use in source and binary forms, with or without
   modification, are permitted provided that the following conditions
   are met:

   - Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.

   - Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.

   THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
   ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
   LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
   A PARTICULAR PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR
   CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
   EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
   PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
   PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
   LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
   NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
   SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

/* Replaces the int8 loops of Opus' dnn/vec_neon.h in the RADE V2 decoder; build.py puts it in place. Reading the
 * weights from memory every 40 ms is most of the decoder's work on this chip, so the layers that take it well have
 * weights of 4 bits (-7..7), two to a byte (cgemv4_8x4, sparse_cgemv4_8x4); build.py makes compute_linear choose. */
static inline void quant_x(opus_int8 *x, const float *_x, int cols)
{
   const float32x4_t const127 = vdupq_n_f32(127.);
   for (int i=0;i<cols;i+=8) {
      int32x4_t xi0 = vcvtnq_s32_f32(vmulq_f32(const127, vld1q_f32(&_x[i])));
      int32x4_t xi4 = vcvtnq_s32_f32(vmulq_f32(const127, vld1q_f32(&_x[i+4])));
      vst1_s8(&x[i], vmovn_s16(vcombine_s16(vmovn_s32(xi0), vmovn_s32(xi4))));
   }
}
/* int8. Cortex-A9 (no SDOT): two 4-column blocks share one 16-bit accumulator (2 * 128 * 127 fits), so 64 products
 * take 4 VMULL + 4 VMLAL + 4 VPADAL. Same integers as the original. */
typedef struct { int32x4_t a, b, c, d; } acc4;
#define MAC8 "vmull.s8 q6,d4,d0\n vmull.s8 q7,d5,d0\n vmull.s8 q8,d6,d0\n vmull.s8 q9,d7,d0\n" \
             "vmlal.s8 q6,d8,d1\n vmlal.s8 q7,d9,d1\n vmlal.s8 q8,d10,d1\n vmlal.s8 q9,d11,d1\n" \
             "vpadal.s16 %q[a],q6\n vpadal.s16 %q[b],q7\n vpadal.s16 %q[c],q8\n vpadal.s16 %q[d],q9\n"
#define CLOB "q0","q2","q3","q4","q5","q6","q7","q8","q9","cc","memory"

static inline __attribute__((always_inline)) acc4 mac1(acc4 s, const opus_int8 *w, int8x8_t x0)
{
   s.a = vpadalq_s16(s.a, vmull_s8(vld1_s8(w), x0)); s.b = vpadalq_s16(s.b, vmull_s8(vld1_s8(w+8), x0));
   s.c = vpadalq_s16(s.c, vmull_s8(vld1_s8(w+16), x0)); s.d = vpadalq_s16(s.d, vmull_s8(vld1_s8(w+24), x0));
   return s;
}
#define DUPX(p) vreinterpret_s8_s32(vld1_dup_s32((const int32_t*)(const void*)(p)))
static inline void out8(float *o, const float *scale, acc4 s)
{
   int32x4_t lo = vcombine_s32(vpadd_s32(vget_low_s32(s.a), vget_high_s32(s.a)), vpadd_s32(vget_low_s32(s.b), vget_high_s32(s.b)));
   int32x4_t hi = vcombine_s32(vpadd_s32(vget_low_s32(s.c), vget_high_s32(s.c)), vpadd_s32(vget_low_s32(s.d), vget_high_s32(s.d)));
   vst1q_f32(o, vmulq_f32(vld1q_f32(scale), vcvtq_f32_s32(lo))); vst1q_f32(o+4, vmulq_f32(vld1q_f32(scale+4), vcvtq_f32_s32(hi)));
}
static inline void cgemv8x4(float *_out, const opus_int8 *w, const float *scale, int rows, int cols, const float *_x)
{
   opus_int32 x_int[MAX_INPUTS/4]; opus_int8 *x = (opus_int8*) x_int; quant_x(x, _x, cols);
   for (int i=0;i<rows;i+=8) {
      acc4 s = { vdupq_n_s32(0), vdupq_n_s32(0), vdupq_n_s32(0), vdupq_n_s32(0) }; int j=0;
      int k = (cols-1)/8; const opus_int8 *xp = x; j = k*8;
      if (k) __asm__ volatile("1: vld1.32 {d0[]},[%[x]]!\n vld1.32 {d1[]},[%[x]]!\n vld1.8 {d4-d7},[%[w]]!\n vld1.8 {d8-d11},[%[w]]!\n"
         "subs %[k],%[k],#1\n" MAC8 "bne 1b\n" : [w]"+r"(w), [x]"+r"(xp), [k]"+r"(k), [a]"+w"(s.a), [b]"+w"(s.b), [c]"+w"(s.c), [d]"+w"(s.d) :: CLOB);
      for (;j<cols;j+=4) { s = mac1(s, w, DUPX(&x[j])); w += 32; }
      out8(&_out[i], &scale[i], s);
   }
}
static inline void sparse_cgemv8x4(float *_out, const opus_int8 *w, const int *idx, const float *scale, int rows, int cols, const float *_x)
{
   opus_int32 x_int[MAX_INPUTS/4]; opus_int8 *x = (opus_int8*) x_int; quant_x(x, _x, cols);
   for (int i=0;i<rows;i+=8) {
      acc4 s = { vdupq_n_s32(0), vdupq_n_s32(0), vdupq_n_s32(0), vdupq_n_s32(0) }; int n = *idx++, j=0;
      int k = n/2, t, u; j = k*2;
      if (k) __asm__ volatile("1: ldr %[t],[%[i]],#4\n ldr %[u],[%[i]],#4\n add %[t],%[t],%[x]\n add %[u],%[u],%[x]\n vld1.32 {d0[]},[%[t]]\n vld1.32 {d1[]},[%[u]]\n"
         "vld1.8 {d4-d7},[%[w]]!\n vld1.8 {d8-d11},[%[w]]!\n subs %[k],%[k],#1\n" MAC8 "bne 1b\n"
         : [w]"+r"(w), [i]"+r"(idx), [k]"+r"(k), [t]"=&r"(t), [u]"=&r"(u), [a]"+w"(s.a), [b]"+w"(s.b), [c]"+w"(s.c), [d]"+w"(s.d) : [x]"r"(x) : CLOB);
      for (;j<n;j++) { s = mac1(s, w, DUPX(&x[*idx++])); w += 32; }
      out8(&_out[i], &scale[i], s);
   }
}

/* 4 bits. An 8 x 4 block is 16 bytes; byte n holds weight n in its low half and weight 16 + n in its high half. */
/* 32 products of 127 * 7 fit in 16 bits, so the 32-bit sums are only touched every 32 blocks. */
typedef struct { int16x8_t a, b, c, d; } acc16;
#define UNPACK_MAC(w, x) "vshl.i8 q4," w ",#4\n vshr.s8 q5," w ",#4\n vshr.s8 q4,q4,#4\n" \
   "vmlal.s8 %q[a],d8," x "\n vmlal.s8 %q[b],d9," x "\n vmlal.s8 %q[c],d10," x "\n vmlal.s8 %q[d],d11," x "\n"
#define CLOB4 "q0","q2","q3","q4","q5","cc","memory"
#define CHUNK 32
static inline __attribute__((always_inline)) acc16 mac1_4(acc16 s, const opus_int8 *w, const opus_int8 *x)
{
   int8x8_t v = vreinterpret_s8_s32(vld1_dup_s32((const int32_t*)(const void*)x)); int8x16_t p = vld1q_s8(w), l = vshrq_n_s8(vshlq_n_s8(p, 4), 4), h = vshrq_n_s8(p, 4);
   s.a = vmlal_s8(s.a, vget_low_s8(l), v); s.b = vmlal_s8(s.b, vget_high_s8(l), v);
   s.c = vmlal_s8(s.c, vget_low_s8(h), v); s.d = vmlal_s8(s.d, vget_high_s8(h), v);
   return s;
}
#define ZERO4 { vdupq_n_s16(0), vdupq_n_s16(0), vdupq_n_s16(0), vdupq_n_s16(0) }
#define SUMS int32x4_t sa = vdupq_n_s32(0), sb = sa, sc = sa, sd = sa
#define ADD_UP sa = vpadalq_s16(sa, s.a), sb = vpadalq_s16(sb, s.b), sc = vpadalq_s16(sc, s.c), sd = vpadalq_s16(sd, s.d)
static inline __attribute__((always_inline)) void out8_4(float *o, const float *scale, int32x4_t a, int32x4_t b, int32x4_t c, int32x4_t d)
{
   int32x4_t lo = vcombine_s32(vpadd_s32(vget_low_s32(a), vget_high_s32(a)), vpadd_s32(vget_low_s32(b), vget_high_s32(b)));
   int32x4_t hi = vcombine_s32(vpadd_s32(vget_low_s32(c), vget_high_s32(c)), vpadd_s32(vget_low_s32(d), vget_high_s32(d)));
   vst1q_f32(o, vmulq_f32(vld1q_f32(scale), vcvtq_f32_s32(lo))); vst1q_f32(o+4, vmulq_f32(vld1q_f32(scale+4), vcvtq_f32_s32(hi)));
}
static inline void cgemv4_8x4(float *_out, const opus_int8 *w, const float *scale, int rows, int cols, const float *_x)
{
   opus_int32 x_int[MAX_INPUTS/4]; opus_int8 *x = (opus_int8*) x_int; quant_x(x, _x, cols);
   for (int i=0;i<rows;i+=8) {
      SUMS; const opus_int8 *xp = x;
      for (int left=cols/4;left>0;left-=CHUNK) {
         acc16 s = ZERO4; int n = left < CHUNK ? left : CHUNK, k = n/2;
         if (k) __asm__ volatile("1: vld1.32 {d0[]},[%[x]]!\n vld1.32 {d1[]},[%[x]]!\n vld1.8 {d4-d7},[%[w]]!\n subs %[k],%[k],#1\n"
            UNPACK_MAC("q2", "d0") UNPACK_MAC("q3", "d1") "bne 1b\n"
            : [w]"+r"(w), [x]"+r"(xp), [k]"+r"(k), [a]"+w"(s.a), [b]"+w"(s.b), [c]"+w"(s.c), [d]"+w"(s.d) :: CLOB4);
         if (n&1) { s = mac1_4(s, w, xp); w += 16; xp += 4; }
         ADD_UP;
      }
      out8_4(&_out[i], &scale[i], sa, sb, sc, sd);
   }
}
static inline void sparse_cgemv4_8x4(float *_out, const opus_int8 *w, const int *idx, const float *scale, int rows, int cols, const float *_x)
{
   opus_int32 x_int[MAX_INPUTS/4]; opus_int8 *x = (opus_int8*) x_int; quant_x(x, _x, cols);
   for (int i=0;i<rows;i+=8) {
      SUMS;
      for (int left=*idx++;left>0;left-=CHUNK) {
         acc16 s = ZERO4; int n = left < CHUNK ? left : CHUNK, k = n/2, t, u;
         if (k) __asm__ volatile("1: ldr %[t],[%[i]],#4\n ldr %[u],[%[i]],#4\n add %[t],%[t],%[x]\n add %[u],%[u],%[x]\n vld1.32 {d0[]},[%[t]]\n vld1.32 {d1[]},[%[u]]\n"
            "vld1.8 {d4-d7},[%[w]]!\n subs %[k],%[k],#1\n" UNPACK_MAC("q2", "d0") UNPACK_MAC("q3", "d1") "bne 1b\n"
            : [w]"+r"(w), [i]"+r"(idx), [k]"+r"(k), [t]"=&r"(t), [u]"=&r"(u), [a]"+w"(s.a), [b]"+w"(s.b), [c]"+w"(s.c), [d]"+w"(s.d) : [x]"r"(x) : CLOB4);
         if (n&1) { s = mac1_4(s, w, &x[*idx++]); w += 16; }
         ADD_UP;
      }
      out8_4(&_out[i], &scale[i], sa, sb, sc, sd);
   }
}
