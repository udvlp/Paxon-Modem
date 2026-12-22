/* SPDX-License-Identifier: Apache-2.0
 *
 * The external SPI flash, see flash.h. Pins and SPI set-up after App/driver/py25q16.c of
 * https://github.com/armel/uv-k1-k5v3-firmware-custom, Copyright 2025 muzkr; changed: polled,
 * no sector cache.
 */
#include "flash.h"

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

void flash_program_settings(uint32_t offset, const void *from, uint32_t n)
{
    const uint8_t *p = from;
    if (n == 0u || offset >= FLASH_SECTOR || offset % 256u + n > 256u)
        return;
    wait_ready();
    write_enable();
    command(0x02, FLASH_SETTINGS + offset);
    while (n--)
        xfer(*p++);
    CS_HIGH();
    wait_ready();
}

void flash_erase_settings(void)
{
    wait_ready();
    write_enable();
    command(0x20, FLASH_SETTINGS);
    CS_HIGH();
    wait_ready();
}
