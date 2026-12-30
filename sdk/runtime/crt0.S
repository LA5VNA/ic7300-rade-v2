@ APP.BIN header + entry point. The loader checks the header, then calls _hb_start(api) on the
@ UI thread. We zero .bss and hand over to the C runtime (runtime.c), which runs main() as a
@ coroutine on the app's own stack.

    .syntax unified
    .arm

#include "hb/abi.h"

    .section .hb_header, "a"
    .word   HB_APP_MAGIC
    .word   HB_ABI_VERSION
    .word   _hb_start
    .word   __hb_image_end

    .text
    .global _hb_start
_hb_start:
#ifdef __ARM_FP
    @ --fpu apps: let this task use VFP and NEON (CP10, CP11). The
    mrc     p15, 0, r1, c1, c0, 2       @ kernel notices, and keeps d0-d15 and FPSCR for it from then on.
    orr     r1, r1, #0xf00000           @ d16-d31 it does not save, but nothing in the firmware uses them.
    mcr     p15, 0, r1, c1, c0, 2
    isb
#endif
    ldr     r1, =__bss_start
    ldr     r2, =__bss_end
    mov     r3, #0
1:  cmp     r1, r2
    strlo   r3, [r1], #4
    blo     1b
    b       hb_runtime_start        @ r0 = api, still intact; returns straight to the loader

@ void hb_coro_switch(struct hb_coro *from, struct hb_coro *to)
@ Saves callee-saved state on the current stack, stores sp in *from, loads sp from *to and
@ restores. Ten words (r12 as padding) keep sp 8-byte aligned. --fpu apps also keep d8-d15 and
@ FPSCR; the rest are scratch registers in any call. Apps only ever switch from their own code,
@ never from inside a firmware call.
    .global hb_coro_switch
hb_coro_switch:
    push    {r4-r12, lr}
#ifdef __ARM_FP
    vmrs    r2, fpscr
    vpush   {d8-d15}
    push    {r2, r3}
#endif
    str     sp, [r0]
    ldr     sp, [r1]
#ifdef __ARM_FP
    pop     {r2, r3}
    vpop    {d8-d15}
    vmsr    fpscr, r2
#endif
    pop     {r4-r12, lr}
    bx      lr
