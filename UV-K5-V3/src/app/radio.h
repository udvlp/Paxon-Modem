/* SPDX-License-Identifier: Apache-2.0
 *
 * The radio: receiving, sending, what the display shows of it.
 */
#ifndef RADIO_H
#define RADIO_H

#include <stdbool.h>
#include <stdint.h>

void radio_init(void);
/* Call often: the samples of 13 ms fit in between. */
void radio_poll(uint32_t ms);
/* The settings changed: takes them over, after the transmission if there is one. */
void radio_apply(void);
/* Only the speaker of the data modes changed: reception goes on. */
void radio_speaker(void);
/* Opens the squelch as long as `on`; with the data modes the speaker, if it is off. */
void radio_monitor(bool on);

bool radio_sending(void);
/* The same, but only FM. */
bool radio_talking(void);
/* FM: as long as `on`, the PTT key transmits the call tone of 1750 Hz instead of the microphone. */
void radio_call(bool on);
bool radio_calling(void);
/* A signal (data modes) or the squelch open (FM). */
bool radio_dcd(void);
/* Nothing is sent or received: the main loop may take some time for something else, */
bool radio_idle(void);
/* and says so afterwards: the samples that did not fit in are no loss. */
void radio_skip(void);
int radio_rssi(void);         /* dBm */
unsigned radio_battery(void); /* 10 mV */
/* The memory of the transmit queue is wanted for something else. */
void radio_capture_stop(void);
/* Why the transmitter is locked, NULL: it is not. */
const char *radio_tx_lock(void);

typedef struct {
    uint32_t received, sent, overruns;
    char calls[24]; /* "FROM>TO" of the last frame received */
} radio_stats_t;
extern radio_stats_t radio_stats;

#endif
