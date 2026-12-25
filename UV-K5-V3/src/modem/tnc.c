/* SPDX-License-Identifier: Apache-2.0
 *
 * 6PACK with the extension of the PR430, see tnc.h.
 */
#include "tnc.h"

#include <string.h>

#include "hdlc.h"

#ifndef VERSION_TEXT /* the UV-K5 V1 has its own */
#define VERSION_TEXT "UV-K5-V3 6PACK " FIRMWARE_VERSION
#endif

/* ---- priority bytes ---- */
#define PRIO_STATE  0x80u
#define PRIO_DCD    0x08u
#define PRIO_RX     0x10u /* a received frame follows */
#define PRIO_SENT   0x20u /* a frame has been sent */
#define RESYNC      0xE8u
#define CALIBRATE   0xE0u
/* ---- standard bytes ---- */
#define FRAME_MARK  0x40u
#define TX_UNDERRUN 0x48u
#define RX_FULL     0x58u
#define LED         0x60u /* + 0x08 CON, + 0x10 STA, + number of the TNC */
/* ---- the byte in front of a frame ---- */
#define LEAD_COMMAND 0xFEu
#define LEAD_MAX_TX  0xFBu
/* ---- commands ---- */
#define CMD_FREQUENCY 0x01u
#define CMD_MODE      0x02u
#define CMD_POWER     0x03u
#define CMD_STATE     0x10u
#define CMD_FREQ_HZ   0x20u /* own: Hz in 32 bits, any band */
#define CMD_VERSION   0x21u /* own */

#define ALIVE_MS   500u  /* a priority byte at least this often */
#define STATE_MS   500u
#define HOST_MS    3000u
#define COMMAND_MS 5000u /* the host speaks the extension */
/* Paxon takes a write that is not through after 10 s for a broken port, however many frames are
 * in it. So the time counts from the first byte that had to wait until the host has nothing more
 * to say for QUIET_MS; after STALL_MS what finds no room is dropped. */
#define STALL_MS   9000u
#define QUIET_MS   30u
/* Its RESYNC waits behind the frame: the answer comes by itself, or it takes the TNC for gone. */
#define SYNC_MS    1000u
/* CALIBRATE keys the transmitter for 15 s, and on a serial line one wrong bit makes it out of
 * RESYNC or an LED byte. So it only counts once the host goes on as Paxon does: the PR430 driver
 * sends CALIBRATE RESYNC in one go, 100 ms after the last RESYNC; the 6PACK driver CALIBRATE, then
 * with its next second LED RESYNC. A damaged byte leaves a gap in this rhythm. */
#define CAL_GAP_MS    10u   /* to the RESYNC, from the byte before it */
#define CAL_DIRECT_MS 500u  /* from one RESYNC to the next, without */
#define CAL_LED_MS    1500u /* and with the LED byte between */

/* byte in front, frame, checksum */
#define COOKED_MAX (1u + FRAME_MAX + 1u)

static struct {
    uint32_t ms;
    uint32_t host_at, command_at, alive_at, state_at, stall_at, input_at, sync_at;
    uint32_t lost_tx, lost_rx;
    bool host, command;
    enum { CAL_NONE, CAL_SEEN, CAL_LED } calibrate; /* CALIBRATE is there, the LED byte as well */
    uint32_t calibrate_at, resync_at; /* the last byte of it, the last RESYNC */
    bool dcd, tx;
    /* from the host */
    bool in_frame, overflow;
    bool waiting; /* a frame in `cooked` waits for room, */
    bool stalled; /* and the host with it, since stall_at */
    uint8_t group, held;
    uint16_t n;
    uint8_t cooked[COOKED_MAX];
} t;

void tnc_init(void)
{
    memset(&t, 0, sizeof t);
}

static uint8_t state_byte(void)
{
    return (uint8_t)(PRIO_STATE | (t.dcd && !t.tx ? PRIO_DCD : 0u));
}

static void send_byte(uint8_t b)
{
    port_write(&b, 1);
    if ((b & 0xC0u) == PRIO_STATE)
        t.alive_at = t.ms;
}

/* Codes lead, data and checksum between two frame marks; with `announce` the priority byte in
 * front. */
static bool send_frame(uint8_t lead, const uint8_t *data, unsigned len, bool announce)
{
    static uint8_t out[3u + (COOKED_MAX * 4u + 2u) / 3u];
    unsigned o = 0;
    uint8_t sum = 0;
    if (len > FRAME_MAX)
        return false;
    if (announce)
        out[o++] = state_byte() | PRIO_RX;
    out[o++] = FRAME_MARK;
    unsigned total = len + 2u;
    uint32_t group = 0;
    unsigned have = 0;
    for (unsigned i = 0; i < total; i++) {
        uint8_t b = i == 0 ? lead : i <= len ? data[i - 1u] : (uint8_t)~sum;
        sum = (uint8_t)(sum + b);
        group |= (uint32_t)b << (8u * have);
        if (++have == 3u || i + 1u == total) {
            uint8_t b0 = (uint8_t)group, b1 = (uint8_t)(group >> 8), b2 = (uint8_t)(group >> 16);
            out[o++] = b0 & 0x3Fu;
            out[o++] = (uint8_t)(((b0 >> 6) << 4) | (b1 & 0x0Fu));
            if (have >= 2u)
                out[o++] = (uint8_t)(((b1 >> 4) << 2) | (b2 & 3u));
            if (have == 3u)
                out[o++] = b2 >> 2;
            group = 0;
            have = 0;
        }
    }
    out[o++] = FRAME_MARK;
    if (!port_write(out, o))
        return false;
    if (announce)
        t.alive_at = t.ms;
    return true;
}

/* ---------------------------------------------------------------- commands ---- */

static uint32_t get32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void answer_frequency(void)
{
    uint32_t f = port_frequency();
    int32_t shift = port_shift();
    /* 12.5 kHz steps above 400 MHz in 16 bits, the shift in 100 kHz steps in 8; for what does not
     * fit there is no answer: Paxon then shows no frequency instead of a wrong one, or asks for
     * it in Hz */
    if (f < 400000000u || f % 12500u || shift % 100000 || shift < -12800000 || shift > 12700000)
        return;
    uint32_t ch = (f - 400000000u) / 12500u;
    uint8_t a[4] = {CMD_FREQUENCY, (uint8_t)(ch >> 8), (uint8_t)ch, (uint8_t)(shift / 100000)};
    send_frame(LEAD_COMMAND, a, sizeof a, false);
}

static void answer_mode(void)
{
    uint8_t a[2] = {CMD_MODE, port_mode()};
    send_frame(LEAD_COMMAND, a, sizeof a, false);
}

static void answer_hz(void)
{
    uint8_t a[9];
    a[0] = CMD_FREQ_HZ;
    put32(a + 1, port_frequency());
    put32(a + 5, (uint32_t)port_shift());
    send_frame(LEAD_COMMAND, a, sizeof a, false);
}

static void command(const uint8_t *c, unsigned n)
{
    if (n == 0)
        return;
    t.command = true;
    t.command_at = t.ms;
    switch (c[0]) {
    case CMD_FREQUENCY:
        if (n >= 4u) {
            uint32_t ch = ((uint32_t)c[1] << 8) | c[2];
            port_set_frequency(400000000u + ch * 12500u, (int8_t)c[3] * 100000);
        }
        answer_frequency();
        break;
    case CMD_MODE:
        if (n >= 2u)
            port_set_mode(c[1] & 0x10u ? MODE_FM : (c[1] & 0x7Fu) == 1u ? MODE_AFSK : MODE_FSK);
        answer_mode();
        break;
    case CMD_POWER:
        if (n >= 2u)
            port_set_power(c[1]);
        break;
    case CMD_FREQ_HZ:
        if (n >= 9u)
            port_set_frequency(get32(c + 1), (int32_t)get32(c + 5));
        answer_hz();
        break;
    case CMD_VERSION: {
        static const uint8_t text[] = "\x21" VERSION_TEXT;
        send_frame(LEAD_COMMAND, text, sizeof text - 1u, false);
        break;
    }
#ifdef MEASUREMENTS
    case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: {
        static uint8_t a[TEST_ANSWER];
        unsigned k = port_test(c, n, a);
        if (k)
            send_frame(LEAD_COMMAND, a, k, false);
        break;
    }
#endif
    default:
        break;
    }
}

/* --------------------------------------------------------------- from host ---- */

/* Gives the frame in `cooked` to the radio; false: no room. */
static bool hand_over(void)
{
    if (port_send(t.cooked + 1, t.n - 2u, t.cooked[0])) {
        t.waiting = false;
        t.n = 0;
        return true;
    }
    if (!t.stalled || t.ms - t.stall_at < STALL_MS)
        return false;
    t.waiting = false;
    t.n = 0;
    tnc_sent(false);
    return true;
}

static void end_of_frame(void)
{
    if (t.overflow) {
        /* too long for the air: the host must not wait for it; a command it does not wait for */
        if (t.cooked[0] <= LEAD_MAX_TX)
            tnc_sent(false);
        return;
    }
    uint8_t sum = 0;
    for (unsigned i = 0; i < t.n; i++)
        sum = (uint8_t)(sum + t.cooked[i]);
    if (sum != 0xFFu)
        return;
    uint8_t lead = t.cooked[0];
    if (lead == LEAD_COMMAND) {
        command(t.cooked + 1, t.n - 2u);
    } else if (lead <= LEAD_MAX_TX) {
        if (t.n < FRAME_MIN + 2u) {
            tnc_sent(false);
            return;
        }
        t.waiting = true;
        hand_over();
    }
}

static void data_char(uint8_t c)
{
    if (!t.in_frame)
        return;
    uint8_t b, group = t.group;
    t.group = (uint8_t)((group + 1u) & 3u);
    switch (group) {
    case 0:
        t.held = c;
        return;
    case 1:
        b = (uint8_t)(t.held | ((c & 0x30u) << 2));
        t.held = c & 0x0Fu;
        break;
    case 2:
        b = (uint8_t)(t.held | ((c & 0x3Cu) << 2));
        t.held = c & 0x03u;
        break;
    default:
        b = (uint8_t)(t.held | (c << 2));
        break;
    }
    if (t.n < COOKED_MAX)
        t.cooked[t.n++] = b;
    else
        t.overflow = true;
}

/* Whether this RESYNC confirms the CALIBRATE before it. */
static bool calibration_meant(void)
{
    return t.host && t.calibrate != CAL_NONE && t.ms - t.calibrate_at < CAL_GAP_MS
        && t.ms - t.resync_at < (t.calibrate == CAL_LED ? CAL_LED_MS : CAL_DIRECT_MS);
}

bool tnc_input(uint8_t b)
{
    t.input_at = t.ms;
    if (t.waiting && !hand_over()) {
        if (!t.stalled) {
            t.stalled = true;
            t.stall_at = t.ms;
        }
        /* it is there, only not heard */
        t.host_at = t.command_at = t.ms;
        return false;
    }
    bool meant = b == RESYNC && calibration_meant();
    if ((b & 0xE0u) != LED)
        t.calibrate = CAL_NONE;
    if (b == RESYNC) {
        if (meant)
            port_calibrate();
        t.host = true;
        t.host_at = t.sync_at = t.resync_at = t.ms;
        send_byte(RESYNC + 1u); /* one TNC in the ring */
    } else if (b == CALIBRATE) {
        t.calibrate = CAL_SEEN;
        t.calibrate_at = t.ms;
    } else if ((b & 0xE0u) == LED) {
        if (t.calibrate != CAL_NONE) {
            if (!(b & 7u)) /* TNC 0 */
                t.calibrate = CAL_LED;
            t.calibrate_at = t.ms;
        }
    } else if (b & 0x80u) {
        /* the announcement of a frame, other TNCs: nothing to do */
    } else if ((b & 0xF8u) == FRAME_MARK) {
        if (t.in_frame && t.n > 1u && t.group != 1u)
            end_of_frame();
        t.in_frame = b == FRAME_MARK; /* TNC 0 */
        t.overflow = false;
        t.group = 0;
        if (!t.waiting)
            t.n = 0;
    } else if (!(b & 0x40u)) {
        data_char(b);
    }
    return true;
}

/* --------------------------------------------------------------- from radio ---- */

void tnc_received(const uint8_t *frame, unsigned len)
{
    if (!send_frame(0, frame, len, true)) {
        t.lost_rx++;
        send_byte(RX_FULL);
    }
}

void tnc_dcd(bool on)
{
    if (on == t.dcd)
        return;
    t.dcd = on;
    send_byte(state_byte());
}

void tnc_transmitting(bool on)
{
    if (on == t.tx)
        return;
    t.tx = on;
    send_byte(state_byte());
}

void tnc_sent(bool ok)
{
    if (!ok) {
        t.lost_tx++;
        send_byte(TX_UNDERRUN);
    }
    send_byte(state_byte() | PRIO_SENT);
}

uint32_t tnc_lost_tx(void)
{
    return t.lost_tx;
}

uint32_t tnc_lost_rx(void)
{
    return t.lost_rx;
}

void tnc_calibrated(void)
{
    send_byte(CALIBRATE);
}

void tnc_radio_changed(void)
{
    if (t.command) {
        answer_frequency();
        answer_mode();
    }
}

bool tnc_host_alive(void)
{
    return t.host;
}

void tnc_poll(uint32_t ms)
{
    t.ms = ms;
    if (ms - t.input_at >= QUIET_MS)
        t.stalled = false;
    if (t.waiting)
        hand_over();
    if (t.waiting && t.stalled && t.host && ms - t.sync_at >= SYNC_MS) {
        t.sync_at = ms;
        send_byte(RESYNC + 1u);
    }
    if (t.host && ms - t.host_at >= HOST_MS)
        t.host = false;
    if (t.command && ms - t.command_at >= COMMAND_MS)
        t.command = false;
    if (ms - t.alive_at >= ALIVE_MS)
        send_byte(state_byte());
    /* only to a host that speaks the extension */
    if (t.command && !t.tx && ms - t.state_at >= STATE_MS) {
        t.state_at = ms;
        int s = (port_rssi() + 125) * 63 / 75; /* -125 to -50 dBm */
        uint8_t a[4] = {CMD_STATE, (uint8_t)(s < 0 ? 0 : s > 63 ? 63 : s), 0x80u, port_level()};
        send_frame(LEAD_COMMAND, a, sizeof a, false);
    }
}
