/* SPDX-License-Identifier: Apache-2.0
 *
 * The serial port on USB-C (CDC-ACM). The host is stopped (NAK) while the receive ring is
 * full: nothing gets lost.
 */
#ifndef USB_H
#define USB_H

#include <stdbool.h>
#include <stdint.h>

void usb_init(void);
/* Call often. */
void usb_poll(uint32_t ms);

/* The oldest byte from the host; false: none. It stays until usb_pop. */
bool usb_peek(uint8_t *b);
void usb_pop(void);

/* All bytes or none (no room). A port that nobody has open takes everything and drops it. */
bool usb_write(const uint8_t *data, unsigned len);

/* A program has the port open. */
bool usb_open(void);

/* The cable is connected and the host has set the device up. */
bool usb_connected(void);

/* Counts the milliseconds of the host, modulo 256: its clock comes from a crystal. */
uint8_t usb_frame(void);

#endif
