/* SPDX-License-Identifier: Apache-2.0
 *
 * An UV-K5 V3 for the tests: runs the finished firmware image. Emulated are the processor
 * (Cortex-M0+: ARMv6-M with interrupts and a pessimistic count of cycles), TIM3, SysTick, ADC,
 * the BK4829 at its three wires, display, SPI flash, keys, a USB host that sets the serial port up,
 * and USART1 with DMA for a host at the programming cable. On the air is another station with a transmitter and a receiver of its own.
 *
 * What it cannot show: whether the real chip does with its registers what we expect. Everything
 * the firmware does wrong by itself it can: accesses to nowhere, writing flash outside of our
 * sector, transmitting outside of the band, too little time or stack.
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "demod.h"
#include "mod.h"

#define HZ 48000000u
#define PI 3.14159265358979323846

/* ------------------------------------------------------------------- state ---- */

static uint8_t flash[0x20000], ram[0x4000];
static uint32_t r[16], n_f, z_f, c_f, v_f, primask, ipsr;
static uint64_t cyc;
static uint32_t pending, enabled; /* interrupts 0..31 */
static bool tick_pending;
static uint8_t prio[32], tick_prio;
static uint32_t regs_a[0x24000 / 4], regs_g[0x1800 / 4];
static uint32_t st_ctrl, st_load;
static uint64_t st_base;
static uint64_t tim_next, tim_last;
static bool tim_on;
static uint64_t next_event;
static char err[256];

/* results */
static uint32_t min_sp, max_round, max_tim_isr, max_bias;
static uint64_t last_feed, isr_start, isr_cycles, isr_since;
static bool fed;
/* the watchdog: runs, takes values, and until when it is busy taking them over */
static bool wdg_on, wdg_open;
static uint64_t wdg_busy;
static bool asleep, reset_wanted;
static uint64_t slept, slept_since;

static void fail(const char *fmt, ...)
{
    if (err[0])
        return;
    va_list a;
    va_start(a, fmt);
    int n = snprintf(err, sizeof err, "%.6f s, pc %08x: ", (double)cyc / HZ, (unsigned)r[15]);
    vsnprintf(err + n, sizeof err - (size_t)n, fmt, a);
    va_end(a);
}

static void event_at(uint64_t t)
{
    if (t < next_event)
        next_event = t;
}

/* --------------------------------------------------------------------- air ---- */

static uint64_t rng;
static double gauss(void)
{
    double u, v;
    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
    u = ((double)(rng >> 11) + 1) / 9007199254740993.0;
    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
    v = (double)(rng >> 11) / 9007199254740992.0;
    return sqrt(-2 * log(u)) * cos(2 * PI * v);
}

#define AIR_FS 192000
typedef struct { double b0, a1, a2, x1, x2, y1, y2; } biquad_t;
static void lp_set(biquad_t *q, double fc)
{
    double w = tan(PI * fc / AIR_FS), k = 1 / (1 + w * sqrt(2.0) + w * w);
    memset(q, 0, sizeof *q);
    q->b0 = w * w * k;
    q->a1 = 2 * (w * w - 1) * k;
    q->a2 = (1 - w * sqrt(2.0) + w * w) * k;
}
static double lp(biquad_t *q, double x)
{
    double y = q->b0 * (x + 2 * q->x1 + q->x2) - q->a1 * q->y1 - q->a2 * q->y2;
    q->x2 = q->x1; q->x1 = x; q->y2 = q->y1; q->y1 = y;
    return y;
}

/* the other station sends */
static bool air_fsk, air_on, air_wanted;
static txgen_t air_gen;
static mod_t air_mod;
static double air_phase, air_bits, air_noise;
static int air_line;
static biquad_t air_lp[2];
static double air_hp, air_hpx, air_v;
static uint64_t air_t; /* cycles of the last step */

static void air_step(void)
{
    double f;
    if (air_wanted && !air_on) {
        air_wanted = false;
        air_on = true;
        txgen_start(&air_gen, air_fsk ? 240 : 45, 3, false);
        mod_init(&air_mod, air_fsk);
        air_bits = 0;
    }
    if (air_on && air_bits <= 0) {
        int b = mod_next(&air_mod, &air_gen);
        if (b < 0)
            air_on = false;
        else
            air_line = b;
        air_bits += AIR_FS / (air_fsk ? 9600.0 : 1200.0);
    }
    if (air_on) {
        air_bits -= 1;
        if (air_fsk) {
            f = air_line ? 2400 : -2400;
        } else {
            air_phase += (air_line ? 2200.0 : 1200.0) / AIR_FS;
            f = 3000 * sin(2 * PI * air_phase);
        }
        f += 300 + air_noise * gauss();
    } else {
        f = 6000 * gauss();
    }
    f = lp(&air_lp[1], lp(&air_lp[0], f));
    double a = exp(-2 * PI * (air_fsk ? 1000.0 : 300.0) / AIR_FS);
    air_hp = a * (air_hp + f - air_hpx);
    air_hpx = f;
    air_v = air_hp;
}

static void air_filters(void)
{
    for (int i = 0; i < 2; i++)
        lp_set(&air_lp[i], air_fsk ? 5000 : 3000);
}

/* ... and receives */
static demod_t mon;
static uint8_t mon_buf[1 << 16];
static uint32_t mon_n;
static double mon_t;
/* The tone generators: a phase of 20 bits, 26 MHz / 256 times a second. They start with REG_30 and
 * turn from then on by REG_71 and REG_72, also while REG_70 has them off (measured). */
static uint32_t nco_phase, nco_phase2, nco_start;
static double nco_next, nco_out; /* the chip works it out 26 MHz / 1024 times a second (measured) */
static double clock_off; /* by so much the processor is faster than it should be */
static bool mon_running;
static uint32_t tx_ms_total;

void demod_frame(const uint8_t *f, unsigned len);
/* sim.c has the function; it calls this one while the emulator runs */
void emu_demod_frame(const uint8_t *f, unsigned len)
{
    if (mon_n + len + 2 <= sizeof mon_buf) {
        mon_buf[mon_n++] = (uint8_t)len;
        mon_buf[mon_n++] = (uint8_t)(len >> 8);
        memcpy(mon_buf + mon_n, f, len);
        mon_n += len;
    }
}

/* ------------------------------------------------------------------ BK4829 ---- */

static uint16_t bk[128];
static uint32_t bk_shift, bk_count;
static bool bk_reading;
static uint32_t bk_writes;
static uint64_t scl_edge;
static uint32_t min_scl = 1000000;
static int rssi_idle, rssi_signal;
/* What the squelch goes by besides the level: high without a signal. Only for FM. */
static int noise_idle;
static bool sq_open;

/* The chip takes a frequency over when REG_30 switches it on, not before: a real one that was told new
 * frequencies while it transmitted sent a carrier without modulation. */
static uint32_t bk_latched;
static uint32_t bk_freq(void) { return bk_latched; }
static bool bk_keyed(void) { return (bk[0x33] & 0x20) && (bk[0x36] >> 8) && (bk[0x30] & 0x02); }
static bool bk_receiving(void) { return bk[0x30] == 0xBFF1 && (bk[0x33] & 0x40); }

static void nco_run(double until);

static void bk_put(uint32_t reg, uint16_t v)
{
    /* unmuted: AFSK, or with the filters off FSK 9600 */
    if (reg == 0x50 && mon_running && (bk[0x50] & 0x8000) && !(v & 0x8000))
        /* without one of the bits 3 to 5 a low-pass at 3 kHz stays */
        demod_init(&mon, (bk[0x2B] & 7) == 7 && (bk[0x2B] & 0x38));
    if (reg >= 0x70 && reg <= 0x72 && bk[0x30])
        nco_run((double)cyc);
    bk[reg] = v;
    if (reg == 0x30 && v) {
        bk_latched = ((uint32_t)bk[0x39] << 16) | bk[0x38];
        nco_phase = nco_phase2 = nco_start;
        nco_next = (double)cyc;
    }
    bk_writes++;
    if (reg == 0x36 || reg == 0x33 || reg == 0x38 || reg == 0x39 || reg == 0x30) {
        if (bk_keyed()) {
            uint32_t f = bk_freq();
            if (!((f >= 14400000 && f <= 14600000) || (f >= 43000000 && f <= 44000000)))
                fail("transmits on %u0 Hz", f);
            if (bk[0x33] & 0x40)
                fail("transmits with the receiver on");
            if ((uint32_t)(bk[0x36] >> 8) > max_bias)
                max_bias = bk[0x36] >> 8;
            if (!mon_running) {
                mon_running = true;
                nco_run((double)cyc);
                mon_t = (double)cyc;
                demod_init(&mon, bk[0x50] >> 15);
            }
        } else {
            mon_running = false;
        }
    }
}

static uint16_t bk_get(uint32_t reg)
{
    if (reg == 0x67)
        return (uint16_t)((air_on ? rssi_signal : rssi_idle) * 2 + 320);
    if (reg == 0x65 || reg == 0x63)
        return (uint16_t)noise_idle;
    if (reg == 0x0C) {
        int level = (air_on ? rssi_signal : rssi_idle) * 2 + 320, noise = noise_idle;
        if (sq_open)
            sq_open = level >= (bk[0x78] & 0xFF) && noise <= (bk[0x4F] >> 8 & 0x7F) && noise <= (bk[0x4D] & 0xFF);
        else
            sq_open = level >= bk[0x78] >> 8 && noise <= (bk[0x4F] & 0x7F) && noise <= (bk[0x4E] & 0xFF);
        return sq_open ? 2 : 0;
    }
    return bk[reg];
}

static void nco_run(double until)
{
    while (nco_next <= until) {
        nco_out = 0;
        nco_phase = (nco_phase + 4u * bk[0x71]) & 0xFFFFF;
        nco_phase2 = (nco_phase2 + 4u * bk[0x72]) & 0xFFFFF;
        if (bk[0x70] & 0x8000)
            nco_out += ((bk[0x70] >> 8) & 127) * 3 * sin(2 * PI * nco_phase / 0x100000);
        if (bk[0x70] & 0x80)
            nco_out += (bk[0x70] & 127) * 3 * sin(2 * PI * nco_phase2 / 0x100000);
        nco_next += HZ / (26e6 / 1024) * (1 + clock_off);
    }
}

/* The other station's receiver, up to now. */
static void monitor(void)
{
    if (!mon_running)
        return;
    double step = HZ / SAMPLE_RATE * (1 + clock_off);
    while (mon_t + step <= (double)cyc) {
        mon_t += step;
        nco_run(mon_t);
        double v = 0;
        if (!(bk[0x50] & 0x8000))
            v = nco_out;
        demod_sample(&mon, (uint16_t)(2048 + v));
    }
    nco_run((double)cyc);
}

/* ------------------------------------------------------------------ display ---- */

static uint8_t lcd[8][132];
static uint32_t lcd_page, lcd_col, lcd_skip;
static bool lcd_lit;

/* ---------------------------------------------------------------- SPI flash ---- */

static uint8_t *nor;
static uint32_t nor_n, nor_cmd, nor_addr, nor_writes;
static bool nor_wel;
static uint64_t nor_busy; /* until then it erases or programs */
static bool nor_open; /* the test restores the calibration */
#define SETTINGS 0x015000u /* two sectors */
#define CALIBRATION 0x010000u

static uint8_t nor_xfer(uint8_t v)
{
    uint8_t out = 0xFF;
    uint32_t n = nor_n++;
    if (n == 0) {
        nor_cmd = v;
        nor_addr = 0;
        if (v != 0x05 && cyc < nor_busy)
            fail("flash command %02x while it is busy", v);
        if (v == 0x06)
            nor_wel = true;
        else if (v != 0x03 && v != 0x02 && v != 0x20 && v != 0x05)
            fail("flash command %02x", v);
    } else if (nor_cmd == 0x05) {
        out = cyc < nor_busy;
    } else if (n < 4) {
        nor_addr = (nor_addr << 8) | v;
        if (n == 3 && (nor_cmd == 0x02 || nor_cmd == 0x20)) {
            if (!nor_wel)
                fail("flash write without enable");
            uint32_t sector = nor_addr & ~0xFFFu;
            if (sector != SETTINGS && sector != SETTINGS + 0x1000 && !(sector == CALIBRATION && nor_open))
                fail("flash write at %06x", nor_addr);
            else if (nor_cmd == 0x20)
                memset(nor + sector, 0xFF, 0x1000);
            nor_wel = false;
            nor_writes++;
            /* the longest times of the data sheet; a reset of the processor does not end them */
            nor_busy = cyc + (nor_cmd == 0x20 ? 300 : 3) * (HZ / 1000);
        }
    } else if (nor_cmd == 0x03) {
        out = nor[nor_addr++ & 0x1FFFFF];
    } else if (nor_cmd == 0x02) {
        nor[nor_addr & 0x1FFFFF] &= v;
        nor_addr = (nor_addr & ~0xFFu) | ((nor_addr + 1) & 0xFFu);
    }
    return out;
}

/* --------------------------------------------------------------------- GPIO ---- */

#define G(port, off) regs_g[((port) * 0x400 + (off)) / 4]
enum { PA = 0, PB = 1, PC = 2, PF = 5 };
static bool com_line(void);
static int key_col = -1, key_row;
static bool ptt;

static uint32_t gpio_in(uint32_t port)
{
    uint32_t v = G(port, 0x14);
    if (port == PB) {
        v |= 0xF400u;
        if (ptt || !com_line())
            v &= ~0x400u;
        if (key_col == 0 || (key_col > 0 && !(v & (1u << (7 - key_col)))))
            v &= ~(0x8000u >> key_row);
        if (((G(PB, 0) >> 18) & 3u) == 0) { /* SDA is an input */
            uint32_t reg = bk_shift & 0x7F, i = bk_count - 8u;
            uint32_t bit = i < 16u ? (bk_get(reg) >> (15u - i)) & 1u : 1u;
            v = (v & ~0x200u) | (bit << 9);
        }
    }
    return v;
}

static void gpio_out(uint32_t port, uint32_t v)
{
    uint32_t old = G(port, 0x14);
    G(port, 0x14) = v;
    uint32_t rise = v & ~old, fall = old & ~v;
    if (port == PF && (fall & 0x200u)) {
        bk_shift = 0;
        bk_count = 0;
        bk_reading = false;
    }
    if (port == PF)
        lcd_lit = (v & 0x100u) != 0;
    if (port == PB && ((rise | fall) & 0x100u)) {
        uint32_t d = (uint32_t)(cyc - scl_edge);
        scl_edge = cyc;
        if (!(G(PF, 0x14) & 0x200u)) {
            if (bk_count && d < min_scl)
                min_scl = d;
            if (rise & 0x100u) {
                bk_count++;
                if (!bk_reading)
                    bk_shift = (bk_shift << 1) | ((v >> 9) & 1u);
                if (bk_count == 8)
                    bk_reading = (bk_shift & 0x80u) != 0;
                if (bk_count == 24 && !bk_reading) {
                    monitor();
                    bk_put((bk_shift >> 16) & 0x7F, (uint16_t)bk_shift);
                }
            }
        }
    }
    if (port == PA && (rise & 8u))
        nor_n = 0;
}

/* ---------------------------------------------------------------------- USB ---- */

static struct {
    uint8_t int_usb, int_in, int_out, e_usb, e_in, e_out, index;
    uint8_t ep0[64], ep0_n, ep0_r, ep0_csr;
    uint8_t in1[64], in1_n, in1_csr;
    uint8_t out2[64], out2_n, out2_r, out2_csr;
    uint8_t addr;
    /* host */
    int step, phase;
    uint32_t replugs;
    uint32_t merged; /* the end of the data and of the status stage came as one interrupt */
    uint64_t at, asked;
    uint8_t answer[512];
    uint32_t answer_n, want;
    bool ready, dtr;
    uint8_t *to; /* bytes for the radio */
    uint32_t to_w, to_r;
    uint8_t *from;
    uint32_t from_n;
    uint32_t naks;
} u;
#define TO_SIZE (1u << 20)

static void usb_irq(void)
{
    if ((u.int_usb & u.e_usb) || (u.int_in & u.e_in) || (u.int_out & u.e_out))
        pending |= 1u << 31;
}

static uint32_t usb_read(uint32_t a)
{
    uint8_t v = 0;
    switch (a) {
    case 0x04: v = u.int_usb; u.int_usb = 0; break;
    case 0x05: v = u.int_out; u.int_out = 0; break;
    case 0x06: v = u.int_in; u.int_in = 0; break;
    case 0x08: v = u.e_usb; break;
    case 0x09: v = u.e_out; break;
    case 0x0A: v = u.e_in; break;
    case 0x0C: return (uint32_t)((double)cyc / (HZ / 1000 * (1 + clock_off))) & 0x7FF; /* of 1 ms */
    case 0x0E: v = u.index; break;
    case 0x10: v = u.ep0_csr; break;
    case 0x11: v = u.ep0_n; break;
    case 0x15: v = u.index == 1 ? u.in1_csr : 0; break;
    case 0x19: v = u.index == 2 ? u.out2_csr : 0; break;
    case 0x1C: v = u.index == 2 ? u.out2_n : 0; break;
    case 0x20: v = u.ep0_r < 64 ? u.ep0[u.ep0_r++] : 0; break;
    case 0x28: v = u.out2_r < 64 ? u.out2[u.out2_r++] : 0; break;
    default: break;
    }
    return v;
}

static void usb_write_reg(uint32_t a, uint8_t v)
{
    switch (a) {
    case 0x00: u.addr = v; break;
    case 0x08: u.e_usb = v; break;
    case 0x09: u.e_out = v; usb_irq(); break;
    case 0x0A: u.e_in = v; usb_irq(); break;
    case 0x0E: u.index = v; break;
    case 0x10:
        if (v & 0x40) {
            u.ep0_csr &= ~0x01;
            if (!(v & 0x02))
                u.ep0_n = 0;
        }
        if (v & 0x80)
            u.ep0_csr &= ~0x10;
        u.ep0_csr |= v & (0x02 | 0x08 | 0x20);
        break;
    case 0x15:
        if (u.index == 1) {
            if (v & 0x08) {
                u.in1_n = 0;
                u.in1_csr = 0;
            }
            u.in1_csr = (uint8_t)((u.in1_csr & ~0x01) | (v & 0x01));
        }
        break;
    case 0x19:
        if (u.index == 2) {
            if (v & 0x10)
                v &= ~0x01;
            u.out2_csr = v & 0x01;
        }
        break;
    case 0x20:
        if (u.ep0_n < 64)
            u.ep0[u.ep0_n++] = v;
        break;
    case 0x24:
        if (u.in1_csr & 1)
            fail("USB: writes into a packet on its way");
        else if (u.in1_n < 64)
            u.in1[u.in1_n++] = v;
        else
            fail("USB: packet too long");
        break;
    default: break;
    }
}

static const struct { uint8_t s[8]; const char *name; } script[] = {
    {{0x80, 6, 0, 1, 0, 0, 64, 0}, "device descriptor"},
    {{0x00, 5, 7, 0, 0, 0, 0, 0}, "address"},
    {{0x80, 6, 0, 2, 0, 0, 255, 0}, "configuration descriptor"},
    {{0x80, 6, 2, 3, 9, 4, 255, 0}, "product string"},
    {{0x00, 9, 1, 0, 0, 0, 0, 0}, "configuration"},
    {{0x21, 0x22, 1, 0, 0, 0, 0, 0}, "DTR"},
};
#define STEPS (int)(sizeof script / sizeof script[0])

static void usb_host(void)
{
    if (cyc < u.at)
        return;
    u.at = cyc + 3000; /* a packet every 60 us */
    if (!u.ready) {
        switch (u.phase) {
        case 0: /* reset */
            if (!(u.e_usb & 4))
                break;
            u.int_usb |= 4;
            u.phase = 1;
            u.at = cyc + HZ / 100;
            break;
        case 1: /* setup */
            if (u.step == STEPS || (u.step == STEPS - 1 && !u.dtr)) {
                u.ready = true;
                break;
            }
            memcpy(u.ep0, script[u.step].s, 8);
            u.ep0_n = 8;
            u.ep0_r = 0;
            u.ep0_csr |= 0x01;
            u.int_in |= 1;
            u.answer_n = 0;
            u.want = script[u.step].s[6];
            u.phase = 2;
            u.asked = cyc;
            break;
        case 2:
            /* A real host tries again after some seconds: here every request has to be answered. */
            if (cyc - u.asked > HZ / 20)
                fail("USB: %s not answered", script[u.step].name);
            if (u.ep0_csr & 0x20) {
                fail("USB: %s refused", script[u.step].name);
                break;
            }
            if (u.ep0_csr & 0x02) { /* data for the host */
                memcpy(u.answer + u.answer_n, u.ep0, u.ep0_n);
                u.answer_n += u.ep0_n;
                u.ep0_n = 0;
                if (u.ep0_csr & 0x08)
                    u.phase = 3;
                u.ep0_csr &= ~0x0A;
                u.int_in |= 1;
            } else if (u.ep0_csr & 0x08) { /* no data */
                u.ep0_csr &= ~0x08;
                u.phase = 3;
            }
            break;
        case 3: /* status stage done */
            u.merged += u.int_in & 1;
            u.int_in |= 1;
            if (script[u.step].s[0] == 0x80) {
                uint32_t n = script[u.step].s[3] == 2 ? u.answer[2] | u.answer[3] << 8 : u.answer[0];
                if (u.answer_n != n || !n)
                    fail("USB: %s with %u of %u bytes", script[u.step].name, u.answer_n, n);
            }
            if (u.step == 2 && u.addr != 7)
                fail("USB: address %u", u.addr);
            u.step++;
            u.phase = 1;
            u.at = cyc + HZ / 1000;
            break;
        }
        usb_irq();
        return;
    }
    if (u.in1_csr & 1) {
        if (u.from_n + u.in1_n <= TO_SIZE) {
            memcpy(u.from + u.from_n, u.in1, u.in1_n);
            u.from_n += u.in1_n;
        }
        u.in1_n = 0;
        u.in1_csr = 0;
        u.int_in |= 2;
    }
    if (u.to_r != u.to_w) {
        if (u.out2_csr & 1) {
            u.naks++;
        } else {
            uint32_t n = u.to_w - u.to_r;
            if (n > 64)
                n = 64;
            for (uint32_t i = 0; i < n; i++)
                u.out2[i] = u.to[u.to_r++ % TO_SIZE];
            u.out2_n = (uint8_t)n;
            u.out2_r = 0;
            u.out2_csr |= 1;
            u.int_out |= 4;
        }
    }
    usb_irq();
}

/* ---------------------------------------------------------------- registers ---- */

#define A(addr) regs_a[((addr) - 0x40000000u) / 4]
#define TIM3 0x40000400u
#define ADC1 0x40012400u
#define SPI1 0x40013000u
#define SPI2 0x40003800u
#define IWDG 0x40003000u
#define USBR 0x40005C00u
#define USART1 0x40013800u
#define SYSCFG 0x40010000u
#define DMA_CH2 0x4002001Cu
#define RCC 0x40021000u

/* The programming cable: USART1 at PA9 and PA10, channel 2 of the DMA takes the bytes. */
static struct {
    uint32_t host_baud; /* 0: no cable */
    uint8_t *to, *from;
    uint32_t to_w, to_r, from_n;
    uint64_t rx_at, tx_at; /* the byte on its way is through */
    uint8_t rx_byte, tx_byte, held;
    bool rx_busy, tx_busy, full; /* full: `held` waits for the shift register */
    uint32_t dma_n;              /* bytes left in the ring */
} com;

/* Bits per cycle of the processor, whose clock is off. */
static double com_host_rate(void) { return com.host_baud / (HZ * (1 + clock_off)); }
static double com_rate(void) { return A(USART1 + 0x08) ? 1.0 / A(USART1 + 0x08) : 0; }
static bool com_fits(void)
{
    double q = com_rate() / com_host_rate();
    return q > 0.98 && q < 1.02;
}

/* The line from the host, which the PTT key shares. */
static bool com_line(void)
{
    if (!com.rx_busy || cyc >= com.rx_at)
        return true;
    uint32_t i = 9 - (uint32_t)((double)(com.rx_at - cyc) * com_host_rate());
    return i == 0 ? false : i > 8 ? true : com.rx_byte >> (i - 1) & 1;
}

static void com_irq(void)
{
    if ((A(USART1 + 0x0C) & 0x80u) && !com.full)
        pending |= 1u << 27;
}

static void com_run(void)
{
    uint32_t cr1 = A(USART1 + 0x0C), ccr = A(DMA_CH2);
    if (com.rx_busy && cyc >= com.rx_at) {
        com.rx_busy = false;
        if ((cr1 & 0x2004u) == 0x2004u && (A(USART1 + 0x14) & 0x40u) && (ccr & 1u)) {
            if ((G(PA, 0) >> 20 & 3u) != 2u || (G(PA, 0x24) >> 8 & 15u) != 1u)
                fail("USART1: PA10 is not its pin");
            if (!(A(RCC + 0x38) & 1u))
                fail("DMA1 without clock");
            if ((A(SYSCFG + 0x08) >> 8 & 0x3Fu) != 7u || A(DMA_CH2 + 8) != USART1 + 4 || (ccr & 0xFB0u) != 0xA0u)
                fail("DMA1: channel 2 does not serve the receiver");
            uint32_t len = A(DMA_CH2 + 4), a = A(DMA_CH2 + 12) - 0x20000000u + len - com.dma_n;
            if (a < sizeof ram)
                ram[a] = com_fits() ? com.rx_byte : (uint8_t)(com.rx_byte * 7 + 0x80);
            else
                fail("DMA outside of the RAM");
            if (--com.dma_n == 0)
                com.dma_n = len;
        }
    }
    if (com.host_baud && !com.rx_busy && com.to_r != com.to_w) {
        com.rx_byte = com.to[com.to_r++ % TO_SIZE];
        com.rx_busy = true;
        com.rx_at = cyc + (uint64_t)(10 / com_host_rate());
    }
    if (com.tx_busy && cyc >= com.tx_at) {
        com.tx_busy = false;
        if (com.host_baud && com.from_n < TO_SIZE)
            com.from[com.from_n++] = com_fits() ? com.tx_byte : 0;
    }
    if (com.full && !com.tx_busy && (cr1 & 0x2008u) == 0x2008u && com_rate() > 0) {
        if ((G(PA, 0) >> 18 & 3u) != 2u || (G(PA, 0x24) >> 4 & 15u) != 1u)
            fail("USART1: PA9 is not its pin");
        com.tx_byte = com.held;
        com.full = false;
        com.tx_busy = true;
        com.tx_at = cyc + (uint64_t)(10 / com_rate());
    }
    com_irq();
    if (com.rx_busy)
        event_at(com.rx_at);
    if (com.tx_busy)
        event_at(com.tx_at);
}

static uint8_t spi_in[2], spi_have[2];
static uint64_t spi_at[2]; /* then the byte is through; interrupts go on meanwhile */
static double battery_v;
static uint32_t air_only; /* the other station sends on this frequency (10 Hz), 0: on any */

/* a conversion takes 54 cycles of 12 MHz */
static bool adc_new;
static uint64_t adc_at;
static uint32_t adc_v;

static uint32_t adc_value(void)
{
    if ((A(ADC1 + 0x38) & 0x1F) == 8)
        return (uint32_t)(battery_v * 100 * 2000 / 760);
    if (!bk_receiving())
        return 2048;
    while (air_t + HZ / AIR_FS <= cyc) {
        air_t += HZ / AIR_FS;
        air_step();
    }
    double v = 2048 + gauss() + 0.065 * (air_only && bk_freq() != air_only ? 2000 * gauss() : air_v);
    return v < 0 ? 0 : v > 4095 ? 4095 : (uint32_t)v;
}

static void tim_update(void)
{
    bool on = A(TIM3) & 1;
    if (on && !tim_on)
        tim_last = cyc;
    /* no preload: a new period counts at once */
    tim_next = tim_last + (uint64_t)(A(TIM3 + 0x28) + 1) * (A(TIM3 + 0x2C) + 1);
    tim_on = on;
    if (tim_on)
        event_at(tim_next);
}

static uint32_t io_read(uint32_t a, unsigned size)
{
    if (a == TIM3 + 0x24 && tim_on)
        return (uint32_t)((cyc - tim_last) / (A(TIM3 + 0x28) + 1));
    if (a >= 0x50000000u && a < 0x50001800u) {
        uint32_t port = (a >> 10) & 7;
        if ((a & 0x3FC) == 0x10)
            return gpio_in(port);
        return regs_g[(a - 0x50000000u) / 4];
    }
    if (a >= 0xE000E000u && a < 0xE000F000u) {
        if (a == 0xE000E018u)
            return st_load - (uint32_t)((cyc - st_base) % (st_load + 1u));
        if (a == 0xE000E014u)
            return st_load;
        if (a == 0xE000E010u)
            return st_ctrl;
        if (a == 0xE000E100u || a == 0xE000E180u)
            return enabled;
        if (a == 0xE000E200u || a == 0xE000E280u)
            return pending;
        if (a >= 0xE000E400u && a < 0xE000E420u) {
            uint32_t i = a - 0xE000E400u;
            return prio[i] | prio[i + 1] << 8 | prio[i + 2] << 16 | (uint32_t)prio[i + 3] << 24;
        }
        if (a == 0xE000ED20u)
            return (uint32_t)tick_prio << 24;
        return 0;
    }
    if (a < 0x40000000u || a >= 0x40024000u) {
        fail("reads %08x", a);
        return 0;
    }
    if (a >= USBR && a < USBR + 0x40) {
        uint32_t v = usb_read(a - USBR);
        return v; /* 16 bits have only OUT_COUNT, always below 256, and the number of the frame */
    }
    switch (a & ~3u) {
    case IWDG + 0x0C: return cyc < wdg_busy ? 3 : 0; /* PVU, RVU */
    case ADC1: return adc_new && cyc >= adc_at ? 2 : 0; /* EOC */
    case ADC1 + 0x08: return A(ADC1 + 0x08) & ~4u;
    case ADC1 + 0x50:
        if (adc_new && cyc < adc_at)
            fail("ADC: read during a conversion");
        adc_new = false;
        return adc_v;
    case USART1: return (com.full ? 0u : 0x80u) | (com.full || com.tx_busy ? 0u : 0x40u);
    case DMA_CH2 + 4: return com.dma_n;
    case SPI1 + 0x08: return 2u | (spi_have[0] && cyc >= spi_at[0]);
    case SPI2 + 0x08: return 2u | (spi_have[1] && cyc >= spi_at[1]);
    case SPI1 + 0x0C: spi_have[0] = 0; return spi_in[0];
    case SPI2 + 0x0C: spi_have[1] = 0; return spi_in[1];
    default: break;
    }
    uint32_t v = A(a & ~3u);
    return v >> (8 * (a & 3));
}

static void lcd_byte(uint8_t v)
{
    if (G(PB, 0x14) & 4u)
        fail("display: byte without select");
    if (G(PA, 0x14) & 0x40u) {
        if (lcd_col < 132)
            lcd[lcd_page][lcd_col] = v;
        lcd_col++;
    } else if (lcd_skip) {
        lcd_skip = 0;
    } else if (v == 0x81) {
        lcd_skip = 1;
    } else if ((v & 0xF8) == 0xB0) {
        lcd_page = v & 7;
    } else if ((v & 0xF0) == 0x10) {
        lcd_col = (lcd_col & 0x0F) | (uint32_t)(v & 0x0F) << 4;
    } else if ((v & 0xF0) == 0x00) {
        lcd_col = (lcd_col & 0xF0) | (v & 0x0F);
    }
}

static void io_write(uint32_t a, uint32_t v, unsigned size)
{
    if (a >= 0x50000000u && a < 0x50001800u) {
        uint32_t port = (a >> 10) & 7, off = a & 0x3FC;
        if (off == 0x18)
            gpio_out(port, (G(port, 0x14) & ~(v >> 16)) | (v & 0xFFFF));
        else if (off == 0x28)
            gpio_out(port, G(port, 0x14) & ~v);
        else if (off == 0x14)
            gpio_out(port, v);
        else
            regs_g[(a - 0x50000000u) / 4] = v;
        return;
    }
    if (a >= 0xE000E000u && a < 0xE000F000u) {
        if (a == 0xE000E010u) {
            st_ctrl = v;
            st_base = cyc;
            event_at(cyc + st_load + 1u);
        } else if (a == 0xE000E014u) {
            st_load = v;
        } else if (a == 0xE000E100u) {
            enabled |= v;
        } else if (a == 0xE000E180u) {
            enabled &= ~v;
        } else if (a == 0xE000E280u) {
            pending &= ~v;
        } else if (a >= 0xE000E400u && a < 0xE000E420u) {
            for (unsigned i = 0; i < 4; i++)
                prio[a - 0xE000E400u + i] = (uint8_t)(v >> (8 * i)) & 0xC0;
        } else if (a == 0xE000ED20u) {
            tick_prio = (uint8_t)(v >> 24) & 0xC0;
        } else if (a == 0xE000ED0Cu && v == 0x05FA0004u) {
            reset_wanted = true;
        }
        return;
    }
    if (a < 0x40000000u || a >= 0x40024000u) {
        fail("writes %08x", a);
        return;
    }
    if (a >= USBR && a < USBR + 0x40) {
        usb_write_reg(a - USBR, (uint8_t)v);
        return;
    }
    if (a == SPI1 + 0x0C) {
        lcd_byte((uint8_t)v);
        spi_have[0] = 1;
        spi_at[0] = cyc + 8 * 64;
        return;
    }
    if (a == SPI2 + 0x0C) {
        if (G(PA, 0x14) & 8u)
            fail("flash: byte without select");
        spi_in[1] = nor_xfer((uint8_t)v);
        spi_have[1] = 1;
        spi_at[1] = cyc + 8 * 4;
        return;
    }
    if (size != 4)
        fail("%u bytes to register %08x", size, a);
    A(a) = v;
    if (a >= USART1 && a < USART1 + 0x1C) {
        if (a == USART1 + 4) {
            if (com.full)
                fail("USART1: overwrites a byte");
            com.held = (uint8_t)v;
            com.full = true;
        }
        com_run();
    }
    if (a == DMA_CH2 + 4) {
        if (A(DMA_CH2) & 1u)
            fail("DMA1: a new length while channel 2 runs");
        com.dma_n = v;
    }
    if (a == ADC1 + 0x08 && (v & 0x400000u)) {
        if (adc_new && cyc < adc_at)
            fail("ADC: started during a conversion");
        adc_v = adc_value();
        adc_new = true;
        adc_at = cyc + 54 * 4;
    }
    if ((a & ~0x3FFu) == TIM3) {
        if (a == TIM3 + 0x10)
            pending &= ~(1u << 16);
        tim_update();
    } else if (a == IWDG && v == 0xCCCC) {
        wdg_on = true;
        wdg_open = false;
        last_feed = cyc;
    } else if (a == IWDG && v == 0x5555) {
        wdg_open = true;
    } else if (a == IWDG + 4 || a == IWDG + 8) {
        /* a real one may not keep what it gets while it stands still */
        if (!wdg_on || !wdg_open)
            fail("watchdog: value %x before it runs and is open", v);
        wdg_busy = cyc + 5u * 32u * (HZ / 32768u);
    } else if (a == IWDG && v == 0xAAAA) {
        uint64_t gap = cyc - last_feed;
        /* 4096 * 4 / 32768 s after the reset */
        uint64_t limit = wdg_busy ? (uint64_t)(A(IWDG + 8) + 1u) * (4u << (A(IWDG + 4) & 7u)) * (HZ / 32768u)
                                  : HZ / 2u;
        if (cyc < wdg_busy)
            fail("watchdog: fed before it has taken the new values");
        if (wdg_on && gap > limit)
            fail("watchdog: not fed for %u ms", (unsigned)(gap / (HZ / 1000u)));
        if (fed && gap > max_round)
            max_round = (uint32_t)gap;
        fed = true;
        wdg_open = false;
        last_feed = cyc;
    }
}

/* ---------------------------------------------------------------- processor ---- */

static uint32_t load(uint32_t a, unsigned size)
{
    if (a & (size - 1)) {
        fail("unaligned read %08x", a);
        return 0;
    }
    uint8_t *p;
    cyc += 2;
    if (a >= 0x20000000u && a < 0x20004000u)
        p = ram + (a - 0x20000000u);
    else if (a >= 0x08000000u && a < 0x08020000u) {
        p = flash + (a - 0x08000000u);
        cyc += 1;
    } else {
        uint32_t v = io_read(a, size);
        return size == 4 ? v : size == 2 ? v & 0xFFFF : v & 0xFF;
    }
    if (size == 4)
        return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
    return size == 2 ? (uint32_t)(p[0] | p[1] << 8) : p[0];
}

static void store(uint32_t a, uint32_t v, unsigned size)
{
    if (a & (size - 1)) {
        fail("unaligned write %08x", a);
        return;
    }
    if (a >= 0x20000000u && a < 0x20004000u) {
        uint8_t *p = ram + (a - 0x20000000u);
        cyc += 2;
        for (unsigned i = 0; i < size; i++)
            p[i] = (uint8_t)(v >> (8 * i));
        return;
    }
    cyc += a >= 0x50000000u && a < 0x50001800u ? 1 : 2;
    io_write(a, v, size);
}

static void set_sp(uint32_t v)
{
    r[13] = v & ~3u;
    if (r[13] < min_sp)
        min_sp = r[13];
}

static uint32_t nz(uint32_t v)
{
    n_f = v >> 31;
    z_f = v == 0;
    return v;
}
static uint32_t adc(uint32_t a, uint32_t b, uint32_t c)
{
    uint64_t s = (uint64_t)a + b + c;
    uint32_t v = (uint32_t)s;
    c_f = (uint32_t)(s >> 32);
    v_f = ((a ^ v) & (b ^ v)) >> 31;
    return nz(v);
}

static int current_prio(void)
{
    return ipsr == 0 ? 256 : ipsr == 15 ? tick_prio : ipsr >= 16 ? prio[ipsr - 16] : -1;
}

static void enter(uint32_t exc)
{
    uint32_t psr = n_f << 31 | z_f << 30 | c_f << 29 | v_f << 28 | ipsr;
    uint32_t align = (r[13] >> 2) & 1;
    uint32_t sp = (r[13] - 32) & ~7u;
    uint32_t f[8] = {r[0], r[1], r[2], r[3], r[12], r[14], r[15], psr | align << 9};
    for (unsigned i = 0; i < 8; i++)
        store(sp + 4 * i, f[i], 4);
    r[14] = ipsr ? 0xFFFFFFF1u : 0xFFFFFFF9u;
    set_sp(sp);
    if (!ipsr)
        isr_since = cyc;
    ipsr = exc;
    r[15] = load(0x08002800u + 4 * exc, 4) & ~1u;
    if (exc == 32)
        isr_start = cyc;
}

static void leave(void)
{
    if (ipsr == 32) {
        uint32_t d = (uint32_t)(cyc - isr_start) + 16;
        if (d > max_tim_isr)
            max_tim_isr = d;
    }
    uint32_t sp = r[13];
    r[0] = load(sp, 4); r[1] = load(sp + 4, 4); r[2] = load(sp + 8, 4); r[3] = load(sp + 12, 4);
    r[12] = load(sp + 16, 4); r[14] = load(sp + 20, 4); r[15] = load(sp + 24, 4) & ~1u;
    uint32_t psr = load(sp + 28, 4);
    r[13] = (sp + 32) | (psr >> 9 & 1) << 2;
    n_f = psr >> 31; z_f = psr >> 30 & 1; c_f = psr >> 29 & 1; v_f = psr >> 28 & 1;
    ipsr = psr & 63;
    if (!ipsr)
        isr_cycles += cyc - isr_since;
}

static void interrupts(void)
{
    if (primask)
        return;
    int best = current_prio();
    uint32_t exc = 0;
    if (tick_pending && tick_prio < best) {
        best = tick_prio;
        exc = 15;
    }
    uint32_t p = pending & enabled;
    for (unsigned i = 0; p; i++, p >>= 1) {
        if ((p & 1) && prio[i] < best) {
            best = prio[i];
            exc = 16 + i;
        }
    }
    if (!exc)
        return;
    if (exc == 15)
        tick_pending = false;
    else
        pending &= ~(1u << (exc - 16));
    enter(exc);
}

static void events(void)
{
    next_event = cyc + 3000;
    if (st_ctrl & 1) {
        static uint64_t ticks;
        uint64_t n = (cyc - st_base) / (st_load + 1u);
        if (n != ticks) {
            if (n > ticks && (st_ctrl & 2))
                tick_pending = true;
            ticks = n;
        }
        event_at(st_base + (n + 1) * (st_load + 1u));
    }
    if (tim_on) {
        if (cyc >= tim_next) {
            tim_last = tim_next;
            tim_next += (uint64_t)(A(TIM3 + 0x28) + 1) * (A(TIM3 + 0x2C) + 1);
            A(TIM3 + 0x10) |= 1;
            if (A(TIM3 + 0x0C) & 1) {
                if (pending & (1u << 16))
                    fail("TIM3 interrupt lost");
                pending |= 1u << 16;
            }
        }
        event_at(tim_next);
    }
    usb_host();
    com_run();
    monitor();
}

static void branch(uint32_t to)
{
    r[15] = to & ~1u;
    cyc += 2; /* one more than the core: flash */
}

static void bx(uint32_t to)
{
    if (ipsr && (to & 0xFFFFFFF0u) == 0xFFFFFFF0u) {
        leave();
        return;
    }
    if (!(to & 1))
        fail("leaves Thumb: %08x", to);
    branch(to);
}

static void step(void)
{
    uint32_t pc = r[15];
    if (pc < 0x08002800u || pc >= 0x08020000u) {
        fail("runs outside of the flash");
        return;
    }
    uint32_t op = flash[pc - 0x08000000u] | flash[pc - 0x08000000u + 1] << 8;
    r[15] = pc + 2;
    cyc += 1;
    /* a wait state for every word of the flash: worse than with its prefetch */
    if (!(pc & 2))
        cyc += 1;
    uint32_t d = op & 7, m = op >> 3 & 7, i5 = op >> 6 & 31, t, a, b;
    switch (op >> 11) {
    case 0x00: /* LSL */
        t = r[m];
        if (i5) {
            c_f = t >> (32 - i5) & 1;
            t <<= i5;
        }
        r[d] = nz(t);
        break;
    case 0x01: /* LSR */
        t = r[m];
        c_f = i5 ? t >> (i5 - 1) & 1 : t >> 31;
        r[d] = nz(i5 ? t >> i5 : 0);
        break;
    case 0x02: /* ASR */
        t = r[m];
        c_f = i5 ? t >> (i5 - 1) & 1 : t >> 31;
        r[d] = nz((uint32_t)((int32_t)t >> (i5 ? i5 : 31)));
        break;
    case 0x03: /* ADD, SUB */
        b = op & 0x400 ? op >> 6 & 7 : r[op >> 6 & 7];
        r[d] = op & 0x200 ? adc(r[m], ~b, 1) : adc(r[m], b, 0);
        break;
    case 0x04: r[op >> 8 & 7] = nz(op & 0xFF); break;
    case 0x05: adc(r[op >> 8 & 7], ~(op & 0xFF), 1); break;
    case 0x06: r[op >> 8 & 7] = adc(r[op >> 8 & 7], op & 0xFF, 0); break;
    case 0x07: r[op >> 8 & 7] = adc(r[op >> 8 & 7], ~(op & 0xFF), 1); break;
    case 0x08:
        if (op & 0x400) {
            uint32_t hd = d | (op >> 4 & 8), hm = op >> 3 & 15;
            uint32_t vm = hm == 15 ? pc + 4 : r[hm];
            switch (op >> 8 & 3) {
            case 0:
                t = (hd == 15 ? pc + 4 : r[hd]) + vm;
                if (hd == 15) branch(t);
                else if (hd == 13) set_sp(t);
                else r[hd] = t;
                break;
            case 1: adc(hd == 15 ? pc + 4 : r[hd], ~vm, 1); break;
            case 2:
                if (hd == 15) branch(vm);
                else if (hd == 13) set_sp(vm);
                else r[hd] = vm;
                break;
            default:
                if (op & 0x80)
                    r[14] = (pc + 2) | 1;
                bx(vm);
                break;
            }
            break;
        }
        a = r[d];
        b = r[m];
        switch (op >> 6 & 15) {
        case 0: r[d] = nz(a & b); break;
        case 1: r[d] = nz(a ^ b); break;
        case 2:
            b &= 0xFF;
            if (b) c_f = b <= 32 ? a >> (32 - b) & 1 : 0;
            r[d] = nz(b < 32 ? a << b : 0);
            break;
        case 3:
            b &= 0xFF;
            if (b) c_f = b <= 32 ? a >> (b - 1) & 1 : 0;
            r[d] = nz(b < 32 ? a >> b : 0);
            break;
        case 4:
            b &= 0xFF;
            if (b) c_f = b < 32 ? a >> (b - 1) & 1 : a >> 31;
            r[d] = nz((uint32_t)((int32_t)a >> (b < 32 ? b : 31)));
            break;
        case 5: r[d] = adc(a, b, c_f); break;
        case 6: r[d] = adc(a, ~b, c_f); break;
        case 7:
            b &= 0xFF;
            if (b) {
                uint32_t k = b & 31;
                if (k) a = a >> k | a << (32 - k);
                c_f = a >> 31;
            }
            r[d] = nz(a);
            break;
        case 8: nz(a & b); break;
        case 9: r[d] = adc(~b, 0, 1); break;
        case 10: adc(a, ~b, 1); break;
        case 11: adc(a, b, 0); break;
        case 12: r[d] = nz(a | b); break;
        case 13: r[d] = nz(a * b); break;
        case 14: r[d] = nz(a & ~b); break;
        default: r[d] = nz(~b); break;
        }
        break;
    case 0x09: r[op >> 8 & 7] = load(((pc + 4) & ~3u) + (op & 0xFF) * 4, 4); break;
    case 0x0A:
    case 0x0B:
        a = r[m] + r[op >> 6 & 7];
        switch (op >> 9 & 7) {
        case 0: store(a, r[d], 4); break;
        case 1: store(a, r[d], 2); break;
        case 2: store(a, r[d], 1); break;
        case 3: r[d] = (uint32_t)(int8_t)load(a, 1); break;
        case 4: r[d] = load(a, 4); break;
        case 5: r[d] = load(a, 2); break;
        case 6: r[d] = load(a, 1); break;
        default: r[d] = (uint32_t)(int16_t)load(a, 2); break;
        }
        break;
    case 0x0C: store(r[m] + i5 * 4, r[d], 4); break;
    case 0x0D: r[d] = load(r[m] + i5 * 4, 4); break;
    case 0x0E: store(r[m] + i5, r[d], 1); break;
    case 0x0F: r[d] = load(r[m] + i5, 1); break;
    case 0x10: store(r[m] + i5 * 2, r[d], 2); break;
    case 0x11: r[d] = load(r[m] + i5 * 2, 2); break;
    case 0x12: store(r[13] + (op & 0xFF) * 4, r[op >> 8 & 7], 4); break;
    case 0x13: r[op >> 8 & 7] = load(r[13] + (op & 0xFF) * 4, 4); break;
    case 0x14: r[op >> 8 & 7] = ((pc + 4) & ~3u) + (op & 0xFF) * 4; break;
    case 0x15: r[op >> 8 & 7] = r[13] + (op & 0xFF) * 4; break;
    case 0x16:
    case 0x17:
        if ((op & 0xFF00) == 0xB000) {
            t = (op & 0x7F) * 4;
            set_sp(op & 0x80 ? r[13] - t : r[13] + t);
        } else if ((op & 0xFF00) == 0xB200) {
            t = r[m];
            r[d] = (op >> 6 & 3) == 0 ? (uint32_t)(int16_t)t : (op >> 6 & 3) == 1 ? (uint32_t)(int8_t)t
                 : (op >> 6 & 3) == 2 ? t & 0xFFFF : t & 0xFF;
        } else if ((op & 0xFE00) == 0xB400) { /* PUSH */
            uint32_t n = 0;
            for (unsigned i = 0; i < 9; i++) n += op >> i & 1;
            a = r[13] - 4 * n;
            set_sp(a);
            for (unsigned i = 0; i < 9; i++)
                if (op >> i & 1) {
                    store(a, r[i == 8 ? 14 : i], 4);
                    cyc -= 1;
                    a += 4;
                }
        } else if ((op & 0xFE00) == 0xBC00) { /* POP */
            a = r[13];
            t = 0;
            for (unsigned i = 0; i < 9; i++)
                if (op >> i & 1) {
                    uint32_t v = load(a, 4);
                    cyc -= 1;
                    a += 4;
                    if (i == 8) t = v;
                    else r[i] = v;
                }
            r[13] = a;
            if (op & 0x100) bx(t);
        } else if ((op & 0xFFEF) == 0xB662) {
            primask = op >> 4 & 1;
        } else if ((op & 0xFF00) == 0xBA00) {
            t = r[m];
            if ((op >> 6 & 3) == 0) r[d] = t >> 24 | (t >> 8 & 0xFF00) | (t << 8 & 0xFF0000) | t << 24;
            else if ((op >> 6 & 3) == 1) r[d] = (t >> 8 & 0xFF00FF) | (t << 8 & 0xFF00FF00);
            else r[d] = (uint32_t)(int16_t)(t >> 8 & 0xFF | t << 8);
        } else if (op == 0xBF30) { /* WFI */
            asleep = true;
        } else if ((op & 0xFF0F) != 0xBF00) {
            fail("instruction %04x", op);
        }
        break;
    case 0x18:
    case 0x19: { /* STM, LDM */
        uint32_t n = op >> 8 & 7;
        a = r[n];
        for (unsigned i = 0; i < 8; i++)
            if (op >> i & 1) {
                if (op & 0x800) r[i] = load(a, 4);
                else store(a, r[i], 4);
                cyc -= 1;
                a += 4;
            }
        if (!(op & 0x800) || !(op >> n & 1)) r[n] = a;
        break;
    }
    case 0x1A:
    case 0x1B: {
        bool y;
        switch (op >> 9 & 7) {
        case 0: y = z_f; break;
        case 1: y = c_f; break;
        case 2: y = n_f; break;
        case 3: y = v_f; break;
        case 4: y = c_f && !z_f; break;
        case 5: y = n_f == v_f; break;
        case 6: y = !z_f && n_f == v_f; break;
        default: y = true; fail("instruction %04x", op); break;
        }
        if (y != (op >> 8 & 1)) branch(pc + 4 + (uint32_t)((int32_t)(int8_t)op * 2));
        break;
    }
    case 0x1C: branch(pc + 4 + (uint32_t)((int32_t)(op << 21) >> 20)); break;
    case 0x1E: {
        uint32_t o2 = flash[pc - 0x08000000u + 2] | flash[pc - 0x08000000u + 3] << 8;
        r[15] = pc + 4;
        cyc += 1;
        if ((o2 & 0xD000) == 0xD000) { /* BL */
            uint32_t s = op >> 10 & 1, i1 = !((o2 >> 13 & 1) ^ s), i2 = !((o2 >> 11 & 1) ^ s);
            uint32_t off = i1 << 23 | i2 << 22 | (op & 0x3FF) << 12 | (o2 & 0x7FF) << 1;
            if (s) off |= 0xFF000000u;
            r[14] = (pc + 4) | 1;
            branch(pc + 4 + off);
        } else if ((op & 0xFFF0) == 0xF380) { /* MSR */
            if ((o2 & 0xFF) == 16) primask = r[op & 15] & 1;
            else if ((o2 & 0xFF) == 8) set_sp(r[op & 15]);
            else fail("MSR %02x", o2 & 0xFF);
        } else if (op == 0xF3EF) { /* MRS */
            uint32_t s = o2 & 0xFF;
            r[o2 >> 8 & 15] = s == 16 ? primask : s == 8 ? r[13] : s == 5 ? ipsr : 0;
        } else if (op != 0xF3BF) { /* DSB, DMB, ISB */
            fail("instruction %04x %04x", op, o2);
        }
        break;
    }
    default:
        fail("instruction %04x", op);
        break;
    }
}

/* --------------------------------------------------------------- for the tests ---- */

int emu_active;

/* The processor starts again. The radio chip, the RAM and what is around the device stay as they
 * are; the USB host finds the device anew. */
static void cpu_reset(void)
{
    uint8_t *to = u.to, *from = u.from;
    bool dtr = u.dtr;
    memset(&u, 0, sizeof u);
    u.to = to;
    u.from = from;
    u.dtr = dtr;
    u.at = com.host_baud ? UINT64_MAX : cyc + HZ / 2;
    com.full = com.tx_busy = false;
    com.dma_n = 0;
    memset(regs_a, 0, sizeof regs_a);
    memset(regs_g, 0, sizeof regs_g);
    memset(r, 0, sizeof r);
    memset(prio, 0, sizeof prio);
    next_event = 0;
    pending = enabled = 0;
    tick_pending = tim_on = adc_new = false;
    st_ctrl = st_load = 0;
    primask = ipsr = 0;
    n_f = z_f = c_f = v_f = 0;
    nor_n = 0;
    fed = asleep = reset_wanted = false;
    wdg_on = wdg_open = false;
    wdg_busy = 0;
    r[13] = load(0x08002800u, 4);
    r[15] = load(0x08002804u, 4) & ~1u;
}

/* SPI flash: 0 without calibration, 1 with it, 2 as it was: switched off and on again. `baud`: the host is at
 * the programming cable, nothing at the USB; 0: at the USB. */
void emu_init(const uint8_t *image, uint32_t len, int nor_flash, int dtr, uint32_t baud)
{
    com.host_baud = baud;
    com.to_w = com.to_r = com.from_n = 0;
    com.rx_busy = false;
    emu_active = 1;
    if (!nor) {
        nor = malloc(1 << 21);
        u.to = malloc(TO_SIZE);
        u.from = malloc(TO_SIZE);
        com.to = malloc(TO_SIZE);
        com.from = malloc(TO_SIZE);
    }
    u.dtr = dtr != 0;
    memset(flash, 0xFF, sizeof flash);
    memcpy(flash + 0x2800, image, len);
    for (unsigned i = 0; i < sizeof ram; i++)
        ram[i] = (uint8_t)(i * 37 + 11); /* anything but zero */
    if (nor_flash != 2)
        memset(nor, 0xFF, 1 << 21);
    if (nor_flash == 1) {
        for (unsigned i = 0; i < 0x200; i++)
            nor[0x10000 + i] = (uint8_t)(i * 7 + (i >> 8)); /* every place different */
        for (unsigned b = 0; b < 2; b++) /* squelch */
            for (unsigned l = 0; l < 10; l++) {
                uint8_t *q = nor + 0x10000 + 0x60 * b + l, s = (uint8_t)(b * 2 + l * 3);
                q[0x00] = 70 + s, q[0x10] = 66 + s; /* level */
                q[0x20] = 50 - s, q[0x30] = 54 - s; /* noise */
                q[0x40] = 90 - s, q[0x50] = 86 - s; /* glitches */
            }
        static const uint8_t p[3][3] = {{40, 42, 45}, {70, 74, 80}, {120, 126, 134}};
        for (unsigned b = 0; b < 7; b++)
            memcpy(nor + 0x100D0 + b * 16, p, 9);
        static const uint8_t misc[8] = {5, 0, 0x46, 0, 0x50, 0, 0x2C, 0x0E};
        memcpy(nor + 0x10188, misc, 8);
        nor[0x10146] = 0xD0; /* 2000 */
        nor[0x10147] = 0x07;
    }
    memset(bk, 0, sizeof bk);
    bk[0x71] = 0x1000; /* what a real one has there is unknown: not zero */
    bk[0x72] = 0x2A00;
    memset(lcd, 0xAA, sizeof lcd);
    memset(&air_gen, 0, sizeof air_gen);
    memset(&mon, 0, sizeof mon);
    txq_init();
    rng = 88172645463325252ull;
    air_fsk = air_on = air_wanted = false;
    air_noise = 1000;
    air_hp = air_hpx = air_v = 0;
    air_t = 0;
    air_filters();
    mon_n = 0;
    mon_running = false;
    rssi_idle = -124;
    rssi_signal = -90;
    noise_idle = 70;
    sq_open = false;
    battery_v = 7.9;
    air_only = 0;
    clock_off = 0;
    spi_at[0] = spi_at[1] = 0;
    nco_phase = nco_phase2 = nco_start = 0;
    err[0] = 0;
    cyc = 0;
    max_round = max_tim_isr = max_bias = 0;
    isr_cycles = slept = slept_since = 0;
    nor_writes = 0;
    nor_busy = 0;
    nor_open = false;
    key_col = -1;
    ptt = false;
    min_scl = 1000000;
    cpu_reset();
    min_sp = r[13];
}

void emu_ms(uint32_t ms)
{
    uint64_t end = cyc + (uint64_t)ms * (HZ / 1000);
    while (cyc < end && !err[0]) {
        if (cyc >= next_event)
            events();
        if (tick_pending || (pending & enabled)) {
            asleep = false;
            interrupts();
        }
        if (asleep) {
            uint64_t to = next_event < end ? next_event : end;
            if (to > cyc) {
                slept += to - cyc;
                cyc = to;
            }
            continue;
        }
        step();
        if (reset_wanted)
            cpu_reset();
    }
}

/* The firmware goes astray: into its handler for that, or (0) the watchdog resets it. */
void emu_crash(int fault)
{
    asleep = false;
    if (fault)
        enter(3);
    else
        cpu_reset();
}
/* The cable is unplugged and plugged in again. What the host had not yet got rid of is gone. */
void emu_replug(int dtr)
{
    com.host_baud = 0;
    u.ready = false;
    u.step = u.phase = 0;
    u.dtr = dtr != 0;
    /* each time 5 us later: at another point of the bits that the radio sends */
    u.at = cyc + HZ / 10 + u.replugs++ * (HZ / 190000);
    u.ep0_csr = u.in1_csr = u.out2_csr = 0;
    u.ep0_n = u.in1_n = 0;
    u.to_r = u.to_w;
}
/* The cable is unplugged: 3 ms later the bus counts as asleep. Or (1) the computer wakes up again. */
void emu_bus_silent(int resume)
{
    u.int_usb |= resume ? 2 : 1;
    u.at = resume ? cyc + HZ / 100 : UINT64_MAX;
    if (!resume)
        u.to_r = u.to_w;
    usb_irq();
}
/* The rate of the host at the programming cable from now on; the USB stays as it is. */
void emu_host_baud(uint32_t baud) { com.host_baud = baud; }
void emu_air_only(uint32_t f) { air_only = f; }
/* The processor is faster by this share; the phase (20 bits) at which the tone generator starts. */
void emu_clock(double off, uint32_t phase)
{
    clock_off = off;
    nco_start = phase;
}

const char *emu_error(void) { return err; }
int emu_usb_ready(void) { return u.ready; }
/* The host is at the cable when there is one. */
void emu_host(const uint8_t *p, uint32_t n)
{
    while (n--) {
        if (com.host_baud)
            com.to[com.to_w++ % TO_SIZE] = *p++;
        else
            u.to[u.to_w++ % TO_SIZE] = *p++;
    }
    event_at(cyc);
}
uint32_t emu_host_waiting(void) { return com.host_baud ? com.to_w - com.to_r : u.to_w - u.to_r; }
uint32_t emu_output(uint8_t *to, uint32_t max)
{
    uint8_t *from = com.host_baud ? com.from : u.from;
    uint32_t *have = com.host_baud ? &com.from_n : &u.from_n;
    uint32_t n = *have < max ? *have : max;
    memcpy(to, from, n);
    memmove(from, from + n, *have - n);
    *have -= n;
    return n;
}
/* The other station: which mode, a frame to send, the frames it heard (length in two bytes). */
void emu_air_mode(int fsk, double noise)
{
    air_fsk = fsk != 0;
    air_noise = noise;
    air_filters();
}
int emu_air_send(const uint8_t *f, uint32_t n)
{
    if (!txq_put(f, n, 0))
        return 0;
    if (!air_on)
        air_wanted = true;
    return 1;
}
uint32_t emu_air_heard(uint8_t *to, uint32_t max)
{
    uint32_t n = mon_n < max ? mon_n : max;
    memcpy(to, mon_buf, n);
    mon_n = 0;
    return n;
}
void emu_key(int col, int row) { key_col = col; key_row = row; }
void emu_ptt(int on) { ptt = on != 0; }
void emu_battery(double v) { battery_v = v; }
void emu_squelch(int level, int noise)
{
    rssi_idle = level;
    noise_idle = noise;
}
void emu_calibration_open(void) { nor_open = true; }
void emu_set_nor(uint32_t a, uint32_t v) { nor[a & 0x1FFFFF] = (uint8_t)v; }
uint32_t emu_nor(uint32_t a) { return nor[a & 0x1FFFFF]; }
uint32_t emu_bk(uint32_t reg) { return bk[reg & 127]; }
int emu_keyed(void) { return bk_keyed(); }
int emu_light(void) { return lcd_lit; }
/* 128 x 64, one byte per pixel */
void emu_lcd(uint8_t *to)
{
    for (unsigned y = 0; y < 64; y++)
        for (unsigned x = 0; x < 128; x++)
            to[y * 128 + x] = lcd[y / 8][x + 4] >> (y % 8) & 1;
}
/* 0 longest main loop round (us), 1 longest TIM3 interrupt (cycles), 2 stack used (bytes),
 * 3 highest PA bias, 4 flash writes, 5 shortest half clock at the BK4829 (ns), 6 share of the
 * interrupts (per mille), 7 NAKs, 8 share of the time asleep since emu_stat_reset (per mille),
 * 9 USB requests with two events in one interrupt */
uint32_t emu_stat(int i)
{
    switch (i) {
    case 0: return max_round / 48;
    case 1: return max_tim_isr;
    case 2: return 0x20004000u - min_sp;
    case 3: return max_bias;
    case 4: return nor_writes;
    case 5: return min_scl * 1000 / 48;
    case 6: return cyc ? (uint32_t)(isr_cycles * 1000 / cyc) : 0;
    case 8: return cyc > slept_since ? (uint32_t)(slept * 1000 / (cyc - slept_since)) : 0;
    case 9: return u.merged;
    default: return u.naks;
    }
}
/* what lies at the speaker's amplifier (PA8) and the flashlight (PC13) */
int emu_speaker(void) { return G(PA, 0x14) >> 8 & 1; }
int emu_flashlight(void) { return G(PC, 0x14) >> 13 & 1; }
void emu_stat_reset(void)
{
    max_round = max_tim_isr = 0;
    slept = 0;
    slept_since = cyc;
    fed = false;
}
void emu_done(void) { emu_active = 0; }
