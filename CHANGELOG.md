# Changelog

Changes in this repository, on top of [ic7300-homebrew](https://github.com/jeskko/ic7300-homebrew) at commit `84fb65b`.

## v1.0 (30.12.2026)

First version.

- **RADERX:** RADE V2 digital voice, receiving and sending, with call sign in FreeDV's format. It doesn't transmit before a call sign is set, and refuses `N0CALL` and `NOCALL`.
- **MICTEST2:** measures whether apps get the microphone.
- **Loader:** transmitting from apps, PTT, the microphone, and larger apps (`--tx-mic`).
- **DSP program 3.13:** gives apps the microphone while the radio transmits. It replaces 3.12, which was never published here and lost all microphone sound.
- **`dsp_check.py`:** the build refuses a DSP change that breaks the processor's rules, such as the one in 3.12.
- **Emulator:** the microphone's way through the DSP, PTT, and fixes in timers and sound.
- **Documentation:** README, credits, notices, and how to transmit from an app.
- **Corrected on 31.12.2026:** RADE uses USB on all bands. The documents said LSB below 10 MHz, which was wrong. The apps are unchanged.

Tried on one IC-7300, with DSP program 3.13:

- **This build** (`RADERX.BIN` `f07c3fbf`, `MICTEST2.BIN` `a8e5c16e`), on 31 December 2026, into a dummy load at the lowest power: `MICTEST2` gave `RESULT 4`, and
  RADE V2 speech, EXIT while PTT is held, ten quick presses of PTT and 2 minutes of speech without a break all worked. The call sign `LA5VNA` was
  received with another radio and shown in FreeDV. This build has not been tried with an antenna.
- **An earlier build**, on 30 December 2026: into a dummy load, and in a two-way RADE V2 contact on 80 m with a German station, with the radio's own
  microphone. That was `RADERX` as it was before the call sign check described above.
