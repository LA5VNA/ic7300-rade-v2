/* Receiver audio for homebrew apps (ABI v4).
 *
 * hb_audio_open() starts capturing the radio's demodulated RX audio (DX_REC L: what the
 * demodulator hands the speaker path, before the AF gain knob, so volume doesn't change it)
 * at 12 kHz, mono, int16; hb_audio_open_rate(8000) does the same at 8 kHz. hb_audio_read() then returns whatever has arrived since the last
 * call, without waiting. The runtime keeps 16384 samples (1.37 s at 12 kHz, 2.05 s at 8): read at least that often
 * -- once per UI loop pass is plenty -- or new samples are dropped (and counted in
 * hb_audio_overruns()) until there is room again.
 *
 *     hb_audio_open();
 *     for (;;) {
 *         int16_t buf[1024];
 *         int n = hb_audio_read(buf, 1024);
 *         process(buf, n);
 *         hb_yield();
 *     }
 *
 * Capture stops with hb_audio_close(), and in any case when main() returns. Under the hood:
 * the loader hands every 36-sample 48 kHz block to the runtime from the system-tick ISR, and
 * the runtime decimates them into a single-producer/single-consumer ring. At 12 kHz that is a plain
 * 4-sample average, since the DSP has already low-passed the stream; at 8 kHz a 60-tap filter.
 *
 * Blocks the firmware itself missed (its DMA buffer was overwritten before the tick got to it)
 * are detected from the time between blocks and filled with interpolated samples, so the
 * stream keeps its length and timing; hb_audio_gaps() counts them.
 */
#ifndef HB_AUDIO_H
#define HB_AUDIO_H

#include <stdbool.h>
#include <stdint.h>

#define HB_AUDIO_RATE   12000
#define HB_MIC_RATE     16000

bool hb_audio_open(void);               /* 12 kHz */
bool hb_audio_open_rate(int hz);        /* 12000 or 8000 (hb/tx.h's rate, properly filtered) */
/* The microphone instead of the receiver (ABI v6), at 16 kHz: DX_REC R, after the radio's MIC GAIN. The
 * sound itself is 3.1 kHz wide, whatever the rate. Same queue, same functions; hb_audio_open() and
 * hb_audio_open_rate() switch back to the receiver. */
bool hb_mic_open(void);
/* Whether the microphone is also there while the app itself transmits. With the stock DSP program it isn't,
 * the app hears its own signal; a loader built with --tx-mic changes that. See sdk/api/transmit.md. */
bool hb_mic_while_tx(void);
void hb_audio_close(void);
int hb_audio_read(int16_t *buf, int max);
uint32_t hb_audio_overruns(void);
uint32_t hb_audio_gaps(void);           /* 0.75 ms blocks filled in (see above) */

/* Playing to the speaker: 8 kHz mono, low-passed at 3.6 kHz by the DSP, through the same path as
 * the QSO recorder's playback (DR_AF L). The DSP adds it to the received audio. The queue holds
 * 4096 samples (0.51 s) and is emptied in step with hb_audio_read()'s clock, so an app that writes
 * one sample per received one never drifts. hb_speaker_write() returns how many it took and never
 * waits. An empty queue plays silence; after the first sound that counts as an underrun until
 * hb_speaker_drop(). Closes with hb_speaker_close() and when main() returns. */
#define HB_SPEAKER_RATE 8000
#define HB_SPEAKER_QUEUE 4096

bool hb_speaker_open(void);
void hb_speaker_close(void);
int hb_speaker_write(const int16_t *pcm, int n);
int hb_speaker_queued(void);
uint32_t hb_speaker_underruns(void);    /* 0.75 ms blocks of silence in the middle of the sound */
/* Takes the received audio off the speaker, the way the squelch does. In the emulator the app still
 * gets it from hb_audio_read(); not checked on a radio. Undone when the app ends. */
void hb_rx_mute(bool on);

/* On the radio hb_rx_mute() silences DX_REC L as well, so an app that mutes and goes on listening needs the
 * DSP's other copy of the same sound, DX_FMT L. hb_audio_tap(true) asks for it, and the receiver is read from
 * there as soon as it has been seen to be as loud as DX_REC L. Call it again all the time, every 20 ms or
 * so: a change of mode turns the copy off. True means the copy is in use and has sound in it: only then
 * is it safe to mute. Call hb_audio_tap(false) before main() returns. */
bool hb_audio_tap(bool on);
int hb_audio_tap_level(void);   /* DX_FMT L in percent of DX_REC L when last compared; 110 is right */
void hb_speaker_drop(void);             /* the sound ends here on purpose: empties the queue */

#endif
