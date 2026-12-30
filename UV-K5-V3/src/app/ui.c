/* SPDX-License-Identifier: Apache-2.0
 *
 * Display and keys, see ui.h.
 */
#include "ui.h"

#include <stddef.h>
#include <string.h>

#include "hw.h"
#include "keys.h"
#include "lcd.h"
#include "radio.h"
#include "serial.h"
#include "settings.h"
#include "tnc.h"
#include "usb.h"

#define DRAW_MS  500u
#define KEY_MS   20u
#define LIGHT_MS 10000u
#define ENTRY_MS 10000u
#define STEP_HZ  12500u
#define DIGITS   7u /* MHz with four decimals */

static uint32_t now, key_at, draw_at, light_at, entry_at;
static bool redraw, locked, light, flashlight;
static char entry[DIGITS + 1];
static uint8_t entered;

/* -------------------------------------------------------------------- menu ---- */

enum {
    M_MODE, M_POWER, M_WIDTH, M_SHIFT, M_SPEAKER, M_SQUELCH, M_CTCSS, M_SOUND, M_LEVEL, M_TWIST,
    M_FSK_DEV, M_BAUD, M_LIGHT, M_COUNT
};
static const char *const menu_name[M_COUNT] = {
    "Mode", "Power", "Bandwidth", "Shift", "Speaker", "Squelch (FM)", "CTCSS (FM)",
    "Soundmodem level", "AFSK1k2 level", "AFSK1k2 twist",
    "FSK9k6 deviation", "Baud rate", "Light",
};
static bool menu, editing;
static uint8_t item;

static const uint8_t powers[4] = {0x00, 0x10, 0x40, 0xFF};
static const char *const power_name[4] = {"Minimum", "Low", "Medium", "High"};
static const int32_t shifts[] = {0, -600000, 600000, -1600000, 1600000, -7600000, 7600000, -9400000};
#define SHIFTS (int)(sizeof shifts / sizeof shifts[0])

static int power_index(void)
{
    uint8_t p = settings.power;
    return p < 8u ? 0 : p < 0x20u ? 1 : p < 0xA0u ? 2 : 3;
}

static const char *mode_name(void)
{
    switch (settings.mode) {
    case MODE_FSK:
        return "FSK 9600";
    case MODE_FM:
        return "FM voice";
    case MODE_SOUND:
        return "Soundmodem";
    default:
        return "AFSK 1200";
    }
}

static char *put_ctcss(char *o)
{
    if (!settings.ctcss)
        return put_str(o, "Off");
    return put_str(put_num(o, ctcss_tones[settings.ctcss - 1u], 1, 1), " Hz");
}

static void value_text(unsigned i, char *o)
{
    static const char *const lights[3] = {"Off", "10 s", "On"};
    switch (i) {
    case M_MODE:
        put_str(o, mode_name());
        break;
    case M_POWER:
        put_str(o, power_name[power_index()]);
        break;
    case M_WIDTH:
        put_str(o, settings.narrow ? "12.5 kHz" : "25 kHz");
        break;
    case M_SHIFT:
        put_str(put_num(o, settings.shift / 1000, 1, 3), " MHz");
        break;
    case M_SPEAKER:
        put_str(o, settings.speaker ? "On" : "Off");
        break;
    case M_SQUELCH:
        put_num(o, settings.squelch, 1, 0);
        break;
    case M_CTCSS:
        put_ctcss(o);
        break;
    case M_SOUND:
        put_num(o, settings.sound_level, 1, 0);
        break;
    case M_LEVEL:
        put_num(o, settings.afsk_level, 1, 0);
        break;
    case M_TWIST:
        put_str(put_num(o, settings.twist, 1, 0), " dB");
        break;
    case M_FSK_DEV:
        put_str(put_num(o, settings.fsk_dev * 10, 1, 3), " kHz");
        break;
    case M_BAUD:
        put_num(o, (int32_t)bauds[settings.baud], 1, 0);
        break;
    default:
        put_str(o, lights[settings.light]);
        break;
    }
}

static int clamp(int v, int low, int high)
{
    return v < low ? low : v > high ? high : v;
}
static int turn(int v, int d, int n)
{
    return (v + d + n) % n;
}

static void change(unsigned i, int d)
{
    switch (i) {
    case M_MODE: {
        static const uint8_t modes[4] = {MODE_AFSK, MODE_FSK, MODE_FM, MODE_SOUND};
        int m = 0;
        while (m < 3 && modes[m] != settings.mode)
            m++;
        settings.mode = modes[turn(m, d, 4)];
        tnc_radio_changed();
        break;
    }
    case M_POWER:
        settings.power = powers[clamp(power_index() + d, 0, 3)];
        break;
    case M_WIDTH:
        settings.narrow = !settings.narrow;
        break;
    case M_SHIFT: {
        int k = 0;
        for (int n = 0; n < SHIFTS; n++)
            if (shifts[n] == settings.shift)
                k = n;
        settings.shift = shifts[turn(k, d, SHIFTS)];
        tnc_radio_changed();
        break;
    }
    case M_SPEAKER:
        settings.speaker = !settings.speaker;
        break;
    case M_SQUELCH:
        settings.squelch = (uint8_t)clamp(settings.squelch + d, 0, 9);
        break;
    case M_CTCSS:
        settings.ctcss = (uint8_t)turn(settings.ctcss, d, CTCSS_TONES + 1);
        break;
    case M_SOUND:
        settings.sound_level = (uint8_t)clamp(settings.sound_level + d, 1, SOUND_LEVELS);
        break;
    case M_LEVEL:
        settings.afsk_level = (uint8_t)clamp(settings.afsk_level + d, 10, 127);
        break;
    case M_TWIST:
        settings.twist = (int8_t)clamp(settings.twist + d, -6, 6);
        break;
    case M_FSK_DEV:
        settings.fsk_dev = (uint16_t)clamp(settings.fsk_dev + 10 * d, 100, 400);
        break;
    case M_BAUD: /* in use when the editing ends */
        settings.baud = (uint8_t)turn(settings.baud, d, BAUDS);
        break;
    default:
        settings.light = (uint8_t)turn(settings.light, d, 3);
        break;
    }
    settings_changed();
    /* The rest does not concern the receiver: a frame on its way is not lost by it. */
    if (i == M_MODE || i == M_WIDTH || (i == M_SQUELCH && settings.mode == MODE_FM))
        radio_apply();
    else if (i == M_SPEAKER)
        radio_speaker();
}

static void draw_menu(void)
{
    char s[24];
    lcd_text(0, 0, "Menu");
    put_num(put_str(put_num(s, item + 1, 1, 0), "/"), M_COUNT, 1, 0);
    lcd_text(93, 0, s);
    lcd_rule(0);
    unsigned first = item < 3u ? 0 : item > M_COUNT - 3u ? M_COUNT - 5u : item - 2u;
    /* 9 pixels each instead of 8, so that the inverted one touches no other; from below, as they move down */
    for (unsigned l = 5; l-- > 0u;) {
        lcd_text(6, l + 1u, menu_name[first + l]);
        lcd_down(l + 1u, l + 2u, first + l == item);
    }
    value_text(item, s);
    lcd_text(0, 7, editing ? "> " : "= ");
    lcd_text(12, 7, s);
    if (editing)
        lcd_invert(0, 7, LCD_W);
}

/* ------------------------------------------------------------------ screen ---- */

static void draw_main(void)
{
    char s[24], *o;

    lcd_text(0, 0, mode_name());
    bool host = tnc_host_alive() && (usb_connected() || serial_is_open());
    lcd_text(settings.mode == MODE_SOUND ? 71 : 67, 0, host ? "HOST" : usb_connected() ? "USB" : "");
    put_str(put_num(s, (int32_t)radio_battery() / 10, 1, 1), "V");
    lcd_text(100, 0, s);
    lcd_text(0, 1, "Paxon-Modem");
    if (locked)
        lcd_text(86, 1, "LOCKED");
    else
        lcd_text(LCD_W - 7u * (sizeof FIRMWARE_VERSION - 1u), 1, FIRMWARE_VERSION);

    if (entered) {
        /* "144.8___" */
        for (unsigned i = 0; i < 3u; i++)
            s[i] = i < entered ? entry[i] : '-';
        s[3] = '.';
        for (unsigned i = 3; i < DIGITS; i++)
            s[i + 1u] = i < entered ? entry[i] : '-';
        s[DIGITS + 1u] = 0;
    } else {
        put_num(s, (int32_t)(settings.frequency / 100u), DIGITS, 4);
    }
    lcd_big(0, 2, s);
    if (settings.shift) {
        put_num(s, settings.shift / 100000, 1, 1);
        lcd_text(86, 2, s);
    }
    static const char *const power_short[4] = {"MIN", "LOW", "MID", "HIGH"};
    lcd_text(86, 3, power_short[power_index()]);

    if (radio_sending()) {
        const char *what = radio_calling() ? "CALL TONE" : "SENDING";
        lcd_text(0, 4, what);
        lcd_invert(0, 4, 7u * strlen(what) + 1u);
    } else {
        const char *lock = radio_tx_lock();
        if (lock) {
            put_str(put_str(s, "TX OFF: "), lock);
            lcd_text(0, 4, s);
        } else if (tnc_lost_tx() || tnc_lost_rx() || radio_stats.overruns) {
            uint32_t rx = tnc_lost_rx() + radio_stats.overruns;
            o = put_num(put_str(s, "LOST TX "), (int32_t)(tnc_lost_tx() % 1000u), 1, 0);
            put_num(put_str(o, " RX "), (int32_t)(rx % 1000u), 1, 0);
            lcd_text(0, 4, s);
        }
    }

    if (settings.mode != MODE_FM && settings.mode != MODE_SOUND) {
        o = put_num(put_str(s, "RX "), (int32_t)(radio_stats.received % 100000u), 1, 0);
        o = put_num(put_str(o, " TX "), (int32_t)(radio_stats.sent % 100000u), 1, 0);
        *o = 0;
        lcd_text(0, 5, s);
        lcd_text(0, 6, radio_stats.calls);
    } else if (settings.ctcss && settings.mode == MODE_FM) {
        put_ctcss(put_str(s, "CTCSS "));
        lcd_text(0, 5, s);
    }

    if (!radio_sending()) {
        int r = radio_rssi();
        int bar = clamp(r + 130, 0, 80); /* -130 to -50 dBm */
        lcd_bar(0, 7, 82, (unsigned)bar);
        put_num(s, r, 1, 0);
        lcd_text(86, 7, s);
        if (radio_dcd()) {
            lcd_text(115, 7, "RX");
            lcd_invert(114, 7, 14);
        }
    }
}

static void draw(void)
{
    lcd_clear();
    if (menu)
        draw_menu();
    else
        draw_main();
    lcd_show();
}

/* -------------------------------------------------------------------- keys ---- */

static void set_frequency(uint32_t hz)
{
    if (!frequency_ok(hz) || hz == settings.frequency)
        return;
    settings.frequency = hz;
    settings_changed();
    radio_apply();
    tnc_radio_changed();
}

static void enter(void)
{
    uint32_t f = 0;
    for (unsigned i = 0; i < DIGITS; i++)
        f = f * 10u + (i < entered ? (uint32_t)(entry[i] - '0') : 0u);
    entered = 0;
    set_frequency(f * 100u);
}

static void key(uint8_t k)
{
    light_at = now;
    redraw = true;
    if (k == (KEY_F | KEY_LONG)) {
        locked = !locked;
        return;
    }
    if (locked || (k & KEY_LONG))
        return;
    if (k == KEY_SIDE2) {
        if (radio_talking()) /* there it is the call tone */
            return;
        flashlight = !flashlight;
        if (flashlight)
            FLASHLIGHT_ON();
        else
            FLASHLIGHT_OFF();
        return;
    }
    if (menu) {
        int d = k == KEY_UP ? 1 : k == KEY_DOWN ? -1 : 0;
        if (k == KEY_MENU)
            editing = !editing;
        else if (k == KEY_EXIT && editing)
            editing = false;
        else if (k == KEY_EXIT)
            menu = false;
        else if (d && editing)
            change(item, d);
        else if (d)
            item = (uint8_t)turn(item, -d, M_COUNT);
        return;
    }
    if (k <= KEY_9) {
        if (entered < DIGITS)
            entry[entered++] = (char)('0' + k);
        entry_at = now;
        if (entered == DIGITS)
            enter();
    } else if (k == KEY_MENU) {
        if (entered)
            enter();
        else
            menu = true;
    } else if (k == KEY_EXIT) {
        if (entered)
            entered--;
    } else if (k == KEY_UP || k == KEY_DOWN) {
        entered = 0;
        /* to the next multiple of the step */
        uint32_t f = settings.frequency;
        set_frequency(k == KEY_UP ? (f / STEP_HZ + 1u) * STEP_HZ : (f - 1u) / STEP_HZ * STEP_HZ);
    }
}

void ui_init(void)
{
    draw();
    light_at = ms_ticks;
}

void ui_poll(uint32_t ms)
{
    static bool was_sending, was_calling, was_dcd;
    now = ms;
    /* first the keys: a whole picture takes up to 0.1 s, a short press would get lost */
    if (ms - key_at >= KEY_MS) {
        key_at = ms;
        uint8_t k = keys_poll();
        if (k != KEY_NONE)
            key(k);
        if (!editing && serial_baud() != bauds[settings.baud])
            serial_init(bauds[settings.baud]);
        uint8_t held = locked ? KEY_NONE : keys_held();
        radio_monitor(held == KEY_SIDE1);
        radio_call(held == KEY_SIDE1 || held == KEY_SIDE2);
        if (entered && ms - entry_at >= ENTRY_MS) {
            entered = 0;
            redraw = true;
        }
        bool on = settings.light == LIGHT_ON ||
                  (settings.light == LIGHT_AUTO && ms - light_at < LIGHT_MS);
        if (on != light) {
            light = on;
            if (on)
                BACKLIGHT_ON();
            else
                BACKLIGHT_OFF();
        }
        if (radio_sending() != was_sending || radio_calling() != was_calling) {
            was_sending = radio_sending();
            was_calling = radio_calling();
            redraw = true;
        }
        if (radio_dcd() != was_dcd) {
            was_dcd = !was_dcd;
            redraw = true;
        }
        return;
    }
    if (lcd_feed())
        return;
    if (redraw || ms - draw_at >= DRAW_MS) {
        redraw = false;
        draw_at = ms;
        draw();
    }
}
