/* SPDX-License-Identifier: Apache-2.0
 *
 * From the bits of the sender (hdlc.h) to the level of the line. Hardware independent.
 */
#ifndef MOD_H
#define MOD_H

#include "hdlc.h"

typedef struct {
    bool fsk;
    bool nrzi;
    uint32_t scr;
} mod_t;

static inline void mod_init(mod_t *m, bool fsk)
{
    m->fsk = fsk;
    m->nrzi = false;
    m->scr = 0;
}

/* The line for the next bit: AFSK 0 = 1200 Hz, 1 = 2200 Hz; FSK 0 = low, 1 = high frequency.
 * -1 at the end of the transmission. */
static inline int mod_next(mod_t *m, txgen_t *g)
{
    int b = txgen_bit(g);
    if (b < 0)
        return -1;
    if (!b)
        m->nrzi = !m->nrzi;
    if (!m->fsk)
        return m->nrzi;
    /* G3RUH: x^17 + x^12 + 1 */
    unsigned out = ((unsigned)m->nrzi ^ (m->scr >> 11) ^ (m->scr >> 16)) & 1u;
    m->scr = (m->scr << 1) | out;
    return (int)out;
}

#endif
