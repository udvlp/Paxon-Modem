/* SPDX-License-Identifier: Apache-2.0
 *
 * The external SPI flash (PY25Q16, 2 MB): the calibration of the factory, which is written
 * only when the user restores a backup of it, and two sectors for the settings of this firmware.
 */
#ifndef FLASH_H
#define FLASH_H

#include <stdbool.h>
#include <stdint.h>

#define FLASH_CALIBRATION 0x010000u
/* Two sectors that neither the original firmware nor armel's uses (free: 0x012000 to 0x016FFF). */
#define FLASH_SETTINGS    0x015000u
/* Up to version 1.1: only read, there are apps of armel's firmware now. */
#define FLASH_OLD_SETTINGS 0x1C8000u
#define FLASH_SECTOR      0x1000u

void flash_init(void);
void flash_read(uint32_t addr, void *to, uint32_t n);
/* Only within the two sectors of the settings; anything else is ignored. `n` within one page. */
void flash_program_settings(uint32_t offset, const void *from, uint32_t n);
/* The first or the second: up to 0.3 s. */
void flash_erase_settings(unsigned which);
/* All of the sector with the calibration, up to half a second. True: it reads back the same; it is
 * not touched when it was the same before. What else is in the sector goes into the `spare` one of
 * the settings first. */
bool flash_write_calibration(const uint8_t sector[FLASH_SECTOR], unsigned spare);
/* At the start: puts back what else was in the sector if that was interrupted. */
void flash_finish_calibration(uint8_t sector[FLASH_SECTOR]);

#endif
