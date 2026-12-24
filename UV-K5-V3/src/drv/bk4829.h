/* SPDX-License-Identifier: Apache-2.0
 *
 * The bus and the pins of the BK4829, the radio chip of the UV-K5 V3.
 */
#ifndef BK4829_H
#define BK4829_H

#include <stdbool.h>
#include <stdint.h>

/* Outputs of the chip, as bits of REG_33. */
enum {
    BK_RX_ENABLE = 0x40u >> 0,
    BK_PA_ENABLE = 0x40u >> 1,
    BK_UHF_LNA = 0x40u >> 3,
    BK_VHF_LNA = 0x40u >> 4,
    BK_LED_GREEN = 0x40u >> 5,
    BK_LED_RED = 0x40u >> 6
};

/* Transmitter and receiver off, whatever happened before; needs hw_init only. */
void bk_off(void);
void bk_init(void);
void bk_write(uint8_t reg, uint16_t value);
uint16_t bk_read(uint8_t reg);
/* reg = (reg & ~clear) | set */
void bk_modify(uint8_t reg, uint16_t clear, uint16_t set);
/* As bk_write with shorter pauses, for the bits of FSK 9600; takes the same time for every value. */
void bk_write_fast(uint8_t reg, uint16_t value);
void bk_pins(uint16_t clear, uint16_t set);
/* 10 Hz units */
void bk_frequency(uint32_t f);
int bk_rssi_dbm(void);

#endif
