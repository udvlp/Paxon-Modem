/* SPDX-License-Identifier: Apache-2.0
 *
 * The radio, see radio.h.
 *
 * Receiving: TIM3 samples the audio at PA4 with 38.4 kHz into a ring, the main loop
 * demodulates. Sending: TIM3 runs with the bits; AFSK switches the tone generator of the
 * BK4829. FSK 9600 lets its two tone generators stand still, half a turn apart, and switches which
 * of them is heard: two levels. The chip takes over new frequencies only when it is switched on, so
 * its PLL cannot be moved with the bits.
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
#include "serial.h"
#include "settings.h"
#include "tnc.h"
#include "usb.h"

#define RING 512u /* power of two: 13 ms */

#define TX_LIMIT_MS  30000u /* data: then the channel gets a pause */
#define TX_PAUSE_MS  1000u
#define FM_LIMIT_MS  180000u
#define CALIBRATE_MS 15000u
#define PTT_MS       10u /* the key bounces */
#define PTT_LOOK_MS  5u  /* looking takes up to a millisecond */
#define CLOCK_MS     1500u
#define CLOCK_UNIT   256 /* of settings.clock, in units of bit_measured: 2 % fit into 16 bits */
#define CLOCK_KEEP   640 /* 0.05 %: smaller changes are not worth writing the flash */

#define VHF_UHF 280000000u

radio_stats_t radio_stats;

static demod_t demod;
static txgen_t gen;
static mod_t mod;

static uint16_t ring[RING];
static volatile uint32_t ring_w;
static uint32_t ring_r;

/* ---- the bit interrupt while sending ---- */
enum { ISR_SAMPLE, ISR_AFSK, ISR_FSK };
static volatile uint8_t isr;
static volatile bool tx_done;
static int tx_next; /* the line for the next bit, -1: the end */
static int tx_line; /* the line now */
static uint16_t tone_reg[2], gain_reg[2];
/* FSK: the cycles of a bit, 16.16, and what is left of the last one */
#define FSK_BIT (CPU_HZ / 9600u << 16)
static uint32_t fsk_bit, fsk_frac;
static uint32_t bit_measured; /* the same, 0: not yet; see clock_poll */
/* A change of the line goes through these gains of both generators first, see fsk_change(). */
#define STEPS_MAX 4u
static uint16_t step_reg[2][STEPS_MAX];
static uint8_t steps = 3, step_level[STEPS_MAX] = {20, 50, 80}; /* % of the way */
static uint16_t step_cycles = 625; /* 13 us */
/* REG_71 and REG_72 while the generators turn into place: 90 and 270 degrees, and 25 more, where the
 * modulation is strongest (measured). */
#define TURN_MS 2u
static const uint16_t turn_word[2] = {1291u + 363u, 3u * 1291u + 363u};

/* ---- main loop ---- */
static enum { RX, TX_SETTLE, TX_PA, TX_RAMP, TX_ON } state;
static uint32_t now, state_at, tx_at, pause_at;
static bool pausing, apply, calibrate, calibrating, dcd;
static bool monitor; /* the key that opens the squelch is down */
static bool call;    /* FM: a key for the call tone is down */
static bool calling; /* and the tone is what the transmitter sends */
static bool release; /* FM: sent for too long, first let go of the key */
static bool ptt;     /* the key, free of bounces */
static uint32_t ptt_at, look_at;
static uint32_t sent_seen;
/* of this transmission: the settings may change meanwhile */
static uint8_t tx_mode;
static uint32_t tx_f;
static uint16_t tx_dev;
static int rssi = -160;
static uint32_t rssi_at, squelch_at, battery_at;
static uint16_t battery; /* 10 mV */

/* ---- measurements: commands 0x70 to 0x76 of the host ---- */
#define CAPTURE_SAMPLES (TXQ_SIZE / 3u * 2u) /* 12 bits each: 71 ms */
#define EXTRA_MAX 8u

/* What the host sets. */
static uint32_t test_bit;    /* 0: bit_measured */
static uint8_t test_gain;    /* 0: from the deviation */
static uint8_t test_pattern; /* the line changes every so many bits, 0: the frame */
static uint8_t pattern_at;
static bool pattern_line;
/* Registers of the host: [0] sending, [1] receiving, written after REG_30 starts the chip; [2] and [3]
 * the same before it. What makes up the filters seems to count only from that start on. */
static struct {
    uint8_t n, reg[EXTRA_MAX];
    uint16_t value[EXTRA_MAX];
} extra[4];
static uint8_t *capture; /* the memory of the transmit queue */
static uint32_t capture_n;

/* ---- calibration of the factory ---- */
static uint8_t power_table[2][3][3]; /* VHF, UHF; low, mid, high; three frequencies */
/* UHF, VHF; what opens and closes the squelch: signal (0.5 dB above -160 dBm), noise and glitches, each at
 * the levels 0 to 9 */
enum { SQ_OPEN_RSSI, SQ_CLOSE_RSSI, SQ_OPEN_NOISE, SQ_CLOSE_NOISE, SQ_CLOSE_GLITCH, SQ_OPEN_GLITCH, SQ_VALUES };
static uint8_t squelch_table[2][SQ_VALUES][10];
static uint16_t battery_cal = 2000;
static uint16_t af_gain;
static uint16_t reg_4b; /* as the chip starts */
static bool sound_set;  /* sound_setup has changed registers that the other modes leave alone */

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
    (void)adc_next(); /* the first one is ready with the first interrupt */
    timer_start(ISR_SAMPLE, SAMPLE_CYCLES);
}

static void tx_end_isr(void)
{
    TIM3->CR1 = 0;
    tx_done = true;
}

static uint32_t cycles_now(void)
{
    uint32_t ms, v;
    do {
        ms = ms_ticks;
        v = SysTick->VAL;
    } while (ms != ms_ticks);
    return ms * (CPU_HZ / 1000u) + (CPU_HZ / 1000u - 1u) - v;
}

static int next_line(void)
{
    int line = mod_next(&mod, &gen);
    /* the pattern, as long as the frame would last */
    if (line >= 0 && test_pattern) {
        if (++pattern_at >= test_pattern) {
            pattern_at = 0;
            pattern_line = !pattern_line;
        }
        line = pattern_line;
    }
    return line;
}

/* The chip takes the gains over only 25390 times per second (26 MHz / 1024), at moments nobody knows:
 * a hard change of the line would come up to 0.38 bits too late, every time another part of that.
 * With a ramp in steps of 1/8 bit the chip finds about the value that belongs to its moment. */
static void fsk_change(int line)
{
    for (uint32_t i = 0; i < steps; i++) {
        bk_write_fast(0x70, step_reg[line][i]);
        while (TIM3->CNT < (i + 1u) * step_cycles)
            ;
    }
    bk_write_fast(0x70, gain_reg[line]);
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
    int n = tx_next;
    if (n < 0) {
        tx_end_isr();
        return;
    }
    bool change = n != tx_line;
    tx_line = n;
    if (what == ISR_FSK) {
        uint32_t c = fsk_frac + fsk_bit;
        fsk_frac = c & 0xFFFFu;
        TIM3->ARR = (c >> 16) - 1u; /* of the bit that has just begun */
        if (change)
            fsk_change(n);
    } else if (change) {
        bk_write(0x71, tone_reg[n]);
        bk_write(0x70, gain_reg[n]);
    }
    tx_next = next_line();
}

/* ------------------------------------------------------------- calibration ---- */

static void load_calibration(void)
{
    for (unsigned band = 0; band < 2u; band++)
        for (unsigned i = 0; i < SQ_VALUES; i++)
            flash_read(FLASH_CALIBRATION + 0x60u * band + 0x10u * i, squelch_table[band][i], 10);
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

/* Audio in both directions, keyed by the PTT: no data of the host. */
static bool is_audio(uint8_t mode)
{
    return mode == MODE_FM || mode == MODE_SOUND;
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

static void write_extra(unsigned which)
{
    for (unsigned i = 0; i < extra[which].n; i++)
        bk_write(extra[which].reg[i], extra[which].value[i]);
}

/* The squelch of the chip. It opens when signal, noise and glitches all are on the good side of what the
 * factory has set, as in the original firmware. The level alone says little: the noise at the antenna
 * may be stronger than a good signal elsewhere. */
static void squelch_setup(void)
{
    unsigned level = settings.squelch;
    uint8_t v[SQ_VALUES];
    for (unsigned i = 0; i < SQ_VALUES; i++)
        v[i] = squelch_table[settings.frequency < VHF_UHF][i][level];
    if (v[SQ_OPEN_RSSI] == 0u || v[SQ_OPEN_RSSI] == 0xFFu || v[SQ_CLOSE_RSSI] > v[SQ_OPEN_RSSI] ||
        v[SQ_OPEN_NOISE] == 0u || v[SQ_CLOSE_NOISE] > 127u || v[SQ_OPEN_NOISE] > v[SQ_CLOSE_NOISE] ||
        v[SQ_OPEN_GLITCH] == 0u || v[SQ_CLOSE_GLITCH] == 0u) {
        /* no calibration: something that works */
        v[SQ_OPEN_RSSI] = (uint8_t)(50u + 5u * level);
        v[SQ_CLOSE_RSSI] = (uint8_t)(v[SQ_OPEN_RSSI] - 6u);
        v[SQ_OPEN_NOISE] = (uint8_t)(64u - 4u * level);
        v[SQ_CLOSE_NOISE] = (uint8_t)(v[SQ_OPEN_NOISE] + 5u);
        v[SQ_OPEN_GLITCH] = v[SQ_CLOSE_GLITCH] = (uint8_t)(100u - 9u * level);
    }
    bk_write(0x4D, (uint16_t)(0xA000u | v[SQ_CLOSE_GLITCH]));
    bk_write(0x4E, (uint16_t)(0x6F00u | v[SQ_OPEN_GLITCH])); /* with the delays of the original */
    bk_write(0x4F, (uint16_t)(v[SQ_CLOSE_NOISE] << 8 | v[SQ_OPEN_NOISE]));
    bk_write(0x78, (uint16_t)(v[SQ_OPEN_RSSI] << 8 | v[SQ_CLOSE_RSSI]));
}

static void rx_setup(void)
{
    bool fm = settings.mode == MODE_FM, sound = settings.mode == MODE_SOUND;
    bool fsk = settings.mode == MODE_FSK;
    bool flat = fsk || sound; /* the sound modem gets what was measured with FSK 9600 */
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
    bk_write(0x43, fsk || (sound && !settings.narrow) ? 0x7E2C : bandwidth());
    bk_frequency(settings.frequency / 10u);
    /* FM; compander, VOX and scrambler off */
    bk_modify(0x31, 0x000F, 0);
    bk_write(0x42, 0x6B5A);
    bk_write(0x2A, 0x7400);
    bk_write(0x2F, 0x9890);
    bk_write(0x54, 0x9009);
    bk_write(0x55, 0x31A9);
    /* flat: no high-pass, low-pass and de-emphasis in the audio path */
    bk_write(0x2B, flat ? 0x0700 : 0x0000);
    if (sound_set) {
        bk_write(0x40, 0x3516);
        bk_write(0x19, 0x1041);
        bk_write(0x4B, reg_4b);
        sound_set = false;
    }
    /* AFC only for speech: without a signal it runs away on the noise and comes back too slowly, the
     * first frame after a pause is lost (12 of 12, with AFC off none). */
    bk_modify(0x73, 0x0010, fm ? 0 : 0x0010);
    bk_write(0x3D, 0x2AAB);
    bk_write(0x48, af_gain);
    bk_write(0x47, flat ? 0x6942 : 0x6142);
    /* on */
    bk_write(0x37, 0x9F1F);
    /* flat: a fixed gain of the receiver, its highest. While the chip turns it down after a strong signal
     * has come, up to 25 ms long, each step disturbs a bit. */
    bk_write(0x7E, flat ? 0xB03E : 0x303E);
    if (fm || sound)
        squelch_setup();
    write_extra(3);
    bk_write(0x30, 0);
    bk_write(0x30, 0xBFF1);
    bk_pins(BK_VHF_LNA | BK_UHF_LNA, lna(settings.frequency) | BK_RX_ENABLE);
    write_extra(1);

    demod_init(&demod, fsk);
    state = RX;
    apply = false;
    if (sound) {
        SPEAKER_ON(); /* the modem on the computer decides itself */
    } else if (!fm) {
        sampling_start();
        if (settings.speaker || monitor)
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

/* Two samples in three bytes, the first one in the lower bits. */
static void capture_sample(uint16_t v)
{
    if (!capture || capture_n >= CAPTURE_SAMPLES || !txq_lent())
        return;
    uint8_t *p = capture + capture_n / 2u * 3u;
    if (capture_n++ & 1u) {
        p[1] = (uint8_t)(p[1] | (v & 15u) << 4);
        p[2] = (uint8_t)(v >> 4);
    } else {
        p[0] = (uint8_t)v;
        p[1] = (uint8_t)(v >> 8);
    }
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
    while (n--) {
        uint16_t v = ring[ring_r++ & (RING - 1u)] & 0xFFFu;
        capture_sample(v);
        demod_sample(&demod, v);
    }
    set_dcd(demod_dcd(&demod));
}

void radio_skip(void)
{
    if (ring_w - ring_r > RING)
        ring_r = ring_w;
}

static void squelch(void)
{
    bool on = monitor || settings.squelch == 0 || (bk_read(0x0C) & 2u);
    if (on != dcd) {
        set_dcd(on);
        if (on || settings.mode == MODE_SOUND)
            SPEAKER_ON();
        else
            SPEAKER_OFF();
    }
}

static void measure_battery(void)
{
    bool sampling = isr == ISR_SAMPLE && (TIM3->CR1 & TIM_CR1_CEN);
    battery = (uint16_t)((uint32_t)adc_battery(sampling) * 760u / battery_cal);
}

/* -------------------------------------------------------------------- send ---- */

/* The whole signal stays inside the amateur band. */
static bool in_band(uint32_t f)
{
    return (f >= 144010000u && f <= 145990000u) || (f >= 430010000u && f <= 439990000u);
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
    if (!settings.ctcss || tx_mode != MODE_FM)
        return;
    bk_write(0x51, 0x9040);
    bk_write(0x07, (uint16_t)((ctcss_tones[settings.ctcss - 1u] * 206488u + 50000u) / 100000u));
}

/* The microphone input without pre-emphasis, filters and gain control, for a modem on the computer. The
 * values are those of the BK4819 (quansheng-packet), the gain of the microphone has one bit more here;
 * nobody has measured them with the BK4829. The deviation is logarithmic: 0x100 doubles it. */
static void sound_setup(void)
{
    uint16_t deviation = (uint16_t)(0x562u + 0x20u * settings.sound_level);
    if (settings.narrow)
        deviation = (uint16_t)(deviation - 0x100u);
    bk_write(0x7E, 0xB006);
    bk_write(0x19, 0x9041);
    bk_write(0x4B, reg_4b | 0x0020u);
    bk_write(0x7D, 0xE940u | 63u);
    bk_write(0x40, (uint16_t)(0x3000u | deviation));
    sound_set = true;
}

static void tx_setup(void)
{
    tx_f = tx_frequency();
    tx_mode = settings.mode;
    tx_dev = settings.fsk_dev;
    bool sound = tx_mode == MODE_SOUND;
    timer_stop();
    set_dcd(false);
    SPEAKER_OFF();
    bk_pins(BK_RX_ENABLE | BK_LED_GREEN, 0);
    /* flat: no high-pass, low-pass and pre-emphasis on the way to the transmitter; bits 3 to 5 are not
     * documented, any of them opens a second low-pass at 3 kHz (measured). Then the widest filter.
     * All this counts from REG_30 on. */
    bool fsk = tx_mode == MODE_FSK;
    bk_write(0x2B, fsk || sound ? 0x003F : 0);
    bk_write(0x43, fsk || (sound && !settings.narrow) ? 0x31E8 : bandwidth());
    if (sound)
        sound_setup();
    bk_frequency(tx_f / 10u);
    bk_write(0x47, 0x6042); /* audio off */
    bk_write(0x70, 0);
    bk_write(0x51, 0);
    bk_write(0x50, 0xBB18); /* muted until the first bit */
    bk_write(0x36, 0);
    bk_write(0x37, 0x9D1F);
    bk_write(0x52, 0x028F);
    /* Both tone generators start with REG_30 and turn from there on, heard or not. FSK turns them into place
     * from zero: with the last tone of AFSK left in here they ended up anywhere, and the first frame came
     * with next to no deviation. */
    bk_write(0x71, 0);
    bk_write(0x72, 0);
    write_extra(2);
    bk_write(0x30, 0);
    if (is_audio(tx_mode))
        fm_source(call && !sound);
    else
        bk_write(0x30, 0xC3FA); /* without the microphone */
    write_extra(0);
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

/* The gain that gives this deviation: measured with two radios on 2026-12-24, 12.5 is 20 Hz (estimated
 * from AFSK); it bends, and from 110 on the chip limits. */
static uint32_t fsk_gain(uint32_t a)
{
    static const uint16_t curve[11][2] = {{0, 0},     {45, 5},    {84, 10},   {157, 20},   {229, 30},  {351, 40},
                                          {501, 50},  {645, 60},  {876, 70},  {1452, 90},  {2436, 110}};
    unsigned i = 1;
    while (i < 10u && a > curve[i][0])
        i++;
    uint32_t a0 = curve[i - 1u][0], a1 = curve[i][0], g0 = curve[i - 1u][1], g1 = curve[i][1];
    a = a > a1 ? a1 : a;
    return g0 + ((a - a0) * (g1 - g0) + (a1 - a0) / 2u) / (a1 - a0);
}

/* REG_70 for a level of -100 to 100 % of `a`: bits 15 and 7: both generators on, one of them heard */
static uint16_t fsk_level(uint32_t a, int32_t percent)
{
    uint32_t g = fsk_gain(a * (uint32_t)(percent < 0 ? -percent : percent) / 100u);
    return (uint16_t)(0x8080u | (percent < 0 ? g : g << 8));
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
    tx_line = 0;
    tx_next = next_line();
    if (fsk) {
        uint32_t a = tx_dev * 25u / 4u;
        if (test_gain)
            for (a = 0; a < 2436u && fsk_gain(a) < test_gain; a++)
                ;
        fsk_bit = test_bit ? test_bit : bit_measured ? bit_measured
                : FSK_BIT + (uint32_t)(settings.clock * CLOCK_UNIT);
        fsk_frac = 0;
        gain_reg[0] = fsk_level(a, -100);
        gain_reg[1] = fsk_level(a, 100);
        for (unsigned i = 0; i < steps; i++) {
            step_reg[1][i] = fsk_level(a, 2 * step_level[i] - 100);
            step_reg[0][i] = fsk_level(a, 100 - 2 * step_level[i]);
        }
        bk_write(0x71, turn_word[0]);
        bk_write(0x72, turn_word[1]);
        bk_write(0x70, 0x8080);
        uint32_t from = cycles_now();
        while (cycles_now() - from < TURN_MS * (CPU_HZ / 1000u))
            ;
        bk_write(0x71, 0);
        bk_write(0x72, 0);
        tx_line = tx_next;
        bk_write(0x70, gain_reg[tx_line]);
        bk_write(0x50, 0x3B18);
        timer_start(ISR_FSK, CPU_HZ / 9600u);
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
        if (!is_audio(tx_mode)) {
            tx_bits();
        } else {
            fm_ctcss();
            bk_write(0x50, 0x3B18);
        }
        return;
    default:
        break;
    }
    if (is_audio(tx_mode)) {
        if (now - state_at >= FM_LIMIT_MS) {
            release = true;
        } else if (ptt) {
            if (call != calling && tx_mode == MODE_FM) {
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
    if (txq_put(frame, len, txdelay))
        return true;
    /* The USB holds the host back until there is room, the serial line cannot. */
    if (!serial_is_open())
        return false;
    tnc_sent(false);
    return true;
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
/* The host knows only FM: it sees that for the sound modem, and FM from it does not end the sound modem. */
uint8_t port_mode(void)
{
    return settings.mode == MODE_SOUND ? MODE_FM : settings.mode;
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
    if (mode != port_mode()) {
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

/* The clock of the processor is off by up to 1 %. That of the computer at the USB is good to some
 * 0.001 %: from it comes the length of a bit of FSK 9600. */
static void clock_poll(void)
{
    static uint32_t at, from;
    static uint8_t frame;
    static bool have;
    if (!usb_connected()) {
        have = false;
        return;
    }
    if (now - at < CLOCK_MS)
        return;
    at = now;
    uint8_t f = usb_frame();
    uint32_t begin = cycles_now();
    while (usb_frame() == f) {
        if (cycles_now() - begin > CPU_HZ / 1000u * 3u / 2u) {
            have = false;
            return;
        }
    }
    uint32_t to = cycles_now();
    f = usb_frame();
    uint32_t cycles = to - from;
    uint32_t about = (cycles + CPU_HZ / 2000u) / (CPU_HZ / 1000u);
    /* the counter tells only the last 8 bits */
    uint32_t frames = about + (uint32_t)(int32_t)(int8_t)(uint8_t)((uint8_t)(f - frame) - about);
    if (have && about >= 1000u && about < 10000u) {
        /* cycles per millisecond, 16.16 */
        uint32_t c = (cycles / frames << 16) + (cycles % frames << 16) / frames;
        c = c / 96u * 10u;
        if (c > FSK_BIT / 100u * 98u && c < FSK_BIT / 100u * 102u)
            bit_measured = c;
        /* kept for the serial line, which tells no time */
        int32_t off = (int32_t)(c - FSK_BIT) / CLOCK_UNIT, change = off - settings.clock;
        if (bit_measured == c && (change > CLOCK_KEEP || change < -CLOCK_KEEP)) {
            settings.clock = (int16_t)off;
            settings_changed();
        }
    }
    from = to;
    frame = f;
    have = true;
}

/* ------------------------------------------------------------ measurements ---- */

void radio_capture_stop(void)
{
    capture = NULL;
}

static uint8_t *put_u32(uint8_t *a, uint32_t v)
{
    for (int s = 24; s >= 0; s -= 8)
        *a++ = (uint8_t)(v >> s);
    return a;
}

unsigned port_test(const uint8_t *c, unsigned n, uint8_t *a)
{
    uint8_t *o = a;
    *o++ = c[0];
    switch (c[0]) {
    case 0x70: /* FSK 9600 */
        if (n >= 7u && c[5] <= 127u && state == RX) {
            uint32_t g = (uint32_t)c[1] << 24 | (uint32_t)c[2] << 16 | (uint32_t)c[3] << 8 | c[4];
            if (!g || (g > FSK_BIT / 100u * 95u && g < FSK_BIT / 100u * 105u)) {
                test_bit = g;
                test_gain = c[5];
                test_pattern = c[6];
            }
        }
        o = put_u32(o, test_bit);
        *o++ = test_gain;
        *o++ = test_pattern;
        break;
    case 0x71: { /* registers: which list, see `extra`; then register, value */
        if (n < 2u || c[1] > 3u || (n - 2u) % 3u || (n - 2u) / 3u > EXTRA_MAX || state != RX)
            return 0;
        /* frequency, power amplifier, its switches and the chip itself are not for tests */
        for (unsigned i = 2; i < n; i += 3)
            if (c[i] == 0u || c[i] > 0x7Fu || (c[i] >= 0x30u && c[i] <= 0x3Bu))
                return 0;
        extra[c[1]].n = (uint8_t)((n - 2u) / 3u);
        for (unsigned i = 0; i < extra[c[1]].n; i++) {
            extra[c[1]].reg[i] = c[2u + 3u * i];
            extra[c[1]].value[i] = (uint16_t)(c[3u + 3u * i] << 8 | c[4u + 3u * i]);
        }
        if (c[1] & 1u)
            radio_apply();
        *o++ = c[1];
        *o++ = extra[c[1]].n;
        break;
    }
    case 0x72: /* captures the audio of the receiver from now on */
        capture = state == RX && !is_audio(settings.mode) ? txq_lend() : NULL;
        capture_n = 0;
        *o++ = capture != NULL;
        break;
    case 0x73: { /* reads it, from this byte on */
        if (n < 3u)
            return 0;
        uint32_t at = (uint32_t)c[1] << 8 | c[2], have = capture && txq_lent() ? capture_n / 2u * 3u : 0;
        *o++ = c[1];
        *o++ = c[2];
        for (unsigned i = 0; i < 240u && at < have; i++)
            *o++ = capture[at++];
        break;
    }
    case 0x74: /* the clock */
        o = put_u32(o, bit_measured);
        o = put_u32(o, RCC->CR);
        o = put_u32(o, RCC->CFGR);
        o = put_u32(o, RCC->PLLCFGR);
        break;
    case 0x75: /* the ramp at a change of the line: steps, cycles from one to the next, levels */
        if (n >= 4u && c[1] <= STEPS_MAX && n >= 4u + c[1] && state == RX) {
            uint32_t cycles = (uint32_t)c[2] << 8 | c[3];
            if (c[1] * cycles <= 2500u) { /* the next bit has to be worked out as well */
                steps = c[1];
                step_cycles = (uint16_t)cycles;
                for (unsigned i = 0; i < steps; i++)
                    step_level[i] = c[4u + i] > 100u ? 100u : c[4u + i];
            }
        }
        *o++ = steps;
        *o++ = (uint8_t)(step_cycles >> 8);
        *o++ = (uint8_t)step_cycles;
        for (unsigned i = 0; i < steps; i++)
            *o++ = step_level[i];
        break;
    case 0x76: /* reads registers of the chip */
        if (n < 2u || n > 9u || state != RX)
            return 0;
        for (unsigned i = 1; i < n; i++) {
            uint16_t v = bk_read(c[i] & 0x7Fu);
            *o++ = c[i] & 0x7Fu;
            *o++ = (uint8_t)(v >> 8);
            *o++ = (uint8_t)v;
        }
        break;
    default:
        return 0;
    }
    return (unsigned)(o - a);
}

/* --------------------------------------------------------------- main loop ---- */

void radio_apply(void)
{
    apply = true;
}

void radio_speaker(void)
{
    /* otherwise rx_setup does it */
    if (state != RX || apply || is_audio(settings.mode))
        return;
    if (settings.speaker || monitor)
        SPEAKER_ON();
    else
        SPEAKER_OFF();
}

void radio_monitor(bool on)
{
    if (on == monitor)
        return;
    monitor = on;
    radio_speaker(); /* in FM squelch() does it */
}

void radio_call(bool on)
{
    call = on;
}
bool radio_calling(void)
{
    return calling;
}
bool radio_talking(void)
{
    return state != RX && tx_mode == MODE_FM;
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
    return state == RX && (!dcd || is_audio(settings.mode));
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
    reg_4b = bk_read(0x4B);
    load_calibration();
    rx_setup();
    measure_battery();
}

/* Only where it counts: with data the receiver must not wait for it. */
static void look_at_key(void)
{
    if (!is_audio(state == RX ? settings.mode : tx_mode)) {
        ptt = false;
        return;
    }
    if (now - look_at < PTT_LOOK_MS)
        return;
    look_at = now;
    if (ptt_pressed() == ptt) {
        ptt_at = now;
    } else if (now - ptt_at >= PTT_MS) {
        ptt = !ptt;
        ptt_at = now;
    }
}

void radio_poll(uint32_t ms)
{
    now = ms;
    look_at_key();
    if (state != RX) {
        tx_poll();
        return;
    }
    if (apply)
        rx_setup();
    if (!dcd && txq_empty())
        clock_poll();

    if (ms - rssi_at >= 50u) {
        rssi_at = ms;
        rssi = bk_rssi_dbm();
    }
    bool audio = is_audio(settings.mode);
    if (!audio) {
        demodulate();
    } else if (ms - squelch_at >= 10u) {
        squelch_at = ms;
        squelch();
    }
    bool data = !txq_empty() || calibrate;
    if (ms - battery_at >= 2000u) {
        battery_at = ms;
        measure_battery();
    }

    if (!ptt)
        release = false;
    if (data && (audio || radio_tx_lock())) {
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
        if (ms - pause_at < TX_PAUSE_MS || (dcd && !audio))
            return;
        pausing = false;
    }
    if (data || (audio && ptt && !release && !radio_tx_lock()))
        tx_setup();
}
