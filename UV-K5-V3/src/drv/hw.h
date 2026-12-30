/* SPDX-License-Identifier: Apache-2.0
 *
 * Board of the UV-K5 V3 (PY32F071xB): pins, clock, time, ADC, watchdog.
 */
#ifndef HW_H
#define HW_H

#include <stdbool.h>
#include <stdint.h>

#include "py32f0xx.h"

#define CPU_HZ 48000000u

/* Pins without a driver of their own. */
#define BACKLIGHT_ON()  (GPIOF->BSRR = 1u << 8)
#define BACKLIGHT_OFF() (GPIOF->BSRR = 1u << (8 + 16))
#define SPEAKER_ON()    (GPIOA->BSRR = 1u << 8)
#define SPEAKER_OFF()   (GPIOA->BSRR = 1u << (8 + 16))
#define FLASHLIGHT_ON()  (GPIOC->BSRR = 1u << 13)
#define FLASHLIGHT_OFF() (GPIOC->BSRR = 1u << (13 + 16))

extern volatile uint32_t ms_ticks;

void hw_init(void);
void delay_us(uint32_t us); /* at most some 10 ms */
void delay_ms(uint32_t ms);

/* The PTT key presumably shares its line with the data from the host (serial.h), as on the V1; not verified
 * on the V3. Pressed when the line is low for longer than a character. Takes up to that time, a millisecond
 * with 9600 baud. */
bool ptt_pressed(void);

/* A sample of the audio that adc_battery has taken over, with bit 15; 0: none. */
extern volatile uint16_t adc_held;

/* The receiver's audio at PA4: starts a conversion, its value is there with the next call. */
static inline uint16_t adc_next(void)
{
    uint16_t v = (uint16_t)ADC1->DR;
    if (adc_held) {
        v = adc_held;
        adc_held = 0;
    }
    ADC1->CR2 |= ADC_CR2_SWSTART | ADC_CR2_EXTTRIG;
    return v;
}
/* The battery. `sampling`: TIM3 calls adc_next with SAMPLE_CYCLES, and none of its samples suffers. */
#define SAMPLE_CYCLES 1250u
uint16_t adc_battery(bool sampling);

void watchdog_start(void);
static inline void watchdog_feed(void)
{
    IWDG->KR = 0xAAAAu;
}

#endif
