/* SPDX-License-Identifier: Apache-2.0
 *
 * HDLC as AX.25 uses it, see hdlc.h.
 */
#include "hdlc.h"

#include <string.h>

uint16_t fcs_byte(uint16_t crc, uint8_t v)
{
    crc ^= v;
    for (unsigned i = 0; i < 8u; i++)
        crc = (uint16_t)((crc >> 1) ^ ((crc & 1u) ? 0x8408u : 0u));
    return crc;
}

/* ---------------------------------------------------------------- receiver ---- */

void hdlc_rx_init(hdlc_rx_t *h)
{
    memset(h, 0, sizeof *h);
}

/* The address field ends (bit 0 of an SSID byte) before the control byte, after two to ten
 * addresses. */
static bool address_ok(const uint8_t *f, unsigned len)
{
    for (unsigned i = 0; i < 70u && i + 1u < len; i++) {
        if (f[i] & 1u)
            return i >= 13u && i % 7u == 6u;
    }
    return false;
}

static bool call_char(uint8_t c)
{
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ';
}

unsigned hdlc_rx_bit(hdlc_rx_t *h, unsigned bit)
{
    if (h->since_flag < 255u)
        h->since_flag++;
    h->sr = (uint8_t)((h->sr >> 1) | (bit << 7));

    if (h->sr == 0x7Eu) {
        unsigned len = 0;
        if (h->in_frame && h->n >= FRAME_MIN + 2u && h->nbits == 7u && h->crc == FCS_GOOD &&
            address_ok(h->buf, h->n - 2u))
            len = h->n - 2u;
        if (h->since_flag > 8u)
            h->flags = 0;
        if (h->flags < 255u)
            h->flags++;
        h->since_flag = 0;
        h->in_frame = true;
        h->plausible = true;
        h->n = 0;
        h->crc = FCS_INIT;
        h->ones = h->byte = h->nbits = 0;
        return len;
    }

    if (bit) {
        if (++h->ones > 6u) { /* abort */
            h->ones = 7;
            h->in_frame = false;
            return 0;
        }
    } else {
        if (h->ones == 5u) { /* stuffed zero */
            h->ones = 0;
            return 0;
        }
        h->ones = 0;
    }
    if (!h->in_frame)
        return 0;

    h->byte |= (uint8_t)(bit << h->nbits);
    if (++h->nbits == 8u) {
        if (h->n < sizeof h->buf) {
            h->crc = fcs_byte(h->crc, h->byte);
            if (h->n < 6u && ((h->byte & 1u) || !call_char((uint8_t)(h->byte >> 1))))
                h->plausible = false;
            h->buf[h->n++] = h->byte;
        } else {
            h->in_frame = false;
        }
        h->byte = h->nbits = 0;
    }
    return 0;
}

bool hdlc_rx_busy(const hdlc_rx_t *h)
{
    return (h->flags >= 3u && h->since_flag < 24u) || (h->in_frame && h->n >= 3u && h->plausible);
}

/* ------------------------------------------------------------------- queue ---- */

/* Each frame: length low, length high, TXDELAY, bytes. */
static uint8_t q_buf[TXQ_SIZE];
static volatile uint32_t q_w, q_r;
static bool q_lent; /* main loop only */

#define Q(i) q_buf[(i) & (TXQ_SIZE - 1u)]
#if defined(__GNUC__)
#define BARRIER() __asm__ volatile("" ::: "memory")
#else
#define BARRIER() ((void)0)
#endif

void txq_init(void)
{
    q_w = q_r = 0;
    q_lent = false;
}

bool txq_empty(void)
{
    return q_w == q_r;
}

bool txq_put(const uint8_t *frame, unsigned len, uint8_t txdelay)
{
    uint32_t w = q_w;
    if (TXQ_SIZE - (w - q_r) < len + 3u)
        return false;
    q_lent = false;
    Q(w) = (uint8_t)len;
    Q(w + 1u) = (uint8_t)(len >> 8);
    Q(w + 2u) = txdelay;
    w += 3u;
    for (unsigned i = 0; i < len; i++)
        Q(w + i) = frame[i];
    BARRIER(); /* the bytes before the index the interrupt looks at */
    q_w = w + len;
    return true;
}

static unsigned q_len(void)
{
    uint32_t r = q_r;
    return Q(r) | ((unsigned)Q(r + 1u) << 8);
}

uint8_t txq_txdelay(void)
{
    return Q(q_r + 2u);
}

void txq_drop(void)
{
    if (!txq_empty())
        q_r = q_r + 3u + q_len();
}

uint8_t *txq_lend(void)
{
    q_lent = txq_empty();
    return q_lent ? q_buf : NULL;
}

bool txq_lent(void)
{
    return q_lent;
}

/* ------------------------------------------------------------------ sender ---- */

void txgen_start(txgen_t *g, unsigned preamble, unsigned tail, bool calibrate)
{
    g->state = TXG_PREAMBLE;
    g->count = (uint16_t)(preamble ? preamble : 1u);
    g->tail = (uint8_t)tail;
    g->nbits = 0;
    g->ones = 0;
    g->stuff = g->stuff_now = false;
    g->stop = false;
    g->calibrate = calibrate;
}

static void set_byte(txgen_t *g, uint8_t v, bool stuff)
{
    g->cur = v;
    g->nbits = 8;
    if (!stuff)
        g->ones = 0;
    g->stuff = stuff;
}

/* A frame waits and may go out now: its first byte. */
static bool begin_frame(txgen_t *g)
{
    if (g->stop || txq_empty())
        return false;
    g->count = (uint16_t)q_len();
    q_r = q_r + 3u;
    g->crc = FCS_INIT;
    g->ones = 0;
    g->state = TXG_DATA;
    return true;
}

/* Loads the next byte; false: the transmission has ended. */
static bool next_byte(txgen_t *g)
{
    switch (g->state) {
    case TXG_PREAMBLE:
        if (g->count) {
            g->count--;
            set_byte(g, 0x7E, false);
            return true;
        }
        break;
    case TXG_DATA:
        if (g->count) {
            uint8_t v = Q(q_r);
            q_r = q_r + 1u;
            g->count--;
            g->crc = fcs_byte(g->crc, v);
            set_byte(g, v, true);
            return true;
        }
        g->crc = (uint16_t)~g->crc;
        g->state = TXG_FCS;
        set_byte(g, (uint8_t)g->crc, true);
        return true;
    case TXG_FCS:
        g->state = TXG_CLOSE;
        g->count = 0;
        set_byte(g, (uint8_t)(g->crc >> 8), true);
        return true;
    case TXG_CLOSE:
        if (g->count == 0) { /* the closing flag */
            g->count = 1;
            set_byte(g, 0x7E, false);
            return true;
        }
        g->sent = g->sent + 1u;
        break;
    case TXG_TAIL:
        if (g->count) {
            /* a frame that came meanwhile still goes out */
            if (begin_frame(g))
                return next_byte(g);
            g->count--;
            set_byte(g, 0x7E, false);
            return true;
        }
        g->state = TXG_IDLE;
        return false;
    default:
        return false;
    }
    /* after the preamble or a frame */
    if (begin_frame(g))
        return next_byte(g);
    g->state = TXG_TAIL;
    g->count = g->tail;
    return next_byte(g);
}

int txgen_bit(txgen_t *g)
{
    if (g->calibrate)
        return 0;
    if (g->stuff_now) {
        g->stuff_now = false;
        g->ones = 0;
        return 0;
    }
    if (g->nbits == 0 && !next_byte(g))
        return -1;
    int bit = g->cur & 1;
    g->cur >>= 1;
    g->nbits--;
    if (g->stuff) {
        if (!bit)
            g->ones = 0;
        else if (++g->ones == 5u)
            g->stuff_now = true;
    }
    return bit;
}
