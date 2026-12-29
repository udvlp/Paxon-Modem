/* SPDX-License-Identifier: Apache-2.0
 *
 * The display (ST7565, 128 x 64) and drawing into its frame buffer. 8 lines of 18
 * characters, 21 when they stand closer.
 */
#ifndef LCD_H
#define LCD_H

#include <stdbool.h>
#include <stdint.h>

#define LCD_W 128u
#define LCD_LINES 8u

void lcd_init(void);
/* Sends some bytes of the frame buffer; call often. False: nothing to do. */
bool lcd_feed(void);
/* Shows the frame buffer from now on (its drawing is complete). */
void lcd_show(void);

void lcd_clear(void);
/* Text at column x (pixels); returns the column behind it. */
unsigned lcd_text(unsigned x, unsigned line, const char *s);
/* Big digits on two lines; '.', '-', ' ' and digits. */
unsigned lcd_big(unsigned x, unsigned line, const char *s);
void lcd_invert(unsigned x, unsigned line, unsigned w);
/* Moves a line down by n pixels, 1 to 7, over what the next one shows; inverted with one more row above it. */
void lcd_down(unsigned line, unsigned n, bool inverted);
/* A line across at the lower edge of `line`. */
void lcd_rule(unsigned line);
/* A bar of w pixels, filled to `on`. */
void lcd_bar(unsigned x, unsigned line, unsigned w, unsigned on);

/* Decimal number, at least `digits` long, with `dot` digits behind the point. */
char *put_num(char *o, int32_t v, unsigned digits, unsigned dot);
char *put_str(char *o, const char *s);

#endif
