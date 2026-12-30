/* SPDX-License-Identifier: Apache-2.0
 *
 * 6PACK firmware of the UV-K5 V3 for Paxon NT: brings the parts together.
 */
#include <stddef.h>

#include "backup.h"
#include "bk4829.h"
#include "flash.h"
#include "hdlc.h"
#include "hw.h"
#include "lcd.h"
#include "radio.h"
#include "serial.h"
#include "settings.h"
#include "tnc.h"
#include "ui.h"
#include "usb.h"

/* Bytes from the host in one round: the samples of the receiver must not wait. */
#define HOST_BYTES 64u

/* To where the host is: at the serial line, or else at the USB, which drops it when nobody is there. */
bool port_answer(const uint8_t *data, unsigned len)
{
    return serial_is_open() ? serial_write(data, len) : usb_write(data, len);
}

bool port_write(const uint8_t *data, unsigned len)
{
    return backup_active() || port_answer(data, len);
}

/* A byte from the serial line. The USB goes first: as long as a program has it open, nothing else counts.
 * The PTT key pulls the same line and makes bytes as well: only the RESYNC of 6PACK (E8) or the packet of a
 * backup program (AB) tell that there is a host. */
static void serial_input(uint8_t b)
{
    if (usb_open())
        return;
    if (b == 0xE8u || b == 0xABu)
        serial_open(true);
    /* port_send never lets a frame of this host wait, so tnc_input takes every byte */
    if (!backup_input(b))
        tnc_input(b);
}

/* The original firmware shows it at 0x1E00, armel's from version 5 on at 0xB000. */
uint32_t port_calibration_at(uint32_t addr)
{
    return addr >= 0xB000u ? addr - 0xB000u : addr - 0x1E00u;
}

/* The flash erases whole sectors: what else is in this one has to be written again as well. */
static uint8_t *sector;
_Static_assert(TXQ_SIZE >= FLASH_SECTOR, "a sector does not fit into the queue");

uint8_t *port_restore_begin(void)
{
    radio_capture_stop();
    sector = radio_sending() ? NULL : txq_lend();
    if (sector)
        flash_read(FLASH_CALIBRATION, sector, FLASH_SECTOR);
    return sector;
}

bool port_restore_ready(void)
{
    return txq_lent();
}

restore_t port_restore(void)
{
    if (radio_sending() || !txq_lent())
        return RESTORE_FAILED;
    return flash_write_calibration(sector, settings_spare()) ? RESTORE_DONE : RESTORE_FAILED;
}

void port_restart(void)
{
    __disable_irq();
    TIM3->CR1 = 0;
    bk_off();
    NVIC_SystemReset();
}

bool port_memory(uint32_t addr, uint8_t *to, unsigned n)
{
    uint32_t at = port_calibration_at(addr);
    if (at >= CALIBRATION_SIZE || n > CALIBRATION_SIZE - at)
        return false;
    flash_read(FLASH_CALIBRATION + at, to, n);
    return true;
}

int main(void)
{
    hw_init();
    /* After the watchdog the radio chip still does what it did, the transmitter included. */
    bk_off();
    lcd_init();
    flash_init();
    settings_load();
    flash_finish_calibration(txq_lend());
    tnc_init();
    usb_init();
    serial_init(bauds[settings.baud]);
    radio_init();
    ui_init();
    watchdog_start();

    for (;;) {
        watchdog_feed();
        uint32_t ms = ms_ticks;
        radio_poll(ms);
        usb_poll(ms);
        if (usb_open() && serial_is_open())
            serial_open(false);
        backup_poll(ms);
        uint8_t b;
        unsigned n = 0;
        for (; n < HOST_BYTES && usb_peek(&b) && (backup_input(b) || tnc_input(b)); n++)
            usb_pop();
        for (; n < HOST_BYTES && serial_get(&b); n++)
            serial_input(b);
        tnc_poll(ms);
        ui_poll(ms);
        if (settings_poll(ms, radio_idle()))
            radio_skip();
        /* Until the next millisecond, not only the next sample or bit: the interrupts take care of
         * them, and the ring of the samples holds 13 ms. */
        if (n < HOST_BYTES) {
            do
                __WFI();
            while (ms_ticks == ms);
        }
    }
}

/* Out of order: the transmitter off, then from the start. */
void HardFault_Handler(void)
{
    port_restart();
}
