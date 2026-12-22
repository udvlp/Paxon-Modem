/* SPDX-License-Identifier: Apache-2.0
 *
 * Board of the UV-K5 V1, see hw.h. Pins, backlight and ADC set-up after src/board.c and driver/adc.c
 * of https://github.com/nsnw/uv-k5-aprs, Copyright 2023 Dual Tachyon, 2026 Andy Smith; changed.
 */
#include "hw.h"

#include <stddef.h>

#include "bk4819.h"
#include "portcon.h"
#include "pwmplus.h"
#include "saradc.h"
#include "syscon.h"
#include "serial.h"

#define WATCHDOG_MS 2000u

volatile uint32_t ms_ticks;
uint32_t cpu_hz = 48000000u;

static void (*volatile bit_isr)(void);
static volatile uint32_t unfed;
static volatile bool watching;

/* -------------------------------------------------------------------- time ---- */

void SysTick_Handler(void)
{
    static uint8_t sixths;
    void (*isr)(void) = bit_isr;
    if (isr) {
        isr();
        /* 1200 a second: five sixths of a millisecond */
        sixths += 5u;
        if (sixths < 6u)
            return;
        sixths -= 6u;
    }
    ms_ticks = ms_ticks + 1u;
    if (watching && ++unfed > WATCHDOG_MS) {
        bk_off();
        NVIC_SystemReset();
    }
}

static void tick(uint32_t hz)
{
    SysTick->LOAD = cpu_hz / hz - 1u;
    SysTick->VAL = 0;
}

void bit_clock(void (*isr)(void))
{
    __disable_irq();
    bit_isr = isr;
    tick(isr ? 1200u : 1000u);
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;
    __enable_irq();
}

/* SysTick counts down and begins again. */
void delay_us(uint32_t us)
{
    uint32_t left = us * 48u, last = SysTick->VAL;
    for (;;) {
        uint32_t v = SysTick->VAL;
        uint32_t d = v <= last ? last - v : last + (SysTick->LOAD + 1u) - v;
        if (d >= left)
            return;
        left -= d;
        last = v;
    }
}

void delay_ms(uint32_t ms)
{
    while (ms--)
        delay_us(1000);
}

void watchdog_start(void)
{
    unfed = 0;
    watching = true;
}

void watchdog_feed(void)
{
    unfed = 0;
}

/* -------------------------------------------------------------------- pins ---- */

static void set(volatile uint32_t *reg, uint32_t clear, uint32_t v)
{
    *reg = (*reg & ~clear) | v;
}
#define PINS(...) pins((const uint8_t[]){__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__}))
static uint32_t pins(const uint8_t *p, unsigned n)
{
    uint32_t v = 0;
    while (n--)
        v |= 1u << *p++;
    return v;
}

static void pins_init(void)
{
    /* The levels first: radio bus idle, flashlight and speaker off; the bus of the EEPROM high, that of
     * the voice chip (12, 13) at rest. */
    set(&GPIOC->DATA, PINS(3, 4), PINS(0, 1, 2));
    set(&GPIOA->DATA, PINS(12), PINS(10, 11, 13));

    /* A: key rows 3..6, UART 7 and 8, battery 9 and 14, key columns 10..13 (10 and 11 are also the
     * bus of the EEPROM) */
    set(&PORTCON_PORTA_SEL0,
        PORTCON_PORTA_SEL0_A3_MASK | PORTCON_PORTA_SEL0_A4_MASK | PORTCON_PORTA_SEL0_A5_MASK |
            PORTCON_PORTA_SEL0_A6_MASK | PORTCON_PORTA_SEL0_A7_MASK,
        PORTCON_PORTA_SEL0_A7_BITS_UART1_TX);
    set(&PORTCON_PORTA_SEL1,
        PORTCON_PORTA_SEL1_A8_MASK | PORTCON_PORTA_SEL1_A9_MASK | PORTCON_PORTA_SEL1_A10_MASK |
            PORTCON_PORTA_SEL1_A11_MASK | PORTCON_PORTA_SEL1_A12_MASK |
            PORTCON_PORTA_SEL1_A13_MASK | PORTCON_PORTA_SEL1_A14_MASK,
        PORTCON_PORTA_SEL1_A8_BITS_UART1_RX | PORTCON_PORTA_SEL1_A9_BITS_SARADC_CH4 |
            PORTCON_PORTA_SEL1_A14_BITS_SARADC_CH9);
    set(&PORTCON_PORTA_IE, PINS(10, 11, 12, 13), PINS(3, 4, 5, 6, 8));
    set(&PORTCON_PORTA_PU, PINS(10, 11, 12, 13), PINS(3, 4, 5, 6));
    set(&PORTCON_PORTA_PD, PINS(3, 4, 5, 6, 10, 11, 12, 13), 0);
    set(&PORTCON_PORTA_OD, PINS(10, 11, 12, 13), PINS(3, 4, 5, 6));
    set(&GPIOA->DIR, PINS(3, 4, 5, 6), PINS(10, 11, 12, 13));

    /* B: backlight 6, display 7..11, broadcast receiver 15 (stays off) */
    set(&GPIOB->DATA, 0, PINS(9, 11, 15));
    set(&PORTCON_PORTB_SEL0, PORTCON_PORTB_SEL0_B6_MASK | PORTCON_PORTB_SEL0_B7_MASK,
        PORTCON_PORTB_SEL0_B6_BITS_PWMP0_CH0 | PORTCON_PORTB_SEL0_B7_BITS_SPI0_SSN);
    set(&PORTCON_PORTB_SEL1,
        PORTCON_PORTB_SEL1_B8_MASK | PORTCON_PORTB_SEL1_B9_MASK | PORTCON_PORTB_SEL1_B10_MASK |
            PORTCON_PORTB_SEL1_B11_MASK | PORTCON_PORTB_SEL1_B15_MASK,
        PORTCON_PORTB_SEL1_B8_BITS_SPI0_CLK | PORTCON_PORTB_SEL1_B10_BITS_SPI0_MOSI);
    set(&PORTCON_PORTB_IE, PINS(6, 7, 8, 9, 10, 11, 15), 0);
    set(&PORTCON_PORTB_PU, PINS(6, 9, 11, 15), 0);
    set(&PORTCON_PORTB_PD, PINS(6, 9, 11, 15), 0);
    set(&PORTCON_PORTB_OD, PINS(6, 9, 11, 15), 0);
    set(&GPIOB->DIR, 0, PINS(9, 11, 15));

    /* C: radio bus 0..2, flashlight 3, speaker 4, PTT 5 */
    set(&PORTCON_PORTC_SEL0,
        PORTCON_PORTC_SEL0_C0_MASK | PORTCON_PORTC_SEL0_C1_MASK | PORTCON_PORTC_SEL0_C2_MASK |
            PORTCON_PORTC_SEL0_C3_MASK | PORTCON_PORTC_SEL0_C4_MASK | PORTCON_PORTC_SEL0_C5_MASK,
        0);
    set(&PORTCON_PORTC_IE, PINS(0, 1, 2, 3, 4), PINS(5));
    set(&PORTCON_PORTC_PU, PINS(0, 1, 2, 3, 4), PINS(5));
    set(&PORTCON_PORTC_PD, PINS(0, 1, 2, 3, 4, 5), 0);
    set(&PORTCON_PORTC_OD, PINS(0, 1, 2, 3, 4), PINS(5));
    set(&GPIOC->DIR, PINS(5), PINS(0, 1, 2, 3, 4));
}

bool ptt_pressed(void)
{
    /* ten bits: a character with its start bit has at most nine low ones */
    uint32_t us = 10000000u / serial_baud() + 20u;
    uint32_t left = us * 48u, last = SysTick->VAL;
    while (!(GPIOC->DATA & (1u << 5))) {
        uint32_t v = SysTick->VAL;
        uint32_t d = v <= last ? last - v : last + (SysTick->LOAD + 1u) - v;
        if (d >= left)
            return true;
        left -= d;
        last = v;
    }
    return false;
}

/* --------------------------------------------------------- backlight, ADC ---- */

static void backlight_init(void)
{
    PWM_PLUS0_CLKSRC |= (48000000u / 1024u / 25000u) << 16;
    PWM_PLUS0_PERIOD = 1023;
    PWM_PLUS0_CH0_COMP = 0;
    PWM_PLUS0_GEN = PWMPLUS_GEN_CH0_OE_BITS_ENABLE | PWMPLUS_GEN_CH0_OUTINV_BITS_ENABLE;
    PWM_PLUS0_CFG = PWMPLUS_CFG_CNT_REP_BITS_ENABLE | PWMPLUS_CFG_COUNTER_EN_BITS_ENABLE;
}

void backlight(bool on)
{
    PWM_PLUS0_CH0_COMP = on ? 1020u : 0u;
}

#define CH_VOLTAGE 4u /* A9 */
#define CH_CURRENT 9u /* A14: not used, but the last of the two */
#define ADC_CH(n) ((volatile ADC_Channel_t *)&SARADC_CH0)[n]

static void adc_init(void)
{
    SARADC_CFG &= ~SARADC_CFG_ADC_EN_MASK;
    /* Reading and writing SYSCON_CLK_SEL have their fields at different places; the original
     * firmware finds the one of the ADC at bit 7. */
    uint32_t v = SYSCON_CLK_SEL;
    uint32_t pll = (v & SYSCON_CLK_SEL_R_PLL_MASK) >> SYSCON_CLK_SEL_R_PLL_SHIFT;
    v &= ~(SYSCON_CLK_SEL_R_PLL_MASK | (3u << 7));
    v |= pll << SYSCON_CLK_SEL_W_PLL_SHIFT;
    v &= ~SYSCON_CLK_SEL_W_SARADC_SMPL_MASK;
    SYSCON_CLK_SEL = v | (SYSCON_CLK_SEL_W_SARADC_SMPL_VALUE_DIV2 << SYSCON_CLK_SEL_W_SARADC_SMPL_SHIFT);

    set(&SARADC_CFG,
        SARADC_CFG_CH_SEL_MASK | SARADC_CFG_AVG_MASK | SARADC_CFG_CONT_MASK |
            SARADC_CFG_SMPL_SETUP_MASK | SARADC_CFG_MEM_MODE_MASK | SARADC_CFG_SMPL_CLK_MASK |
            SARADC_CFG_SMPL_WIN_MASK | SARADC_CFG_ADC_TRIG_MASK | SARADC_CFG_DMA_EN_MASK,
        ((1u << CH_VOLTAGE | 1u << CH_CURRENT) << SARADC_CFG_CH_SEL_SHIFT) |
            (SARADC_CFG_AVG_VALUE_8_SAMPLE << SARADC_CFG_AVG_SHIFT) |
            (SARADC_CFG_CONT_VALUE_SINGLE << SARADC_CFG_CONT_SHIFT) |
            (SARADC_CFG_MEM_MODE_VALUE_CHANNEL << SARADC_CFG_MEM_MODE_SHIFT) |
            (SARADC_CFG_SMPL_CLK_VALUE_INTERNAL << SARADC_CFG_SMPL_CLK_SHIFT) |
            (SARADC_CFG_SMPL_WIN_VALUE_15_CYCLE << SARADC_CFG_SMPL_WIN_SHIFT) |
            (SARADC_CFG_SMPL_SETUP_VALUE_1_CYCLE << SARADC_CFG_SMPL_SETUP_SHIFT) |
            (SARADC_CFG_ADC_TRIG_VALUE_CPU << SARADC_CFG_ADC_TRIG_SHIFT));
    SARADC_EXTTRIG_SEL = 0;
    set(&SARADC_CALIB_OFFSET, SARADC_CALIB_OFFSET_VALID_MASK, SARADC_CALIB_OFFSET_VALID_BITS_YES);
    set(&SARADC_CALIB_KD, SARADC_CALIB_KD_VALID_MASK, SARADC_CALIB_KD_VALID_BITS_YES);
    SARADC_IF = 0xFFFFFFFFu;
    SARADC_IE = 0;
    SARADC_CFG |= SARADC_CFG_ADC_EN_BITS_ENABLE;
    set(&SARADC_START, SARADC_START_SOFT_RESET_MASK, SARADC_START_SOFT_RESET_BITS_ASSERT);
    set(&SARADC_START, SARADC_START_SOFT_RESET_MASK, SARADC_START_SOFT_RESET_BITS_DEASSERT);
}

uint16_t adc_battery(void)
{
    set(&SARADC_START, SARADC_START_START_MASK, SARADC_START_START_BITS_ENABLE);
    for (unsigned n = 0; !(ADC_CH(CH_CURRENT).STAT & ADC_CHx_STAT_EOC_MASK) && n < 5000u; n++) {
    }
    SARADC_IF = 1u << CH_CURRENT;
    (void)ADC_CH(CH_CURRENT).DATA;
    SARADC_IF = 1u << CH_VOLTAGE;
    return (uint16_t)((ADC_CH(CH_VOLTAGE).DATA & ADC_CHx_DATA_DATA_MASK) >> ADC_CHx_DATA_DATA_SHIFT);
}

void hw_init(void)
{
    /* The boot loader has set up the clock: the RC oscillator with 48 MHz. */
    uint32_t delta = SYSCON_RC_FREQ_DELTA;
    uint32_t off = (delta & SYSCON_RC_FREQ_DELTA_RCHF_DELTA_MASK) >> SYSCON_RC_FREQ_DELTA_RCHF_DELTA_SHIFT;
    if (off < 2000000u) /* else nothing was measured */
        cpu_hz = delta & SYSCON_RC_FREQ_DELTA_RCHF_SIG_MASK ? 48000000u + off : 48000000u - off;

    SYSCON_DEV_CLK_GATE =
        SYSCON_DEV_CLK_GATE_GPIOA_BITS_ENABLE | SYSCON_DEV_CLK_GATE_GPIOB_BITS_ENABLE |
        SYSCON_DEV_CLK_GATE_GPIOC_BITS_ENABLE | SYSCON_DEV_CLK_GATE_UART1_BITS_ENABLE |
        SYSCON_DEV_CLK_GATE_SPI0_BITS_ENABLE | SYSCON_DEV_CLK_GATE_SARADC_BITS_ENABLE |
        SYSCON_DEV_CLK_GATE_PWM_PLUS0_BITS_ENABLE;

    tick(1000);
    NVIC_SetPriority(SysTick_IRQn, 0);
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
    pins_init();
    backlight_init();
    adc_init();
    __enable_irq();
}
