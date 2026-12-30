/* SPDX-License-Identifier: Apache-2.0
 *
 * Board of the UV-K5 V3, see hw.h. Pins and ADC set-up after App/board.c and the audio capture
 * of App/apps/app_overlay.c of https://github.com/armel/uv-k1-k5v3-firmware-custom, Copyright
 * 2023 Dual Tachyon, 2025 muzkr, 2026 Armel F4HWN and contributors; changed.
 */
#include "hw.h"

#include "py32f071_ll_adc.h"
#include "py32f071_ll_bus.h"
#include "py32f071_ll_gpio.h"
#include "py32f071_ll_rcc.h"
#include "serial.h"

volatile uint32_t ms_ticks;

void SysTick_Handler(void)
{
    ms_ticks = ms_ticks + 1u;
}

/* SysTick counts down from 47999 to 0 in 1 ms. */
void delay_us(uint32_t us)
{
    uint32_t left = us * (CPU_HZ / 1000000u), last = SysTick->VAL;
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

static void gpio_init(void)
{
    LL_IOP_GRP1_EnableClock(LL_IOP_GRP1_PERIPH_GPIOA | LL_IOP_GRP1_PERIPH_GPIOB |
                            LL_IOP_GRP1_PERIPH_GPIOC | LL_IOP_GRP1_PERIPH_GPIOF);

    LL_GPIO_InitTypeDef init;
    LL_GPIO_StructInit(&init);
    init.OutputType = LL_GPIO_OUTPUT_PUSHPULL;
    init.Speed = LL_GPIO_SPEED_FREQ_VERY_HIGH;

    /* the levels first, then the direction */
    BACKLIGHT_OFF();
    SPEAKER_OFF();
    GPIOC->BSRR = 1u << (13 + 16);                                  /* flashlight off */
    GPIOA->BSRR = (1u << 6) | (1u << 3);                            /* LCD A0, flash CS */
    GPIOB->BSRR = (1u << 2) | (1u << 8) | (1u << 9) | (0xFu << 3);  /* LCD CS, radio SCL, SDA, keys */
    GPIOF->BSRR = 1u << 9;                                          /* radio CS */

    init.Mode = LL_GPIO_MODE_OUTPUT;
    init.Pull = LL_GPIO_PULL_NO;
    init.Pin = LL_GPIO_PIN_8; /* backlight */
    LL_GPIO_Init(GPIOF, &init);

    init.Pull = LL_GPIO_PULL_UP;
    init.Mode = LL_GPIO_MODE_INPUT;
    /* key rows PB15..12, PTT PB10 */
    init.Pin = LL_GPIO_PIN_15 | LL_GPIO_PIN_14 | LL_GPIO_PIN_13 | LL_GPIO_PIN_12 | LL_GPIO_PIN_10;
    LL_GPIO_Init(GPIOB, &init);

    init.Mode = LL_GPIO_MODE_OUTPUT;
    /* key columns PB6..3, radio SCL PB8 and SDA PB9, LCD CS PB2 */
    init.Pin = LL_GPIO_PIN_6 | LL_GPIO_PIN_5 | LL_GPIO_PIN_4 | LL_GPIO_PIN_3 | LL_GPIO_PIN_9 |
               LL_GPIO_PIN_8 | LL_GPIO_PIN_2;
    LL_GPIO_Init(GPIOB, &init);
    /* speaker amplifier PA8, LCD A0 PA6, flash CS PA3 */
    init.Pin = LL_GPIO_PIN_8 | LL_GPIO_PIN_6 | LL_GPIO_PIN_3;
    LL_GPIO_Init(GPIOA, &init);
    init.Pin = LL_GPIO_PIN_13; /* flashlight */
    LL_GPIO_Init(GPIOC, &init);
    init.Pin = LL_GPIO_PIN_9; /* radio CS */
    LL_GPIO_Init(GPIOF, &init);
}

bool ptt_pressed(void)
{
    /* ten bits: a character with its start bit has at most nine low ones */
    uint32_t us = 10000000u / serial_baud() + 20u;
    uint32_t left = us * (CPU_HZ / 1000000u), last = SysTick->VAL;
    while (!(GPIOB->IDR & (1u << 10))) {
        uint32_t v = SysTick->VAL;
        uint32_t d = v <= last ? last - v : last + (SysTick->LOAD + 1u) - v;
        if (d >= left)
            return true;
        left -= d;
        last = v;
    }
    return false;
}

#define CH_AUDIO   4u /* PA4 */
#define CH_BATTERY 8u /* PB0 */

static void adc_select(uint32_t channel)
{
    ADC1->SQR3 = (ADC1->SQR3 & ~0x1Fu) | channel;
}

static void adc_init(void)
{
    LL_GPIO_SetPinMode(GPIOB, LL_GPIO_PIN_0, LL_GPIO_MODE_ANALOG);
    LL_GPIO_SetPinMode(GPIOB, LL_GPIO_PIN_1, LL_GPIO_MODE_ANALOG);
    LL_GPIO_SetPinMode(GPIOA, LL_GPIO_PIN_4, LL_GPIO_MODE_ANALOG);

    /* The audio reaches PA4 through a capacitor: DAC1 on the same pin holds it at mid-scale. */
    LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_DAC1);
    DAC1->CR = (1u << 0) | (1u << 1) | (1u << 2) | (7u << 3); /* EN1, BOFF1, TEN1, software */
    DAC1->DHR12R1 = 2048u;
    DAC1->SWTRIGR = 1u;

    LL_APB1_GRP2_EnableClock(LL_APB1_GRP2_PERIPH_ADC1);
    LL_RCC_SetADCClockSource(LL_RCC_ADC_CLKSOURCE_PCLK_DIV4);
    LL_ADC_SetCommonPathInternalCh(ADC1_COMMON, LL_ADC_PATH_INTERNAL_NONE);
    LL_ADC_SetResolution(ADC1, LL_ADC_RESOLUTION_12B);
    LL_ADC_SetDataAlignment(ADC1, LL_ADC_DATA_ALIGN_RIGHT);
    LL_ADC_SetSequencersScanMode(ADC1, LL_ADC_SEQ_SCAN_DISABLE);
    LL_ADC_REG_SetTriggerSource(ADC1, LL_ADC_REG_TRIG_SOFTWARE);
    LL_ADC_REG_SetContinuousMode(ADC1, LL_ADC_REG_CONV_SINGLE);
    LL_ADC_REG_SetDMATransfer(ADC1, LL_ADC_REG_DMA_TRANSFER_NONE);
    LL_ADC_REG_SetSequencerLength(ADC1, LL_ADC_REG_SEQ_SCAN_DISABLE);
    LL_ADC_REG_SetSequencerDiscont(ADC1, LL_ADC_REG_SEQ_DISCONT_DISABLE);
    LL_ADC_REG_SetSequencerRanks(ADC1, LL_ADC_REG_RANK_1, LL_ADC_CHANNEL_8);
    /* 41.5 + 12.5 cycles at 12 MHz: 4.5 us */
    LL_ADC_SetChannelSamplingTime(ADC1, LL_ADC_CHANNEL_8, LL_ADC_SAMPLINGTIME_41CYCLES_5);
    LL_ADC_SetChannelSamplingTime(ADC1, LL_ADC_CHANNEL_4, LL_ADC_SAMPLINGTIME_41CYCLES_5);

    LL_ADC_StartCalibration(ADC1);
    while (LL_ADC_IsCalibrationOnGoing(ADC1)) {
    }
    LL_ADC_Enable(ADC1);
    adc_select(CH_AUDIO);
}

/* The value of the running conversion; reading it clears EOC as well. */
static uint16_t finish(void)
{
    for (unsigned n = 0; !(ADC1->SR & ADC_SR_EOC) && n < 200u; n++) {
    }
    return (uint16_t)(ADC1->DR & 0xFFFu);
}

static uint16_t convert(void)
{
    ADC1->CR2 |= ADC_CR2_SWSTART | ADC_CR2_EXTTRIG;
    return finish();
}

volatile uint16_t adc_held;

uint16_t adc_battery(bool sampling)
{
    uint32_t sum = 0;
    for (unsigned i = 0; i < 4u; i++) {
        /* Right behind an interrupt there are 26 us until the next one; this takes 21 at most: the end
         * of the running conversion and three more. The other interrupts wait as well. */
        __disable_irq();
        while (sampling && (TIM3->CNT > 220u || (TIM3->SR & TIM_SR_UIF))) { /* in this order */
            __enable_irq();
            __NOP();
            __disable_irq();
        }
        uint16_t audio = sampling ? finish() : 0u;
        adc_select(CH_BATTERY);
        (void)convert(); /* still has some of the other channel */
        sum += convert();
        adc_select(CH_AUDIO);
        (void)convert();
        if (sampling)
            adc_held = audio | 0x8000u;
        __enable_irq();
    }
    return (uint16_t)(sum / 4u);
}

void watchdog_start(void)
{
    /* Started first, then the values, then the wait until it has taken them over: the usual order for
     * this kind of watchdog. Whether it keeps values written before the start has not been measured;
     * without them it would run with 0.5 s. */
    IWDG->KR = 0xCCCCu;
    IWDG->KR = 0x5555u;
    IWDG->PR = 3u;     /* 32768 Hz / 32 */
    IWDG->RLR = 2047u; /* 2 s */
    for (uint32_t from = ms_ticks; IWDG->SR && ms_ticks - from < 50u;) {
    }
    IWDG->KR = 0xAAAAu;
}

void hw_init(void)
{
    /* The boot loader has set up the clock: 48 MHz, for USB too. */
    LL_APB1_GRP2_EnableClock(LL_APB1_GRP2_PERIPH_SYSCFG);
    LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_PWR);
    SysTick->LOAD = CPU_HZ / 1000u - 1u;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
    NVIC_SetPriority(SysTick_IRQn, 1);
    gpio_init();
    adc_init();
    __enable_irq();
}
