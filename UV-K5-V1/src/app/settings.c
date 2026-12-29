/* SPDX-License-Identifier: Apache-2.0
 *
 * The settings, see settings.h: records of 32 bytes in the EEPROM, written in turn so that they
 * share the wear and the one before survives a power cut. The good one with the highest number
 * counts.
 */
#include "settings.h"

#include <string.h>

#include "eeprom.h"
#include "hdlc.h"
#include "tnc.h"

#define MAGIC   0x5136u /* "6Q" */
#define SAVE_MS 3000u

typedef struct {
    uint16_t magic;
    uint16_t crc; /* of what follows */
    uint32_t number;
    settings_t s;
} record_t;
_Static_assert(sizeof(settings_t) == 24 && sizeof(record_t) == 32, "record of 32 bytes");

#define RECORDS (EEPROM_SETTINGS_SIZE / sizeof(record_t))
#define PAGES   (sizeof(record_t) / EEPROM_PAGE)

const uint16_t ctcss_tones[CTCSS_TONES] = {
    670,  693,  719,  744,  770,  797,  825,  854,  885,  915,  948,  974,  1000,
    1035, 1072, 1109, 1148, 1188, 1230, 1273, 1318, 1365, 1413, 1462, 1514, 1567,
    1598, 1622, 1655, 1679, 1713, 1738, 1773, 1799, 1835, 1862, 1899, 1928, 1966,
    1995, 2035, 2065, 2107, 2181, 2257, 2291, 2336, 2418, 2503, 2541,
};
/* Paxon opens a PR430 with 57600. */
const uint32_t bauds[BAUDS] = {57600, 38400, 19200, 9600};

settings_t settings;
static settings_t saved;
static uint32_t slot, number; /* of the last record */
static record_t out;          /* being written */
static uint8_t page = PAGES;  /* its next page */
static bool wanted, timing;
static uint32_t since;

static uint16_t crc_of(const record_t *r)
{
    const uint8_t *p = (const uint8_t *)&r->number;
    uint16_t c = FCS_INIT;
    for (unsigned i = 0; i < sizeof r->number + sizeof r->s; i++)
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
    if (s->mode == MODE_FM && s->old_flat == 1u)
        s->mode = MODE_SOUND;
    s->old_flat = 0;
    if (s->mode != MODE_FM && s->mode != MODE_SOUND)
        s->mode = MODE_AFSK;
    if (s->squelch > 9u)
        s->squelch = 3;
    if (s->ctcss > CTCSS_TONES)
        s->ctcss = 0;
    if (s->sound_level < 1u || s->sound_level > SOUND_LEVELS)
        s->sound_level = 16;
    if (s->afsk_level < 10u || s->afsk_level > 127u)
        s->afsk_level = 66;
    if (s->twist < -6 || s->twist > 6)
        s->twist = 0;
    if (s->afsk_rx > AFSK_RX_1X)
        s->afsk_rx = AFSK_RX_2X;
    if (s->baud >= BAUDS)
        s->baud = 0;
    if (s->light > LIGHT_ON)
        s->light = LIGHT_AUTO;
    s->narrow = s->narrow == 1u;
    s->speaker = s->speaker == 1u;
}

void settings_load(void)
{
    record_t r;
    bool found = false;
    memset(&settings, 0, sizeof settings);
    settings.power = 0x10;
    settings.squelch = 3;
    settings.light = LIGHT_AUTO;
    for (uint32_t i = 0; i < RECORDS; i++) {
        if (!eeprom_read(EEPROM_SETTINGS + i * sizeof r, &r, sizeof r) || r.magic != MAGIC ||
            r.crc != crc_of(&r))
            continue;
        if (found && (int32_t)(r.number - number) < 0)
            continue;
        found = true;
        slot = i;
        number = r.number;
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
    if (!idle)
        return;
    if (page < PAGES) { /* one at a time: each takes 8 ms */
        eeprom_write_settings(slot * sizeof out + page * EEPROM_PAGE,
                              (const uint8_t *)&out + page * EEPROM_PAGE);
        page++;
        return;
    }
    if (!wanted)
        return;
    if (!timing) {
        timing = true;
        since = ms;
        return;
    }
    if (ms - since < SAVE_MS)
        return;
    wanted = false;
    if (!memcmp(&saved, &settings, sizeof saved))
        return;
    saved = settings;
    slot = (slot + 1u) % RECORDS;
    out.magic = MAGIC;
    out.number = ++number;
    out.s = settings;
    out.crc = crc_of(&out);
    page = 0;
}
