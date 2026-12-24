/* SPDX-License-Identifier: Apache-2.0
 *
 * The BK4829, see bk4829.h. Bus timing and start-up values from App/driver/bk4829.c of
 * https://github.com/armel/uv-k1-k5v3-firmware-custom, Copyright 2023 Dual Tachyon, 2025 muzkr
 * and contributors; changed.
 */
#include "bk4829.h"

#include "hw.h"

#define CS_LOW()   (GPIOF->BSRR = 1u << (9 + 16))
#define CS_HIGH()  (GPIOF->BSRR = 1u << 9)
#define SCL_LOW()  (GPIOB->BSRR = 1u << (8 + 16))
#define SCL_HIGH() (GPIOB->BSRR = 1u << 8)
#define SDA_LOW()  (GPIOB->BSRR = 1u << (9 + 16))
#define SDA_HIGH() (GPIOB->BSRR = 1u << 9)
#define SDA_IN()   (GPIOB->MODER &= ~(3u << 18))
#define SDA_OUT()  (GPIOB->MODER = (GPIOB->MODER & ~(3u << 18)) | (1u << 18))

#define NOP10() __asm__ volatile("nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n")
static inline void pause(void)
{
    NOP10();
    NOP10();
    NOP10();
    NOP10();
}

static uint16_t pins;

static void put(uint32_t v, unsigned bits)
{
    for (uint32_t m = 1u << (bits - 1u); m; m >>= 1) {
        if (v & m)
            SDA_HIGH();
        else
            SDA_LOW();
        pause();
        SCL_HIGH();
        pause();
        SCL_LOW();
        pause();
    }
}

void bk_write(uint8_t reg, uint16_t value)
{
    CS_HIGH();
    SCL_LOW();
    pause();
    CS_LOW();
    put(reg, 8);
    pause();
    put(value, 16);
    pause();
    CS_HIGH();
    pause();
    SCL_HIGH();
    SDA_HIGH();
}

/* 11 us: the ramp of FSK 9600 writes every 13 us. The clock is about 170 ns high and low. */
#define NOP4() __asm__ volatile("nop\n nop\n nop\n nop\n")
void bk_write_fast(uint8_t reg, uint16_t value)
{
    uint32_t v = ((uint32_t)reg << 16) | value;
    SCL_LOW();
    NOP4();
    CS_LOW();
#pragma GCC unroll 24
    for (unsigned i = 0; i < 24u; i++) {
        /* clock and data low; setting a bit wins over clearing it */
        GPIOB->BSRR = (1u << 25) | (1u << 24) | ((v >> (23u - i) & 1u) << 9);
        NOP4();
        SCL_HIGH(); /* working out the next bit takes long enough */
    }
    SCL_LOW();
    NOP4();
    CS_HIGH();
    NOP4();
    SCL_HIGH();
    SDA_HIGH();
}

uint16_t bk_read(uint8_t reg)
{
    uint16_t v = 0;
    CS_HIGH();
    SCL_LOW();
    pause();
    CS_LOW();
    put(reg | 0x80u, 8);
    SDA_IN();
    pause();
    for (unsigned i = 0; i < 16u; i++) {
        v = (uint16_t)((v << 1) | ((GPIOB->IDR >> 9) & 1u));
        SCL_HIGH();
        pause();
        SCL_LOW();
        pause();
    }
    SDA_OUT();
    CS_HIGH();
    pause();
    SCL_HIGH();
    SDA_HIGH();
    return v;
}

void bk_modify(uint8_t reg, uint16_t clear, uint16_t set)
{
    bk_write(reg, (uint16_t)((bk_read(reg) & ~clear) | set));
}

void bk_pins(uint16_t clear, uint16_t set)
{
    uint16_t v = (uint16_t)((pins & ~clear) | set);
    if (v != pins) {
        pins = v;
        bk_write(0x33, v);
    }
}

void bk_frequency(uint32_t f)
{
    bk_write(0x38, (uint16_t)f);
    bk_write(0x39, (uint16_t)(f >> 16));
}

int bk_rssi_dbm(void)
{
    return (int)(bk_read(0x67) & 0x1FFu) / 2 - 160;
}

void bk_off(void)
{
    SDA_OUT(); /* perhaps in the middle of bk_read */
    pins = 0x9000;
    bk_write(0x33, pins); /* the power amplifier first */
    bk_write(0x36, 0);
    bk_write(0x30, 0);
}

void bk_init(void)
{
    static const uint16_t init[][2] = {
        {0x00, 0x8000}, {0x00, 0x0000}, {0x37, 0x9D1F}, {0x36, 0x0022},
        /* AGC */
        {0x10, 0x0318}, {0x11, 0x033A}, {0x12, 0x03DB}, {0x13, 0x03DF}, {0x14, 0x0210},
        {0x49, 0x2AB2}, {0x7B, 0x73DC},
        {0x7D, 0xE920}, {0x48, 0x33A8}, {0x40, 0x3516},
        {0x1C, 0x07C0}, {0x1D, 0xE555}, {0x1E, 0x4C58}, {0x1F, 0xC65A}, {0x3E, 0x94C6},
        {0x73, 0x4691}, {0x77, 0x88EF}, {0x19, 0x1041}, {0x28, 0x0A40}, {0x29, 0xAA00},
        {0x2A, 0x6600}, {0x2C, 0x1822}, {0x2F, 0x9890}, {0x53, 0x2028}, {0x7E, 0x303E},
        /* 28 is 0x0B40 there: bit 8, the noise gate, would mute weak data */
        {0x46, 0x600A}, {0x4A, 0x5430}, {0x07, 0x61CE},
        {0x33, 0x9000}, {0x3F, 0x0000},
    };
    CS_HIGH();
    SCL_HIGH();
    SDA_HIGH();
    pins = 0x9000;
    for (unsigned i = 0; i < sizeof init / sizeof init[0]; i++)
        bk_write((uint8_t)init[i][0], init[i][1]);
}
