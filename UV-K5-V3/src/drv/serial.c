/* SPDX-License-Identifier: Apache-2.0
 *
 * The serial line, see serial.h. Pins, UART and DMA of the receiver after App/driver/uart.c of
 * https://github.com/armel/uv-k1-k5v3-firmware-custom, Copyright 2023 Dual Tachyon, 2025 muzkr;
 * changed.
 */
#include "serial.h"

#include "hw.h"
#include "py32f071_ll_bus.h"
#include "py32f071_ll_dma.h"
#include "py32f071_ll_gpio.h"
#include "py32f071_ll_rcc.h"
#include "py32f071_ll_system.h"

#define RX_SIZE 512u /* power of two: 89 ms at 57600 baud */
#define TX_SIZE 640u /* the longest frame takes 540 */

static uint8_t rx[RX_SIZE], tx[TX_SIZE];
static uint32_t rx_r, tx_w, baud;
static volatile uint32_t tx_r;
static bool open;

/* Where the DMA writes next. */
static uint32_t rx_w(void)
{
    return (RX_SIZE - DMA1_Channel2->CNDTR) & (RX_SIZE - 1u);
}

uint32_t serial_baud(void)
{
    return baud;
}

void serial_init(uint32_t rate)
{
    baud = rate;
    LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_DMA1);
    LL_APB1_GRP2_EnableClock(LL_APB1_GRP2_PERIPH_USART1);
    NVIC_DisableIRQ(USART1_IRQn);
    LL_APB1_GRP2_ForceReset(LL_APB1_GRP2_PERIPH_USART1);
    LL_APB1_GRP2_ReleaseReset(LL_APB1_GRP2_PERIPH_USART1);
    tx_r = tx_w = 0;

    /* TX PA9, RX PA10 */
    LL_GPIO_InitTypeDef pins;
    LL_GPIO_StructInit(&pins);
    pins.Pin = LL_GPIO_PIN_9 | LL_GPIO_PIN_10;
    pins.Mode = LL_GPIO_MODE_ALTERNATE;
    pins.Alternate = LL_GPIO_AF1_USART1;
    pins.Speed = LL_GPIO_SPEED_FREQ_VERY_HIGH;
    pins.OutputType = LL_GPIO_OUTPUT_PUSHPULL;
    pins.Pull = LL_GPIO_PULL_UP;
    LL_GPIO_Init(GPIOA, &pins);

    /* channel 2 writes every byte into the ring, round and round */
    DMA1_Channel2->CCR = 0;
    DMA1_Channel2->CNDTR = RX_SIZE;
    DMA1_Channel2->CPAR = (uint32_t)(uintptr_t)&USART1->DR;
    DMA1_Channel2->CMAR = (uint32_t)(uintptr_t)rx;
    LL_SYSCFG_SetDMARemap(DMA1, LL_DMA_CHANNEL_2, LL_SYSCFG_DMA_MAP_USART1_RD);
    DMA1_Channel2->CCR = DMA_CCR_PL_1 | DMA_CCR_MINC | DMA_CCR_CIRC | DMA_CCR_EN;
    rx_r = 0;

    uint32_t clock = __LL_RCC_CALC_PCLK1_FREQ(CPU_HZ, LL_RCC_GetAPB1Prescaler());
    USART1->BRR = (clock + rate / 2u) / rate; /* sixteenths of a bit, 16 times oversampled */
    USART1->CR3 = USART_CR3_DMAR;
    USART1->CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE;
    NVIC_SetPriority(USART1_IRQn, 3); /* behind samples, clock and USB */
    NVIC_EnableIRQ(USART1_IRQn);
}

bool serial_get(uint8_t *b)
{
    if (rx_r == rx_w())
        return false;
    *b = rx[rx_r];
    rx_r = (rx_r + 1u) & (RX_SIZE - 1u);
    return true;
}

void serial_open(bool on)
{
    open = on;
    if (!on) {
        NVIC_DisableIRQ(USART1_IRQn);
        tx_r = tx_w;
        NVIC_EnableIRQ(USART1_IRQn);
    }
}

bool serial_is_open(void)
{
    return open;
}

/* The transmitter takes the next byte. */
void USART1_IRQHandler(void)
{
    uint32_t r = tx_r;
    if (r == tx_w) {
        USART1->CR1 &= ~USART_CR1_TXEIE;
    } else if (USART1->SR & USART_SR_TXE) {
        USART1->DR = tx[r];
        tx_r = r + 1u == TX_SIZE ? 0u : r + 1u;
    }
}

bool serial_write(const uint8_t *data, unsigned len)
{
    if (!open)
        return true;
    uint32_t w = tx_w, r = tx_r;
    uint32_t used = w >= r ? w - r : w + TX_SIZE - r;
    if (TX_SIZE - 1u - used < len)
        return false;
    while (len--) {
        tx[w] = *data++;
        if (++w == TX_SIZE)
            w = 0;
    }
    NVIC_DisableIRQ(USART1_IRQn);
    tx_w = w;
    USART1->CR1 |= USART_CR1_TXEIE;
    NVIC_EnableIRQ(USART1_IRQn);
    return true;
}
