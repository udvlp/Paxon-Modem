/* SPDX-License-Identifier: Apache-2.0
 *
 * The display, see lcd.h. SPI and controller set-up after driver/st7565.c and driver/spi.c of
 * https://github.com/nsnw/uv-k5-aprs, Copyright 2023 Dual Tachyon, 2026 Andy Smith; changed.
 * The drawing is that of the UV-K5 V3 firmware.
 */
#include "lcd.h"

#include <string.h>

#include "font.h"
#include "hw.h"
#include "spi.h"

#define A0    (1u << 9)
#define RESET (1u << 11)

#define FEED 16u /* bytes at a time */

static uint8_t fb[LCD_LINES][LCD_W];
static uint8_t page = LCD_LINES, col;
static bool again;

static void put(uint8_t v)
{
    while (SPI0->FIFOST & SPI_FIFOST_TFF_MASK) {
    }
    SPI0->WDR = v;
}

/* Everything is out: A0 and the select line may change. Bit 5 is not in any documentation; the
 * original firmware waits for it. */
static void sent(void)
{
    for (unsigned n = 0; (SPI0->IF & 0x20u) && n < 10000u; n++) {
    }
}

static void select(bool on)
{
    if (on)
        SPI0->CR &= ~SPI_CR_MSR_SSN_MASK;
    else
        SPI0->CR |= SPI_CR_MSR_SSN_BITS_ENABLE;
}

static void cmd(uint8_t v)
{
    GPIOB->DATA &= ~A0;
    put(v);
}

/* What follows is data for this line. */
static void line_begin(unsigned line)
{
    cmd((uint8_t)(0xB0u | line));
    cmd(0x10); /* column 4: the glass begins there */
    cmd(0x04);
    sent();
    GPIOB->DATA |= A0;
}

void lcd_init(void)
{
    SPI0->CR &= ~SPI_CR_SPE_MASK;
    SPI0->CR = (SPI0->CR & ~(SPI_CR_SPR_MASK | SPI_CR_CPHA_MASK | SPI_CR_CPOL_MASK | SPI_CR_MSTR_MASK |
                             SPI_CR_LSB_MASK | SPI_CR_RF_CLR_MASK)) |
               SPI_CR_SPR_BITS_FPCLK_DIV_16 | (1u << SPI_CR_CPHA_SHIFT) | (1u << SPI_CR_CPOL_SHIFT) |
               (1u << SPI_CR_MSTR_SHIFT);
    SPI0->IE = 0;
    SPI0->CR |= SPI_CR_SPE_BITS_ENABLE;

    GPIOB->DATA |= RESET;
    delay_ms(1);
    GPIOB->DATA &= ~RESET;
    delay_ms(20);
    GPIOB->DATA |= RESET;
    delay_ms(120);

    /* 1/9 bias, COM normal, SEG reversed, not inverted, RAM shown, regulator 5.0, contrast */
    static const uint8_t setup[] = {0xA2, 0xC0, 0xA1, 0xA6, 0xA4, 0x24, 0x81, 31};
    select(true);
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
        line_begin(l);
        for (unsigned i = 0; i < LCD_W; i++)
            put(0);
        sent();
    }
    cmd(0xAF);
    sent();
    select(false);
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
    select(true);
    if (col == 0) {
        if (page == 0)
            cmd(0x40);
        line_begin(page);
    }
    GPIOB->DATA |= A0;
    for (unsigned i = 0; i < FEED; i++)
        put(fb[page][col++]);
    sent();
    select(false);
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
