; dsp_mic.s: while the microphone is muted (bit 2 of command word 0x00: the voice-memory transmitter, which
; apps send through), give the Main CPU the microphone on DX_REC R instead of the transmitted signal.
;
; Stock code, 0x1180b16c-0x1180b18a:   *(struct + 628) += 0.7 * A15      (A15 = what goes to the modulator)
; Patched: the first instruction, ldw *+b15(72),b4, becomes  b .S1 stub  and the five that follow run in its
; delay slots (A4 = 0.7 * A15 as before; what they put in B4/B5 is garbage and is set again here).
; stub: *(struct + 628) += muted ? 0.7 * gain * microphone : A4, then back to 0x1180b18c.
; The microphone is SP+44: the same band-limited microphone signal as the stock code's own SP+40, one
; 96 kHz frame later, which nothing overwrites. gain = the stock MIC GAIN factor at 0x1181b6a0.
; Uses B0, B4-B7: all are set again before they are read after 0x1180b18c.
        .text
        .nocmp
stub:   ldw     .D2T2   *+b15(72),b4            ; the struct
        ldw     .D1T2   *+a12(0),b0             ; command word 0x00. Not parallel with the load above: both use data path T2
        ldw     .D2T2   *+b15(44),b6            ; microphone
||      mvk     .S2     0xffffb6a0,b5
        mvkh    .S2     0x11810000,b5
        ldw     .D2T2   *+b5(0),b5              ; gain
        nop     1
        addk    .S2     628,b4
        extu    .S2     b0,29,31,b0             ; muted?
        ldw     .D2T2   *+b4(0),b7
        mpysp   .M2     b5,b6,b5
        mvk     .S2     0x3333,b6
        mvkh    .S2     0x3f330000,b6           ; 0.7
        nop     1
        mpysp   .M2     b5,b6,b5
        nop     3
        [!b0]   mv      .L2X    a4,b5
||      b       .S2     stub                    ; dsp.py points this at 0x1180b18c
        addsp   .L2     b5,b7,b5
        nop     3
        stw     .D2T2   b5,*+b4(0)
