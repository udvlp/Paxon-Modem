/* SPDX-License-Identifier: Apache-2.0
 *
 * The EEPROM, see eeprom.h. The bus after driver/i2c.c and driver/eeprom.c of
 * https://github.com/nsnw/uv-k5-aprs, Copyright 2023 Dual Tachyon, 2026 Andy Smith; changed.
 */
#include "eeprom.h"

#include <string.h>

#include "hw.h"
#include "portcon.h"

#define SCL (1u << 10)
#define SDA (1u << 11)

static void line(uint32_t pin, bool high)
{
    if (high)
        GPIOA->DATA |= pin;
    else
        GPIOA->DATA &= ~pin;
    delay_us(1);
}

static void sda_in(void)
{
    PORTCON_PORTA_IE |= SDA;
    PORTCON_PORTA_OD &= ~SDA;
    GPIOA->DIR &= ~SDA;
}

static void sda_out(void)
{
    PORTCON_PORTA_IE &= ~SDA;
    PORTCON_PORTA_OD |= SDA;
    GPIOA->DIR |= SDA;
}

static void start(void)
{
    line(SDA, true);
    line(SCL, true);
    line(SDA, false);
    line(SCL, false);
}

void eeprom_bus_stop(void)
{
    line(SDA, false);
    line(SCL, false);
    line(SCL, true);
    line(SDA, true);
}

static bool put(uint8_t v)
{
    for (unsigned i = 0; i < 8u; i++, v = (uint8_t)(v << 1)) {
        line(SDA, v & 0x80u);
        line(SCL, true);
        line(SCL, false);
    }
    GPIOA->DATA |= SDA;
    sda_in();
    delay_us(1);
    line(SCL, true);
    bool ack = !(GPIOA->DATA & SDA);
    line(SCL, false);
    GPIOA->DATA |= SDA;
    sda_out();
    return ack;
}

static uint8_t get(bool last)
{
    uint8_t v = 0;
    sda_in();
    for (unsigned i = 0; i < 8u; i++) {
        delay_us(1);
        line(SCL, true);
        v = (uint8_t)((v << 1) | ((GPIOA->DATA & SDA) ? 1u : 0u));
        line(SCL, false);
    }
    GPIOA->DATA |= SDA;
    sda_out();
    line(SDA, last);
    line(SCL, true);
    line(SCL, false);
    return v;
}

bool eeprom_bus_stuck(void)
{
    GPIOA->DATA |= SDA;
    sda_in();
    delay_us(2);
    bool low = !(GPIOA->DATA & SDA);
    sda_out();
    return low;
}

void eeprom_init(void)
{
    for (unsigned i = 0; i < 9u && eeprom_bus_stuck(); i++) {
        line(SCL, false);
        delay_us(5);
        line(SCL, true);
        delay_us(5);
    }
    eeprom_bus_stop();
}

static bool address(uint32_t addr)
{
    start();
    return put(0xA0) && put((uint8_t)(addr >> 8)) && put((uint8_t)addr);
}

bool eeprom_read(uint32_t addr, void *to, unsigned n)
{
    uint8_t *p = to;
    memset(p, 0xFF, n);
    bool ok = address(addr);
    if (ok) {
        start();
        ok = put(0xA1);
    }
    for (; ok && n; n--)
        *p++ = get(n == 1u);
    eeprom_bus_stop();
    return ok;
}

static void write_page(uint32_t addr, const uint8_t *p)
{
    bool ok = address(addr);
    for (unsigned i = 0; ok && i < EEPROM_PAGE; i++)
        ok = put(p[i]);
    eeprom_bus_stop();
    delay_ms(8);
}

void eeprom_write_settings(uint32_t offset, const void *page)
{
    if (offset % EEPROM_PAGE == 0u && offset < EEPROM_SETTINGS_SIZE)
        write_page(EEPROM_SETTINGS + offset, page);
}

void eeprom_write_calibration(uint32_t offset, const void *page)
{
    if (offset % EEPROM_PAGE == 0u && offset < EEPROM_SIZE - EEPROM_CALIBRATION)
        write_page(EEPROM_CALIBRATION + offset, page);
}
