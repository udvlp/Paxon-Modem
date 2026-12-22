/* SPDX-License-Identifier: Apache-2.0
 *
 * The BK4819, see bk4819.h. Bus timing and start-up values from driver/bk4819.c of
 * https://github.com/nsnw/uv-k5-aprs, Copyright 2023 Dual Tachyon, 2026 Andy Smith; changed.
 */
#include "bk4819.h"

#include "hw.h"
#include "portcon.h"

#define SCN (1u << 0)
#define SCL (1u << 1)
#define SDA (1u << 2)

/* Port C has no registers to set single pins: read, change, write. */
#define HIGH(pin) (GPIOC->DATA |= (pin))
#define LOW(pin)  (GPIOC->DATA &= ~(pin))

#define NOP10() __asm__ volatile("nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop\n")
/* Some 0.9 us; not from SysTick, bk_off has to work without. */
static void pause(void)
{
    NOP10();
    NOP10();
    NOP10();
    NOP10();
}

static uint16_t pins;

static void sda_in(void)
{
    PORTCON_PORTC_IE |= SDA;
    GPIOC->DIR &= ~SDA;
}

static void sda_out(void)
{
    PORTCON_PORTC_IE &= ~SDA;
    GPIOC->DIR |= SDA;
}

static void put(uint32_t v, unsigned bits)
{
    for (uint32_t m = 1u << (bits - 1u); m; m >>= 1) {
        if (v & m)
            HIGH(SDA);
        else
            LOW(SDA);
        pause();
        HIGH(SCL);
        pause();
        LOW(SCL);
        pause();
    }
}

static void begin(void)
{
    HIGH(SCN);
    LOW(SCL);
    pause();
    LOW(SCN);
}

static void end(void)
{
    HIGH(SCN);
    pause();
    HIGH(SCL);
    HIGH(SDA);
}

void bk_write(uint8_t reg, uint16_t value)
{
    begin();
    put(reg, 8);
    pause();
    put(value, 16);
    pause();
    end();
}

uint16_t bk_read(uint8_t reg)
{
    uint16_t v = 0;
    begin();
    put(reg | 0x80u, 8);
    sda_in();
    pause();
    for (unsigned i = 0; i < 16u; i++) {
        v = (uint16_t)((v << 1) | ((GPIOC->DATA >> 2) & 1u));
        HIGH(SCL);
        pause();
        LOW(SCL);
        pause();
    }
    sda_out();
    end();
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
    sda_out(); /* perhaps in the middle of bk_read */
    pins = 0x9000;
    bk_write(0x33, pins); /* the power amplifier first */
    bk_write(0x36, 0);
    bk_write(0x30, 0);
}

void bk_init(void)
{
    static const uint16_t init[][2] = {
        {0x00, 0x8000}, {0x00, 0x0000}, {0x37, 0x1D0F}, {0x36, 0x0022},
        /* AGC */
        {0x13, 0x03BE}, {0x12, 0x037B}, {0x11, 0x027B}, {0x10, 0x007A}, {0x14, 0x0019},
        {0x49, 0x2A38}, {0x7B, 0x8420},
        {0x19, 0x1041}, {0x7D, 0xE940}, {0x48, 0xB3A8}, {0x1F, 0x5454}, {0x3E, 0xA037},
        {0x33, 0x9000}, {0x3F, 0x0000},
    };
    HIGH(SCN);
    HIGH(SCL);
    HIGH(SDA);
    pins = 0x9000;
    for (unsigned i = 0; i < sizeof init / sizeof init[0]; i++)
        bk_write((uint8_t)init[i][0], init[i][1]);
    bk_modify(0x7E, 0xF000, 0x3000); /* AGC runs */
}
