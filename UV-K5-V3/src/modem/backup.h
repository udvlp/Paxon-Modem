/* SPDX-License-Identifier: Apache-2.0
 *
 * Lets the programs that back up and restore the calibration of a Quansheng (UV Studio, k5prog) do
 * so with this firmware as well, over the same port as 6PACK. Hardware independent;
 * docs/PROTOKOLL.md describes it.
 *
 * Only a complete calibration is written: its pieces are collected first, and the last one gets
 * its answer when all of it is in the memory and has been read back.
 */
#ifndef BACKUP_H
#define BACKUP_H

#include <stdbool.h>
#include <stdint.h>

#define CALIBRATION_SIZE 0x200u

/* One byte from the host. True: it belongs to such a program and is none of 6PACK. */
bool backup_input(uint8_t b);
/* Call often, before the bytes of the host; `ms` runs on. */
void backup_poll(uint32_t ms);
/* Such a program is at the port: it does not understand 6PACK, which has to be silent. */
bool backup_active(void);

/* ---- provided by the user of the module ---- */
/* Bytes for the host, all or none, also while 6PACK is silent. */
bool port_answer(const uint8_t *data, unsigned len);
/* The memory at the address the original firmware gives it; false: not to be read. */
bool port_memory(uint32_t addr, uint8_t *to, unsigned n);
/* Where in the calibration this address lies; CALIBRATION_SIZE or more: not in it. */
uint32_t port_calibration_at(uint32_t addr);
/* Room for a calibration, all of which will be filled in before port_restore; NULL: not now. */
uint8_t *port_restore_begin(void);
/* What was filled in is still there. */
bool port_restore_ready(void);
typedef enum { RESTORE_BUSY, RESTORE_DONE, RESTORE_FAILED } restore_t;
/* Writes it where it differs and compares. Again and again until it is not busy. */
restore_t port_restore(void);
/* Starts the firmware anew, so that the new calibration counts. */
void port_restart(void);

#endif
