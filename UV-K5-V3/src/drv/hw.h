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
#define PTT_PRESSED()   (!(GPIOB->IDR & (1u << 10)))

extern volatile uint32_t ms_ticks;

void hw_init(void);
void delay_us(uint32_t us); /* at most some 10 ms */
void delay_ms(uint32_t ms);

/* The receiver's audio at PA4: starts a conversion, its value is there with the next call. */
static inline uint16_t adc_next(void)
{
    uint16_t v = (uint16_t)ADC1->DR;
    ADC1->CR2 |= ADC_CR2_SWSTART | ADC_CR2_EXTTRIG;
    return v;
}
/* The battery; only while nothing calls adc_next. */
uint16_t adc_battery(void);

void watchdog_start(void);
static inline void watchdog_feed(void)
{
    IWDG->KR = 0xAAAAu;
}

#endif
