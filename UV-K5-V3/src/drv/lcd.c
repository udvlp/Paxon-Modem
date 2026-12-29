/* SPDX-License-Identifier: Apache-2.0
 *
 * The display, see lcd.h. SPI and controller set-up after App/driver/st7565.c of
 * https://github.com/armel/uv-k1-k5v3-firmware-custom, Copyright 2023 Dual Tachyon and
 * contributors; changed.
 */
#include "lcd.h"

#include <string.h>

#include "font.h"
#include "hw.h"
#include "py32f071_ll_bus.h"
#include "py32f071_ll_gpio.h"
#include "py32f071_ll_spi.h"

#define CS_LOW()  (GPIOB->BSRR = 1u << (2 + 16))
#define CS_HIGH() (GPIOB->BSRR = 1u << 2)
#define A0_LOW()  (GPIOA->BSRR = 1u << (6 + 16))
#define A0_HIGH() (GPIOA->BSRR = 1u << 6)

#define FEED 16u /* bytes at a time: 0.2 ms */

static uint8_t fb[LCD_LINES][LCD_W];
static uint8_t page = LCD_LINES, col;
static bool again;

/* Waits for the byte to be out: A0 may change after it. */
static void put(uint8_t v)
{
    while (!LL_SPI_IsActiveFlag_TXE(SPI1)) {
    }
    LL_SPI_TransmitData8(SPI1, v);
    while (!LL_SPI_IsActiveFlag_RXNE(SPI1)) {
    }
    (void)LL_SPI_ReceiveData8(SPI1);
}

static void cmd(uint8_t v)
{
    A0_LOW();
    put(v);
}

static void select(unsigned line)
{
    cmd((uint8_t)(0xB0u | line));
    cmd(0x10); /* column 4: the glass begins there */
    cmd(0x04);
}

void lcd_init(void)
{
    LL_APB1_GRP2_EnableClock(LL_APB1_GRP2_PERIPH_SPI1);

    LL_GPIO_InitTypeDef pin;
    LL_GPIO_StructInit(&pin);
    pin.Mode = LL_GPIO_MODE_ALTERNATE;
    pin.Alternate = LL_GPIO_AF0_SPI1;
    pin.OutputType = LL_GPIO_OUTPUT_PUSHPULL;
    pin.Speed = LL_GPIO_SPEED_FREQ_VERY_HIGH;
    pin.Pin = LL_GPIO_PIN_5; /* SCK */
    pin.Pull = LL_GPIO_PULL_UP;
    LL_GPIO_Init(GPIOA, &pin);
    pin.Pin = LL_GPIO_PIN_7; /* data */
    pin.Pull = LL_GPIO_PULL_NO;
    LL_GPIO_Init(GPIOA, &pin);

    LL_SPI_InitTypeDef spi;
    LL_SPI_StructInit(&spi);
    spi.TransferDirection = LL_SPI_FULL_DUPLEX;
    spi.Mode = LL_SPI_MODE_MASTER;
    spi.DataWidth = LL_SPI_DATAWIDTH_8BIT;
    spi.ClockPolarity = LL_SPI_POLARITY_HIGH;
    spi.ClockPhase = LL_SPI_PHASE_2EDGE;
    spi.NSS = LL_SPI_NSS_SOFT;
    spi.BitOrder = LL_SPI_MSB_FIRST;
    spi.CRCCalculation = LL_SPI_CRCCALCULATION_DISABLE;
    spi.BaudRate = LL_SPI_BAUDRATEPRESCALER_DIV64;
    LL_SPI_Init(SPI1, &spi);
    LL_SPI_Enable(SPI1);

    /* 1/9 bias, COM normal, SEG reversed, not inverted, RAM shown, regulator 5.0, contrast */
    static const uint8_t setup[] = {0xA2, 0xC0, 0xA1, 0xA6, 0xA4, 0x24, 0x81, 31};
    CS_LOW();
    cmd(0xAE); /* off: the RAM holds anything */
    cmd(0xE2); /* reset */
    delay_ms(120);
    for (unsigned i = 0; i < sizeof setup; i++)
        cmd(setup[i]);
    /* the power circuit in steps */
    cmd(0x2B);
    delay_ms(1);
    cmd(0x2E);
    delay_ms(1);
    for (unsigned i = 0; i < 4u; i++)
        cmd(0x2F);
    delay_ms(40);
    cmd(0x40); /* start line 0 */
    for (unsigned l = 0; l < LCD_LINES; l++) {
        select(l);
        A0_HIGH();
        for (unsigned i = 0; i < LCD_W; i++)
            put(0);
    }
    cmd(0xAF);
    CS_HIGH();
}

void lcd_show(void)
{
    if (page >= LCD_LINES)
        page = col = 0;
    else
        again = true;
}

bool lcd_feed(void)
{
    if (page >= LCD_LINES)
        return false;
    CS_LOW();
    if (col == 0) {
        if (page == 0)
            cmd(0x40);
        select(page);
    }
    A0_HIGH();
    for (unsigned i = 0; i < FEED; i++)
        put(fb[page][col++]);
    CS_HIGH();
    if (col >= LCD_W) {
        col = 0;
        if (++page >= LCD_LINES && again) {
            again = false;
            page = 0;
        }
    }
    return true;
}

/* ----------------------------------------------------------------- drawing ---- */

void lcd_clear(void)
{
    memset(fb, 0, sizeof fb);
}

unsigned lcd_text(unsigned x, unsigned line, const char *s)
{
    /* the glyphs fill their 6 columns: closer together only when the line needs it */
    unsigned step = x + strlen(s) * 7u <= LCD_W + 1u ? 7u : 6u;
    for (; *s && x + 6u <= LCD_W; s++, x += step) {
        unsigned c = (uint8_t)*s;
        if (c > ' ' && c <= '~')
            memcpy(&fb[line][x], font_small[c - '!'], 6);
    }
    return x;
}

unsigned lcd_big(unsigned x, unsigned line, const char *s)
{
    for (; *s; s++) {
        unsigned w = *s == '.' ? 4u : 11u;
        if (x + w > LCD_W)
            break;
        if (*s == '.') {
            fb[line + 1u][x] = fb[line + 1u][x + 1u] = 0x60;
        } else if (*s != ' ') {
            const uint8_t *g = font_big[*s == '-' ? 10 : *s - '0'];
            memcpy(&fb[line][x], g, 10);
            memcpy(&fb[line + 1u][x], g + 10, 10);
        }
        x += w;
    }
    return x;
}

void lcd_invert(unsigned x, unsigned line, unsigned w)
{
    /* the glyphs begin at the upper edge: one more row above them */
    for (; w && x < LCD_W; w--, x++) {
        fb[line][x] ^= 0xFF;
        if (line)
            fb[line - 1u][x] |= 0x80;
    }
}

void lcd_down(unsigned line, unsigned n, bool inverted)
{
    for (unsigned x = 0; x < LCD_W; x++) {
        unsigned v = (unsigned)fb[line][x] << n ^ (inverted ? 0x1FFu << (n - 1u) : 0);
        fb[line][x] = (uint8_t)v;
        fb[line + 1u][x] |= (uint8_t)(v >> 8);
    }
}

void lcd_rule(unsigned line)
{
    for (unsigned x = 0; x < LCD_W; x++)
        fb[line][x] |= 0x80;
}

void lcd_bar(unsigned x, unsigned line, unsigned w, unsigned on)
{
    for (unsigned i = 0; i < w && x + i < LCD_W; i++)
        fb[line][x + i] = i == 0 || i + 1u == w ? 0x3E : i <= on ? 0x3E : 0x22;
}

char *put_str(char *o, const char *s)
{
    while (*s)
        *o++ = *s++;
    *o = 0;
    return o;
}

char *put_num(char *o, int32_t v, unsigned digits, unsigned dot)
{
    char t[12];
    unsigned n = 0;
    uint32_t u = v < 0 ? 0u - (uint32_t)v : (uint32_t)v;
    if (v < 0)
        *o++ = '-';
    do {
        t[n++] = (char)('0' + u % 10u);
        u /= 10u;
    } while (n < sizeof t && (u || n < digits || n <= dot));
    while (n) {
        *o++ = t[--n];
        if (n && n == dot)
            *o++ = '.';
    }
    *o = 0;
    return o;
}
