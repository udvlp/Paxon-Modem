/* SPDX-License-Identifier: Apache-2.0
 *
 * The external SPI flash (PY25Q16, 2 MB): the calibration of the factory, which is written
 * only when the user restores a backup of it, and one sector for the settings of this firmware.
 */
#ifndef FLASH_H
#define FLASH_H

#include <stdbool.h>
#include <stdint.h>

#define FLASH_CALIBRATION 0x010000u
/* The end of the overlay reserve of armel's firmware, which it does not use. */
#define FLASH_SETTINGS    0x1C8000u
#define FLASH_SECTOR      0x1000u

void flash_init(void);
void flash_read(uint32_t addr, void *to, uint32_t n);
/* Only within the settings sector; anything else is ignored. `n` within one page. */
void flash_program_settings(uint32_t offset, const void *from, uint32_t n);
void flash_erase_settings(void);
/* All of the sector with the calibration, some 100 ms. True: it reads back the same; it is not
 * touched when it was the same before. */
bool flash_write_calibration(const uint8_t sector[FLASH_SECTOR]);

#endif
