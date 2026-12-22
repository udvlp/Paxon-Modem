/* SPDX-License-Identifier: Apache-2.0
 *
 * The keys, see keys.h. Matrix from App/driver/keyboard.c of
 * https://github.com/armel/uv-k1-k5v3-firmware-custom, Copyright 2023 Manuel Jinger, 2023 Dual
 * Tachyon, 2025 muzkr; changed.
 */
#include "keys.h"

#include "hw.h"

#define COLS (0xFu << 3)  /* PB6..3 */
#define ROWS (0xFu << 12) /* PB15..12 */

static uint8_t scan(void)
{
    static const uint8_t map[5][4] = {
        {KEY_SIDE1, KEY_SIDE2, KEY_NONE, KEY_NONE}, /* no column low */
        {KEY_MENU, KEY_1, KEY_4, KEY_7},
        {KEY_UP, KEY_2, KEY_5, KEY_8},
        {KEY_DOWN, KEY_3, KEY_6, KEY_9},
        {KEY_EXIT, KEY_STAR, KEY_0, KEY_F},
    };
    uint8_t key = KEY_NONE;
    for (unsigned c = 0; c < 5u && key == KEY_NONE; c++) {
        GPIOB->BSRR = COLS;
        if (c)
            GPIOB->BSRR = 1u << (7u - c + 16u);
        delay_us(10);
        uint32_t rows = GPIOB->IDR & ROWS;
        delay_us(5);
        if ((GPIOB->IDR & ROWS) != rows)
            continue;
        for (unsigned r = 0; r < 4u; r++) {
            if (!(rows & (1u << (15u - r)))) {
                key = map[c][r];
                break;
            }
        }
    }
    GPIOB->BSRR = COLS;
    return key;
}

static uint8_t last = KEY_NONE, held;

uint8_t keys_held(void)
{
    return held ? last : KEY_NONE;
}

uint8_t keys_poll(void)
{
    uint8_t k = scan();
    if (k != last) {
        last = k;
        held = 0;
        return KEY_NONE;
    }
    if (k == KEY_NONE)
        return KEY_NONE;
    if (held < 255u)
        held++;
    if (held == 1u) /* the same twice: pressed */
        return k;
    if (k == KEY_UP || k == KEY_DOWN) {
        if (held >= 25u) { /* after 0.5 s ten times a second */
            held = 20;
            return k;
        }
    } else if (held == 50u) {
        return k | KEY_LONG;
    }
    return KEY_NONE;
}
