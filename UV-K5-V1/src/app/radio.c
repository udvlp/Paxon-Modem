/* SPDX-License-Identifier: Apache-2.0
 *
 * The radio, see radio.h.
 *
 * The audio of the receiver does not reach the processor of this transceiver. So the FSK modem in
 * the BK4819 decides about the bits (it knows the tones of Bell 202) and the main loop fetches them
 * from its FIFO; HDLC is done here. Its bit clock runs free after a sync word that noise may have
 * brought, so by default it samples twice per bit: one of the two streams has the samples away
 * from the edges (as long as the clocks do not drift apart too far during a frame). What the chip
 * decides wrongly nobody notices here, so blocks of FX.25 help: they bring check bytes along.
 * Sending: the interrupt runs with the bits and switches the tone generator.
 *
 * Register values and the order of the steps come from src/tx.c, src/radio.c and src/aprs.c of
 * https://github.com/nsnw/uv-k5-aprs, Copyright 2023 Dual Tachyon, 2026 Andy Smith VE6LY; the set-up
 * of the receiver for Bell 202 from app/aprs_minimal.c of
 * https://github.com/bcanata/uv-k5-firmware-ta1js, the doubled samples from
 * https://github.com/MegaTheLEGEND/Open-UV5R-Mini, the flat audio path from packet.h of
 * https://github.com/M0LTE/quansheng-packet; changed. See NOTICE.
 */
#include "radio.h"

#include <stddef.h>
#include <string.h>

#include "bk4819.h"
#include "eeprom.h"
#include "fx25.h"
#include "hdlc.h"
#include "hw.h"
#include "lcd.h"
#include "mod.h"
#include "settings.h"
#include "tnc.h"

#define TX_LIMIT_MS  30000u /* data: then the channel gets a pause */
#define TX_PAUSE_MS  1000u
#define FM_LIMIT_MS  180000u
#define CALIBRATE_MS 15000u
#define PTT_MS       10u /* the key bounces */
#define PTT_LOOK_MS  5u  /* looking takes up to a millisecond */

#define VHF_UHF 280000000u

/* ---- the FSK modem of the chip ---- */
#define FSK_SYNC   0x0002u /* interrupts, REG_3F and REG_02 */
#define FSK_FULL   0x1000u
#define FSK_END    0x2000u
#define FULL_WORDS 4u /* in the FIFO: the interrupt; */
#define FIFO_WORDS 8u /* it holds no more */
/* The chip ends a window when its counter of the words reaches the length, which takes at most WINDOW of them:
 * 6.8 or 13.6 s. Then the frame on the air is lost. But it looks for the very number: the counter starts over
 * at WINDOW, and a length that it has passed already ends nothing. So the length changes in time between the
 * two halves, and the window lasts as long as there is something to hear. Measured with a BK4829. */
#define WINDOW     1024u
#define CHANGE     88u /* words after the length has been passed: neither too early nor too late */
#define AGAIN_MS   5u    /* the next words take longer, even when this loop was late by 20 ms */
#define SILENCE_MS 120u  /* no words: it has stopped, although the window is not over */
/* A new window begins, with nothing on the air, before the old one ends in the middle of a frame. */
#define OLD_2X_MS  2000u
/* With one sample per bit a sync word from noise is worth nothing: soon wait for the next. */
#define OLD_1X_MS  300u
#define SAME       8u /* samples: the other stream has the same frame as well */

radio_stats_t radio_stats;

static txgen_t gen;
static mod_t mod;

/* ---- receiver ---- */
static hdlc_rx_t rx[2]; /* with one sample per bit only the first */
static fx25_rx_t fx[2];
static struct {
    enum { NO_BLOCK, BLOCK, CORRECTING } state;
    uint32_t from, to; /* samples */
} block[2]; /* complete ones of FX.25 */
static uint8_t level_before[2];
static bool twice, synced;
static uint8_t stream;     /* the next sample goes there */
static uint32_t samples;
static uint32_t words;     /* of this window */
static uint32_t length;    /* where it ends: WINDOW or half of it */
static uint32_t sync_at, word_at, quiet_at, irq_at;
static uint32_t same_at;   /* the last good frame, in samples, */
static uint16_t same_len, same_fcs;

/* ---- the bit interrupt while sending ---- */
static volatile bool tx_done;
static int tx_next; /* the line for the next bit, -1: the end */
static int tx_line; /* the line now */
static uint16_t tone_reg[2], gain_reg[2];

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
static int rssi = -160;
static uint32_t rssi_at, squelch_at, battery_at;
static uint16_t battery; /* 10 mV */

/* ---- calibration of the factory ---- */
static uint8_t power_table[2][3][3]; /* VHF, UHF; low, mid, high; three frequencies */
/* UHF, VHF; what opens and closes the squelch: signal (0.5 dB above -160 dBm), noise and glitches, each at
 * the levels 0 to 9 */
enum { SQ_OPEN_RSSI, SQ_CLOSE_RSSI, SQ_OPEN_NOISE, SQ_CLOSE_NOISE, SQ_CLOSE_GLITCH, SQ_OPEN_GLITCH, SQ_VALUES };
static uint8_t squelch_table[2][SQ_VALUES][10];
static uint16_t battery_cal = 2000;
static uint16_t af_gain;

/* ---- what the chip has in these registers after a reset ---- */
static uint16_t reg_40, reg_7e;

static void bit_isr(void)
{
    /* The tone changes first, at the same time after every interrupt; the next bit is worked out
     * behind it. */
    int n = tx_next;
    if (n < 0) {
        tx_done = true;
        return;
    }
    if (n != tx_line) {
        bk_write(0x71, tone_reg[n]);
        bk_write(0x70, gain_reg[n]);
        tx_line = n;
    }
    tx_next = mod_next(&mod, &gen);
}

/* ------------------------------------------------------------- calibration ---- */

static void load_calibration(void)
{
    for (unsigned band = 0; band < 2u; band++)
        for (unsigned i = 0; i < SQ_VALUES; i++)
            eeprom_read(EEPROM_CALIBRATION + 0x60u * band + 0x10u * i, squelch_table[band][i], 10);
    eeprom_read(EEPROM_CALIBRATION + 0xD0u + 2u * 16u, power_table[0], 9);
    eeprom_read(EEPROM_CALIBRATION + 0xD0u + 5u * 16u, power_table[1], 9);
    uint16_t v;
    eeprom_read(EEPROM_CALIBRATION + 0x146u, &v, 2);
    if (v >= 1500u && v <= 3500u)
        battery_cal = v;
    struct {
        int16_t xtal;
        uint16_t a, b;
        uint8_t volume, dac;
    } misc;
    eeprom_read(EEPROM_CALIBRATION + 0x188u, &misc, sizeof misc);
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
    return settings.narrow ? 0x3448 : 0x3428;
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

static void fsk_length(uint32_t n)
{
    length = n;
    n = 2u * n - 1u; /* bytes */
    bk_write(0x5D, (uint16_t)((n & 0xFFu) << 8 | n >> 8 << 5));
}

/* Waits for the next sync word. */
static void fsk_arm(void)
{
    uint16_t sync = twice ? 0 : 0x0068; /* sync word of 2 or 4 bytes */
    hdlc_rx_init(&rx[0]);
    hdlc_rx_init(&rx[1]);
    fx25_rx_init(&fx[0]);
    fx25_rx_init(&fx[1]);
    stream = 0;
    synced = false;
    words = 0;
    fsk_length(WINDOW);
    bk_write(0x59, 0x4000u | sync); /* FIFO empty */
    bk_write(0x59, 0x1000u | sync);
}

/* The sync word is a flag, up to its last bit: a frame may begin right behind it. */
static void fsk_synced(void)
{
    uint16_t which = bk_read(0x0B) & 0x00C0u; /* found inverted, found as it is */
    for (unsigned k = 0; which != 0u && which != 0x00C0u && k < 2u; k++) {
        for (unsigned i = 0; i < 8u; i++)
            hdlc_rx_bit(&rx[k], (0x7Eu >> i) & 1u);
        level_before[k] = which == 0x0080u;
    }
    synced = true;
    sync_at = word_at = quiet_at = now;
}

static void fsk_start(void)
{
    twice = settings.afsk_rx == AFSK_RX_2X;
    block[0].state = block[1].state = NO_BLOCK;
    if (twice) {
        bk_write(0x70, 0x80E0);
        bk_write(0x71, 22714); /* 2200 Hz */
        bk_write(0x72, 24778); /* 2400 samples */
        /* RX mode for 1200 and 2200 Hz, gain 3, on */
        bk_write(0x58, (1u << 13) | (7u << 10) | (3u << 8) | (3u << 6) | (1u << 1) | 1u);
        /* Flags after NRZI: seven bits the same, one bit the other. */
        bk_write(0x5A, 0xFFFC);
        bk_write(0x5B, 0xFFFC);
    } else {
        bk_write(0x72, 0x3065); /* 1200 samples */
        bk_write(0x58, 0x33C3);
        bk_write(0x5A, 0xFEFE);
        bk_write(0x5B, 0xFEFE);
    }
    bk_write(0x5C, 0xAA30); /* no CRC */
    bk_write(0x5E, (64u << 3) | FULL_WORDS);
    bk_write(0x3F, FSK_SYNC | FSK_FULL | FSK_END);
    fsk_arm();
}

static void frame_received(const uint8_t *f, unsigned len)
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

/* A good frame that ended at sample `at`, unless it is the one that came since `from`. */
static void fsk_frame(const uint8_t *f, unsigned len, uint32_t from, uint32_t at)
{
    uint16_t fcs = (uint16_t)(f[len] | (f[len + 1u] << 8));
    bool same = len == same_len && fcs == same_fcs && samples - same_at <= samples - from;
    same_at = at;
    same_len = (uint16_t)len;
    same_fcs = fcs;
    if (!same)
        frame_received(f, len);
}

static void fsk_sample(unsigned level)
{
    unsigned k = stream;
    if (twice)
        stream ^= 1u;
    samples++;
    unsigned bit = level == level_before[k];
    level_before[k] = (uint8_t)level;
    unsigned len = hdlc_rx_bit(&rx[k], bit);
    if (len)
        fsk_frame(rx[k].buf, len, samples - SAME, samples);
    unsigned size = fx25_rx_bit(&fx[k], bit);
    if (size) {
        block[k].state = BLOCK;
        block[k].from = samples - (twice ? 2u * size : size);
        block[k].to = samples;
    }
}

/* One step of the correction, or the decision that a block needs none. */
static void fsk_correct(void)
{
    unsigned k = block[0].state == CORRECTING || block[1].state != CORRECTING ? 0 : 1;
    if (block[k].state == NO_BLOCK)
        k ^= 1u;
    if (block[k].state == NO_BLOCK)
        return;
    if (block[k].state == BLOCK) {
        /* a frame that came since the block began was the one in it */
        if (same_len && samples - same_at <= samples - block[k].from) {
            block[k].state = NO_BLOCK;
            return;
        }
        fx25_begin(&fx[k]);
        block[k].state = CORRECTING;
    }
    int len = fx25_step();
    if (len < 0)
        return;
    block[k].state = NO_BLOCK;
    if (len)
        fsk_frame(fx25_frame(), (unsigned)len, block[k].from, block[k].to);
}

static void fsk_words(unsigned n)
{
    while (n--) {
        /* the low byte first, of each the high bit */
        uint16_t w = bk_read(0x5F);
        words++;
        for (unsigned i = 0; i < 16u; i++)
            fsk_sample((w >> (i < 8u ? 7u - i : 23u - i)) & 1u);
    }
    word_at = now;
    uint32_t at = words % WINDOW;
    if (length == WINDOW && at >= WINDOW / 2u + CHANGE)
        fsk_length(WINDOW / 2u);
    else if (length != WINDOW && at >= CHANGE && at < WINDOW / 2u)
        fsk_length(WINDOW);
}

/* What is left in the FIFO at the end. */
static void fsk_rest(void)
{
    uint32_t n = (length - words) % WINDOW;
    fsk_words(n < FIFO_WORDS ? n : FIFO_WORDS);
}

static void fsk_poll(void)
{
    fsk_correct();
    if (now == irq_at) /* once per ms is enough */
        return;
    irq_at = now;
    for (unsigned k = 0; k < 3u && (bk_read(0x0C) & 1u); k++) {
        bk_write(0x02, 0);
        uint16_t what = bk_read(0x02);
        if (what & FSK_SYNC)
            fsk_synced();
        /* Now and then the chip tells of the same words again, probably because they still lay there when the
         * interrupt was cleared: four that are none would spoil the frame. */
        if ((what & FSK_FULL) && (words == 0u || now - word_at >= AGAIN_MS)) {
            fsk_words(FULL_WORDS);
            bk_write(0x02, 0);
            what |= bk_read(0x02) & FSK_END;
        }
        if (what & FSK_END) {
            fsk_rest();
            fsk_arm();
        }
    }
    if (synced && now - word_at >= SILENCE_MS) {
        fsk_words(FIFO_WORDS); /* the end of the frame may be in there */
        fsk_arm();
    }
    bool busy = hdlc_rx_busy(&rx[0]) || (twice && hdlc_rx_busy(&rx[1])) ||
                fx25_rx_busy(&fx[0]) || fx25_rx_busy(&fx[1]) ||
                block[0].state != NO_BLOCK || block[1].state != NO_BLOCK;
    if (busy)
        quiet_at = now;
    set_dcd(busy);
    uint32_t old = twice ? OLD_2X_MS : OLD_1X_MS;
    if (synced && now - sync_at >= old && now - quiet_at >= OLD_1X_MS)
        fsk_arm();
}

/* Audio in both directions, keyed by the PTT: no data of the host. */
static bool is_audio(uint8_t mode)
{
    return mode == MODE_FM || mode == MODE_SOUND;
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
    bool audio = is_audio(settings.mode), flat = settings.mode == MODE_SOUND;
    bit_clock(NULL);
    set_dcd(false); /* tells the host too: what it was about is gone */
    SPEAKER_OFF();
    bk_pins(BK_LED_GREEN | BK_LED_RED | BK_PA_ENABLE, 0);
    bk_write(0x36, 0x0088); /* bias 0 */
    bk_write(0x70, 0);      /* no tone */
    bk_write(0x50, 0x3B20);
    bk_write(0x51, 0);
    bk_write(0x3F, 0); /* no interrupts */
    bk_write(0x58, 0); /* no FSK */
    bk_write(0x59, 0);
    bk_write(0x7D, 0xE940u | 16u); /* microphone */
    bk_write(0x43, bandwidth());
    bk_frequency(settings.frequency / 10u);
    /* FM; compander, VOX and scrambler off */
    bk_modify(0x31, 0x000E, 0);
    /* AFC not with data: in the BK4829 of the V3 it runs away on the noise without a signal and comes back too
     * slowly, the first frame after a pause is lost. Not measured with the BK4819. */
    bk_modify(0x73, 0x0010, audio ? 0 : 0x0010);
    /* flat: no filters, no de-emphasis and no DC filter; the rest is for sending */
    bk_write(0x2B, flat ? 0x0707 : 0);
    bk_write(0x7E, (uint16_t)(flat ? reg_7e & ~0x003Fu : reg_7e));
    bk_write(0x40, reg_40);
    bk_write(0x19, 0x1041);
    bk_modify(0x4B, 0x0020, 0);
    bk_write(0x3D, 0x2AAB);
    bk_write(0x48, (uint16_t)(flat ? af_gain | 15u : af_gain));
    bk_write(0x47, flat ? 0x6140 : 0x6142);
    if (audio)
        squelch_setup();
    /* on */
    bk_write(0x37, 0x1F0F);
    bk_write(0x30, 0);
    bk_write(0x30, 0xBFF1);
    bk_pins(BK_VHF_LNA | BK_UHF_LNA, lna(settings.frequency) | BK_RX_ENABLE);

    state = RX;
    apply = false;
    if (!audio) {
        fsk_start();
        if (settings.speaker || monitor)
            SPEAKER_ON();
    }
}

static void squelch(void)
{
    bool on = monitor || settings.squelch == 0 || (bk_read(0x0C) & 2u);
    set_dcd(on);
    /* a modem on the computer decides itself */
    if (on || settings.mode == MODE_SOUND)
        SPEAKER_ON();
    else
        SPEAKER_OFF();
}

static void measure_battery(void)
{
    battery = (uint16_t)((uint32_t)adc_battery() * 760u / battery_cal);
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

/* The source of the audio changes while it is muted. */
static void mute(bool on)
{
    bk_write(0x50, on ? 0xBB20 : 0x3B20);
}

/* The tone generator instead of the microphone. */
static void tone_source(uint16_t frequency, uint16_t gain)
{
    bk_write(0x71, frequency);
    bk_write(0x70, gain);
    bk_write(0x30, 0xC3FA);
}

/* FM: the microphone or the call tone, still muted. */
static void fm_source(bool tone)
{
    calling = tone;
    mute(true);
    if (tone) {
        tone_source(18068, 0xC200); /* 1750 Hz * 10.32444 */
    } else {
        bk_write(0x70, 0);
        bk_write(0x30, 0xC1FE);
    }
}

/* CTCSS below the speech. */
static void fm_ctcss(void)
{
    if (!settings.ctcss || tx_mode != MODE_FM)
        return;
    bk_write(0x51, 0x904A);
    bk_write(0x07, (uint16_t)((ctcss_tones[settings.ctcss - 1u] * 206488u + 50000u) / 100000u));
}

static void tx_setup(void)
{
    tx_f = tx_frequency();
    tx_mode = settings.mode;
    bool flat = tx_mode == MODE_SOUND;
    set_dcd(false);
    SPEAKER_OFF();
    bk_write(0x3F, 0);
    bk_write(0x59, 0);
    bk_write(0x58, 0);
    bk_pins(BK_RX_ENABLE | BK_LED_GREEN, 0);
    bk_write(0x43, bandwidth());
    bk_frequency(tx_f / 10u);
    mute(true); /* until the first bit */
    if (flat) {
        /* no filters, no pre-emphasis, no gain control; the deviation is logarithmic */
        uint16_t deviation = (uint16_t)(0x562u + 0x20u * settings.sound_level);
        if (settings.narrow)
            deviation = (uint16_t)(deviation - 0x100u);
        bk_write(0x2B, 0x0707);
        bk_write(0x47, 0x2041);
        bk_write(0x7E, (uint16_t)((reg_7e & ~0x003Fu) | 0x8000u));
        bk_write(0x19, 0x9041);
        bk_modify(0x4B, 0, 0x0020);
        bk_write(0x7D, 0xE95F);
        bk_write(0x40, (uint16_t)((reg_40 & 0xE000u) | 0x1000u | deviation));
    } else {
        bk_write(0x2B, 0);
        bk_write(0x47, 0x6042); /* audio off */
        bk_write(0x7E, (uint16_t)((reg_7e & ~0x0038u) | (5u << 3)));
    }
    bk_write(0x70, 0);
    bk_write(0x51, 0);
    bk_write(0x36, 0);
    bk_write(0x37, 0x1D0F);
    bk_write(0x52, 0x028F);
    bk_write(0x30, 0);
    bk_write(0x30, 0xC1FE);
    if (is_audio(tx_mode))
        fm_source(call && !flat);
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

static void tx_tones(void)
{
    uint8_t high = twisted(settings.afsk_level, settings.twist);
    /* Hz * 10.32444 */
    tone_reg[0] = 12389;
    tone_reg[1] = 22714;
    gain_reg[0] = (uint16_t)(0x8000u | ((uint32_t)settings.afsk_level << 8));
    gain_reg[1] = (uint16_t)(0x8000u | ((uint32_t)high << 8));
    tone_source(tone_reg[0], gain_reg[0]);
}

static void tx_bits(void)
{
    calibrating = calibrate;
    calibrate = false;
    /* the time so far counts for TXDELAY */
    uint32_t delay = calibrating || txq_empty() ? 0 : txq_txdelay() * 10u;
    uint32_t used = now - tx_at;
    uint32_t flags = delay > used ? (delay - used) * 1200u / 8000u : 0;
    txgen_start(&gen, flags > 4u ? flags : 4u, 2, calibrating);
    mod_init(&mod, false);
    tx_done = false;
    tx_line = 0;
    tx_next = mod_next(&mod, &gen);
    mute(false);
    bit_clock(bit_isr);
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
        if (!is_audio(tx_mode))
            tx_tones();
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
            mute(false);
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
                mute(false);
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
        bit_clock(NULL);
        count_sent();
        pause_at = now;
    }
    mute(true);
    rx_setup();
    tnc_transmitting(false);
    if (calibrating) {
        calibrating = false;
        tnc_calibrated();
    }
}

/* ------------------------------------------------------------------- ports ---- */

/* The serial line has no way to stop the host: what finds no room is lost, and it is told so. */
bool port_send(const uint8_t *frame, unsigned len, uint8_t txdelay)
{
    if (!txq_put(frame, len, txdelay))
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

/* FSK 9600 is beyond this transceiver: it stays with what it has, and says so. */
void port_set_mode(uint8_t mode)
{
    if (mode != port_mode() && mode != MODE_FSK) {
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
/* The deviation is not known. */
uint8_t port_level(void)
{
    return 0;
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
    txq_init();
    bk_init();
    reg_40 = bk_read(0x40);
    reg_7e = (uint16_t)((bk_read(0x7E) & 0x0FFFu) | 0x3000u);
    load_calibration();
    rx_setup();
    measure_battery();
}

static void look_at_key(void)
{
    if (!is_audio(settings.mode) && state == RX) {
        ptt = false;
        return;
    }
    if (!is_audio(tx_mode) && state != RX)
        return;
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

    if (ms - rssi_at >= 50u) {
        rssi_at = ms;
        rssi = bk_rssi_dbm();
    }
    bool audio = is_audio(settings.mode);
    if (!audio) {
        fsk_poll();
    } else if (ms - squelch_at >= 10u) {
        squelch_at = ms;
        squelch();
    }
    if (ms - battery_at >= 2000u) {
        battery_at = ms;
        measure_battery();
    }

    bool data = !txq_empty() || calibrate;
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
