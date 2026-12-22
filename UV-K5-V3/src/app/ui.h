/* SPDX-License-Identifier: Apache-2.0
 *
 * Display and keys.
 */
#ifndef UI_H
#define UI_H

#include <stdint.h>

void ui_init(void);
/* Call often: does a little each time. */
void ui_poll(uint32_t ms);

#endif
