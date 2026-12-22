/* SPDX-License-Identifier: Apache-2.0
 *
 * A transceiver without hardware: the protocol engine, the transmit queue and the modems of
 * the firmware; what it sends comes back over the air to its own receiver.
 */
#include <math.h>
#include <string.h>

#include "demod.h"
#include "mod.h"
#include "tnc.h"

#define PI 3.14159265358979323846

static uint8_t out[65536];
static unsigned out_n;
static demod_t demod;
static txgen_t gen;
static mod_t mod;
static bool sending;
static double bit_left, sample_bits, phase;
static int line;
static uint32_t sent_seen, cal_end;
static bool cal_wanted, tx_allowed;

static uint32_t freq;
static int32_t shift;
static uint8_t mode, power;
static uint32_t now;

bool port_write(const uint8_t *data, unsigned len)
{
    if (out_n + len > sizeof out)
        return false;
    memcpy(out + out_n, data, len);
    out_n += len;
    return true;
}
bool port_send(const uint8_t *frame, unsigned len, uint8_t txdelay)
{
    return txq_put(frame, len, txdelay);
}
void port_calibrate(void) { cal_wanted = true; }
uint32_t port_frequency(void) { return freq; }
int32_t port_shift(void) { return shift; }
uint8_t port_mode(void) { return mode; }
bool port_set_frequency(uint32_t hz, int32_t s)
{
    if (hz < 136000000u || (hz > 174000000u && hz < 400000000u) || hz > 470000000u)
        return false;
    freq = hz;
    shift = s;
    return true;
}
void port_set_mode(uint8_t m)
{
    if (m != mode)
        demod_init(&demod, m == MODE_FSK);
    mode = m;
}
void port_set_power(uint8_t p) { power = p; }
int port_rssi(void) { return -80; }
uint8_t port_level(void) { return demod_level(&demod); }
/* emu.c */
extern int emu_active;
void emu_demod_frame(const uint8_t *frame, unsigned len);
void demod_frame(const uint8_t *frame, unsigned len)
{
    if (emu_active)
        emu_demod_frame(frame, len);
    else
        tnc_received(frame, len);
}

void sim_init(uint32_t f, int m)
{
    freq = f;
    shift = 0;
    mode = (uint8_t)m;
    power = 0xAA;
    out_n = 0;
    sending = false;
    cal_wanted = false;
    tx_allowed = true;
    cal_end = 0;
    now = 0;
    txq_init();
    tnc_init();
    memset(&gen, 0, sizeof gen);
    sent_seen = 0;
    demod_init(&demod, m == MODE_FSK);
}
void sim_allow_tx(int on) { tx_allowed = on != 0; }
uint32_t sim_frequency(void) { return freq; }
int32_t sim_shift(void) { return shift; }
int sim_mode(void) { return mode; }
int sim_power(void) { return power; }
int sim_sending(void) { return sending; }

/* One byte from the host; 0: not taken. */
int sim_input(uint8_t b) { return tnc_input(b); }

/* One millisecond: the main loop and what is on the air. */
void sim_ms(void)
{
    now++;
    tnc_poll(now);
    bool is_fsk = mode == MODE_FSK;
    if (!sending) {
        if (!tx_allowed) {
            while (!txq_empty()) {
                txq_drop();
                tnc_sent(false);
            }
        } else if (cal_wanted || !txq_empty()) {
            unsigned ms = cal_wanted ? 10u : txq_txdelay() * 10u;
            txgen_start(&gen, ms * (is_fsk ? 9600u : 1200u) / 8000u, 2, cal_wanted);
            if (cal_wanted)
                cal_end = now + 15000u;
            mod_init(&mod, is_fsk);
            sending = true;
            bit_left = 0;
            phase = 0;
            sample_bits = (is_fsk ? 9600.0 : 1200.0) / SAMPLE_RATE;
            tnc_transmitting(true);
        }
    }
    if (cal_wanted && sending && now >= cal_end) {
        gen.calibrate = false;
    }
    static double frac;
    frac += SAMPLE_RATE / 1000.0;
    for (; frac >= 1; frac -= 1) {
        double v = 0;
        if (sending) {
            if (bit_left <= 0) {
                int b = mod_next(&mod, &gen);
                if (b < 0) {
                    sending = false;
                    tnc_transmitting(false);
                    if (cal_wanted) {
                        cal_wanted = false;
                        tnc_calibrated();
                    }
                } else {
                    line = b;
                }
                bit_left += 1;
            }
            bit_left -= sample_bits;
            if (is_fsk) {
                v = line ? 150 : -150;
            } else {
                phase += (line ? 2200.0 : 1200.0) / SAMPLE_RATE;
                v = 200 * sin(2 * PI * phase);
            }
        }
        demod_sample(&demod, (uint16_t)(2048 + v));
    }
    tnc_dcd(demod_dcd(&demod));
    while (sent_seen != gen.sent) {
        sent_seen++;
        tnc_sent(true);
    }
}

/* What the transceiver has written since the last call. */
unsigned sim_output(uint8_t *to, unsigned max)
{
    unsigned n = out_n < max ? out_n : max;
    memcpy(to, out, n);
    memmove(out, out + n, out_n - n);
    out_n -= n;
    return n;
}
