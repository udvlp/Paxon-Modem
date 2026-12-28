/* SPDX-License-Identifier: Apache-2.0
 *
 * Board of the UV-K5 V1 (DP32G030): pins, time, ADC, watchdog.
 */
#ifndef HW_H
#define HW_H

#include <stdbool.h>
#include <stdint.h>

#include "ARMCM0.h"
#include "gpio.h"

/* Port C also carries the bus of the radio chip. The bit interrupt writes there as well, but leaves
 * the lines as it finds them: it may come between the read and the write of these. */
#define SPEAKER_ON()  (GPIOC->DATA |= 1u << 4)
#define SPEAKER_OFF() (GPIOC->DATA &= ~(1u << 4))
#define FLASHLIGHT_ON()  (GPIOC->DATA |= 1u << 3)
#define FLASHLIGHT_OFF() (GPIOC->DATA &= ~(1u << 3))
void backlight(bool on);

extern volatile uint32_t ms_ticks;
/* The clock is an RC oscillator; the factory has measured how far it is off. */
extern uint32_t cpu_hz;

void hw_init(void);
void delay_us(uint32_t us); /* at most some 10 ms */
void delay_ms(uint32_t ms);

/* Calls `isr` 1200 times a second from the interrupt of the time, until bit_clock(NULL). */
void bit_clock(void (*isr)(void));

/* The key. It shares its contact in the socket with the serial line from the host, which is low for
 * up to nine bits in a row: only longer than that counts. */
bool ptt_pressed(void);

uint16_t adc_battery(void);

/* The data sheet of the processor's own watchdog is not public. This one lives in the interrupt of
 * the time: it helps when the main loop hangs, not when the interrupts stop. After 2 s the
 * transmitter goes off and the firmware starts again. */
void watchdog_start(void);
void watchdog_feed(void);

#endif
