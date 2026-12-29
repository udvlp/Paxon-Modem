/* SPDX-License-Identifier: Apache-2.0
 *
 * The 6PACK side of the transceiver as Paxon NT expects it: 6PACK with the extension of the
 * PR430 (frequency, shift, mode, power, state of the receiver). Hardware independent;
 * docs/PROTOKOLL.md describes it.
 */
#ifndef TNC_H
#define TNC_H

#include <stdbool.h>
#include <stdint.h>

/* Shown on the display and told to the host. */
#ifndef FIRMWARE_VERSION /* the UV-K5 V1 has its own */
#define FIRMWARE_VERSION "1.8"
#endif

enum {
    MODE_FSK = 0x80,  /* 9600 baud */
    MODE_AFSK = 0x81, /* 1200 baud */
    MODE_FM = 0x10,   /* speech */
    MODE_SOUND = 0x11 /* own: audio without filters for a modem on the computer; the host sees FM */
};

void tnc_init(void);

/* One byte from the host. False: the frame before it still waits for room in the transmit
 * queue; the byte has not been taken, come again with it. */
bool tnc_input(uint8_t b);
/* Call often; `ms` runs on. */
void tnc_poll(uint32_t ms);

/* What happens at the radio. */
void tnc_received(const uint8_t *frame, unsigned len);
void tnc_dcd(bool on);
void tnc_transmitting(bool on);
/* One frame has been sent; `ok` false: it could not be sent and is lost. */
void tnc_sent(bool ok);
/* Frames of the host that did not go out; received ones the host did not take. */
uint32_t tnc_lost_tx(void);
uint32_t tnc_lost_rx(void);
void tnc_calibrated(void);
/* Frequency, shift or mode changed at the radio itself: told without being asked. */
void tnc_radio_changed(void);

/* The host has been heard within the last three seconds. */
bool tnc_host_alive(void);

/* ---- provided by the user of the module ---- */
/* Bytes for the host, all or none. */
bool port_write(const uint8_t *data, unsigned len);
/* A frame to send; false: no room now. */
bool port_send(const uint8_t *frame, unsigned len, uint8_t txdelay);
void port_calibrate(void);
uint32_t port_frequency(void); /* Hz, receive */
int32_t port_shift(void);      /* Hz */
uint8_t port_mode(void);
/* False (nothing changed): outside of what the transceiver can. */
bool port_set_frequency(uint32_t hz, int32_t shift);
void port_set_mode(uint8_t mode);
void port_set_power(uint8_t power); /* 0..255 as the PR430 */
int port_rssi(void);                /* dBm */
uint8_t port_level(void);           /* deviation 0..255 */
#ifdef MEASUREMENTS /* not the UV-K5 V1 */
/* The commands 0x70 to 0x7F for measurements, see docs/PROTOKOLL.md. The length of the answer, at
 * most TEST_ANSWER; 0: none. */
#define TEST_ANSWER 256u
unsigned port_test(const uint8_t *c, unsigned n, uint8_t *answer);
#endif

#endif
