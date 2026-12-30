/* Read a WAV file from the SD card: 16-bit mono PCM only. */
#ifndef HB_WAV_H
#define HB_WAV_H

#include <stdint.h>

/* Loads the whole file into buf (4-byte aligned; the file must fit, header included) and points
 * *pcm at its samples. Returns NULL, or what is wrong, for the screen. Blocks the radio's UI
 * while it reads: don't call it while transmitting. */
const char *hb_wav_load(const char *path, int rate, void *buf, int size,
                        const int16_t **pcm, int *samples);

#endif
