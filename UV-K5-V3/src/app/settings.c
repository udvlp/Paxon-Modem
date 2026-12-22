/* SPDX-License-Identifier: Apache-2.0
 *
 * The settings, see settings.h: records of 32 bytes one behind the other in one sector of the
 * SPI flash, the last good one counts. The sector is erased only when it is full.
 */
#include "settings.h"

#include <string.h>

#include "flash.h"
#include "hdlc.h"
#include "tnc.h"

#define MAGIC   0x5036u /* "6P" */
#define SAVE_MS 3000u

typedef struct {
    uint16_t magic;
    uint16_t crc;
    settings_t s;
} record_t;
_Static_assert(sizeof(settings_t) == 28 && sizeof(record_t) == 32, "record of 32 bytes");

#define RECORDS (FLASH_SECTOR / sizeof(record_t))

const uint16_t ctcss_tones[CTCSS_TONES] = {
    670,  693,  719,  744,  770,  797,  825,  854,  885,  915,  948,  974,  1000,
    1035, 1072, 1109, 1148, 1188, 1230, 1273, 1318, 1365, 1413, 1462, 1514, 1567,
    1598, 1622, 1655, 1679, 1713, 1738, 1773, 1799, 1835, 1862, 1899, 1928, 1966,
    1995, 2035, 2065, 2107, 2181, 2257, 2291, 2336, 2418, 2503, 2541,
};

settings_t settings;
static settings_t saved;
static uint32_t next; /* the first free record */
static bool wanted, timing;
static uint32_t since;

static uint16_t crc_of(const settings_t *s)
{
    const uint8_t *p = (const uint8_t *)s;
    uint16_t c = FCS_INIT;
    for (unsigned i = 0; i < sizeof *s; i++)
        c = fcs_byte(c, p[i]);
    return c;
}

bool frequency_ok(uint32_t hz)
{
    return (hz >= 136000000u && hz <= 174000000u) || (hz >= 400000000u && hz <= 470000000u);
}

static void check(settings_t *s)
{
    if (!frequency_ok(s->frequency)) {
        s->frequency = 144800000u;
        s->shift = 0;
    }
    if (s->shift < -50000000 || s->shift > 50000000)
        s->shift = 0;
    if (s->mode != MODE_FSK && s->mode != MODE_FM)
        s->mode = MODE_AFSK;
    if (s->afsk_level < 10u || s->afsk_level > 127u)
        s->afsk_level = 66;
    if (s->twist < -6 || s->twist > 6)
        s->twist = 0;
    if (s->fsk_tx > FSK_TX_PLL2)
        s->fsk_tx = FSK_TX_OFF;
    if (s->fsk_dev < 100u || s->fsk_dev > 400u)
        s->fsk_dev = 240;
    if (s->squelch > 9u)
        s->squelch = 3;
    if (s->ctcss > CTCSS_TONES)
        s->ctcss = 0;
    if (s->light > LIGHT_ON)
        s->light = LIGHT_AUTO;
    s->narrow = s->narrow == 1u;
    s->speaker = s->speaker == 1u;
}

void settings_load(void)
{
    record_t r;
    memset(&settings, 0, sizeof settings);
    settings.power = 0x10;
    settings.squelch = 3;
    settings.light = LIGHT_AUTO;
    next = 0;
    for (uint32_t i = 0; i < RECORDS; i++) {
        flash_read(FLASH_SETTINGS + i * sizeof r, &r, sizeof r);
        const uint8_t *p = (const uint8_t *)&r;
        bool empty = true;
        for (unsigned k = 0; k < sizeof r; k++)
            empty = empty && p[k] == 0xFFu;
        if (empty)
            continue;
        next = i + 1u;
        if (r.magic == MAGIC && r.crc == crc_of(&r.s))
            settings = r.s;
    }
    check(&settings);
    saved = settings;
}

void settings_changed(void)
{
    wanted = true;
    timing = false;
}

void settings_poll(uint32_t ms, bool idle)
{
    if (!wanted)
        return;
    if (!timing) {
        timing = true;
        since = ms;
        return;
    }
    if (!idle || ms - since < SAVE_MS)
        return;
    wanted = false;
    if (!memcmp(&saved, &settings, sizeof saved))
        return;
    record_t r = {.magic = MAGIC, .crc = crc_of(&settings), .s = settings};
    if (next >= RECORDS) {
        flash_erase_settings();
        next = 0;
    }
    flash_program_settings(next * sizeof r, &r, sizeof r);
    next++;
    saved = settings;
}
