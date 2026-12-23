/* SPDX-License-Identifier: Apache-2.0
 *
 * Receiver for FX.25 (Stensat Group, 2006): a tag of 64 bits, then a block with an AX.25 frame as
 * HDLC sends it (flags, stuffed bits, FCS) and Reed-Solomon check bytes. Receivers that know only
 * AX.25 read the frame all the same. Hardware independent.
 */
#ifndef FX25_H
#define FX25_H

#include "hdlc.h"

typedef struct {
    uint32_t low, high; /* the last 64 bits, the newest highest */
    uint8_t tag;        /* 0: waits for one, otherwise its number + 1 */
    uint8_t block;      /* the tag of the block in buf */
    uint8_t n, byte, nbits;
    uint8_t buf[255];
} fx25_rx_t;

/* Waits for a tag; a complete block stays. */
void fx25_rx_init(fx25_rx_t *x);
/* One bit after NRZI. Returns the bits of the block when it is complete, otherwise 0. The block
 * stays until the next one begins, for 64 bits at least. */
unsigned fx25_rx_bit(fx25_rx_t *x, unsigned bit);
/* Inside a block. */
bool fx25_rx_busy(const fx25_rx_t *x);

/* Correction of a complete block, one at a time: after fx25_begin fx25_step until it returns the
 * length without FCS of the good frame in the block, 0 if there is none; -1: not finished. */
void fx25_begin(fx25_rx_t *x);
int fx25_step(void);
/* The frame with its FCS, until the next fx25_step. */
const uint8_t *fx25_frame(void);

#endif
