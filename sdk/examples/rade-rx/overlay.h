/* The weights for receiving and those for transmitting take turns in the same memory. */
#ifndef OVERLAY_H
#define OVERLAY_H
#include <stdbool.h>
#include <stdint.h>
enum side { SIDE_NONE, SIDE_RX, SIDE_TX };
/* Reads the weights for a side from the SD card, checks them, and gives the radio's UI a pass between the
 * pieces. False when that fails: then neither side's are in place. */
bool overlay_load(enum side s);
/* A small text file, whole. Returns its length, or -1. */
int read_text(const char *path, char *buf, int size);
#endif
