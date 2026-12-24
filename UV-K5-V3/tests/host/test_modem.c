/* SPDX-License-Identifier: Apache-2.0
 *
 * The modems on the computer: the sender of the firmware through a model of the radio path
 * into the receiver of the firmware.
 *
 * Channel, after the models of the APRS RX and AIS RX apps (armel): frequency deviation in Hz,
 * offset, white noise in front of the discriminator's low-pass, audio path (de-emphasis and
 * 3 kHz low-pass for AFSK, 4th-order low-pass for FSK), RC high-pass, 0.065 LSB per Hz around
 * mid-scale, 12 bits, 38.4 kHz with a clock error. Without a carrier the discriminator gives
 * full-scale noise.
 *
 *   test_modem          runs the tests
 *   test_modem table    prints decode rates over the noise
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "demod.h"
#include "mod.h"

#define FS   192000
#define PI   3.14159265358979323846
#define MAXN (FS * 12)

static double sig[MAXN];
static int sig_n;

/* ---- what the receiver found ---- */
static uint8_t got[64][FRAME_MAX];
static unsigned got_len[64];
static unsigned got_n;

void demod_frame(const uint8_t *frame, unsigned len)
{
    if (got_n < 64) {
        memcpy(got[got_n], frame, len);
        got_len[got_n] = len;
    }
    got_n++;
}

/* ---- random numbers ---- */
static uint64_t rng = 88172645463325252ull;
static double uni(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (double)(rng >> 11) / 9007199254740992.0;
}
static double gauss(void)
{
    double u = uni();
    if (u < 1e-300)
        u = 1e-300;
    return sqrt(-2.0 * log(u)) * cos(2.0 * PI * uni());
}

/* ---- frames ---- */
static unsigned make_frame(uint8_t *f, unsigned info)
{
    static const char *calls[2] = {"DL1ABC", "DK0XYZ"};
    unsigned n = 0;
    for (unsigned a = 0; a < 2; a++) {
        for (unsigned i = 0; i < 6; i++)
            f[n++] = (uint8_t)(calls[a][i] << 1);
        f[n++] = (uint8_t)(0x60 | (a ? 1 : 0));
    }
    f[n++] = 0x03;
    f[n++] = 0xF0;
    for (unsigned i = 0; i < info; i++)
        f[n++] = (uint8_t)(uni() * 256);
    return n;
}

/* ---- transmitter: deviation in Hz ---- */
static void put(double v)
{
    if (sig_n < MAXN)
        sig[sig_n++] = v;
}

static void transmit(bool fsk, double dev, double twist_db, unsigned preamble)
{
    txgen_t g;
    mod_t m;
    memset(&g, 0, sizeof g);
    txgen_start(&g, preamble, 3, false);
    mod_init(&m, fsk);
    double ph = 0, t = 0;
    int bit, i = sig_n;
    int last = 0;
    while ((bit = mod_next(&m, &g)) >= 0) {
        if (fsk) {
            /* as the bit interrupt: half way at first, then the full deviation */
            int spb = FS / 9600;
            double to = bit ? dev : -dev, from = last ? dev : -dev;
            for (int k = 0; k < spb; k++)
                put(k < spb / 2 ? (from + to) / 2 : to);
            last = bit;
        } else {
            double f = bit ? 2200.0 : 1200.0;
            double a = bit ? dev * pow(10.0, twist_db / 20.0) : dev;
            t += FS / 1200.0;
            for (; i < (int)t + 0; i++) {
                ph += f / FS;
                put(a * sin(2 * PI * ph));
            }
        }
    }
    (void)i;
}

/* ---- filters ---- */
static void lowpass(double *x, int n, double fc)
{
    double w = tan(PI * fc / FS), q = 1 / sqrt(2.0);
    double k = 1 / (1 + w / q + w * w);
    double b0 = w * w * k, a1 = 2 * (w * w - 1) * k, a2 = (1 - w / q + w * w) * k;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    for (int i = 0; i < n; i++) {
        double y = b0 * x[i] + 2 * b0 * x1 + b0 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x[i];
        y2 = y1; y1 = y;
        x[i] = y;
    }
}
static void highpass(double *x, int n, double fc)
{
    double a = exp(-2 * PI * fc / FS), s = 0, p = 0;
    for (int i = 0; i < n; i++) {
        s = a * (s + x[i] - p);
        p = x[i];
        x[i] = s;
    }
}
static void deemphasis(double *x, int n)
{
    double tau = 750e-6, k = 1 - exp(-1 / (FS * tau));
    double g = sqrt(1 + pow(2 * PI * 1200 * tau, 2)), s = 0;
    for (int i = 0; i < n; i++) {
        s += k * (x[i] - s);
        x[i] = s * g;
    }
}

typedef struct {
    double noise;  /* Hz rms at 192 kHz */
    double offset; /* Hz */
    double ppm;
    double hp, lp; /* Hz */
} channel_t;

static double dcd_on_at, dcd_off_at; /* s, relative to the start and the end of the signal */

/* Puts `sig` through the channel into a fresh receiver; returns the frames found. */
static unsigned receive(bool fsk, const channel_t *c, demod_t *d)
{
    static double x[MAXN + FS];
    int gap = FS * 3 / 10, n = 0;
    for (int i = 0; i < gap; i++)
        x[n++] = 6000 * gauss();
    for (int i = 0; i < sig_n; i++)
        x[n++] = sig[i] + c->offset + c->noise * gauss();
    for (int i = 0; i < gap; i++)
        x[n++] = 6000 * gauss();
    if (fsk) {
        lowpass(x, n, c->lp);
        lowpass(x, n, c->lp);
    } else {
        deemphasis(x, n);
        lowpass(x, n, c->lp);
    }
    highpass(x, n, c->hp);

    demod_init(d, fsk);
    got_n = 0;
    double step = (double)FS / SAMPLE_RATE * (1 + c->ppm * 1e-6), pos = uni() * step;
    double t0 = gap / (double)FS, t1 = (gap + sig_n) / (double)FS;
    dcd_on_at = dcd_off_at = -1;
    while (pos < n - 1) {
        int i = (int)pos;
        double v = x[i] + (x[i + 1] - x[i]) * (pos - i);
        long adc = lround(2048 + 0.065 * v + gauss());
        demod_sample(d, (uint16_t)(adc < 0 ? 0 : adc > 4095 ? 4095 : adc));
        double now = pos / FS;
        bool dcd = demod_dcd(d);
        if (dcd && now > t0 && dcd_on_at < 0)
            dcd_on_at = now - t0;
        if (!dcd && now > t1 && dcd_off_at < 0)
            dcd_off_at = now - t1;
        pos += step;
    }
    return got_n;
}

/* ---- tests ---- */
static int failed;
static void check(bool ok, const char *what, double value)
{
    printf("%-4s %-58s %.3f\n", ok ? "ok" : "FAIL", what, value);
    if (!ok)
        failed = 1;
}

/* Share of `rounds` transmissions of one frame decoded. */
static unsigned by_slicer[SLICERS];
static double rate(bool fsk, const channel_t *c, double dev, double twist, unsigned info, int rounds)
{
    static demod_t d;
    uint8_t f[FRAME_MAX];
    int good = 0;
    memset(by_slicer, 0, sizeof by_slicer);
    for (int r = 0; r < rounds; r++) {
        unsigned len = make_frame(f, info);
        txq_init();
        txq_put(f, len, 0);
        sig_n = 0;
        transmit(fsk, dev, twist, fsk ? 60 : 20);
        receive(fsk, c, &d);
        for (unsigned i = 0; i < got_n && i < 64; i++)
            if (got_len[i] == len && !memcmp(got[i], f, len)) {
                good++;
                break;
            }
        for (unsigned i = 0; i < SLICERS; i++)
            by_slicer[i] += d.by_slicer[i];
    }
    return (double)good / rounds;
}

static void table(void)
{
    puts("FSK 9600, 128 byte info, deviation 2400 Hz: high-pass, low-pass, noise -> rate (by slicer)");
    static const double hps[] = {30, 300, 1000, 1500}, lps[] = {4000, 5000, 7000};
    static const double ns[] = {0, 1000, 1250, 1500, 1750};
    for (unsigned h = 0; h < 4; h++)
        for (unsigned l = 0; l < 3; l++) {
            printf("hp %4.0f lp %4.0f:", hps[h], lps[l]);
            for (unsigned k = 0; k < 5; k++) {
                channel_t c = {ns[k], 300, 40, hps[h], lps[l]};
                double r = rate(true, &c, 2400, 0, 128, 25);
                printf("  %4.0f: %.2f (%u/%u/%u/%u)", ns[k], r, by_slicer[0], by_slicer[1], by_slicer[2],
                       by_slicer[3]);
            }
            puts("");
        }
    puts("AFSK 1200, 64 byte info, deviation 3000 Hz: twist, noise -> rate (by slicer)");
    static const double tw[] = {-6, 0, 6};
    static const double na[] = {0, 2000, 3000, 4000, 5000};
    for (unsigned h = 0; h < 2; h++)
        for (unsigned w = 0; w < 3; w++) {
            printf("hp %4.0f twist %2.0f:", h ? 1000.0 : 300.0, tw[w]);
            for (unsigned k = 0; k < 5; k++) {
                channel_t c = {na[k], 300, 40, h ? 1000.0 : 300.0, 3000};
                double r = rate(false, &c, 3000, tw[w], 64, 15);
                printf("  %5.0f: %.2f (%u/%u/%u/%u)", na[k], r, by_slicer[0], by_slicer[1], by_slicer[2],
                       by_slicer[3]);
            }
            puts("");
        }
}

/* Many frames in one transmission arrive in order; each is reported sent. */
static void test_burst(bool fsk)
{
    static uint8_t f[7][FRAME_MAX];
    unsigned len[7];
    static demod_t d;
    channel_t c = {500, 0, 0, 1000, fsk ? 5000 : 3000};
    txq_init();
    for (unsigned i = 0; i < 7; i++) {
        /* bytes that need stuffing, and the longest frame */
        len[i] = make_frame(f[i], i == 3 ? FRAME_MAX - 16 : 40 + i);
        if (i == 5)
            memset(f[i] + 16, 0xFF, 40);
        check(txq_put(f[i], len[i], 25), "queue takes the frame", i);
    }
    sig_n = 0;
    txgen_t g;
    memset(&g, 0, sizeof g);
    transmit(fsk, 3000, 0, 40);
    check(txq_empty(), "queue empty after the transmission", 0);
    receive(fsk, &c, &d);
    unsigned same = 0;
    for (unsigned i = 0; i < 7 && i < got_n; i++)
        same += got_len[i] == len[i] && !memcmp(got[i], f[i], len[i]);
    check(got_n == 7 && same == 7, fsk ? "FSK: 7 frames in one go" : "AFSK: 7 frames in one go", got_n);
}

/* Noise alone: no frames, hardly ever a carrier. */
static void test_noise(bool fsk)
{
    static demod_t d;
    demod_init(&d, fsk);
    got_n = 0;
    static double x[FS];
    double on = 0, n = 0;
    for (int s = 0; s < 60; s++) {
        for (int i = 0; i < FS; i++)
            x[i] = 6000 * gauss();
        if (fsk) {
            lowpass(x, FS, 5000);
            lowpass(x, FS, 5000);
        } else {
            deemphasis(x, FS);
            lowpass(x, FS, 3000);
        }
        highpass(x, FS, 1000);
        for (int i = 0; i < FS; i += 5) {
            long adc = lround(2048 + 0.065 * x[i]);
            demod_sample(&d, (uint16_t)(adc < 0 ? 0 : adc > 4095 ? 4095 : adc));
            on += demod_dcd(&d);
            n++;
        }
    }
    check(got_n == 0, "no frames from a minute of noise", got_n);
    check(on / n < 0.02, fsk ? "FSK: share of false DCD in noise" : "AFSK: share of false DCD in noise", on / n);
}

static void test_dcd(bool fsk)
{
    static demod_t d;
    double on = 0, off = 0;
    for (int r = 0; r < 10; r++) {
        uint8_t f[FRAME_MAX];
        unsigned len = make_frame(f, 200);
        channel_t c = {1000, 200, 20, 1000, fsk ? 5000 : 3000};
        txq_init();
        txq_put(f, len, 0);
        sig_n = 0;
        transmit(fsk, 3000, 0, fsk ? 200 : 30);
        receive(fsk, &c, &d);
        if (dcd_on_at < 0 || dcd_on_at > on)
            on = dcd_on_at < 0 ? 9 : dcd_on_at;
        if (dcd_off_at < 0 || dcd_off_at > off)
            off = dcd_off_at < 0 ? 9 : dcd_off_at;
    }
    check(on < (fsk ? 0.02 : 0.08), fsk ? "FSK: DCD on after (s, worst)" : "AFSK: DCD on after (s, worst)", on);
    check(off < (fsk ? 0.03 : 0.25), fsk ? "FSK: DCD off after (s, worst)" : "AFSK: DCD off after (s, worst)", off);
}

/* `s` seconds of a sine of `amp` LSB (0: a carrier without modulation) and noise. */
static void feed(demod_t *d, double amp, double noise, double s)
{
    static double t;
    for (int i = 0; i < (int)(s * SAMPLE_RATE); i++, t += 1.0 / SAMPLE_RATE) {
        double v = 2048 + amp * sin(2 * PI * 1200 * t) + noise * gauss();
        demod_sample(d, (uint16_t)(v < 0 ? 0 : v > 4095 ? 4095 : v));
    }
}

/* The level shown follows the signal, down as well. */
static void test_level(bool fsk)
{
    static demod_t d;
    demod_init(&d, fsk);
    feed(&d, 400, 1, 1);
    uint8_t strong = demod_level(&d);
    feed(&d, 0, 1, 10);
    uint8_t none = demod_level(&d);
    check(strong > 80, fsk ? "FSK: level of a signal" : "AFSK: level of a signal", strong);
    check(none < 8, fsk ? "FSK: level 10 s after it" : "AFSK: level 10 s after it", none);
}

/* The other station stops the data and leaves the carrier on: the channel is free. */
static void test_dead_carrier(void)
{
    static const double noise[4] = {1, 5, 20, 390};
    for (unsigned k = 0; k < 4; k++) {
        static demod_t d;
        uint8_t f[FRAME_MAX];
        txq_init();
        txq_put(f, make_frame(f, 200), 0);
        sig_n = 0;
        transmit(true, 2400, 0, 100);
        demod_init(&d, true);
        lowpass(sig, sig_n, 5000);
        highpass(sig, sig_n, 300);
        for (int i = 0; i < sig_n; i += 5)
            demod_sample(&d, (uint16_t)(2048 + 0.065 * sig[i] + gauss()));
        check(demod_dcd(&d), "FSK: DCD on at the end of the data", 0);
        feed(&d, 0, noise[k], 0.1);
        check(!demod_dcd(&d), "FSK: DCD off under a dead carrier, noise (LSB)", noise[k]);
    }
}

/* The carrier comes before the data: after the loud noise it is silent, then weaker modulation
 * starts. The decision feedback must not hold on to the amplitude of the noise. */
static void test_silent_start(void)
{
    static const double hps[2] = {1000, 1500};
    unsigned good = 0;
    for (unsigned k = 0; k < 20; k++) {
        static demod_t d;
        uint8_t f[FRAME_MAX];
        unsigned len = make_frame(f, 150);
        txq_init();
        txq_put(f, len, 0);
        sig_n = 0;
        transmit(true, 1500, 0, 110);
        lowpass(sig, sig_n, 5000);
        highpass(sig, sig_n, hps[k & 1u]);
        demod_init(&d, true);
        got_n = 0;
        feed(&d, 0, 300, 0.3);
        feed(&d, 0, 4, 0.02);
        for (int i = 0; i < sig_n; i += 5)
            demod_sample(&d, (uint16_t)lround(2048 + 0.065 * sig[i] + gauss()));
        good += got_n == 1 && got_len[0] == len && !memcmp(got[0], f, len);
    }
    check(good >= 19, "FSK: noise, silent carrier, then weaker data", good);
}

/* What another UV-K5 V3 sends, as measured: its tone generator takes over a value 25390 times per
 * second at unknown moments, a change of the line is a ramp in steps of 1/8 bit; at first the signal
 * is only a fifteenth as loud as the noise before it, and the processor's clock is off. */
static double test_v3_sender(bool ramp)
{
    static const double way[4] = {0.2, 0.5, 0.8, 1};
    unsigned good = 0;
    for (unsigned k = 0; k < 40; k++) {
        static demod_t d;
        uint8_t f[FRAME_MAX];
        unsigned len = make_frame(f, 200);
        txgen_t g;
        mod_t m;
        txq_init();
        txq_put(f, len, 0);
        memset(&g, 0, sizeof g);
        txgen_start(&g, 14, 3, false);
        mod_init(&m, true);
        double tick = uni() * 1024 / 26e6, t = 0, held = -1, from = -1;
        int bit;
        sig_n = 0;
        while ((bit = mod_next(&m, &g)) >= 0) {
            double to = bit ? 1 : -1;
            for (; tick < t + 1 / 9600.0; tick += 1024 / 26e6) {
                unsigned step = (unsigned)((tick - t) * 9600 * 8);
                while ((double)sig_n / FS < tick)
                    put(held);
                held = ramp && step < 4 ? from + (to - from) * way[step] : to;
            }
            from = to;
            t += 1 / 9600.0;
        }
        lowpass(sig, sig_n, 5000);
        highpass(sig, sig_n, 1000);
        demod_init(&d, true);
        got_n = 0;
        feed(&d, 0, 390, 0.3);
        feed(&d, 0, 3, 0.02);
        double step = 5 * (k & 1u ? 1.006 : 0.994);
        for (double at = 0; at < sig_n; at += step)
            demod_sample(&d, (uint16_t)lround(2048 + 45 * sig[(int)at] + 6 * gauss()));
        good += got_n == 1 && got_len[0] == len && !memcmp(got[0], f, len);
    }
    return good / 40.0;
}

/* The level of the line at every bit is zero data: AFSK changes the tone at every bit. */
static void test_calibration(void)
{
    txgen_t g;
    mod_t m;
    memset(&g, 0, sizeof g);
    txq_init();
    txgen_start(&g, 1, 0, true);
    mod_init(&m, false);
    int last = mod_next(&m, &g), changes = 0;
    for (int i = 0; i < 100; i++) {
        int b = mod_next(&m, &g);
        changes += b != last;
        last = b;
    }
    check(changes == 100, "calibration changes the tone at every bit", changes);
    g.calibrate = false;
    int n = 0;
    while (mod_next(&m, &g) >= 0)
        n++;
    check(n == 8, "calibration ends when told", n);
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "table")) {
        table();
        return 0;
    }
    check(fcs_byte(FCS_INIT, 0) != 0, "fcs", 0);
    for (int fsk = 0; fsk < 2; fsk++) {
        test_burst(fsk);
        test_noise(fsk);
        test_dcd(fsk);
        test_level(fsk);
    }
    test_dead_carrier();
    test_silent_start();
    test_calibration();
    double v3 = test_v3_sender(true);
    check(v3 >= 0.95, "FSK: another UV-K5 V3", v3);
    v3 = test_v3_sender(false);
    check(v3 >= 0.75, "FSK: another UV-K5 V3 without the ramp", v3);
    channel_t a = {2000, 300, 40, 300, 3000}, a1 = {2000, -300, -40, 1000, 3000};
    double r;
    r = rate(false, &a, 3000, 0, 64, 20);
    check(r >= 0.95, "AFSK: noise, offset, clock error, high-pass 300 Hz", r);
    r = rate(false, &a1, 3000, 0, 64, 20);
    check(r >= 0.95, "AFSK: noise, offset, clock error, high-pass 1000 Hz", r);
    r = rate(false, &a, 3000, 6, 64, 20);
    check(r >= 0.95, "AFSK: 2200 Hz 6 dB louder", r);
    a.noise = 1000;
    r = rate(false, &a, 3000, -6, 64, 20);
    check(r >= 0.95, "AFSK: 2200 Hz 6 dB weaker", r);
    channel_t f = {1000, 300, 40, 1000, 5000}, f1 = {1000, -300, -40, 300, 5000};
    channel_t f2 = {500, 0, 0, 1000, 4000}, f3 = {1000, 0, 0, 30, 5000};
    r = rate(true, &f, 2400, 0, 256, 20);
    check(r >= 0.95, "FSK: noise, offset, clock error, high-pass 1000 Hz", r);
    r = rate(true, &f1, 3000, 0, 256, 20);
    check(r >= 0.95, "FSK: noise, offset, clock error, high-pass 300 Hz", r);
    r = rate(true, &f2, 2400, 0, 256, 20);
    check(r >= 0.75, "FSK: narrow audio path (4 kHz)", r);
    r = rate(true, &f3, 3000, 0, 256, 20);
    check(r >= 0.95, "FSK: no high-pass", r);
    /* near the limit: what the filters and slicers gain must not get lost again */
    channel_t w = {4000, 300, 40, 300, 3000}, w1 = {3000, 300, 40, 1000, 3000};
    channel_t w2 = {1500, 300, 40, 5, 5000}, w3 = {1500, 300, 40, 300, 5000};
    r = rate(false, &w, 3000, 0, 128, 40);
    check(r >= 0.9, "AFSK: weak", r);
    r = rate(false, &w1, 3000, -3, 128, 40);
    check(r >= 0.9, "AFSK: weak, 2200 Hz weaker, high-pass 1000 Hz", r);
    r = rate(true, &w2, 2400, 0, 128, 40);
    check(r >= 0.9, "FSK: weak, no high-pass", r);
    r = rate(true, &w3, 2400, 0, 128, 40);
    check(r >= 0.8, "FSK: weak, high-pass 300 Hz", r);
    channel_t w4 = {0, 0, 0, 5, 40000};
    r = rate(true, &w4, 2400, 0, 256, 40);
    check(r >= 0.95, "FSK: steps in the signal, wide audio path", r);
    puts(failed ? "FAILED" : "all tests passed");
    return failed;
}
