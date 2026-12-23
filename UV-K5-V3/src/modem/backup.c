/* SPDX-License-Identifier: Apache-2.0
 *
 * See backup.h. A packet: AB CD, length (16 bits, low byte first as everywhere here), the message,
 * its CRC-16/XMODEM, DC BA; message and CRC are XORed with a fixed table. A message: number,
 * length of the rest, the rest. Format after App/app/uart.c of
 * https://github.com/armel/uv-k1-k5v3-firmware-custom, Copyright 2023 Dual Tachyon.
 */
#include "backup.h"

#include <string.h>

#include "tnc.h"

#ifndef BACKUP_NAME /* the UV-K5 V1 has its own */
#define BACKUP_NAME "UV-K5-V3 " FIRMWARE_VERSION
#endif

#define HELLO       0x0514u
#define HELLO_REPLY 0x0515u
#define READ        0x051Bu
#define READ_REPLY  0x051Cu
#define WRITE       0x051Du
#define WRITE_REPLY 0x051Eu
#define RESTART     0x05DDu

#define NAME_SIZE   16u
#define HELLO_SIZE  (4u + NAME_SIZE + 20u)
#define READ_HEAD   8u
#define WRITE_HEAD  12u /* with the four bytes of the greeting */
#define DATA_MAX    128u
#define PIECE       16u /* the calibration is collected in these */
#define PACKET_MAX  512u  /* longest message of these programs */
#define PART        16u   /* bytes of memory in one round: the receiver must not wait */
#define GAP_MS      100u  /* a packet has no longer gap */
#define ACTIVE_MS   15000u /* k5prog waits up to 10 s for silence */

_Static_assert(sizeof BACKUP_NAME <= NAME_SIZE, "the name does not fit");

static const uint8_t table[16] = {
    0x16, 0x6C, 0x14, 0xE6, 0x2E, 0x91, 0x0D, 0x40, 0x21, 0x35, 0xD5, 0x40, 0x13, 0x03, 0xE9, 0x80,
};

enum { IDLE, MARK, LENGTH_LOW, LENGTH_HIGH, MESSAGE, SKIP };

static struct {
    uint32_t ms, byte_at, heard_at;
    bool active;
    uint8_t state;
    bool bad;
    uint16_t len, n, crc;
    bool reading;
    uint8_t size, done;
    uint16_t addr;
    uint8_t ready; /* bytes in `out` that wait to be sent */
    /* the calibration to be written */
    uint32_t have; /* one bit for each piece */
    uint8_t *copy;
    bool greeted, writing, written;
    uint8_t greeting[4];
    /* a packet to be sent, or the message that comes, behind the first four bytes */
    uint8_t out[4u + WRITE_HEAD + DATA_MAX + 4u];
} b;

_Static_assert(CALIBRATION_SIZE / PIECE == 32u, "one bit for each piece");

/* The message lies behind the first four bytes of `out`. */
static void answer(unsigned len)
{
    uint8_t *p = b.out + 4;
    b.out[0] = 0xAB;
    b.out[1] = 0xCD;
    b.out[2] = (uint8_t)len;
    b.out[3] = 0;
    /* the radio sends FFFF instead of a CRC */
    p[len] = p[len + 1u] = 0xFF;
    for (unsigned i = 0; i < len + 2u; i++)
        p[i] ^= table[i % sizeof table];
    p[len + 2u] = 0xDC;
    p[len + 3u] = 0xBA;
    b.ready = (uint8_t)(len + 8u);
}

static void head(uint8_t *p, uint16_t number, unsigned rest)
{
    p[0] = (uint8_t)number;
    p[1] = (uint8_t)(number >> 8);
    p[2] = (uint8_t)rest;
    p[3] = 0;
}

static void write_answer(void)
{
    uint8_t *p = b.out + 4;
    head(p, WRITE_REPLY, 4);
    p[4] = (uint8_t)b.addr;
    p[5] = (uint8_t)(b.addr >> 8);
    p[6] = p[7] = 0;
    answer(8);
}

/* The output power in two bands, three values for each of three steps: they rise from nothing to
 * something. Not so in an erased memory or a file of something else. */
static bool plausible(const uint8_t *cal)
{
    for (unsigned band = 0; band < 2u; band++) {
        const uint8_t *t = cal + (band ? 0x120u : 0xF0u);
        bool good = true;
        for (unsigned k = 0; k < 3u; k++)
            good = good && t[k] && t[k] != 0xFFu && t[k] <= t[3u + k] && t[3u + k] <= t[6u + k];
        if (good)
            return true;
    }
    return false;
}

/* A piece of the calibration; its answer, for the last one when all of it has been written. */
static void write_message(const uint8_t *m)
{
    uint16_t addr = (uint16_t)(m[4] | m[5] << 8);
    uint32_t at = port_calibration_at(addr);
    unsigned n = m[6];
    if (!b.greeted || memcmp(m + 8, b.greeting, sizeof b.greeting) || n == 0u || n > DATA_MAX ||
        n % PIECE || b.len < WRITE_HEAD + n || at >= CALIBRATION_SIZE || at % PIECE ||
        n > CALIBRATION_SIZE - at)
        return;
    if (b.have && !port_restore_ready())
        b.have = 0;
    if (!b.have)
        b.copy = port_restore_begin();
    if (!b.copy)
        return;
    memcpy(b.copy + at, m + WRITE_HEAD, n);
    for (unsigned i = at / PIECE; i < (at + n) / PIECE; i++)
        b.have |= 1uL << i;
    b.addr = addr;
    if (b.have == 0xFFFFFFFFu) {
        b.have = 0;
        b.writing = plausible(b.copy);
        return;
    }
    write_answer();
}

static void message(void)
{
    uint8_t *p = b.out + 4;
    unsigned number = p[0] | (unsigned)p[1] << 8;
    b.active = true;
    b.heard_at = b.ms;
    if (number == HELLO && b.len >= 8u) {
        memcpy(b.greeting, p + 4, sizeof b.greeting);
        b.greeted = true;
        b.have = 0;
        memset(p, 0, HELLO_SIZE);
        head(p, HELLO_REPLY, HELLO_SIZE - 4u);
        memcpy(p + 4, BACKUP_NAME, sizeof BACKUP_NAME);
        answer(HELLO_SIZE);
    } else if (number == READ && b.len >= READ_HEAD && p[6] >= 1u && p[6] <= DATA_MAX) {
        b.addr = (uint16_t)(p[4] | p[5] << 8);
        b.size = p[6];
        b.done = 0;
        b.reading = true;
    } else if (number == WRITE) {
        write_message(p);
    } else if (number == RESTART && b.written) {
        port_restart();
    }
}

static void message_byte(uint8_t c)
{
    unsigned i = b.n++;
    if (i < b.len + 2u) {
        c ^= table[i % sizeof table];
        if (i < b.len) {
            if (i < WRITE_HEAD + DATA_MAX)
                b.out[4u + i] = c;
            b.crc ^= (uint16_t)(c << 8);
            for (unsigned k = 0; k < 8u; k++)
                b.crc = (uint16_t)((uint32_t)b.crc << 1 ^ (b.crc & 0x8000u ? 0x1021u : 0u));
        } else if (c != (uint8_t)(b.crc >> (i == b.len ? 0 : 8))) {
            b.bad = true;
        }
    } else if (c != (i == b.len + 2u ? 0xDCu : 0xBAu)) {
        b.bad = true;
    }
    if (b.n == b.len + 4u) {
        b.state = IDLE;
        if (!b.bad)
            message();
    }
}

/* The program has gone. */
static void leave(void)
{
    if (b.written)
        port_restart();
    b.active = b.reading = b.greeted = false;
    b.have = 0;
}

bool backup_input(uint8_t c)
{
    /* half a calibration would be worse than a byte lost */
    if (b.writing)
        return true;
    if (b.state != IDLE && b.ms - b.byte_at > GAP_MS)
        b.state = IDLE;
    b.byte_at = b.ms;
    switch (b.state) {
    case MARK:
        if (c == 0xCDu) {
            b.state = LENGTH_LOW;
            return true;
        }
        b.state = IDLE;
        break;
    case LENGTH_LOW:
        b.len = c;
        b.state = LENGTH_HIGH;
        return true;
    case LENGTH_HIGH:
        b.len |= (uint16_t)(c << 8);
        b.n = b.crc = 0;
        b.bad = false;
        /* too long, or nothing in it: none of it may get to 6PACK, where a byte can key the
         * transmitter */
        b.state = b.len >= 4u && b.len <= PACKET_MAX ? MESSAGE : SKIP;
        /* the program has given up waiting for an answer, whose place this takes */
        b.reading = false;
        b.ready = 0;
        return true;
    case MESSAGE:
        message_byte(c);
        return true;
    case SKIP:
        return true;
    default:
        break;
    }
    /* AB means nothing in 6PACK, and Paxon does not send it */
    if (c == 0xABu) {
        b.state = MARK;
        return true;
    }
    leave();
    return false;
}

void backup_poll(uint32_t ms)
{
    b.ms = ms;
    if (b.active && ms - b.heard_at >= ACTIVE_MS)
        leave();
    if (b.writing) {
        restore_t done = port_restore();
        if (done == RESTORE_BUSY)
            return;
        b.writing = false;
        if (done == RESTORE_DONE) {
            b.written = true;
            write_answer();
        }
        b.heard_at = ms;
    }
    if (b.ready && port_answer(b.out, b.ready))
        b.ready = 0;
    if (!b.reading)
        return;
    uint8_t *p = b.out + 4;
    unsigned left = (unsigned)b.size - b.done;
    if (left) {
        unsigned n = left < PART ? left : PART;
        if (port_memory((uint32_t)b.addr + b.done, p + READ_HEAD + b.done, n))
            b.done = (uint8_t)(b.done + n);
        else
            b.reading = false;
        return;
    }
    head(p, READ_REPLY, b.size + 4u);
    p[4] = (uint8_t)b.addr;
    p[5] = (uint8_t)(b.addr >> 8);
    p[6] = b.size;
    p[7] = 0;
    answer(READ_HEAD + b.size);
    b.reading = false;
}

bool backup_active(void)
{
    return b.active;
}
