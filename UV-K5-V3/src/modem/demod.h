/* SPDX-License-Identifier: Apache-2.0
 *
 * The demodulators: AFSK 1200 (Bell 202) and FSK 9600 (G3RUH). Hardware independent, integer
 * only. Input: 12-bit samples around mid-scale at 38.4 kHz.
 */
#ifndef DEMOD_H
#define DEMOD_H

#include "hdlc.h"

#define SAMPLE_RATE 38400u
#define SLICERS     4u
#define BAND_TAPS   65u /* AFSK: the band-pass, */
#define TONE_TAPS   21u /* the filters behind the mixers */

/* The data carrier detect of one slicer: how many of the last 32 changes of the line came when
 * the clock expected them. Noise changes at any time, a signal on the bit boundaries. */
typedef struct {
    uint32_t hist;
    uint8_t good;
    bool on;
} lock_t;

typedef struct {
    int32_t phase;
    lock_t lock;
    hdlc_rx_t hdlc;
    bool level;   /* the slicer */
    bool sampled; /* at the last bit */
    /* FSK */
    uint8_t run; /* bits since the last change */
    uint32_t descr;
    int32_t droop, amp;
    int32_t drift; /* of the clock, 1/256 */
    bool prev;     /* the bit before `level` */
} slicer_t;

typedef struct {
    bool fsk;
    slicer_t sl[SLICERS];
    int32_t dc;
    /* AFSK */
    uint32_t acc;
    uint8_t acc_n;
    uint8_t r, ks;               /* phases of the oscillators */
    uint8_t band_i, tone_i;
    int16_t band[2u * BAND_TAPS]; /* each value twice: always BAND_TAPS in a row */
    int16_t tones[4][2u * TONE_TAPS]; /* 1200 Hz I and Q, 2200 Hz I and Q */
    int32_t level_m, level_s;    /* of the tone while it is sent, 1/16 */
    int32_t pm, ps;              /* peaks, for the display */
    /* FSK */
    int32_t x[16]; /* the last 8 from x[x_i] on, the newest first; twice, to read on without a wrap */
    uint8_t x_i;
    int32_t own, own_dc, own_slow; /* the first slicer: its filter, the mean * 16, the slow part */
    int32_t peak;
    /* the same frame from another slicer */
    uint16_t dup_len, dup_crc;
    uint32_t t, dup_t;
    /* counts frames by slicer (tests, tuning) */
    uint32_t by_slicer[SLICERS];
} demod_t;

void demod_init(demod_t *d, bool fsk);
/* One sample. */
void demod_sample(demod_t *d, uint16_t adc);
/* A signal is there. */
bool demod_dcd(const demod_t *d);
/* The level of the signal, 0..255 (deviation byte of the status). */
uint8_t demod_level(const demod_t *d);

/* A good frame (without FCS), called from demod_sample; provided by the user of the module. */
void demod_frame(const uint8_t *frame, unsigned len);

#endif
