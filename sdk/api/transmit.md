# Transmitting audio (`hb/tx.h`, loader ABI v5; PTT, microphone and `end_with` v6)

Current state (2026-12-30). Tested in the emulator, and with `rade-rx` on one real radio, into a dummy load and in one contact on 80 m; the times below are
from the emulator. On a real radio, use a dummy load and
lowest power first, and be ready to switch the radio off.

An app hands 8 kHz mono samples to the loader; the loader keys the radio, sends them as the
transmitter's modulation, and unkeys. Example:
[`rade-rx`](../examples/rade-rx/) (PTT, microphone, modem).

```c
const char *why = hb_tx_open(20000);        // NULL = keying; else why not, for the screen
while (more && hb_tx_active()) {
    at += hb_tx_write(pcm + at, n - at);    // takes what there is room for
    hb_yield();                             // and look at EXIT here
}
hb_tx_finish();                             // play out the queue, then unkey
while (hb_tx_active())
    hb_yield();
```

| Call | What it does |
|---|---|
| `hb_tx_open(max_ms)` | Asks the radio to transmit. Returns NULL, or a text saying why it can't. `max_ms` is the time limit, never more than `HB_TX_MAX_MS` (6 minutes) |
| `hb_tx_write(pcm, n)` | Queues samples and returns how many it took. The queue holds 8192 (1.02 s) |
| `hb_tx_finish()` | No more audio: the loader unkeys when the queue has been sent, plus 21 ms of silence |
| `hb_tx_end_with(pcm, n, period)` | Ends at once but cleanly: drops all but the next 2 ms of the queue, sends `pcm` instead (2 ms cross-fade), then unkeys. `pcm` must repeat itself every `period` samples from the second period on; `n` samples of it are sent, in step with what went out before, counted from the first sample. For a modem: `period` is the symbol, `pcm` the end-of-over |
| `hb_tx_abort()` | Unkeys now |
| `hb_tx_active()` | True from `open` until the transmission has ended, whoever ended it |
| `hb_tx_end_reason()`, `hb_tx_end_text()` | Why it ended |
| `hb_tx_on_air()` | True once the radio has keyed; the first sample goes out 100 ms later |
| `hb_tx_ms()`, `hb_tx_left_ms()` | Time since `open`, and until the time limit |
| `hb_tx_underruns()` | 0.75 ms blocks sent as silence because the queue was empty |

None of them waits. The radio sends 100 ms of silence after keying, before the first sample. `open`
is refused while the previous transmission is still being released (a few UI passes), outside voice
modes, with DATA on, when MOD INPUT doesn't include MIC, and where TX is inhibited (band edge).

Received audio at the same rate: `hb_audio_open_rate(8000)` in `hb/audio.h`. WAV files:
`hb/wav.h`.

## PTT and the microphone (ABI v6)

```c
hb_ptt_claim(true);                         // from now on PTT is a question to the app
hb_mic_open();                              // microphone at 16 kHz, instead of received audio
...
if (hb_ptt() && !busy) start_sending();     // hb_tx_open(), encode hb_audio_read(), hb_tx_write()
if (!hb_ptt()) hb_tx_end_with(tail, n, period);
```

While an app has claimed PTT, the microphone's PTT, the SEND line, the TRANSMIT key (on, off) and CI-V `1c 00`
don't make the radio transmit; `hb_ptt()` is true instead. Read it at least every 10 ms (it follows the UI passes, so
`hb_yield()`). After a transmission has ended for any other reason than PTT let go, wait for `hb_ptt()` to be false
before the next. When the app returns, hangs or crashes with PTT held, the radio stays in receive until PTT has been let go once.

How: the loader wraps the call of the PTT combiner (`0x20052f48`) and takes the operator's requests out of
`0x203903f4` before the firmware acts on them: hand PTT and SEND `0x0020`, TRANSMIT latch and CI-V `0x8000`,
VOX `0x4000`, CW keying `0x2000`. With SEND as an output (the default) the radio pulls that line itself while it transmits, so the
request is passed on while our own transmission runs, or the radio would hear itself as PTT.

Measured in the emulator with `rade-rx`: from PTT to keyed 0.19 s (reading 1.1 MB from the card), from PTT let go to
off the air 0.13-0.14 s, of which 0.09 s is the end-of-over and about 0.03 s the firmware's own way back to receive.

> **The microphone while transmitting needs a changed DSP program.** `hb_mic_open()` reads DX_REC R. In the stock DSP
> program that is the sum of the microphone, *after* the switch that shuts it (`0x1180ace0`), and DR_AF R, taken at the point
> that also feeds the modulator (`0x1180b16c`). While an app transmits the switch is shut, as in voice memory, so the app gets
> its own signal back and no speech. Shown by running the DSP program itself on a PC.
>
> `sdk/loader/build.py --tx-mic` puts a changed DSP program in the update file as well ([`loader/README.md`](../loader/README.md#the-dsp-program---tx-mic)):
> while the switch is shut, DX_REC R is the microphone before it. What goes to the modulator is bit for bit the same.
> `hb_mic_while_tx()` says whether the radio has it; ask before sending speech. The emulator has no DSP and always gives the microphone.
> Tried on one radio (2026-12-30, version 3.13, dummy load and one contact on the air): the app gets the microphone while it transmits.

## What ends a transmission

Everything below is in the loader (`sdk/loader/tx.c`), outside the app's memory. The times are from
the emulator, from the failure until the radio was receiving.

| What happens | Who notices | Measured |
|---|---|---|
| `main()` returns, or the app is gone for any other reason | UI pass | 0.04 s |
| `hb_tx_abort()` (EXIT) | the app | 0.01 s |
| The app runs on but writes no audio | tick ISR: queue empty for 0.5 s | 1.54 s, of which 1 s is the queue |
| Time limit: what `open` asked for, at most 6 minutes | tick ISR | 3:00.0 (at the 3-minute limit of that run) |
| `hb_tx_end_with()` | the app | `pcm`, and 0.04 s |
| Frequency changed, by the dial or over CI-V | tick ISR | 0.01 s, 0.06 s |
| ∂TX switched on or off, or its offset moved while it is on | tick ISR | 0.06 s |
| Mode change, TX inhibit, MOD INPUT change, SD card removed | the firmware's own voice-memory guards | -- |
| The radio doesn't key within 1 s | tick ISR | -- |
| The app loops without yielding | tick ISR: no UI pass for 1 s. **Restarts the radio** | 1.00 s |
| Crash (data abort, undefined instruction), interrupts off, app writes over its own memory | hardware watchdog. **Restarts the radio** | 0.13 s |

The last two restart the radio because nothing else can: only the UI thread unkeys, and the
firmware's abort handlers are endless loops with interrupts off. A guard in the app, or in the tick
ISR alone, doesn't cover a crash: the radio stays keyed.

While transmitting, an app must therefore not block the UI thread for a second (no file reads:
load first).

**Warning before the time limit.** From 15 seconds before it, a red bar across the top of the
screen counts down ("TX ENDS IN 15 S"). The SDK draws it from `hb_tx_active()`, over whatever the app
shows, so call that at least once a second. There is no bar for limits of 30 s or less, nor after
`hb_tx_finish()`.

**Frequency.** The loader notes the transmit frequency (memory channel and split included) and both
VFO registers at `open`, and compares them every 0.75 ms. So it does with the ∂TX offset, counted as 0
while ∂TX is off. RIT only moves the receiver and doesn't stop anything.

## Quality

- The path is 8 kHz, with the DSP's low-pass at 3.6 kHz. That is enough for **RADE V2**: decoded from
  DR_AF R through a 3.6 kHz low-pass, its SNR estimate was within 0.1 dB of the original file's, both
  sent from a file and received, recorded and sent again.
- **Repeated blocks.** If the firmware is more than one block (0.75 ms) late refilling DR_AF, the
  previous DMA buffer goes out again, and everything after it is 0.75 ms late. In a 10 s RADE V2 signal
  each one costs about 0.4 dB of SNR estimate; 36 a minute cost up to 3 dB, and at 72 a minute it
  loses sync. In the emulator they come from QEMU's clock: with `-icount shift=1` it jumps ahead
  whenever the PC wakes QEMU late (12 and 21 a minute in two runs on an idle PC, thousands on a busy one). With
  `--icount shift=1,sleep=off` (`run_gui.py --fast`) there are none: use that when the audio matters.
  Whether a real radio ever repeats one is not known.

## How it works

The firmware's voice-memory transmitter (T1-T8) keeps its state at `0x203902c9`: `{slot, repeat,
state, ptt_request, ptt_lock, ...}`. Any nonzero `state` makes the DSP modulate from DR_AF R, and
`ptt_request` asks the PTT combiner (`0x200653c8`) to key. The state machine (`0x2004b8e8`) dispatches
states 1-8 and ignores higher ones, but runs its guards for all of them. The loader calls the stock
start function and sets `state = 9`: keyed, voice-memory modulation, no file player. From then on
it keeps the firmware's `txR` ring (`0x203fbd5e`, 8 records of 6 samples) full from the tick ISR.

The watchdog (`0xfcfe0000`, unused by the stock firmware except to restart) runs only from keying until
the radio is receiving again. It overflows after 0.126 s; the tick ISR resets it every 12 ms.
