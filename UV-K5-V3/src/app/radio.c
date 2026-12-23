/* SPDX-License-Identifier: Apache-2.0
 *
 * The radio, see radio.h.
 *
 * Receiving: TIM3 samples the audio at PA4 with 38.4 kHz into a ring, the main loop
 * demodulates. Sending: TIM3 runs with the bits; AFSK switches the tone generator of the
 * BK4829, FSK 9600 moves its PLL (experimental).
 *
 * Register values and the order of the steps come from App/radio.c, App/driver/bk4829.c and the
 * apps aisrx and kisstnc of https://github.com/armel/uv-k1-k5v3-firmware-custom, Copyright 2023
 * Dual Tachyon, 2025 muzkr, 2026 Armel F4HWN, Johan Denoyer F4WAT and contributors; changed.
 */
#include "radio.h"

#include <stddef.h>
#include <string.h>

#include "bk4829.h"
#include "demod.h"
#include "flash.h"
#include "hw.h"
#include "lcd.h"
#include "mod.h"
#include "py32f071_ll_bus.h"
#include "settings.h"
#include "tnc.h"

#define RING 512u /* power of two: 13 ms */

#define TX_LIMIT_MS  30000u /* data: then the channel gets a pause */
#define TX_PAUSE_MS  1000u
#define FM_LIMIT_MS  180000u
#define CALIBRATE_MS 15000u
#define PTT_MS       10u /* the key bounces */

#define VHF_UHF 280000000u

radio_stats_t radio_stats;

static demod_t demod;
static txgen_t gen;
static mod_t mod;

static uint16_t ring[RING];
static volatile uint32_t ring_w;
static uint32_t ring_r;

/* ---- the bit interrupt while sending ---- */
enum { ISR_SAMPLE, ISR_AFSK, ISR_PLL1, ISR_PLL2 };
static volatile uint8_t isr;
static volatile bool tx_done;
static int tx_next; /* the line for the next bit, -1: the end */
static int tx_line; /* the line now */
static bool tx_half, tx_change;
static uint16_t tone_reg[2], gain_reg[2];
static uint32_t pll[3]; /* low, high, centre; 10 Hz */
static uint16_t pll_high;

/* ---- main loop ---- */
static enum { RX, TX_SETTLE, TX_PA, TX_RAMP, TX_ON } state;
static uint32_t now, state_at, tx_at, pause_at;
static bool pausing, apply, calibrate, calibrating, dcd;
static bool call;    /* FM: the key for the call tone is down */
static bool calling; /* and the tone is what the transmitter sends */
static bool release; /* FM: sent for too long, first let go of the key */
static bool ptt;     /* the key, free of bounces */
static uint32_t ptt_at;
static uint32_t sent_seen;
/* of this transmission: the settings may change meanwhile */
static uint8_t tx_mode;
static uint32_t tx_f;
static uint16_t tx_dev;
static int rssi = -160;
static uint32_t rssi_at, battery_at;
static uint16_t battery; /* 10 mV */

/* ---- calibration of the factory ---- */
static uint8_t power_table[2][3][3]; /* VHF, UHF; low, mid, high; three frequencies */
static uint16_t battery_cal = 2000;
static uint16_t af_gain;

/* ------------------------------------------------------------------- timer ---- */

static void timer_start(uint8_t what, uint32_t cycles)
{
    isr = what;
    TIM3->CR1 = 0;
    TIM3->PSC = 0;
    TIM3->ARR = cycles - 1u;
    TIM3->CNT = 0;
    TIM3->EGR = TIM_EGR_UG;
    TIM3->SR = 0;
    TIM3->DIER = TIM_DIER_UIE;
    TIM3->CR1 = TIM_CR1_CEN;
}

static void timer_stop(void)
{
    TIM3->CR1 = 0;
    TIM3->DIER = 0;
    TIM3->SR = 0;
    __DSB();
    NVIC_ClearPendingIRQ(TIM3_IRQn);
}

static void sampling_start(void)
{
    ring_r = ring_w;
    timer_start(ISR_SAMPLE, CPU_HZ / SAMPLE_RATE);
}

/* The high half stays the same during a transmission (one_page). PLL2 writes it all the same: in
 * case the chip takes the frequency over only then. */
static void set_pll(uint32_t f)
{
    bk_write_fast(0x38, (uint16_t)f);
    if (isr == ISR_PLL2)
        bk_write_fast(0x39, pll_high);
}

static void tx_end_isr(void)
{
    TIM3->CR1 = 0;
    tx_done = true;
}

void TIM3_IRQHandler(void)
{
    TIM3->SR = 0;
    uint32_t what = isr;
    if (what == ISR_SAMPLE) {
        uint32_t w = ring_w;
        ring[w & (RING - 1u)] = adc_next();
        ring_w = w + 1u;
        return;
    }
    /* The line changes first, at the same time after every interrupt; the next bit is worked
     * out behind it. */
    if (what == ISR_PLL1 && tx_half) {
        if (tx_change)
            set_pll(pll[tx_line]);
        tx_half = false;
        tx_next = mod_next(&mod, &gen);
        return;
    }
    int n = tx_next;
    if (n < 0) {
        tx_end_isr();
        return;
    }
    tx_change = n != tx_line;
    tx_line = n;
    if (what == ISR_AFSK) {
        if (tx_change) {
            bk_write(0x71, tone_reg[n]);
            bk_write(0x70, gain_reg[n]);
        }
    } else if (what == ISR_PLL2) {
        if (tx_change)
            set_pll(pll[n]);
    } else {
        if (tx_change)
            set_pll(pll[2]); /* half way */
        tx_half = true;
        return;
    }
    tx_next = mod_next(&mod, &gen);
}

/* ------------------------------------------------------------- calibration ---- */

static void load_calibration(void)
{
    flash_read(FLASH_CALIBRATION + 0xD0u + 2u * 16u, power_table[0], 9);
    flash_read(FLASH_CALIBRATION + 0xD0u + 5u * 16u, power_table[1], 9);
    uint16_t v;
    flash_read(FLASH_CALIBRATION + 0x146u, &v, 2);
    if (v >= 1500u && v <= 3500u)
        battery_cal = v;
    struct {
        int16_t xtal;
        uint16_t a, b;
        uint8_t volume, dac;
    } misc;
    flash_read(FLASH_CALIBRATION + 0x188u, &misc, sizeof misc);
    if (misc.xtal < -1000 || misc.xtal > 1000)
        misc.xtal = 0;
    bk_write(0x3B, (uint16_t)(22656 + misc.xtal));
    af_gain = (uint16_t)((11u << 12) | ((misc.volume < 64u ? misc.volume : 58u) << 4) |
                         (misc.dac < 16u ? misc.dac : 8u));
}

/* The three values of each step rise from nothing to something: neither erased nor blank. */
static bool power_known(uint32_t f)
{
    const uint8_t(*t)[3] = power_table[f >= VHF_UHF];
    for (unsigned k = 0; k < 3u; k++) {
        if (t[0][k] == 0u || t[0][k] == 0xFFu || t[0][k] > t[1][k] || t[1][k] > t[2][k])
            return false;
    }
    return true;
}

/* Bias of the power amplifier. */
static uint8_t power_bias(uint32_t f)
{
    bool uhf = f >= VHF_UHF;
    uint32_t low = uhf ? 400000000u : 137000000u, high = uhf ? 470000000u : 174000000u;
    uint32_t mid = (low + high) / 2u;
    uint8_t p = settings.power;
    const uint8_t *t = power_table[uhf][p < 0x20u ? 0 : p < 0xA0u ? 1 : 2];
    int32_t v;
    if (f <= low)
        v = t[0];
    else if (f >= high)
        v = t[2];
    else if (f <= mid)
        v = t[0] + ((int32_t)t[1] - t[0]) * (int32_t)((f - low) / 1000u) /
                       (int32_t)((mid - low) / 1000u);
    else
        v = t[1] + ((int32_t)t[2] - t[1]) * (int32_t)((f - mid) / 1000u) /
                       (int32_t)((high - mid) / 1000u);
    if (p < 8u)
        v = v * 4 / 25;
    return (uint8_t)v;
}

/* ----------------------------------------------------------------- receive ---- */

static uint32_t tx_frequency(void)
{
    return settings.frequency + (uint32_t)settings.shift;
}

static uint16_t bandwidth(void)
{
    return settings.narrow ? 0x4048 : 0x3028;
}

static uint16_t lna(uint32_t f)
{
    return f < VHF_UHF ? BK_VHF_LNA : BK_UHF_LNA;
}

static void set_dcd(bool on)
{
    if (on == dcd)
        return;
    dcd = on;
    bk_pins(on ? 0 : BK_LED_GREEN, on ? BK_LED_GREEN : 0);
    tnc_dcd(on);
}

static void rx_setup(void)
{
    bool fm = settings.mode == MODE_FM, fsk = settings.mode == MODE_FSK;
    timer_stop();
    set_dcd(false); /* tells the host too: what it was about is gone */
    SPEAKER_OFF();
    bk_pins(BK_LED_GREEN | BK_LED_RED | BK_PA_ENABLE, 0);
    bk_write(0x36, 0x0088); /* bias 0 */
    bk_write(0x70, 0);      /* no tone */
    bk_write(0x50, 0x3B18);
    bk_write(0x51, 0);
    bk_write(0x24, 0); /* no DTMF decoder */
    bk_write(0x3F, 0); /* no interrupts */
    bk_write(0x7D, 0xE940u | 32u); /* microphone */
    bk_write(0x43, fsk ? 0x7E2C : bandwidth());
    bk_frequency(settings.frequency / 10u);
    /* FM; compander, VOX and scrambler off */
    bk_modify(0x31, 0x000F, 0);
    bk_write(0x42, 0x6B5A);
    bk_write(0x2A, 0x7400);
    bk_write(0x2F, 0x9890);
    bk_write(0x54, 0x9009);
    bk_write(0x55, 0x31A9);
    /* FSK: no high-pass, low-pass and de-emphasis in the audio path, no AFC */
    bk_write(0x2B, fsk ? 0x0700 : 0x0000);
    bk_modify(0x73, 0x0010, fsk ? 0x0010 : 0);
    bk_write(0x3D, 0x2AAB);
    bk_write(0x48, af_gain);
    bk_write(0x47, fsk ? 0x6942 : 0x6142);
    /* on */
    bk_write(0x37, 0x9F1F);
    bk_write(0x30, 0);
    bk_write(0x30, 0xBFF1);
    bk_pins(BK_VHF_LNA | BK_UHF_LNA, lna(settings.frequency) | BK_RX_ENABLE);

    demod_init(&demod, fsk);
    state = RX;
    apply = false;
    if (!fm) {
        sampling_start();
        if (settings.speaker)
            SPEAKER_ON();
    }
}

void demod_frame(const uint8_t *f, unsigned len)
{
    radio_stats.received++;
    char *o = radio_stats.calls;
    for (unsigned a = 0; a < 2u; a++) {
        const uint8_t *c = f + (a ? 0 : 7);
        for (unsigned i = 0; i < 6u; i++) {
            char ch = (char)(c[i] >> 1);
            if (ch > ' ' && ch <= '~')
                *o++ = ch;
        }
        unsigned ssid = (c[6] >> 1) & 15u;
        if (ssid) {
            *o++ = '-';
            o = put_num(o, (int32_t)ssid, 1, 0);
        }
        if (!a)
            *o++ = '>';
    }
    *o = 0;
    tnc_received(f, len);
}

static void demodulate(void)
{
    uint32_t n = ring_w - ring_r;
    if (n > RING) {
        radio_stats.overruns++;
        ring_r = ring_w;
        return;
    }
    if (n > 128u)
        n = 128u;
    while (n--)
        demod_sample(&demod, ring[ring_r++ & (RING - 1u)] & 0xFFFu);
    set_dcd(demod_dcd(&demod));
}

void radio_skip(void)
{
    if (ring_w - ring_r > RING)
        ring_r = ring_w;
}

static void squelch(void)
{
    int open = -128 + 4 * settings.squelch;
    bool on = settings.squelch == 0 || rssi >= open || (dcd && rssi >= open - 3);
    if (on != dcd) {
        set_dcd(on);
        if (on)
            SPEAKER_ON();
        else
            SPEAKER_OFF();
    }
}

static void measure_battery(void)
{
    bool sampling = state == RX && settings.mode != MODE_FM;
    if (sampling)
        timer_stop();
    battery = (uint16_t)((uint32_t)adc_battery() * 760u / battery_cal);
    if (sampling)
        timer_start(ISR_SAMPLE, CPU_HZ / SAMPLE_RATE);
}

/* -------------------------------------------------------------------- send ---- */

/* The whole signal stays inside the amateur band. */
static bool in_band(uint32_t f)
{
    return (f >= 144010000u && f <= 145990000u) || (f >= 430010000u && f <= 439990000u);
}

/* FSK moves the PLL with two registers of 16 bits. Where both frequencies do not share the high
 * one, every change would lead over a frequency 655 kHz away. */
static bool one_page(uint32_t f, uint32_t dev)
{
    f /= 10u;
    return (f - dev) >> 16 == (f + dev) >> 16;
}

const char *radio_tx_lock(void)
{
    uint32_t f = tx_frequency();
    if (!in_band(f))
        return "BAND";
    if (!power_known(f))
        return "CALIBR.";
    if (battery < 630u)
        return "LOW BATT.";
    if (battery > 890u)
        return "VOLTAGE";
    if (settings.mode == MODE_FSK && settings.fsk_tx == FSK_TX_OFF)
        return "9600";
    if (settings.mode == MODE_FSK && !one_page(f, settings.fsk_dev))
        return "9600 FREQ";
    return NULL;
}

/* FM: the microphone or the tone generator, still muted. */
static void fm_source(bool tone)
{
    calling = tone;
    bk_write(0x50, 0xBB18);
    bk_write(0x71, 18068); /* 1750 Hz * 10.32444 */
    bk_write(0x70, tone ? 0xC200 : 0);
    bk_write(0x30, tone ? 0xC3FA : 0xC1FE);
}

/* CTCSS below the speech. */
static void fm_ctcss(void)
{
    if (!settings.ctcss)
        return;
    bk_write(0x51, 0x9040);
    bk_write(0x07, (uint16_t)((ctcss_tones[settings.ctcss - 1u] * 206488u + 50000u) / 100000u));
}

static void tx_setup(void)
{
    tx_f = tx_frequency();
    tx_mode = settings.mode;
    tx_dev = settings.fsk_dev;
    bool fm = tx_mode == MODE_FM;
    timer_stop();
    set_dcd(false);
    SPEAKER_OFF();
    bk_pins(BK_RX_ENABLE | BK_LED_GREEN, 0);
    bk_write(0x2B, 0);
    bk_write(0x43, tx_mode == MODE_FSK ? 0x3028 : bandwidth());
    bk_frequency(tx_f / 10u);
    bk_write(0x47, 0x6042); /* audio off */
    bk_write(0x70, 0);
    bk_write(0x51, 0);
    bk_write(0x50, 0xBB18); /* muted until the first bit */
    bk_write(0x36, 0);
    bk_write(0x37, 0x9D1F);
    bk_write(0x52, 0x028F);
    bk_write(0x30, 0);
    if (fm)
        fm_source(call);
    else
        bk_write(0x30, 0xC3FA); /* without the microphone */
    state = TX_SETTLE;
    state_at = tx_at = now;
    tnc_transmitting(true);
}

static uint8_t twisted(uint8_t level, int8_t db)
{
    /* 64 * 10^(dB / 20), -6 to 6 dB */
    static const uint8_t factor[13] = {32, 36, 40, 45, 51, 57, 64, 72, 81, 90, 101, 114, 128};
    uint32_t v = ((uint32_t)level * factor[db + 6] + 32u) / 64u;
    return (uint8_t)(v > 127u ? 127u : v);
}

static void tx_bits(void)
{
    bool fsk = tx_mode == MODE_FSK;
    calibrating = calibrate;
    calibrate = false;
    /* the time so far counts for TXDELAY */
    uint32_t delay = calibrating || txq_empty() ? 0 : txq_txdelay() * 10u;
    uint32_t used = now - tx_at;
    uint32_t flags = delay > used ? (delay - used) * (fsk ? 9600u : 1200u) / 8000u : 0;
    uint32_t least = fsk ? 12u : 4u;
    txgen_start(&gen, flags > least ? flags : least, fsk ? 4 : 2, calibrating);
    mod_init(&mod, fsk);
    tx_done = false;
    tx_half = tx_change = false;
    tx_line = 0;
    tx_next = mod_next(&mod, &gen);
    if (fsk) {
        uint32_t f = tx_f / 10u;
        pll[0] = f - tx_dev;
        pll[1] = f + tx_dev;
        pll[2] = f;
        pll_high = (uint16_t)(f >> 16);
        bool two = settings.fsk_tx == FSK_TX_PLL1;
        isr = two ? ISR_PLL1 : ISR_PLL2;
        set_pll(pll[0]);
        timer_start(two ? ISR_PLL1 : ISR_PLL2, CPU_HZ / (two ? 19200u : 9600u));
    } else {
        uint8_t high = twisted(settings.afsk_level, settings.twist);
        /* Hz * 10.32444 */
        tone_reg[0] = 12389;
        tone_reg[1] = 22714;
        gain_reg[0] = (uint16_t)(0x8000u | ((uint32_t)settings.afsk_level << 8));
        gain_reg[1] = (uint16_t)(0x8000u | ((uint32_t)high << 8));
        bk_write(0x71, tone_reg[0]);
        bk_write(0x70, gain_reg[0]);
        bk_write(0x50, 0x3B18);
        timer_start(ISR_AFSK, CPU_HZ / 1200u);
    }
}

/* Reports the frames that have left. */
static void count_sent(void)
{
    uint32_t n = gen.sent;
    while (sent_seen != n) {
        sent_seen++;
        radio_stats.sent++;
        tnc_sent(true);
    }
}

static void tx_poll(void)
{
    switch (state) {
    case TX_SETTLE:
        if (now - state_at < 11u)
            return;
        bk_pins(BK_VHF_LNA | BK_UHF_LNA, lna(tx_f) | BK_PA_ENABLE | BK_LED_RED);
        state = TX_PA;
        state_at = now;
        return;
    case TX_PA:
        if (now - state_at < 5u)
            return;
        bk_write(0x36, (uint16_t)((power_bias(tx_f) << 8) | 0x80u | (tx_f < VHF_UHF ? 0x08u : 0x22u)));
        state = TX_RAMP;
        state_at = now;
        return;
    case TX_RAMP:
        if (now - state_at < 10u)
            return;
        state = TX_ON;
        state_at = now;
        if (tx_mode != MODE_FM) {
            tx_bits();
        } else {
            fm_ctcss();
            bk_write(0x50, 0x3B18);
        }
        return;
    default:
        break;
    }
    if (tx_mode == MODE_FM) {
        if (now - state_at >= FM_LIMIT_MS) {
            release = true;
        } else if (call || ptt) {
            if (call != calling) {
                fm_source(call);
                bk_write(0x50, 0x3B18);
            }
            return;
        }
        calling = false;
    } else {
        if (calibrating && now - state_at >= CALIBRATE_MS)
            gen.calibrate = false;
        if (now - state_at >= TX_LIMIT_MS && !gen.stop) {
            gen.stop = true;
            pausing = true;
        }
        if (!tx_done) {
            count_sent();
            return;
        }
        count_sent();
        pause_at = now;
    }
    bk_write(0x50, 0xBB18);
    rx_setup();
    tnc_transmitting(false);
    if (calibrating) {
        calibrating = false;
        tnc_calibrated();
    }
}

/* ------------------------------------------------------------------- ports ---- */

bool port_send(const uint8_t *frame, unsigned len, uint8_t txdelay)
{
    return txq_put(frame, len, txdelay);
}

void port_calibrate(void)
{
    if (!calibrating)
        calibrate = true;
}

uint32_t port_frequency(void)
{
    return settings.frequency;
}
int32_t port_shift(void)
{
    return settings.shift;
}
uint8_t port_mode(void)
{
    return settings.mode;
}

bool port_set_frequency(uint32_t hz, int32_t shift)
{
    if (!frequency_ok(hz) || shift < -50000000 || shift > 50000000)
        return false;
    if (shift != settings.shift) { /* does not concern the receiver */
        settings.shift = shift;
        settings_changed();
    }
    if (hz != settings.frequency) {
        settings.frequency = hz;
        settings_changed();
        radio_apply();
    }
    return true;
}

void port_set_mode(uint8_t mode)
{
    if (mode != settings.mode) {
        settings.mode = mode;
        settings_changed();
        radio_apply();
    }
}

void port_set_power(uint8_t power)
{
    if (power != settings.power) {
        settings.power = power;
        settings_changed();
    }
}

int port_rssi(void)
{
    return rssi;
}
uint8_t port_level(void)
{
    return demod_level(&demod);
}

/* --------------------------------------------------------------- main loop ---- */

void radio_apply(void)
{
    apply = true;
}

void radio_speaker(void)
{
    /* otherwise rx_setup does it */
    if (state != RX || apply || settings.mode == MODE_FM)
        return;
    if (settings.speaker)
        SPEAKER_ON();
    else
        SPEAKER_OFF();
}

void radio_call(bool on)
{
    call = on;
}
bool radio_calling(void)
{
    return calling;
}

bool radio_sending(void)
{
    return state != RX;
}
bool radio_dcd(void)
{
    return dcd;
}
bool radio_idle(void)
{
    /* in FM nothing is sampled: an open squelch does not matter */
    return state == RX && (!dcd || settings.mode == MODE_FM);
}
int radio_rssi(void)
{
    return rssi;
}
unsigned radio_battery(void)
{
    return battery;
}

void radio_init(void)
{
    LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_TIM3);
    NVIC_SetPriority(TIM3_IRQn, 0);
    NVIC_EnableIRQ(TIM3_IRQn);
    txq_init();
    bk_init();
    load_calibration();
    rx_setup();
    measure_battery();
}

void radio_poll(uint32_t ms)
{
    now = ms;
    if (PTT_PRESSED() == ptt) {
        ptt_at = ms;
    } else if (ms - ptt_at >= PTT_MS) {
        ptt = !ptt;
        ptt_at = ms;
    }
    if (state != RX) {
        tx_poll();
        return;
    }
    if (apply)
        rx_setup();

    if (ms - rssi_at >= 50u) {
        rssi_at = ms;
        rssi = bk_rssi_dbm();
        if (settings.mode == MODE_FM)
            squelch();
    }
    if (settings.mode != MODE_FM)
        demodulate();
    bool fm = settings.mode == MODE_FM;
    bool data = !txq_empty() || calibrate;
    /* Measuring stops the sampling for a moment, so not during a signal; but the transmitter
     * never relies on an old value. In FM nothing is sampled. */
    if ((!dcd || fm || (data && !pausing)) && ms - battery_at >= 2000u) {
        battery_at = ms;
        measure_battery();
    }

    bool key = ptt || call;
    if (!key)
        release = false;
    if (data && (fm || radio_tx_lock())) {
        /* the host must not wait for them */
        while (!txq_empty()) {
            txq_drop();
            tnc_sent(false);
        }
        if (calibrate) {
            calibrate = false;
            tnc_calibrated();
        }
        return;
    }
    if (pausing) {
        /* The host looked at the channel before the pause; somebody else may have it now. */
        if (ms - pause_at < TX_PAUSE_MS || (dcd && !fm))
            return;
        pausing = false;
    }
    if (data || (fm && key && !release && !radio_tx_lock()))
        tx_setup();
}
