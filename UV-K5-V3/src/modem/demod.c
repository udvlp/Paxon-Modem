/* SPDX-License-Identifier: Apache-2.0
 *
 * The demodulators, see demod.h.
 *
 * AFSK: a band-pass, mixers for both tones, root-raised-cosine filters behind them, slicers with
 * and without levels tracked by decision feedback. The scheme and its parameters are those of
 * the soundmodem of Paxon NT, reduced to one path with four slicers in integers.
 *
 * The clock recovery and the oscillator tables are those of the APRS RX and KISS TNC apps, the
 * equaliser of FSK 9600 that of the AIS RX app, both Copyright 2026 Armel F4HWN and contributors,
 * https://github.com/armel/uv-k1-k5v3-firmware-custom (Apache License 2.0). Changed: 38.4 kHz
 * with a decimator for AFSK, carrier detect from the clock recovery, G3RUH descrambler, slicers
 * that restore what the high-pass of the audio path takes away.
 */
#include "demod.h"

#include <string.h>

/* ---- AFSK: 9.6 kHz, 8 samples per bit ---- */
#define AGC_ATT  5
#define AGC_DEC  10
#define PK_MIN   16
#define A_STEP   8192
#define A_CENTER 36864
#define A_SHIFT  2 /* how fast the clock follows: seeking, */
#define A_LOCKED 3 /* and with a signal */
#define Y_MAX    8000
/* time constants of the levels: 2 and 4 bits */
#define LEVEL_M  4
#define LEVEL_S  5

/* Band-pass 1020 to 2380 Hz, 8 bits long, no window: sharp edges. Half of it, << 14. */
static const int16_t band_pass[BAND_TAPS / 2u + 1u] = {
    -162, -316, -94, 79, -38, -39, 267, 371, 0, -295, -135, -8, -252, -298, 219, 587, 242, -148,
    39, 123, -497, -883, -132, 733, 459, 3, 729, 1244, -660, -3316, -2467, 1986, 4642,
};
/* Root raised cosine, roll-off 0.35, 2.5 bits long. Half of it, the whole sums up to 1024. */
static const int16_t rrc[TONE_TAPS / 2u + 1u] = {
    -23, -20, -10, 5, 25, 49, 74, 98, 117, 130, 134,
};

/* round(127 cos(2 pi f n / 9600)) */
static const int8_t cos1200[8] = {127, 90, 0, -90, -127, -90, 0, 90};
static const int8_t cos2200[48] = {
    127, 17,  -123, -49, 110,  77,  -90, -101, 64,  117, -33, -126, 0,   126, 33,  -117,
    -63, 101, 90,   -77, -110, 49,  123, -17,  -127, -17, 123, 49,  -110, -77, 90,  101,
    -64, -117, 33,  126, 0,    -126, -33, 117, 63,  -101, -90, 77,  110,  -49, -123, 17,
};

/* ---- FSK: 38.4 kHz, 4 samples per bit ---- */
#define F_STEP   16384
#define F_CENTER 49152
#define F_SHIFT  2
#define F_LEAD   1932 /* the best moment, seen from the middle of two crossings */
#define F_RUN    28u /* bits without a change: the scrambler hardly ever makes so many */
/* fsk_own(): the filter for the clock, the newest sample first, and its slow part, / 32 */
#define OWN_FILTER(x0, x1, x2, x3, x4, x5) (29 * (x3 + x4) + 20 * x5 + 12 * x2 - 13 * x1 - 18 * x0)
#define OWN_SLOW 24
/* the filter that decides, once per bit, from the sample before the newest on; / 32 the feedback of the
 * last bit, the one before and the slow part: least squares over 300 recordings, with some noise */
#define OWN_DECIDE(x) (-9 * (x)[0] + 5 * (x)[1] + 16 * (x)[2] + 21 * (x)[3] + 19 * (x)[4] + 15 * (x)[5])
#define OWN_LAST (-7)
#define OWN_PREV 4
#define OWN_BACK 42
#define OWN_LEVEL 82 /* / 64: the level of a bit against that of the filter alone */
/* 1 % of F_STEP << 8: how far the clock follows another rate */
#define OWN_DRIFT (F_STEP / 100 * 256)

/* ---- carrier detect ---- */
#define LOCK_ON  27u /* of 32 changes in time */
#define LOCK_OFF 20u
#define OWN_OFF  16u /* the changes of a UV-K5 V3 jitter more; noise has 12 */

void demod_init(demod_t *d, bool fsk)
{
    memset(d, 0, sizeof *d);
    d->fsk = fsk;
    d->dc = fsk ? 2048 << 8 : 2048 << 4;
    d->pm = d->ps = 64;
    d->level_m = d->level_s = 16;
}

/* A change of the line at `phase` where the clock expects `center`. */
static void lock_change(lock_t *l, int32_t phase, int32_t center, int32_t window, uint32_t off)
{
    int32_t e = phase - center;
    /* the phase runs from 0 to 65535 and wraps at the sampling point */
    if (e < -32768)
        e += 65536;
    if (e < 0)
        e = -e;
    uint32_t in_time = e <= window;
    l->good = (uint8_t)(l->good + in_time - (l->hist >> 31));
    l->hist = (l->hist << 1) | in_time;
    if (l->good >= LOCK_ON)
        l->on = true;
    else if (l->good < off)
        l->on = false;
}

/* The line has not changed for longer than bit stuffing or the scrambler allow: no signal. */
static void lock_lost(lock_t *l)
{
    l->hist = 0;
    l->good = 0;
    l->on = false;
}

static void bit(demod_t *d, unsigned k, unsigned b)
{
    hdlc_rx_t *h = &d->sl[k].hdlc;
    unsigned len = hdlc_rx_bit(h, b);
    if (!len)
        return;
    uint16_t crc = (uint16_t)(h->buf[len] | (h->buf[len + 1u] << 8));
    /* the slicers finish within a few bits of each other */
    uint32_t window = 10u * (d->fsk ? 4u : 8u);
    if (len == d->dup_len && crc == d->dup_crc && d->t - d->dup_t < window)
        return;
    d->dup_len = (uint16_t)len;
    d->dup_crc = crc;
    d->dup_t = d->t;
    d->by_slicer[k]++;
    demod_frame(h->buf, len);
}

/* ------------------------------------------------------------------- AFSK ---- */

static int32_t mag(int32_t i, int32_t q)
{
    if (i < 0)
        i = -i;
    if (q < 0)
        q = -q;
    if (i < q) {
        int32_t t = i;
        i = q;
        q = t;
    }
    return i + (q >> 2) + (q >> 3);
}

static void peak(int32_t m, int32_t *pk)
{
    int32_t p = *pk;
    /* down: rounded up, or it would stop below 1 << AGC_DEC */
    p += m > p ? (m - p) >> AGC_ATT : -((p + (1 << AGC_DEC) - 1) >> AGC_DEC);
    if (p < PK_MIN)
        p = PK_MIN;
    *pk = p;
}

/* A symmetric filter over the `taps` (odd) values from `v` on; `half`: up to the middle one. */
static inline int32_t fir(const int16_t *v, unsigned taps, const int16_t *half)
{
    const int16_t *e = v + taps - 1u;
    int32_t sum = 0;
    while (v < e)
        sum += *half++ * (*v++ + *e--);
    return sum + *half * *v;
}

static void track(int32_t *level, int32_t m, unsigned shift)
{
    int32_t l = *level + (((m << 4) - *level) >> shift);
    *level = l < 16 ? 16 : l;
}

static void afsk(demod_t *d, int32_t adc)
{
    d->t++;
    d->dc += ((adc << 4) - d->dc) >> 6;
    int32_t x = adc - (d->dc >> 4);
    unsigned i = d->band_i;
    d->band[i] = d->band[i + BAND_TAPS] = (int16_t)x;
    i = i + 1u == BAND_TAPS ? 0 : i + 1u;
    d->band_i = (uint8_t)i;
    int32_t y = fir(d->band + i, BAND_TAPS, band_pass) >> 14;
    y = y > Y_MAX ? Y_MAX : y < -Y_MAX ? -Y_MAX : y;

    unsigned q = d->ks + 12u;
    if (q >= 48u)
        q -= 48u;
    const int32_t mixed[4] = {y * cos1200[d->r], y * cos1200[(d->r + 6u) & 7u], y * cos2200[d->ks],
                              y * cos2200[q]};
    d->r = (d->r + 1u) & 7u;
    if (++d->ks >= 48u)
        d->ks = 0;

    int32_t out[4];
    i = d->tone_i;
    unsigned next = i + 1u == TONE_TAPS ? 0 : i + 1u;
    for (unsigned n = 0; n < 4u; n++) {
        int16_t *v = d->tones[n];
        v[i] = v[i + TONE_TAPS] = (int16_t)(mixed[n] >> 5);
        out[n] = fir(v + next, TONE_TAPS, rrc) >> 10;
    }
    d->tone_i = (uint8_t)next;

    int32_t low = mag(out[0], out[1]), high = mag(out[2], out[3]);
    peak(low, &d->pm);
    peak(high, &d->ps);
    if (d->sl[0].level)
        track(&d->level_m, low, LEVEL_M);
    else
        track(&d->level_s, high, LEVEL_S);

    /* Each tone against its own level; then for senders whose tones differ by 0, 6, -6 dB. */
    const bool line[SLICERS] = {low * (d->level_s >> 4) > high * (d->level_m >> 4), low > high,
                                2 * low > high, low > 2 * high};
    for (unsigned n = 0; n < SLICERS; n++) {
        slicer_t *s = &d->sl[n];
        bool level = line[n];
        s->phase += A_STEP;
        if (level != s->level) {
            lock_change(&s->lock, s->phase, A_CENTER, 9000, LOCK_OFF);
            s->phase += (A_CENTER - s->phase) >> (s->lock.on ? A_LOCKED : A_SHIFT);
            s->level = level;
        }
        if (s->phase >= 65536) {
            s->phase -= 65536;
            bit(d, n, level == s->sampled);
            s->sampled = level;
            if (s->hdlc.ones > 6u)
                lock_lost(&s->lock);
        }
    }
}

/* -------------------------------------------------------------------- FSK ---- */

/* The scrambler does not make so many bits without a change: a carrier without modulation. The
 * feedback would hold the level for good, and with the amplitude of the noise before it, weaker
 * modulation would not get through. */
static void f_bit(demod_t *d, unsigned n, bool level)
{
    slicer_t *s = &d->sl[n];
    if (++s->run >= F_RUN) {
        s->run = 0;
        s->droop = s->amp = 0;
        s->drift = 0;
        lock_lost(&s->lock);
    }
    /* G3RUH: x^17 + x^12 + 1 */
    unsigned raw = level;
    unsigned out = (raw ^ (s->descr >> 11) ^ (s->descr >> 16)) & 1u;
    s->descr = (s->descr << 1) | raw;
    bit(d, n, out == (unsigned)s->sampled);
    s->sampled = out != 0;
}

/* The receiver for what another UV-K5 V3 sends, fitted to recordings of that (2026-12-24): its audio
 * path takes away the slow part (corner near 1 kHz) and smears a bit into the next two. The filter
 * and the feedback of the decided bits undo both. With 4 samples per bit, crossing and value are
 * interpolated, and the clock follows the other station's rate. */
static inline void fsk_own(demod_t *d, int32_t v, const int32_t *x)
{
    slicer_t *s = &d->sl[0];
    /* the feedback makes up for a mean that follows faster: it is soon rid of the noise */
    d->own_dc += ((v << 4) - d->own_dc) >> 8;
    v -= d->own_dc >> 4;
    int32_t old = d->own;
    d->own = v;
    int32_t a = old + d->own_slow, b = v + d->own_slow;
    s->phase += F_STEP + (s->drift >> 8);
    if ((a > 0) != (b > 0)) {
        /* when it was: b / (b - a) of a sample ago, to 1/8; a division would take too long */
        int32_t phase = s->phase - F_STEP / 16, m = b < 0 ? -b : b, all = m + (a < 0 ? -a : a);
        for (int32_t part = F_STEP / 2; part >= F_STEP / 8; part >>= 1) {
            m <<= 1;
            if (m >= all) {
                m -= all;
                phase -= part;
            }
        }
        lock_change(&s->lock, phase, 32768, 12000, OWN_OFF);
        int32_t e = 32768 + F_LEAD - phase;
        if (e > 32768)
            e -= 65536;
        else if (e < -32768)
            e += 65536;
        /* fast while it is looking, calm with a signal */
        if (s->lock.on) {
            s->phase += e >> 4;
            s->drift += e >> 3;
        } else {
            s->phase += e >> 3;
            s->drift += (e >> 2) + (e >> 3);
        }
        s->drift = s->drift > OWN_DRIFT ? OWN_DRIFT : s->drift < -OWN_DRIFT ? -OWN_DRIFT : s->drift;
    }
    if (s->phase < 65536)
        return;
    s->phase -= 65536;
    int32_t last = s->level ? 1 : -1, prev = s->prev ? 1 : -1;
    int32_t late = s->phase >> 8;
    int32_t z = OWN_DECIDE(x + 1), z1 = OWN_DECIDE(x + 2);
    /* 67 / 59: what a mean makes of the two filters */
    z += ((z1 - z) * (late > 63 ? 63 : late) >> 6) - ((d->own_dc >> 4) * 145 >> 7);
    /* without the feedback: that would hold itself at the level of the noise before the signal */
    s->amp += (((z < 0 ? -z : z) * OWN_LEVEL >> 6) - s->amp) >> 5;
    /* droop: the slow part, -128 to 128 */
    z += (s->amp * ((OWN_BACK * s->droop + 128 * (OWN_LAST * last + OWN_PREV * prev)) >> 5)) >> 7;
    bool level = z > 0;
    s->droop += (((level ? 128 : -128) - s->droop) * 3) >> 3;
    if (level != s->level)
        s->run = 0;
    s->prev = s->level;
    s->level = level;
    f_bit(d, 0, level);
    d->own_slow = (s->amp * ((OWN_SLOW * s->droop) >> 7)) >> 5;
}

/* Decision feedback: a high-pass in the audio path takes the slow part out of the scrambled signal;
 * the low-pass of the decided bits puts it back. Where it lies depends on the other station:
 * `droop` / 32, 2 is near 400 Hz, 0 none. */
static inline void fsk_slice(demod_t *d, unsigned n, int32_t z, int32_t droop)
{
    slicer_t *s = &d->sl[n];
    if (droop)
        z += s->droop;
    bool level = z > 0;
    if (droop) {
        int32_t m = z < 0 ? -z : z;
        s->amp += (m - s->amp) >> 7;
        int32_t want = level ? s->amp : -s->amp;
        s->droop += ((want - s->droop) * droop) >> 5;
    }
    int32_t phase = s->phase + F_STEP;
    if (level != s->level) {
        lock_change(&s->lock, phase, F_CENTER, 12000, LOCK_OFF);
        phase += (F_CENTER - phase) >> F_SHIFT;
        s->level = level;
        s->run = 0;
    }
    if (phase >= 65536) {
        phase -= 65536;
        f_bit(d, n, level);
    }
    s->phase = phase;
}

static void fsk(demod_t *d, int32_t adc)
{
    d->t++;
    d->dc += ((adc << 8) - d->dc) >> 10;
    d->x_i = (d->x_i - 1u) & 7u;
    int32_t *x = d->x + d->x_i;
    int32_t x0 = adc - (d->dc >> 8), x1 = x[1], x2 = x[2], x3 = x[3], x4 = x[4], x5 = x[5];
    x[0] = x[8] = x0;
    /* x1 at DC, x1.6 at 2.4 kHz, x3 at 4.8 kHz: restores the single bits that the low-pass of the
     * audio path flattens */
    int32_t y = (3 * x2 - x0 - x4) * 256;
    /* for one slicer the opposite, a low-pass: less noise where the audio path is wide */
    int32_t smooth = (x1 + 2 * x2 + x3) * 64;
    int32_t a = (y < 0 ? -y : y) >> 7;
    if (a > d->peak)
        d->peak += (a - d->peak) >> 2;
    else
        d->peak -= (d->peak + 255) >> 8; /* as in peak() */

    fsk_own(d, OWN_FILTER(x0, x1, x2, x3, x4, x5), x);
    fsk_slice(d, 1, y, 2);
    fsk_slice(d, 2, y, 0);
    fsk_slice(d, 3, smooth, 0);
}

void demod_sample(demod_t *d, uint16_t adc)
{
    if (d->fsk) {
        fsk(d, adc);
        return;
    }
    /* four samples to one: 9.6 kHz */
    d->acc += adc;
    if (++d->acc_n == 4u) {
        int32_t v = (int32_t)(d->acc >> 2);
        d->acc = 0;
        d->acc_n = 0;
        afsk(d, v);
    }
}

bool demod_dcd(const demod_t *d)
{
    for (unsigned n = 0; n < SLICERS; n++) {
        const slicer_t *s = &d->sl[n];
        if (s->lock.on || (!d->fsk && hdlc_rx_busy(&s->hdlc)))
            return true;
    }
    return false;
}

uint8_t demod_level(const demod_t *d)
{
    int32_t v = d->fsk ? d->peak >> 2 : (d->pm + d->ps) >> 3;
    return (uint8_t)(v > 255 ? 255 : v);
}
