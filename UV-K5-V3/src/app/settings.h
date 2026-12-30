/* SPDX-License-Identifier: Apache-2.0
 *
 * What the transceiver remembers.
 */
#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

enum { LIGHT_OFF, LIGHT_AUTO, LIGHT_ON };

typedef struct {
    uint32_t frequency; /* Hz, receive */
    int32_t shift;      /* Hz, transmit = receive + shift */
    uint16_t fsk_dev;   /* 10 Hz: deviation of FSK 9600 */
    uint8_t mode;       /* MODE_... */
    uint8_t power;      /* 0..255 as the PR430 */
    uint8_t narrow;     /* 12.5 kHz */
    uint8_t speaker;    /* hear the data modes */
    uint8_t squelch;    /* 0..9, FM */
    uint8_t afsk_level; /* 10..127 */
    int8_t twist;       /* dB: 2200 Hz against 1200 Hz */
    uint8_t unused;     /* up to 1.5: whether to send with FSK 9600 */
    uint8_t light;      /* LIGHT_... */
    uint8_t ctcss;      /* FM, sent: 0 none, else ctcss_tones[ctcss - 1] */
    uint8_t sound_level; /* 1..SOUND_LEVELS: deviation of the sound modem */
    uint8_t baud;       /* bauds[baud]: the serial line */
    int16_t clock;      /* the last measured length of a bit of FSK 9600 against the nominal one, see radio.c */
} settings_t;

extern settings_t settings;

#define CTCSS_TONES 50u
extern const uint16_t ctcss_tones[CTCSS_TONES]; /* 0.1 Hz */
#define SOUND_LEVELS 40u
#define BAUDS 4u
extern const uint32_t bauds[BAUDS];

void settings_load(void);
/* Saves some seconds later. */
void settings_changed(void);
/* `idle`: the radio can spare some time now: a millisecond, once in a while 0.3 s. True: it took it. */
bool settings_poll(uint32_t ms, bool idle);
/* The one of the two sectors (0, 1) that does not hold the last settings. */
unsigned settings_spare(void);

/* Frequencies the receiver takes, Hz. */
bool frequency_ok(uint32_t hz);

#endif
