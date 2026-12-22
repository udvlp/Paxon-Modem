/* SPDX-License-Identifier: Apache-2.0
 *
 * The keys.
 */
#ifndef KEYS_H
#define KEYS_H

#include <stdbool.h>
#include <stdint.h>

enum {
    KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9,
    KEY_MENU, KEY_UP, KEY_DOWN, KEY_EXIT, KEY_STAR, KEY_F, KEY_SIDE1, KEY_SIDE2,
    KEY_NONE,
    KEY_LONG = 0x40 /* added: held for a second (once); UP and DOWN repeat instead */
};

/* Call every 20 ms; a key that has just been pressed, or KEY_NONE. */
uint8_t keys_poll(void);
/* The key that is held down now, or KEY_NONE. */
uint8_t keys_held(void);

#endif
