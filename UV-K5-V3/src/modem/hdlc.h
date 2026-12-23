/* SPDX-License-Identifier: Apache-2.0
 *
 * HDLC as AX.25 uses it: flags, bit stuffing, FCS (CRC-16/X.25). Hardware independent.
 * The receiver follows hdlcBit() of the KISS TNC app (Copyright 2026 Johan Denoyer F4WAT,
 * Armel F4HWN, https://github.com/armel/uv-k1-k5v3-firmware-custom), changed.
 */
#ifndef HDLC_H
#define HDLC_H

#include <stdbool.h>
#include <stdint.h>

/* The longest AX.25 frame without FCS. Paxon takes at most 400 decoded bytes from the
 * transceiver, with the byte in front and the checksum. */
#define FRAME_MAX 398u
/* Two addresses and the control byte. */
#define FRAME_MIN 15u

uint16_t fcs_byte(uint16_t crc, uint8_t v);
#define FCS_INIT 0xFFFFu
#define FCS_GOOD 0xF0B8u

/* ---- receiver: one per slicer ---- */
typedef struct {
    uint16_t n, crc;
    uint8_t sr, ones, byte, nbits;
    bool in_frame;
    bool plausible;     /* the first bytes look like an address */
    uint8_t since_flag; /* bits since the last flag, stops at 255 */
    uint8_t flags;      /* flags in a row, stops at 255 */
    uint8_t buf[FRAME_MAX + 2u];
} hdlc_rx_t;

void hdlc_rx_init(hdlc_rx_t *h);
/* One bit after NRZI. Returns the length without FCS when it completes a good frame (in
 * h->buf, valid until the next bit), otherwise 0. */
unsigned hdlc_rx_bit(hdlc_rx_t *h, unsigned bit);
/* Between flags, or inside a frame that begins with an address. */
bool hdlc_rx_busy(const hdlc_rx_t *h);

/* ---- queue of frames to send: one producer (main loop), one consumer (bit interrupt) ---- */
#ifndef TXQ_SIZE /* the UV-K5 V1 has a larger one */
#define TXQ_SIZE 4096u /* power of two */
#endif

void txq_init(void);
/* False when there is no room now. */
bool txq_put(const uint8_t *frame, unsigned len, uint8_t txdelay);
bool txq_empty(void);
/* TXDELAY (10 ms) of the oldest frame; only while the consumer rests. */
uint8_t txq_txdelay(void);
/* Drops the oldest frame; only while the consumer rests. */
void txq_drop(void);
/* The memory of the empty queue (TXQ_SIZE bytes) for something else until the next frame comes;
 * NULL: it is not empty. */
uint8_t *txq_lend(void);
/* No frame has come since. */
bool txq_lent(void);

/* ---- sender: bits before NRZI ---- */
typedef enum { TXG_IDLE, TXG_PREAMBLE, TXG_DATA, TXG_FCS, TXG_CLOSE, TXG_TAIL } txgen_state_t;

typedef struct {
    txgen_state_t state;
    uint16_t count; /* flags left, or bytes left of the frame */
    uint16_t crc;
    uint16_t cur;   /* bits of the current byte, LSB first */
    uint8_t nbits;
    uint8_t ones;
    uint8_t tail;
    bool stuff;
    bool stuff_now;
    volatile bool stop;      /* end after the current frame */
    volatile bool calibrate; /* zeros until cleared */
    volatile uint32_t sent;  /* frames sent, counts up */
} txgen_t;

/* Starts a transmission: `preamble` flags, the queued frames, `tail` flags. With `calibrate`
 * zeros (a change of the line at every bit) until g->calibrate is cleared. */
void txgen_start(txgen_t *g, unsigned preamble, unsigned tail, bool calibrate);
/* The next bit, or -1: the transmission has ended. */
int txgen_bit(txgen_t *g);

#endif
