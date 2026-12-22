/* SPDX-License-Identifier: Apache-2.0
 *
 * What the transceiver remembers.
 */
#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

enum { LIGHT_OFF, LIGHT_AUTO, LIGHT_ON };
enum { AFSK_RX_2X, AFSK_RX_1X };
enum { AUDIO_VOICE, AUDIO_FLAT };

typedef struct {
    uint32_t frequency; /* Hz, receive */
    int32_t shift;      /* Hz, transmit = receive + shift */
    uint8_t mode;       /* MODE_AFSK, MODE_FM */
    uint8_t power;      /* 0..255 as the PR430 */
    uint8_t narrow;     /* 12.5 kHz */
    uint8_t speaker;    /* hear the data mode */
    uint8_t squelch;    /* 0..9, FM */
    uint8_t ctcss;      /* FM, sent: 0 none, else ctcss_tones[ctcss - 1] */
    uint8_t audio;      /* FM: AUDIO_... */
    uint8_t flat_level; /* 0..FLAT_LEVELS: deviation with flat audio */
    uint8_t afsk_level; /* 10..127 */
    int8_t twist;       /* dB: 2200 Hz against 1200 Hz */
    uint8_t afsk_rx;    /* AFSK_RX_... */
    uint8_t baud;       /* bauds[baud] */
    uint8_t light;      /* LIGHT_... */
    uint8_t reserved[3]; /* 0 */
} settings_t;

extern settings_t settings;

#define CTCSS_TONES 50u
extern const uint16_t ctcss_tones[CTCSS_TONES]; /* 0.1 Hz */
#define BAUDS 4u
extern const uint32_t bauds[BAUDS];
#define FLAT_LEVELS 40u

void settings_load(void);
/* Saves some seconds later. */
void settings_changed(void);
/* `idle`: the radio can spare 10 ms now. */
void settings_poll(uint32_t ms, bool idle);

/* Frequencies the receiver takes, Hz. */
bool frequency_ok(uint32_t hz);

#endif
