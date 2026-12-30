# Audio

Current state (2026-09-25). How we got here, including the dead ends: [`audio-history.md`](audio-history.md).

## The CPU ↔ DSP audio link ✅

Fully decoded in `notes/dsp-protocol.md` ("The CPU ↔ DSP audio link, both directions"): 96 kHz I2S,
24-bit left-justified, DMAC ch3/4/5 ping-pong, pumped from the 250 µs TGI3A tick ISR.

| Stream | Content | CPU buffer | Consumers |
|---|---|---|---|
| DX_REC L (SSIF0 RX) | **RX audio**, demodulated, before AF gain, low-passed (CW sidetone during TX) | 48 kHz ring 0x203fbdc0, 8 × 36 int16 (6 ms), pushed by `ssif_rx0L_ring_push36` 0x2005fb28 | `qso_recorder_rx_audio_block` 0x20067254 only (audio scope + QSO recorder, 8 kHz) |
| DX_REC R | mic / TX modulation audio. 48 kHz stream, but **sampled at 12 kHz and 3.1 kHz wide** in the DSP: 0x1180aa44 filters 96 kHz with the biquads at 0x11824490 and keeps every 8th sample, 0x11810adc brings it back to 48 kHz with the biquads at 0x11824440 (−3 dB at 3084 Hz together, worked out from the coefficients) | ring 0x203fc002 | TX voice memory, record-level meter |
| DX_FMT L (SSIF1 RX) | per-mode demod output | ring 0x203fc246 | RTTY decode screen FFT scope, CTCSS detector |
| DR_AF L / R (SSIF0 TX) | speaker playback / audio to the transmitter | txL 0x203fbcc0 / txR 0x203fbd5e | the DSP |

RTTY text doesn't come over this link: the DSP drives the demodulated bit onto pin P8_7 (RTD).

## For apps

- **Reading RX audio**: the 48 kHz ring has a single read index and is only 6 ms deep, so an app
  can't read it directly. The planned tap is a loader hook on `ssif_rx0L_ring_push36` that
  copies into an app-owned ring (ABI v4). Design: [`../sstv-app-design.md`](../sstv-app-design.md).
- **Playing audio** ✅ (emulator, and `rade-rx` on one radio): `hb_speaker_open/write/close`, 8 kHz mono. It feeds the ring the
  recorder's playback uses (txL 0x203fbcc0, 12 usable blocks of 6 samples) from the same 0.75 ms
  interrupt that brings received audio, and stays out of the way while the radio plays a recording
  itself. The DSP low-passes it at 3.6 kHz and adds it to the received audio.
- **Received audio off the speaker** 🟢: `hb_rx_mute()`. The radio does it with DSP command 0x00 bit 10,
  set by `dsp_rx_audio` 0x200b2f00, which has one caller (0x200b3304). In the emulator the bit clears when
  the squelch closes and while the radio plays a recording. In the DSP's program the mute comes before
  DX_REC L, so the app hears nothing either (the program run on a PC; it fits what a radio did).
- **Hearing while muted** 🟢: `hb_audio_tap()`. DX_FMT L is the same sound taken before the mute, 1.10 times as
  loud, once bit 11 of the same word is set. The firmware sets it in RTTY only (0x200b1b30). Shown with the DSP's
  program on a PC and in the emulator with `RZA1H_DSP_MUTE=1`; not checked on a radio. `rade-rx` mutes only while
  the copy has sound in it.
- **Transmitting audio** ✅ (emulator, and `rade-rx` on one radio, into a dummy load and on the air): `hb/tx.h`, described in [`transmit.md`](transmit.md);
  8 kHz, low-passed at 3.6 kHz by the DSP.
- **Reading the microphone** ✅ (emulator, and `rade-rx` and `mictest2` on one radio); while transmitting it needs a loader built with `--tx-mic`
  ([why](transmit.md#ptt-and-the-microphone-abi-v6)): `hb_mic_open()` (ABI v6), DX_REC R at 16 kHz, 3.1 kHz wide, after MIC GAIN.
- **Reading RX audio at 8 kHz** ✅ (emulator, and `rade-rx` on one radio; the filter figures are not measured there): `hb_audio_open_rate(8000)`, with a 60-tap filter
  (flat to 2.6 kHz, 51 dB down from 5.4 kHz).
- **Emulator**: the fake DSP can play a stimulus file into any RX slot (`RZA1H_AF_FILE`, or
  `qom-set /machine/ssif af-file` at runtime). See `qemu-machine/README.md`.
