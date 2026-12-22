/* SPDX-License-Identifier: Apache-2.0
 *
 * The external SPI flash (PY25Q16, 2 MB): the calibration of the factory, which is only read,
 * and one sector for the settings of this firmware.
 */
#ifndef FLASH_H
#define FLASH_H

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

#endif
