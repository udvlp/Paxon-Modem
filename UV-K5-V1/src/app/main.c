/* SPDX-License-Identifier: Apache-2.0
 *
 * 6PACK firmware of the UV-K5 V1 for Paxon NT: brings the parts together.
 */
#include <string.h>

#include "backup.h"
#include "bk4819.h"
#include "eeprom.h"
#include "hdlc.h"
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
    return backup_active() || serial_write(data, len);
}

bool port_answer(const uint8_t *data, unsigned len)
{
    return serial_write(data, len);
}

uint32_t port_calibration_at(uint32_t addr)
{
    return addr - EEPROM_CALIBRATION;
}

static uint8_t *calibration;
static unsigned page, tries;
_Static_assert(CALIBRATION_SIZE == EEPROM_SIZE - EEPROM_CALIBRATION, "size of the calibration");

uint8_t *port_restore_begin(void)
{
    page = tries = 0;
    /* what it holds now is not needed, all of it gets replaced; reading it would take 100 ms, too
     * long for the receiver */
    calibration = radio_sending() ? NULL : txq_lend();
    return calibration;
}

bool port_restore_ready(void)
{
    return txq_lent();
}

/* One page at a time. */
restore_t port_restore(void)
{
    uint8_t now[EEPROM_PAGE];
    unsigned at = page * EEPROM_PAGE;
    if (!txq_lent())
        return RESTORE_FAILED;
    if (at == CALIBRATION_SIZE)
        return RESTORE_DONE;
    if (eeprom_read(EEPROM_CALIBRATION + at, now, sizeof now) && !memcmp(now, calibration + at, sizeof now)) {
        page++;
        tries = 0;
    } else if (tries++ < 3u) {
        eeprom_write_calibration(at, calibration + at);
    } else {
        return RESTORE_FAILED;
    }
    return RESTORE_BUSY;
}

void port_restart(void)
{
    __disable_irq();
    bk_off();
    NVIC_SystemReset();
}

/* All of the EEPROM, as the original firmware. */
bool port_memory(uint32_t addr, uint8_t *to, unsigned n)
{
    return addr < EEPROM_SIZE && n <= EEPROM_SIZE - addr && eeprom_read(addr, to, n);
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
        backup_poll(ms);
        uint8_t b;
        unsigned n = 0;
        /* port_send never lets a frame wait, so tnc_input takes every byte */
        for (; n < HOST_BYTES && serial_get(&b); n++) {
            if (!backup_input(b))
                tnc_input(b);
        }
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
    port_restart();
}
