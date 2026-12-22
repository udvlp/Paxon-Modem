/* SPDX-License-Identifier: Apache-2.0
 *
 * The serial line in the Kenwood socket (8N1). Nothing can hold the host back: what the receive ring
 * does not hold is lost.
 */
#ifndef SERIAL_H
#define SERIAL_H

#include <stdbool.h>
#include <stdint.h>

void serial_init(uint32_t baud);
uint32_t serial_baud(void);
/* Call often: feeds the transmitter. */
void serial_poll(void);

/* The oldest byte from the host; false: none. */
bool serial_get(uint8_t *b);
/* All bytes or none (no room). */
bool serial_write(const uint8_t *data, unsigned len);

#endif
