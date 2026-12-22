/* SPDX-License-Identifier: Apache-2.0
 *
 * 6PACK firmware of the UV-K5 V3 for Paxon NT: brings the parts together.
 */
#include "bk4829.h"
#include "flash.h"
#include "hw.h"
#include "lcd.h"
#include "radio.h"
#include "settings.h"
#include "tnc.h"
#include "ui.h"
#include "usb.h"

/* Bytes from the host in one round: the samples of the receiver must not wait. */
#define HOST_BYTES 64u

bool port_write(const uint8_t *data, unsigned len)
{
    return usb_write(data, len);
}

int main(void)
{
    hw_init();
    /* After the watchdog the radio chip still does what it did, the transmitter included. */
    bk_off();
    lcd_init();
    flash_init();
    settings_load();
    tnc_init();
    usb_init();
    radio_init();
    ui_init();
    watchdog_start();

    for (;;) {
        watchdog_feed();
        uint32_t ms = ms_ticks;
        radio_poll(ms);
        usb_poll(ms);
        uint8_t b;
        unsigned n = 0;
        for (; n < HOST_BYTES && usb_peek(&b) && tnc_input(b); n++)
            usb_pop();
        tnc_poll(ms);
        ui_poll(ms);
        settings_poll(ms, radio_idle());
        /* Until the next interrupt: a sample, a bit, USB, at the latest the next millisecond. */
        if (n < HOST_BYTES)
            __WFI();
    }
}

/* Out of order: the transmitter off, then from the start. */
void HardFault_Handler(void)
{
    __disable_irq();
    TIM3->CR1 = 0;
    bk_off();
    NVIC_SystemReset();
}
