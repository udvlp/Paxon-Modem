/* SPDX-License-Identifier: Apache-2.0
 *
 * The serial line, see serial.h. Set-up of UART and DMA after driver/uart.c of
 * https://github.com/nsnw/uv-k5-aprs, Copyright 2023 Dual Tachyon, 2026 Andy Smith; changed.
 */
#include "serial.h"

#include "dma.h"
#include "hw.h"
#include "uart.h"

#define RX_SIZE 512u  /* power of two: 90 ms at 57600 baud */
#define TX_SIZE 1024u /* power of two: the longest frame takes 540 */

static uint8_t rx[RX_SIZE], tx[TX_SIZE];
static uint32_t rx_r, tx_w, tx_r, baud = 57600;

uint32_t serial_baud(void)
{
    return baud;
}

void serial_init(uint32_t rate)
{
    baud = rate;
    UART1->CTRL = 0;
    /* The original firmware divides by 39053 for 38400 baud: 1.7 % more than one would expect. */
    UART1->BAUD = cpu_hz / (baud / 100u * 39053u / 384u);
    UART1->CTRL = UART_CTRL_RXEN_BITS_ENABLE | UART_CTRL_TXEN_BITS_ENABLE | UART_CTRL_RXDMAEN_BITS_ENABLE;
    UART1->RXTO = 4;
    UART1->FC = 0;
    UART1->FIFO = UART_FIFO_RF_LEVEL_BITS_8_BYTE | UART_FIFO_RF_CLR_BITS_ENABLE | UART_FIFO_TF_CLR_BITS_ENABLE;
    UART1->IE = 0;

    /* channel 0 writes every byte into the ring, round and round */
    DMA_CTR &= ~DMA_CTR_DMAEN_MASK;
    DMA_CH0->CTR = 0;
    DMA_CH0->MSADDR = (uint32_t)(uintptr_t)&UART1->RDR;
    DMA_CH0->MDADDR = (uint32_t)(uintptr_t)rx;
    DMA_CH0->MOD = DMA_CH_MOD_MS_ADDMOD_BITS_NONE | DMA_CH_MOD_MS_SIZE_BITS_8BIT |
                   DMA_CH_MOD_MS_SEL_BITS_HSREQ_MS1 | DMA_CH_MOD_MD_ADDMOD_BITS_INCREMENT |
                   DMA_CH_MOD_MD_SIZE_BITS_8BIT | DMA_CH_MOD_MD_SEL_BITS_SRAM;
    DMA_INTEN = 0;
    DMA_INTST = 0xFFFFFFFFu;
    DMA_CH0->CTR = DMA_CH_CTR_CH_EN_BITS_ENABLE | ((RX_SIZE - 1u) << DMA_CH_CTR_LENGTH_SHIFT) |
                   DMA_CH_CTR_LOOP_BITS_ENABLE | DMA_CH_CTR_PRI_BITS_MEDIUM;
    UART1->IF = UART_IF_RXTO_BITS_SET;
    DMA_CTR |= DMA_CTR_DMAEN_BITS_ENABLE;
    UART1->CTRL |= UART_CTRL_UARTEN_BITS_ENABLE;
    rx_r = (DMA_CH0->ST & 0xFFFu) % RX_SIZE;
    tx_r = tx_w;
}

bool serial_get(uint8_t *b)
{
    if (rx_r == (DMA_CH0->ST & 0xFFFu) % RX_SIZE)
        return false;
    *b = rx[rx_r];
    rx_r = (rx_r + 1u) % RX_SIZE;
    return true;
}

bool serial_write(const uint8_t *data, unsigned len)
{
    if (TX_SIZE - (tx_w - tx_r) < len)
        return false;
    while (len--)
        tx[tx_w++ % TX_SIZE] = *data++;
    serial_poll();
    return true;
}

void serial_poll(void)
{
    while (tx_r != tx_w && !(UART1->IF & UART_IF_TXFIFO_FULL_MASK))
        UART1->TDR = tx[tx_r++ % TX_SIZE];
}
