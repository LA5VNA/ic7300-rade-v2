# `rade-rx` -- RADE V2 digital voice, both ways

Receives RADE V2 (FreeDV's radio autoencoder) and speaks it through the radio's own speaker; press PTT and it sends
your voice as RADE V2. No computer. It takes the lower half of the screen; the radio's frequency and S-meter stay above it.

> **Tried on one radio**, with DSP program 3.13. This build (`f07c3fbf`), on 31 December 2026, into a dummy load at the lowest power: speech, EXIT while PTT is held, ten quick
> presses of PTT, 2 minutes of speech without a break, and the call sign, received with another radio and shown in FreeDV. It has not been tried with an antenna.
> An earlier build, on 30 December 2026, before the call sign check became stricter: receiving, sending into a dummy load, and a two-way contact on 80 m with a German station.
> The numbers below are from the emulator. **Sending needs a loader built with
> `--tx-mic`**, which also changes the DSP's program: see [`transmit.md`](../../api/transmit.md#ptt-and-the-microphone-abi-v6). With
> another loader the app receives, and says `TALK NEEDS LOADER WITH --TX-MIC` when you press PTT.
> Try receiving first. For sending: dummy load, lowest power.

Use USB on all bands, also on 160, 80 and 40 m: RADE always uses USB. DATA off, a filter of at least 2.4 kHz, NR and notch off, MOD INPUT
with MIC in it.

| | |
|---|---|
| **PTT** (or the TRANSMIT key, on and off) | Talk. Wait for the red TX, about 0.2 s. Let go: the speech is cut at once, the end-of-over goes out, and the radio is off the air within 0.15 s |
| **Receiving** | Sync, SNR, frequency offset, processor use, and `HEARD` with the other station's call sign. The hiss is off the speaker while there is speech |
| **Sending** | Microphone level (aim for peaks of 30-80 %), seconds left of the 6 minutes, processor use |
| **EXIT** | Leaves, also in the middle of an over |

Sending stops by itself after 6 minutes and when the frequency or ∂TX changes. PTT must then be let go before the next over.

**Do you hear the digital sound in the speaker while you transmit?** Turn MONI off under FUNCTION, or turn the monitor level all the way down
(tried on the radio).

**The radio's meter shows the S scale while you transmit.** Don't read it as an S value. If it is almost at the top, turn MIC Gain down (seen on one radio).

## On the card

`\homebrew\` needs three files:

- `RADERX.BIN` and `RADERX.TX`, both from the same build. Without a matching `RADERX.TX` it receives, but doesn't send.
- `RADERX.TXT`, a text file with **your call sign**:

      CALL=N0CALL

  Put your own in place of `N0CALL`. **The app doesn't transmit without a call sign**, and says why on the screen: when the file or the line is missing, when the call
  sign isn't 3 to 10 letters, digits and `/` with at least one letter and one digit, and when it has `N0CALL` or `NOCALL` in it. Small letters and spaces
  around it don't matter; other lines are ignored. Receiving works without. (`test_callsign.c` tries the rules on a PC.)

## Building

rade_c and Opus are not in this repo. The top [README](../../../README.md#building) says how to get [rade_c](https://github.com/freedv/rade_c) v2.0.0 and
the Opus 1.6.1 sources. Then:

    RADE_C_DIR=.../rade_c OPUS_DIR=.../opus-1.6.1 FREEDV_BACKEND_DIR=.../freedv-backend python3 sdk/examples/rade-rx/build.py -o RADERX.BIN

This also writes `RADERX.TX` beside it.

## Messages

| | |
|---|---|
| `NO CALL SIGN: SEE RADERX.TXT` | The file is missing: make it (above). The app only receives |
| `NO CALL= LINE`, `CALL SIGN: ...` | The file has no usable call sign. The app only receives |
| `TALK NEEDS LOADER WITH --TX-MIC` | The DSP program is not 3.13. The app only receives |
| `SD CARD: CANNOT READ RADERX.TX` | `RADERX.TX` is missing, or is from another build than `RADERX.BIN` |
| `SELECT A VOICE MODE, DATA OFF` | Choose USB, which is right for RADE on all bands, and turn DATA off |
| `SET MOD INPUT TO INCLUDE MIC` | MENU > SET > Connectors > MOD Input > DATA OFF MOD must have MIC in it |
| `TX INHIBITED (BAND EDGE?)` | The radio doesn't allow transmitting here |
| `STOPPED: FREQUENCY CHANGED`, `STOPPED AT TIME LIMIT` | The dial was turned while sending; 6 minutes have gone |
| `MIC GAIN TOO HIGH` | Turn MIC Gain down |
| `TOO SLOW: SOUND LOST` | The processor didn't keep up. Now and then is nothing to worry about |

## The diagnostic line

The small grey line under the title is for finding out what a real radio does. A picture of it while SYNC is green says most.

| | |
|---|---|
| `OSTM` | Highest reading of the radio's 1 ms timer. Up to 32000: it starts again every millisecond and is no clock. Millions: it runs freely |
| `TAP` | Loudness of the copy the app listens to, in percent of the usual sound. About 110 is right; 0: there is no copy, and the app doesn't mute |
| `MUTE` | 1 while the app asks for the hiss to be off the speaker |
| `SYM`, `MAX` | Microseconds the work on 20 ms of signal takes, usually and at most since the line was last drawn. Must stay well below 20000. The radio's interrupts are included |
| `UI` | Longest time the radio's own work took between two turns of ours, in microseconds |
| `OVR` | 0.75 ms blocks of received sound lost because the app was late |
| `DRY` | 0.75 ms blocks of silence in the middle of the speech |
| `GAP` | Blocks that never came from the radio |

`TOO SLOW: SOUND LOST` stays for 3 seconds after `OVR` or `DRY` last grew.

## How it works: receiving

| Part | What | M instructions per second |
|---|---|---|
| Modem, frame sync | rade_c, on real 8 kHz audio (no Hilbert filter needed) | 12 |
| Decoder | rade_c's network with smaller weights (below), inner loops for this processor (`cgemv_a9.h`) | 16 |
| Vocoder | `vocoder.c`, `vocoder_net.h` | 24 |

**The vocoder** replaces FARGAN, the neural one, which needs about 330 MB of weights read per second and
doesn't fit in the radio. The sound is computed, not predicted: harmonics of the decoded pitch plus noise. A
small neural network (354,816 weights of 4 bits) reads the decoded features and says, every 5 ms, how strong each part
of the spectrum is, the phase of the harmonics, how much noise there is and how the noise swells with the
pitch pulses. The idea is DDSP's (Engel et al. 2020). The signal on the air is untouched, so the other station
needn't know.

The network learnt from FARGAN itself: both got the same features, and the network was trained in PyTorch to sound
like it. The speech behind the features is LibriSpeech dev-clean (openslr.org/12, CC BY 4.0). With another set
of weights, only `vocoder_net.h` changes.

**The decoder.** Reading its weights from memory 25 times a second is most of its work on this processor. The
layers that take it well are stored with 4 bits, the rest with 8 (`decoder4.bin.xz`: rade_c's decoder,
retrained to give the features the original gives; its licence is in `decoder4.LICENSE`).

## How it works: sending

| Part | What | M instructions per second |
|---|---|---|
| Speech features | Opus' LPCNet front end, from the microphone at 16 kHz | 18 |
| Treble | `treble.c`, `treble_net.h` | 13 |
| Encoder | rade_c's, 8-bit weights | 9 |
| Modem | rade_c's | 5 |

**Treble.** The radio samples the microphone at 12 kHz and passes 3.1 kHz, but RADE V2 expects 16 kHz sound. A small network
guesses the 18 band levels the front end cannot see from the ones it can, 100 times a second. It only changes those numbers; no sound is made up in
the radio. It learnt from LibriSpeech dev-clean (openslr.org/12, CC BY 4.0) with and without the radio's filter. On 12 voices it had not heard, a
naturalness measure (DistillMOS) of what the receiving FARGAN says went from 3.16 to 3.90; with a real 16 kHz microphone it is 3.98.

**Call sign.** RADE V2 carries 25 bits a second beside the speech. The app uses them as FreeDV 3 does (`rade_text` in freedv-backend 2.0.0): six bits a
character, a CRC-8 and an LDPC(112,56) code, interleaved, round and round. A round takes 4.5 s for up to 8 characters, 9 s for longer ones. So FreeDV shows this
app's call sign, and this app shows FreeDV's. Checked against FreeDV's own source on a PC: same bits out, and each reads the other
with 13 % of the bits wrong. `callsign.c` is written for this app; the code's matrix comes from FreeDV: `build.py` reads it from freedv-backend's `HRA_56_56.h`.
The app gave no wrong call sign in ten hours of noise.

**End-of-over.** 90 ms, where RADE V2 has 120, sent 1.17 times as strong. rade_c's receiver found it about as often as the full one:
200, 178 and 90 of 200 at 3, 0 and -2 dB, against 200, 186 and 93.

## Memory and processor

**Memory.** The app is a `--big` one. The decoder's weights and the transmitter (weights and variables) don't fit side by side, so they
take turns in the same 1.3 MB (`overlay.c`) and are read from the card at every change: 0.2 s in the emulator, not known on a radio. A checksum says
whether the right thing was read. About 59 KB is free on the receiving side, 137 KB on the sending side.

**Processor.** At an assumed 400 MHz receiving takes an estimated 19-51 % and sending 16-44 %, depending on memory speed; with the radio's own work at most 58 % and 54 %. While the app
runs, the radio's screen loop gets one pass per 10 ms (5 ms when sending) instead of as many as it can take.
