/* SPDX-License-Identifier: Apache-2.0
 *
 * The settings, see settings.h: records of 32 bytes one behind the other in two sectors of the SPI
 * flash, the good one with the highest number counts. When one sector is full the other one is erased,
 * so the last record is there at any moment.
 */
#include "settings.h"

#include <string.h>

#include "flash.h"
#include "hdlc.h"
#include "tnc.h"

#define MAGIC     0x5336u /* "6S" */
#define OLD_MAGIC 0x5036u /* "6P": up to version 1.1, in one sector, without number */
#define SAVE_MS   3000u

typedef struct {
    uint16_t magic;
    uint16_t crc; /* of what follows */
    uint32_t number;
    settings_t s;
} record_t;
typedef struct {
    uint16_t magic, crc;
    settings_t s;
    uint8_t reserved[4];
} old_record_t;
_Static_assert(sizeof(settings_t) == 24 && sizeof(record_t) == 32 && sizeof(old_record_t) == 32,
               "record of 32 bytes");

#define RECORDS (FLASH_SECTOR / sizeof(record_t)) /* in one sector */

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
static uint32_t next;   /* the first free record of both sectors */
static uint32_t number; /* of the last one */
static bool blank;      /* "next" starts a sector that needs no erasing; looked up at the start, it takes long */
static bool wanted, timing;
static uint32_t since;

/* All of a record, old or new, behind magic and CRC. */
static uint16_t crc_of(const void *record)
{
    const uint8_t *p = record;
    uint16_t c = FCS_INIT;
    for (unsigned i = 4; i < sizeof(record_t); i++)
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
    if (s->mode != MODE_FSK && s->mode != MODE_FM && s->mode != MODE_SOUND)
        s->mode = MODE_AFSK;
    if (s->afsk_level < 10u || s->afsk_level > 127u)
        s->afsk_level = 66;
    if (s->twist < -6 || s->twist > 6)
        s->twist = 0;
    if (s->fsk_dev < 100u || s->fsk_dev > 400u)
        s->fsk_dev = 240;
    if (s->squelch > 9u)
        s->squelch = 3;
    if (s->ctcss > CTCSS_TONES)
        s->ctcss = 0;
    if (s->sound_level < 1u || s->sound_level > SOUND_LEVELS) /* 0: saved by a version up to 1.6 */
        s->sound_level = 16;
    if (s->baud >= BAUDS)
        s->baud = 0;
    if (s->light > LIGHT_ON)
        s->light = LIGHT_AUTO;
    s->narrow = s->narrow == 1u;
    s->speaker = s->speaker == 1u;
}

static bool is_free(uint32_t i)
{
    uint8_t p[sizeof(record_t)];
    flash_read(FLASH_SETTINGS + i * sizeof p, p, sizeof p);
    for (unsigned k = 0; k < sizeof p; k++) {
        if (p[k] != 0xFFu)
            return false;
    }
    return true;
}

static bool sector_is_blank(uint32_t first)
{
    for (uint32_t i = 0; i < RECORDS; i++) {
        if (!is_free(first + i))
            return false;
    }
    return true;
}

static bool load_old(void)
{
    old_record_t r;
    bool found = false;
    for (uint32_t i = 0; i < RECORDS; i++) {
        flash_read(FLASH_OLD_SETTINGS + i * sizeof r, &r, sizeof r);
        if (r.magic == OLD_MAGIC && r.crc == crc_of(&r)) {
            settings = r.s;
            found = true;
        }
    }
    return found;
}

void settings_load(void)
{
    record_t r;
    bool found = false;
    memset(&settings, 0, sizeof settings);
    settings.power = 0x10;
    settings.squelch = 3;
    settings.light = LIGHT_AUTO;
    next = 0;
    for (uint32_t i = 0; i < 2u * RECORDS; i++) {
        flash_read(FLASH_SETTINGS + i * sizeof r, &r, sizeof r);
        if (r.magic != MAGIC || r.crc != crc_of(&r) || (found && r.number < number))
            continue;
        found = true;
        settings = r.s;
        number = r.number;
        next = i + 1u;
    }
    /* what an interrupted attempt has left; the start of a sector gets erased anyway */
    while (next % RECORDS && !is_free(next))
        next++;
    if (next >= 2u * RECORDS)
        next = 0;
    blank = next % RECORDS == 0u && sector_is_blank(next);
    bool old = !found && load_old();
    check(&settings);
    saved = settings;
    if (old) { /* to the new place */
        memset(&saved, 0, sizeof saved);
        settings_changed();
    }
}

unsigned settings_spare(void)
{
    blank = false; /* the caller writes there */
    return next && next <= RECORDS ? 1 : 0;
}

void settings_changed(void)
{
    wanted = true;
    timing = false;
}

bool settings_poll(uint32_t ms, bool idle)
{
    if (!wanted)
        return false;
    if (!timing) {
        timing = true;
        since = ms;
        return false;
    }
    if (!idle || ms - since < SAVE_MS)
        return false;
    wanted = false;
    if (!memcmp(&saved, &settings, sizeof saved))
        return false;
    record_t r = {.magic = MAGIC, .number = ++number, .s = settings};
    r.crc = crc_of(&r);
    if (next % RECORDS == 0u && !blank)
        flash_erase_settings(next / RECORDS);
    blank = false;
    flash_program_settings(next * sizeof r, &r, sizeof r);
    next = (next + 1u) % (2u * RECORDS);
    saved = settings;
    return true;
}
