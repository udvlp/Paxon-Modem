/* SPDX-License-Identifier: Apache-2.0
 *
 * 6PACK firmware of the UV-K5 V1 for Paxon NT: brings the parts together.
 */
#include "bk4819.h"
#include "eeprom.h"
#include "hw.h"
#include "lcd.h"
#include "radio.h"
#include "serial.h"
#include "settings.h"
#include "tnc.h"
#include "ui.h"

/* Bytes from the host in one round. */
#define HOST_BYTES 64u

bool port_write(const uint8_t *data, unsigned len)
{
    return serial_write(data, len);
}

int main(void)
{
    hw_init();
    /* After the watchdog the radio chip still does what it did, the transmitter included. */
    bk_off();
    lcd_init();
    eeprom_init();
    settings_load();
    tnc_init();
    serial_init(bauds[settings.baud]);
    radio_init();
    ui_init();
    watchdog_start();

    for (;;) {
        watchdog_feed();
        uint32_t ms = ms_ticks;
        radio_poll(ms);
        serial_poll();
        uint8_t b;
        unsigned n = 0;
        /* port_send never lets a frame wait, so tnc_input takes every byte */
        for (; n < HOST_BYTES && serial_get(&b); n++)
            tnc_input(b);
        tnc_poll(ms);
        ui_poll(ms);
        settings_poll(ms, radio_idle());
        /* Until the next interrupt, at the latest the next millisecond. */
        if (n < HOST_BYTES)
            __WFI();
    }
}

/* Out of order: the transmitter off, then from the start. */
void HardFault_Handler(void)
{
    __disable_irq();
    bk_off();
    NVIC_SystemReset();
}
