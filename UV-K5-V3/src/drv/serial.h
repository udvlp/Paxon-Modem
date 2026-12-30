/* SPDX-License-Identifier: Apache-2.0
 *
 * The serial line in the Kenwood socket (8N1), for the programming cable. Nothing can hold the host
 * back: what the receive ring does not hold is lost.
 */
#ifndef SERIAL_H
#define SERIAL_H

#include <stdbool.h>
#include <stdint.h>

void serial_init(uint32_t baud);
uint32_t serial_baud(void);

/* The oldest byte from the line; false: none. */
bool serial_get(uint8_t *b);

/* Whether there is a host at the line: without one it stays silent, a headset may be plugged in. */
void serial_open(bool on);
bool serial_is_open(void);
/* All bytes or none (no room). While it is not open it takes everything and drops it. */
bool serial_write(const uint8_t *data, unsigned len);

#endif
