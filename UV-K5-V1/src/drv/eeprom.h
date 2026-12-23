/* SPDX-License-Identifier: Apache-2.0
 *
 * The EEPROM (8 KB, I2C): the calibration of the factory, which is written only when the user
 * restores a backup of it, and 128 bytes for the settings of this firmware. Its bus shares two pins with the keys: main loop only.
 */
#ifndef EEPROM_H
#define EEPROM_H

#include <stdbool.h>
#include <stdint.h>

#define EEPROM_SIZE          0x2000u
#define EEPROM_CALIBRATION   0x1E00u
/* Behind what the firmware quansheng-packet uses (0x1D00 to 0x1D6F). */
#define EEPROM_SETTINGS      0x1D80u
#define EEPROM_SETTINGS_SIZE 0x80u
#define EEPROM_PAGE          8u

/* Sets a chip free that was interrupted in the middle of an answer. */
void eeprom_init(void);
/* False: no answer; the bytes are 0xFF then. */
bool eeprom_read(uint32_t addr, void *to, unsigned n);
/* One page of the settings, 8 ms; anything else is ignored. */
void eeprom_write_settings(uint32_t offset, const void *page);
/* One page of the calibration, 8 ms. */
void eeprom_write_calibration(uint32_t offset, const void *page);

/* Something holds the data line low. */
bool eeprom_bus_stuck(void);
/* The bus at rest, after the keys have used its pins. */
void eeprom_bus_stop(void);

#endif
