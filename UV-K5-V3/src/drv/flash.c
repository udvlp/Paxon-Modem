/* SPDX-License-Identifier: Apache-2.0
 *
 * The external SPI flash, see flash.h. Pins and SPI set-up after App/driver/py25q16.c of
 * https://github.com/armel/uv-k1-k5v3-firmware-custom, Copyright 2025 muzkr; changed: polled,
 * no sector cache.
 */
#include "flash.h"

#include <stddef.h>

#include "hdlc.h"
#include "hw.h"
#include "py32f071_ll_bus.h"
#include "py32f071_ll_gpio.h"
#include "py32f071_ll_spi.h"

#define CS_LOW()  (GPIOA->BSRR = 1u << (3 + 16))
#define CS_HIGH() (GPIOA->BSRR = 1u << 3)

static uint8_t xfer(uint8_t v)
{
    while (!LL_SPI_IsActiveFlag_TXE(SPI2)) {
    }
    LL_SPI_TransmitData8(SPI2, v);
    while (!LL_SPI_IsActiveFlag_RXNE(SPI2)) {
    }
    return LL_SPI_ReceiveData8(SPI2);
}

static void command(uint8_t cmd, uint32_t addr)
{
    CS_LOW();
    xfer(cmd);
    xfer((uint8_t)(addr >> 16));
    xfer((uint8_t)(addr >> 8));
    xfer((uint8_t)addr);
}

/* At most 1 s. */
static void wait_ready(void)
{
    for (unsigned i = 0; i < 10000u; i++) {
        CS_LOW();
        xfer(0x05);
        uint8_t s = xfer(0xFF);
        CS_HIGH();
        if (!(s & 1u))
            return;
        delay_us(100);
    }
}

static void write_enable(void)
{
    CS_LOW();
    xfer(0x06);
    CS_HIGH();
}

void flash_init(void)
{
    CS_HIGH();
    LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_SPI2);

    LL_GPIO_InitTypeDef pin;
    LL_GPIO_StructInit(&pin);
    pin.Mode = LL_GPIO_MODE_ALTERNATE;
    pin.Speed = LL_GPIO_SPEED_FREQ_VERY_HIGH;
    pin.OutputType = LL_GPIO_OUTPUT_PUSHPULL;
    pin.Pull = LL_GPIO_PULL_UP;
    pin.Pin = LL_GPIO_PIN_0; /* SCK */
    pin.Alternate = LL_GPIO_AF8_SPI2;
    LL_GPIO_Init(GPIOA, &pin);
    pin.Pin = LL_GPIO_PIN_1 | LL_GPIO_PIN_2; /* MOSI, MISO */
    pin.Alternate = LL_GPIO_AF9_SPI2;
    LL_GPIO_Init(GPIOA, &pin);

    LL_SPI_InitTypeDef spi;
    LL_SPI_StructInit(&spi);
    spi.Mode = LL_SPI_MODE_MASTER;
    spi.TransferDirection = LL_SPI_FULL_DUPLEX;
    spi.DataWidth = LL_SPI_DATAWIDTH_8BIT;
    spi.ClockPhase = LL_SPI_PHASE_2EDGE;
    spi.ClockPolarity = LL_SPI_POLARITY_HIGH;
    spi.BaudRate = LL_SPI_BAUDRATEPRESCALER_DIV4;
    spi.BitOrder = LL_SPI_MSB_FIRST;
    spi.NSS = LL_SPI_NSS_SOFT;
    spi.CRCCalculation = LL_SPI_CRCCALCULATION_DISABLE;
    LL_SPI_Init(SPI2, &spi);
    LL_SPI_Enable(SPI2);
}

void flash_read(uint32_t addr, void *to, uint32_t n)
{
    uint8_t *p = to;
    wait_ready();
    command(0x03, addr);
    while (n--)
        *p++ = xfer(0xFF);
    CS_HIGH();
}

static void program(uint32_t addr, const uint8_t *p, uint32_t n)
{
    wait_ready();
    write_enable();
    command(0x02, addr);
    while (n--)
        xfer(*p++);
    CS_HIGH();
    wait_ready();
}

static void erase(uint32_t sector)
{
    wait_ready();
    write_enable();
    command(0x20, sector);
    CS_HIGH();
    wait_ready();
}

void flash_program_settings(uint32_t offset, const void *from, uint32_t n)
{
    if (n == 0u || offset >= 2u * FLASH_SECTOR || offset % 256u + n > 256u)
        return;
    program(FLASH_SETTINGS + offset, from, n);
}

void flash_erase_settings(unsigned which)
{
    if (which < 2u)
        erase(FLASH_SETTINGS + which * FLASH_SECTOR);
}

static bool same(uint32_t addr, const uint8_t *p, uint32_t n)
{
    bool same = true;
    wait_ready();
    command(0x03, addr);
    while (n--)
        same &= xfer(0xFF) == *p++;
    CS_HIGH();
    return same;
}

static bool write_sector(const uint8_t *sector)
{
    for (unsigned i = 0; i < 3u; i++) {
        if (same(FLASH_CALIBRATION, sector, FLASH_SECTOR))
            return true;
        erase(FLASH_CALIBRATION);
        for (uint32_t at = 0; at < FLASH_SECTOR; at += 256u)
            program(FLASH_CALIBRATION + at, sector + at, 256u);
    }
    return same(FLASH_CALIBRATION, sector, FLASH_SECTOR);
}

/* Behind the calibration there may be something that no backup holds. Before the sector is erased a
 * copy goes to the same place of a sector of the settings, this in front of it. */
#define REST 512u
typedef struct {
    uint32_t magic;
    uint16_t crc;
    uint16_t open; /* 0: not needed any more */
} note_t;
#define NOTE_MAGIC 0x4C414336u /* "6CAL" */

static uint16_t crc_of_rest(const uint8_t *sector)
{
    uint16_t c = FCS_INIT;
    for (uint32_t i = REST; i < FLASH_SECTOR; i++)
        c = fcs_byte(c, sector[i]);
    return c;
}

static void close_note(uint32_t copy)
{
    static const uint8_t closed[2];
    program(copy + offsetof(note_t, open), closed, sizeof closed);
}

static bool keep_rest(uint32_t copy, const uint8_t *sector)
{
    const note_t note = {.magic = NOTE_MAGIC, .crc = crc_of_rest(sector), .open = 0xFFFFu};
    erase(copy);
    for (uint32_t at = REST; at < FLASH_SECTOR; at += 256u)
        program(copy + at, sector + at, 256u);
    if (!same(copy + REST, sector + REST, FLASH_SECTOR - REST))
        return false;
    program(copy, (const uint8_t *)&note, sizeof note);
    return same(copy, (const uint8_t *)&note, sizeof note);
}

bool flash_write_calibration(const uint8_t sector[FLASH_SECTOR], unsigned spare)
{
    uint32_t copy = FLASH_SETTINGS + (spare & 1u) * FLASH_SECTOR;
    if (same(FLASH_CALIBRATION, sector, FLASH_SECTOR))
        return true;
    bool rest = false;
    for (uint32_t i = REST; i < FLASH_SECTOR; i++)
        rest |= sector[i] != 0xFFu;
    if (rest && !keep_rest(copy, sector))
        return false;
    if (!write_sector(sector))
        return false;
    if (rest)
        close_note(copy);
    return true;
}

void flash_finish_calibration(uint8_t sector[FLASH_SECTOR])
{
    for (unsigned i = 0; i < 2u; i++) {
        uint32_t copy = FLASH_SETTINGS + i * FLASH_SECTOR;
        note_t note;
        flash_read(copy, &note, sizeof note);
        if (note.magic != NOTE_MAGIC || note.open != 0xFFFFu)
            continue;
        flash_read(copy + REST, sector + REST, FLASH_SECTOR - REST);
        if (crc_of_rest(sector) != note.crc)
            continue;
        flash_read(FLASH_CALIBRATION, sector, REST);
        if (write_sector(sector))
            close_note(copy);
    }
}
