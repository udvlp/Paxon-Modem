/* SPDX-License-Identifier: Apache-2.0
 *
 * An UV-K5 V1 for the tests: runs the finished firmware image. Emulated are the processor
 * (Cortex-M0: ARMv6-M with interrupts and a pessimistic count of cycles; from the emulator of the
 * UV-K5 V3), SysTick, UART with DMA, ADC, the BK4819 at its three wires with its FSK receiver,
 * display, EEPROM, keys. On the air is another station with a transmitter and a receiver of its own.
 *
 * What it cannot show: whether the real chips do with their registers what we expect. Everything
 * the firmware does wrong by itself it can: accesses to nowhere, writing the EEPROM outside of our
 * area, transmitting outside of the band, too little time or stack.
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "demod.h"
#include "mod.h"

/* The RC oscillator is off by this much, and says so in SYSCON_RC_FREQ_DELTA. */
#define OFF_HZ 240000u
#define HZ (48000000u + OFF_HZ)
#define PI 3.14159265358979323846

#define FLASH_SIZE 0xF000u

/* ------------------------------------------------------------------- state ---- */

static uint8_t flash[FLASH_SIZE], ram[0x4000];
static uint32_t image_len;
static uint32_t r[16], n_f, z_f, c_f, v_f, primask, ipsr;
static uint64_t cyc;
static bool tick_pending;
static uint32_t st_ctrl, st_load;
static uint64_t st_next;
static uint64_t next_event;
static char err[256];

/* results */
static uint32_t min_sp, max_round, max_isr, max_bias;
static uint64_t awake_since, isr_start;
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
static double uniform(void)
{
    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
    return (double)(rng >> 11) / 9007199254740992.0;
}
static double gauss(void)
{
    double u = 1 - uniform();
    return sqrt(-2 * log(u)) * cos(2 * PI * uniform());
}

/* The other station sends: the line of its modem (1200 or 2200 Hz), bit by bit. */
static double air_ppm; /* its clock is slower than ours */
#define AIR_BIT (HZ / 1200.0 * (1 + air_ppm * 1e-6))
static bool air_on, air_wanted;
static txgen_t air_gen;
static mod_t air_mod;
static int air_before, air_line, air_next;
static double air_end; /* of the bit now, cycles */
static double air_noise; /* jitter of the edges, in bits */
static uint32_t air_only; /* on this frequency (10 Hz) only, 0: on any */

/* instead of frames: the bits before NRZI */
static uint8_t air_bits[1 << 16];
static uint32_t air_bits_n, air_bits_i;

static int air_level(void)
{
    if (!air_bits_n)
        return mod_next(&air_mod, &air_gen);
    if (air_bits_i == air_bits_n) {
        air_bits_n = 0;
        return -1;
    }
    if (!air_bits[air_bits_i++])
        air_mod.nrzi = !air_mod.nrzi;
    return air_mod.nrzi;
}

static void air_run(double t)
{
    if (air_wanted && !air_on) {
        air_wanted = false;
        air_on = true;
        txgen_start(&air_gen, 45, 3, false);
        mod_init(&air_mod, false);
        air_before = air_line = air_level();
        air_next = air_level();
        air_end = t + AIR_BIT;
    }
    while (air_on && t >= air_end) {
        air_before = air_line;
        air_line = air_next;
        air_end += AIR_BIT;
        if (air_line < 0)
            air_on = false;
        else if (air_next >= 0)
            air_next = air_level();
    }
}

/* ... and receives */
static demod_t mon;
static uint8_t mon_buf[1 << 16];
static uint32_t mon_n;
static double mon_t;
static double mon_phase;
static bool mon_running;

/* sim.c of the UV-K5 V3 is not here: the frames of the demodulator are all of the monitor */
void demod_frame(const uint8_t *f, unsigned len)
{
    if (mon_n + len + 2 <= sizeof mon_buf) {
        mon_buf[mon_n++] = (uint8_t)len;
        mon_buf[mon_n++] = (uint8_t)(len >> 8);
        memcpy(mon_buf + mon_n, f, len);
        mon_n += len;
    }
}

/* ------------------------------------------------------------------ BK4819 ---- */

static uint16_t bk[128];
static uint32_t bk_shift, bk_count;
static bool bk_reading;
static uint16_t bk_value; /* being read */
static uint64_t scl_edge;
static uint32_t min_scl = 1000000;
static int rssi_idle, rssi_signal;
/* What the squelch goes by besides the level: high without a signal. */
static int noise_idle;
static bool sq_open;
static uint16_t irq, irq_read;

static uint32_t bk_freq(void) { return ((uint32_t)bk[0x39] << 16) | bk[0x38]; }
static bool bk_keyed(void) { return (bk[0x33] & 0x20) && (bk[0x36] >> 8) && (bk[0x30] & 0x02); }
static bool bk_receiving(void) { return bk[0x30] == 0xBFF1 && (bk[0x33] & 0x40); }
static bool bk_hears(void) { return bk_receiving() && air_on && (!air_only || bk_freq() == air_only); }

/* The FSK receiver as others have measured it: until the sync word its clock follows the edges, then
 * it runs free; now and then noise passes for a sync word. Measured with the BK4829 of a UV-K5 V3: the
 * receiver ends when its counter of 11 bits meets the length of REG_5D, and only then, so another length
 * written on the way counts; now and then the interrupt for words in the FIFO comes twice, there once in 300 times. */
static struct {
    bool on, synced;
    double next, slip; /* of the sample, cycles */
    uint32_t sr, bits, words;
    uint16_t fifo[8];
    uint32_t n;
    uint32_t noise_syncs, syncs, twice;
    uint16_t found; /* the sync word, REG_0B */
} m;

static void irq_set(uint16_t v)
{
    irq |= v & bk[0x3F];
}

static void fsk_control(uint16_t v)
{
    if (v & 0x4000)
        m.n = 0;
    m.on = (v & 0x1000) != 0;
    m.synced = false;
    m.sr = m.bits = m.words = 0;
    m.next = (double)cyc + HZ / 2400.0;
}

static bool fsk_match(void)
{
    uint32_t w = (uint32_t)bk[0x5A] << 16 | bk[0x5B], mask = 0xFFFFFFFFu;
    if (!(bk[0x59] & 8)) {
        w = bk[0x5A];
        mask = 0xFFFFu;
    }
    m.found = (m.sr & mask) == w ? 0x40 : (~m.sr & mask) == w ? 0x80 : 0;
    return m.found != 0;
}

static void fsk_run(void)
{
    if (!m.on || !(bk[0x58] & 1) || !bk_receiving()) {
        air_run((double)cyc);
        m.next = (double)cyc + HZ / 2400.0;
        return;
    }
    double rate = bk[0x72] / 10.32444, period = HZ / rate;
    while (m.next <= (double)cyc) {
        double t = m.next;
        m.next += period;
        air_run(t);
        unsigned bit;
        if (bk_hears()) {
            double p = 1 - (air_end - t) / AIR_BIT, q = p + air_noise * gauss();
            bit = (q < 0 ? air_before : q >= 1 && air_next >= 0 ? air_next : air_line) == 1;
            if (!m.synced) { /* towards the middle of its samples */
                double part = period / AIR_BIT, e = fmod(p, part) - part / 2;
                m.next -= e * AIR_BIT * 0.2;
            }
        } else {
            bit = uniform() < 0.5;
        }
        m.sr = m.sr << 1 | bit;
        if (!m.synced) {
            bool noise = !bk_hears() && uniform() < 0.8 / rate;
            if (fsk_match() || noise) {
                m.synced = true;
                m.bits = m.words = 0;
                m.syncs++;
                m.noise_syncs += noise;
                if (noise && !m.found)
                    m.found = m.sr & 1 ? 0x80 : 0x40;
                if (noise)
                    m.next += uniform() * period;
                irq_set(0x0002);
            }
            continue;
        }
        if (++m.bits < 16)
            continue;
        m.bits = 0;
        if (m.n == 8) {
            fail("FIFO of the FSK receiver overflows");
            return;
        }
        m.fifo[m.n++] = (uint16_t)(m.sr << 8 | (m.sr >> 8 & 0xFF)); /* the first byte is the low one */
        if (m.n == (bk[0x5E] & 7u))
            irq_set(0x1000);
        uint32_t bytes = (bk[0x5D] >> 8 | (bk[0x5D] >> 5 & 7u) << 8) + 1u;
        if ((++m.words * 2 - bytes) % 2048 == 0) {
            m.on = false;
            irq_set(0x2000);
            return;
        }
    }
}

static void bk_put(uint32_t reg, uint16_t v)
{
    if (reg == 0x00 && (v & 0x8000)) {
        memset(bk, 0, sizeof bk);
        bk[0x40] = 0x34D0;
        bk[0x7E] = 0x302E;
        mon_running = false;
        return;
    }
    fsk_run();
    if (reg == 0x50 && mon_running && (bk[0x50] & 0x8000) && !(v & 0x8000))
        demod_init(&mon, false);
    bk[reg] = v;
    if (reg == 0x02) {
        irq_read = irq;
        irq = 0;
        if (m.n && m.n >= (bk[0x5E] & 7u) && uniform() < 0.005) {
            irq_set(0x1000);
            m.twice++;
        }
    }
    if (reg == 0x59)
        fsk_control(v);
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
                mon_t = (double)cyc;
                demod_init(&mon, false);
            }
        } else {
            mon_running = false;
        }
    }
}

static bool squelch_open(void)
{
    int level = (bk_hears() ? rssi_signal : rssi_idle) * 2 + 320, noise = bk_hears() ? 5 : noise_idle;
    if (sq_open)
        sq_open = level >= (bk[0x78] & 0xFF) && noise <= (bk[0x4F] >> 8 & 0x7F) && noise <= (bk[0x4D] & 0xFF);
    else
        sq_open = level >= bk[0x78] >> 8 && noise <= (bk[0x4F] & 0x7F) && noise <= (bk[0x4E] & 0xFF);
    return sq_open;
}

static uint16_t bk_get(uint32_t reg)
{
    fsk_run();
    if (reg == 0x5F && m.n) {
        uint16_t v = m.fifo[0];
        memmove(m.fifo, m.fifo + 1, 2 * --m.n);
        return v;
    }
    if (reg == 0x67)
        return (uint16_t)((bk_hears() ? rssi_signal : rssi_idle) * 2 + 320);
    if (reg == 0x02)
        return irq_read;
    if (reg == 0x0B)
        return m.found;
    if (reg == 0x0C)
        return (uint16_t)((irq != 0) | squelch_open() << 1);
    return bk[reg];
}

/* The other station's receiver, up to now. */
static void monitor(void)
{
    if (!mon_running)
        return;
    while (mon_t + (double)HZ / SAMPLE_RATE <= (double)cyc) {
        mon_t += (double)HZ / SAMPLE_RATE;
        double v = 0;
        if (!(bk[0x50] & 0x8000) && (bk[0x70] & 0x8000)) {
            mon_phase += bk[0x71] / 10.32444 / SAMPLE_RATE;
            v = ((bk[0x70] >> 8) & 127) * 3 * sin(2 * PI * mon_phase);
        }
        demod_sample(&mon, (uint16_t)(2048 + v));
    }
}

/* ------------------------------------------------------------------ display ---- */

static uint8_t lcd[8][132];
static uint32_t lcd_page, lcd_col, lcd_skip;
static uint64_t spi_until;

/* ------------------------------------------------------------------- EEPROM ---- */

static uint8_t eeprom[0x2000];
static struct {
    enum { E_IDLE, E_DEVICE, E_HIGH, E_LOW, E_WRITE, E_READ } state;
    uint32_t bits, shift, addr;
    bool low; /* holds the line low */
    bool ack; /* the ninth clock */
    bool stop_reading;
    uint8_t page[32];
    uint32_t n, at;
    uint64_t busy;
    uint32_t writes;
} e;
static bool eeprom_open; /* the test restores the calibration */
#define SETTINGS 0x1D80u
#define CALIBRATION 0x1E00u

static void eeprom_clock(bool rise, bool sda)
{
    if (e.state == E_IDLE)
        return;
    if (rise) {
        if (e.ack) {
            if (e.state == E_READ && sda)
                e.stop_reading = true;
        } else if (e.state != E_READ) {
            e.shift = e.shift << 1 | sda;
        }
        e.bits++;
        return;
    }
    if (e.bits == 8 && !e.ack) { /* the falling edge before the ninth clock */
        e.ack = true;
        e.low = false;
        if (e.state == E_READ)
            return;
        uint8_t v = (uint8_t)e.shift;
        e.low = true;
        switch (e.state) {
        case E_DEVICE:
            if ((v & 0xFE) != 0xA0 || cyc < e.busy) {
                e.low = false;
                e.state = E_IDLE;
            } else {
                e.state = v & 1 ? E_READ : E_HIGH;
            }
            break;
        case E_HIGH: e.addr = (uint32_t)v << 8; e.state = E_LOW; break;
        case E_LOW: e.addr = (e.addr | v) & 0x1FFF; e.at = e.addr; e.n = 0; e.state = E_WRITE; break;
        default:
            e.page[e.n++ % 32] = v;
            break;
        }
        return;
    }
    if (e.ack && e.bits == 9) {
        e.ack = false;
        e.bits = 0;
        e.low = false;
        if (e.stop_reading) {
            e.state = E_IDLE;
            e.stop_reading = false;
            return;
        }
    }
    if (e.state == E_READ && !e.ack) {
        if (e.bits == 0)
            e.shift = eeprom[e.addr++ & 0x1FFF];
        e.low = !(e.shift >> (7 - e.bits) & 1);
    }
}

static void eeprom_edge(bool stop)
{
    if (stop && e.state == E_WRITE && e.n) {
        bool in = e.at >= SETTINGS && e.at + e.n <= SETTINGS + 0x80;
        in = in || (eeprom_open && e.at >= CALIBRATION && e.at + e.n <= 0x2000);
        if (!in || e.at / 32 != (e.at + e.n - 1) / 32)
            fail("EEPROM: writes %u bytes at %04x", e.n, e.at);
        else
            memcpy(eeprom + e.at, e.page, e.n);
        e.writes++;
        e.busy = cyc + HZ / 200;
    }
    e.state = stop ? E_IDLE : E_DEVICE;
    e.bits = 0;
    e.n = 0;
    e.ack = e.low = e.stop_reading = false;
}

/* --------------------------------------------------------------------- UART ---- */

static struct {
    uint32_t ctrl, baud, fifo_n;
    uint8_t fifo[8];
    uint64_t tx_at, rx_at; /* the byte on its way is through */
    uint8_t rx_byte;
    bool rx_busy;
    uint32_t dma[5], dma_on; /* CTR MOD MSADDR MDADDR ST */
    /* host */
    uint32_t host_baud;
    uint8_t *to;
    uint32_t to_w, to_r;
    uint8_t *from;
    uint32_t from_n;
} u;
#define TO_SIZE (1u << 20)
#define HOST_BYTE ((uint64_t)HZ * 10 / u.host_baud)

/* The original firmware divides by 39053 for 38400 baud. */
static double uart_rate(void) { return u.baud ? (double)HZ / u.baud * 38400 / 39053 : 0; }
static bool uart_fits(void)
{
    double q = uart_rate() / u.host_baud;
    return q > 0.98 && q < 1.02;
}

static void uart_run(void)
{
    if (u.rx_busy && cyc >= u.rx_at) {
        u.rx_busy = false;
        if ((u.ctrl & 1) && (u.dma[0] & 1) && u.dma_on) {
            uint32_t len = (u.dma[0] >> 1 & 0xFFF) + 1;
            uint32_t a = u.dma[3] - 0x20000000u + u.dma[4];
            if (a < sizeof ram)
                ram[a] = uart_fits() ? u.rx_byte : (uint8_t)(u.rx_byte * 7 + 0x80);
            else
                fail("DMA outside of the RAM");
            u.dma[4] = (u.dma[4] + 1) % len;
        }
    }
    if (!u.rx_busy && u.to_r != u.to_w) {
        u.rx_byte = u.to[u.to_r++ % TO_SIZE];
        u.rx_busy = true;
        u.rx_at = cyc + HOST_BYTE;
    }
    if (u.fifo_n && cyc >= u.tx_at) {
        if (u.from_n < TO_SIZE)
            u.from[u.from_n++] = uart_fits() ? u.fifo[0] : 0;
        memmove(u.fifo, u.fifo + 1, 7);
        u.fifo_n--;
        u.tx_at = cyc + (uint64_t)(HZ * 10 / uart_rate());
    }
    if (u.rx_busy)
        event_at(u.rx_at);
    if (u.fifo_n)
        event_at(u.tx_at);
}

/* The line from the host, which the key shares. */
static bool rx_line(void)
{
    if (!u.rx_busy || cyc >= u.rx_at)
        return true;
    uint32_t i = 9 - (uint32_t)((u.rx_at - cyc) * u.host_baud / HZ);
    return i == 0 ? false : i > 8 ? true : u.rx_byte >> (i - 1) & 1;
}

/* --------------------------------------------------------------------- GPIO ---- */

enum { PA, PB, PC };
static uint32_t g_out[3], g_dir[3];
static int key_col = -1, key_row;
static bool ptt;

static bool sda_line(void)
{
    return (!(g_dir[PA] & 0x800u) || (g_out[PA] & 0x800u)) && !e.low;
}

static uint32_t gpio_in(uint32_t port)
{
    uint32_t v = g_out[port];
    if (port == PA) {
        v |= 0x78u;
        if (key_col == 0 || (key_col > 0 && !(v & (1u << (9 + key_col)))))
            v &= ~(8u << key_row);
        if (!(g_dir[PA] & 0x800u))
            v = (v & ~0x800u) | (sda_line() ? 0x800u : 0u);
    } else if (port == PC) {
        v |= 0x20u;
        if (ptt || !rx_line())
            v &= ~0x20u;
        if (!(g_dir[PC] & 4u)) {
            uint32_t i = bk_count - 8u;
            uint32_t bit = i < 16u ? bk_value >> (15u - i) & 1u : 1u;
            v = (v & ~4u) | bit << 2;
        }
    }
    return v;
}

static void gpio_out(uint32_t port, uint32_t v, uint32_t dir)
{
    bool scl0 = g_out[PA] & 0x400u, sda0 = sda_line();
    uint32_t old = g_out[port];
    if (port == PC && (g_dir[PC] & ~dir & 4u))
        bk_value = bk_get(bk_shift & 0x7F);
    g_out[port] = v;
    g_dir[port] = dir;
    uint32_t rise = v & ~old, fall = old & ~v;
    if (port == PA) {
        bool scl = v & 0x400u, sda = sda_line();
        if (scl0 && scl && sda0 != sda)
            eeprom_edge(sda);
        else if (scl0 != scl)
            eeprom_clock(scl, sda);
    }
    if (port == PB && ((rise | fall) & 0x200u) && cyc < spi_until)
        fail("display: A0 changes during a byte");
    if (port != PC)
        return;
    if (fall & 1u) {
        bk_shift = 0;
        bk_count = 0;
        bk_reading = false;
    }
    if ((rise | fall) & 2u) {
        uint32_t d = (uint32_t)(cyc - scl_edge);
        scl_edge = cyc;
        if (!(v & 1u)) {
            if (bk_count && d < min_scl)
                min_scl = d;
            if (rise & 2u) {
                bk_count++;
                if (!bk_reading)
                    bk_shift = (bk_shift << 1) | ((v >> 2) & 1u);
                if (bk_count == 8)
                    bk_reading = (bk_shift & 0x80u) != 0;
                if (bk_count == 24 && !bk_reading) {
                    monitor();
                    bk_put((bk_shift >> 16) & 0x7F, (uint16_t)bk_shift);
                }
            }
        }
    }
}

/* ---------------------------------------------------------------- registers ---- */

/* What only takes values: SYSCON, PMU, PORTCON, PWM_PLUS0, the rest of SPI0 and SARADC. */
static const struct { uint32_t from, to; } plain[] = {
    {0x40000000u, 0x400000A0u}, {0x40000800u, 0x40000840u}, {0x400B0000u, 0x400B0500u},
    {0x400B4000u, 0x400B4100u}, {0x400B8000u, 0x400B801Cu}, {0x400BA000u, 0x400BA0F8u},
};
static uint32_t regs[6][0x500 / 4];
#define SPI0   0x400B8000u
#define SARADC 0x400BA000u
#define UART1  0x4006B800u
#define DMA    0x40001000u

static double battery_v;

static uint32_t *reg_at(uint32_t a)
{
    for (unsigned i = 0; i < sizeof plain / sizeof plain[0]; i++)
        if (a >= plain[i].from && a < plain[i].to)
            return &regs[i][(a - plain[i].from) / 4];
    return NULL;
}

static uint32_t io_read(uint32_t a)
{
    if (a >= 0x40060000u && a < 0x40061800u && (a & 0x7F8) == 0) {
        uint32_t port = (a >> 11) & 3;
        return a & 4 ? g_dir[port] : gpio_in(port);
    }
    if (a >= 0xE000E000u && a < 0xE000F000u) {
        if (a == 0xE000E018u)
            return st_next > cyc ? (uint32_t)(st_next - cyc - 1) : 0;
        if (a == 0xE000E014u)
            return st_load;
        if (a == 0xE000E010u)
            return st_ctrl;
        return 0;
    }
    switch (a) {
    case 0x40000078u: return 1u << 31 | OFF_HZ << 11;
    case SPI0 + 0x14: return cyc < spi_until ? 0x20u : 0u;
    case SPI0 + 0x18: return spi_until > cyc + 7 * 128 ? 1u << 4 : 0u;
    case UART1 + 0x00: return u.ctrl;
    case UART1 + 0x04: return u.baud;
    case UART1 + 0x14: return u.fifo_n == 8 ? 1u << 14 : 0u;
    case DMA: return u.dma_on;
    case DMA + 0x110: return u.dma[4];
    case SARADC + 0x10 + 8 * 4 + 4: return (uint32_t)(battery_v * 100 * 2000 / 760);
    case SARADC + 0x10 + 8 * 9: return 1;
    default: break;
    }
    uint32_t *p = reg_at(a);
    if (!p) {
        fail("reads %08x", a);
        return 0;
    }
    return *p;
}

static void lcd_byte(uint8_t v)
{
    if (regs[4][0] & 0x1000u || !(regs[4][0] & 8u))
        fail("display: byte without select or SPI");
    if (spi_until > cyc + 8 * 128)
        fail("SPI: FIFO overflows");
    spi_until = (spi_until > cyc ? spi_until : cyc) + 128;
    if (g_out[PB] & 0x200u) {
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

static void io_write(uint32_t a, uint32_t v)
{
    if (a >= 0x40060000u && a < 0x40061800u && (a & 0x7F8) == 0) {
        uint32_t port = (a >> 11) & 3;
        gpio_out(port, a & 4 ? g_out[port] : v, a & 4 ? v : g_dir[port]);
        return;
    }
    if (a >= 0xE000E000u && a < 0xE000F000u) {
        if (a == 0xE000E010u) {
            if ((v & 1) && !(st_ctrl & 1))
                st_next = cyc + st_load + 1u;
            st_ctrl = v;
        } else if (a == 0xE000E014u) {
            st_load = v;
        } else if (a == 0xE000E018u) {
            st_next = cyc + st_load + 1u;
        } else if (a == 0xE000ED04u && (v & 1u << 25)) {
            tick_pending = false;
        } else if (a == 0xE000ED0Cu && v == 0x05FA0004u) {
            reset_wanted = true;
        }
        event_at(st_next);
        return;
    }
    if (a >= UART1 && a < UART1 + 0x24) {
        if (a == UART1 + 0x08) {
            if (u.fifo_n == 8)
                fail("UART: FIFO overflows");
            else if (!u.fifo_n)
                u.tx_at = cyc + (uint64_t)(HZ * 10 / uart_rate());
            if (u.fifo_n < 8)
                u.fifo[u.fifo_n++] = (uint8_t)v;
            event_at(u.tx_at);
        } else if (a == UART1) {
            u.ctrl = v;
        } else if (a == UART1 + 0x04) {
            u.baud = v;
        }
        return;
    }
    if (a >= DMA && a < DMA + 0x114) {
        if (a == DMA)
            u.dma_on = v & 1;
        if (a >= DMA + 0x100)
            u.dma[(a - DMA - 0x100) / 4] = v;
        if (a == DMA + 0x100 && (v & 1))
            u.dma[4] = 0;
        return;
    }
    uint32_t *p = reg_at(a);
    if (!p) {
        fail("writes %08x", a);
        return;
    }
    *p = v;
    if (a == SPI0 + 0x04)
        lcd_byte((uint8_t)v);
    if (a == SPI0 && cyc < spi_until)
        fail("SPI: changes during a byte");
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
    else if (a < image_len) {
        p = flash + a;
        cyc += 1;
    } else {
        if (size != 4)
            fail("%u bytes from %08x", size, a);
        return io_read(a);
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
    cyc += 2;
    if (a >= 0x20000000u && a < 0x20004000u) {
        uint8_t *p = ram + (a - 0x20000000u);
        for (unsigned i = 0; i < size; i++)
            p[i] = (uint8_t)(v >> (8 * i));
        return;
    }
    if (size != 4)
        fail("%u bytes to %08x", size, a);
    io_write(a, v);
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
    ipsr = exc;
    r[15] = load(4 * exc, 4) & ~1u;
    isr_start = cyc;
}

static void leave(void)
{
    uint32_t d = (uint32_t)(cyc - isr_start) + 16;
    if (d > max_isr)
        max_isr = d;
    uint32_t sp = r[13];
    r[0] = load(sp, 4); r[1] = load(sp + 4, 4); r[2] = load(sp + 8, 4); r[3] = load(sp + 12, 4);
    r[12] = load(sp + 16, 4); r[14] = load(sp + 20, 4); r[15] = load(sp + 24, 4) & ~1u;
    uint32_t psr = load(sp + 28, 4);
    r[13] = (sp + 32) | (psr >> 9 & 1) << 2;
    n_f = psr >> 31; z_f = psr >> 30 & 1; c_f = psr >> 29 & 1; v_f = psr >> 28 & 1;
    ipsr = psr & 63;
}

static void events(void)
{
    next_event = cyc + 3000;
    if (st_ctrl & 1) {
        if (cyc >= st_next) {
            if (st_ctrl & 2) {
                if (tick_pending)
                    fail("SysTick interrupt lost");
                tick_pending = true;
            }
            st_next += st_load + 1u;
        }
        event_at(st_next);
    }
    uart_run();
    fsk_run();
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
    if (pc >= FLASH_SIZE) {
        fail("runs outside of the flash");
        return;
    }
    uint32_t op = flash[pc] | flash[pc + 1] << 8;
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
            if (cyc - awake_since > max_round)
                max_round = (uint32_t)(cyc - awake_since);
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
        uint32_t o2 = flash[pc + 2] | flash[pc + 3] << 8;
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

/* The processor starts again. The radio chip, the RAM and what is around the device stay as they
 * are. */
static void cpu_reset(void)
{
    memset(regs, 0, sizeof regs);
    memset(g_out, 0, sizeof g_out);
    memset(g_dir, 0, sizeof g_dir);
    memset(r, 0, sizeof r);
    u.ctrl = u.baud = u.fifo_n = u.dma_on = 0;
    memset(u.dma, 0, sizeof u.dma);
    next_event = 0;
    tick_pending = false;
    st_ctrl = st_load = 0;
    st_next = 0;
    spi_until = 0;
    primask = ipsr = 0;
    n_f = z_f = c_f = v_f = 0;
    e.state = E_IDLE;
    e.low = false;
    asleep = reset_wanted = false;
    awake_since = cyc;
    r[13] = load(0, 4);
    r[15] = load(4, 4) & ~1u;
}

/* EEPROM: 0 without calibration, 1 with it, 2 as it was: switched off and on again. */
void emu_init(const uint8_t *image, uint32_t len, int memory, uint32_t baud)
{
    if (!u.to) {
        u.to = malloc(TO_SIZE);
        u.from = malloc(TO_SIZE);
    }
    u.to_w = u.to_r = u.from_n = 0;
    u.rx_busy = false;
    u.host_baud = baud;
    err[0] = 0;
    cyc = 0;
    memset(flash, 0xFF, sizeof flash);
    if (len > sizeof flash)
        fail("the image is too large");
    else
        memcpy(flash, image, len);
    image_len = len;
    for (unsigned i = 0; i < sizeof ram; i++)
        ram[i] = (uint8_t)(i * 37 + 11); /* anything but zero */
    memset(&e, 0, sizeof e);
    eeprom_open = false;
    if (memory != 2)
        memset(eeprom, 0xFF, sizeof eeprom);
    if (memory == 1) {
        for (unsigned i = 0; i < sizeof eeprom; i++)
            if (i < 0x1D80 || i >= 0x1E00)
                eeprom[i] = (uint8_t)(i * 7 + (i >> 8)); /* every place different */
        for (unsigned b = 0; b < 2; b++) /* squelch */
            for (unsigned l = 0; l < 10; l++) {
                uint8_t *q = eeprom + CALIBRATION + 0x60 * b + l, s = (uint8_t)(b * 2 + l * 3);
                q[0x00] = 70 + s, q[0x10] = 66 + s; /* level */
                q[0x20] = 50 - s, q[0x30] = 54 - s; /* noise */
                q[0x40] = 90 - s, q[0x50] = 86 - s; /* glitches */
            }
        static const uint8_t p[3][3] = {{40, 42, 45}, {70, 74, 80}, {120, 126, 134}};
        for (unsigned b = 0; b < 7; b++)
            memcpy(eeprom + 0x1ED0 + b * 16, p, 9);
        static const uint8_t misc[8] = {5, 0, 0x46, 0, 0x50, 0, 0x2C, 0x0E};
        memcpy(eeprom + 0x1F88, misc, 8);
        eeprom[0x1F46] = 0xD0; /* 2000 */
        eeprom[0x1F47] = 0x07;
    }
    memset(bk, 0, sizeof bk);
    memset(&m, 0, sizeof m);
    irq = irq_read = 0;
    memset(lcd, 0xAA, sizeof lcd);
    memset(&air_gen, 0, sizeof air_gen);
    memset(&mon, 0, sizeof mon);
    txq_init();
    rng = 88172645463325252ull;
    air_on = air_wanted = false;
    air_bits_n = 0;
    air_noise = 0.05;
    air_ppm = 100;
    mon_n = 0;
    mon_running = false;
    rssi_idle = -124;
    rssi_signal = -90;
    noise_idle = 70;
    sq_open = false;
    battery_v = 7.9;
    air_only = 0;
    max_round = max_isr = max_bias = 0;
    slept = slept_since = 0;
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
        if (tick_pending && !primask && !ipsr) {
            if (asleep)
                awake_since = cyc;
            asleep = false;
            tick_pending = false;
            enter(15);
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

/* The firmware goes astray: into its handler for that, or (0) it hangs in an endless loop. */
void emu_crash(int fault)
{
    while (ipsr && !err[0])
        step();
    asleep = false;
    if (fault) {
        enter(3);
    } else {
        flash[FLASH_SIZE - 2] = 0xFE; /* b . */
        flash[FLASH_SIZE - 1] = 0xE7;
        r[15] = FLASH_SIZE - 2;
    }
}
void emu_air_only(uint32_t f) { air_only = f; }

const char *emu_error(void) { return err; }
void emu_host(const uint8_t *p, uint32_t n)
{
    while (n--)
        u.to[u.to_w++ % TO_SIZE] = *p++;
}
void emu_host_baud(uint32_t baud) { u.host_baud = baud; }
uint32_t emu_host_waiting(void) { return u.to_w - u.to_r; }
uint32_t emu_output(uint8_t *to, uint32_t max)
{
    uint32_t n = u.from_n < max ? u.from_n : max;
    memcpy(to, u.from, n);
    memmove(u.from, u.from + n, u.from_n - n);
    u.from_n -= n;
    return n;
}
/* The other station: jitter of its signal, how much slower its clock is, a frame to send, the frames it heard (length in two
 * bytes). */
void emu_air_noise(double noise, double ppm)
{
    air_noise = noise;
    air_ppm = ppm;
}
int emu_air_send(const uint8_t *f, uint32_t n)
{
    if (!txq_put(f, n, 0))
        return 0;
    if (!air_on)
        air_wanted = true;
    return 1;
}
/* The whole transmission, bit by bit, one per byte. */
int emu_air_bits(const uint8_t *bits, uint32_t n)
{
    if (air_on || air_bits_n || n > sizeof air_bits)
        return 0;
    memcpy(air_bits, bits, n);
    air_bits_n = n;
    air_bits_i = 0;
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
uint32_t emu_bk(uint32_t reg) { return bk[reg & 127]; }
int emu_keyed(void) { return bk_keyed(); }
int emu_speaker(void) { return (g_out[PC] & 0x10u) != 0; }
int emu_flashlight(void) { return (g_out[PC] & 8u) != 0; }
void emu_calibration_open(void) { eeprom_open = true; }
void emu_set_eeprom(uint32_t a, uint32_t v) { eeprom[a & 0x1FFF] = (uint8_t)v; }
uint32_t emu_eeprom(uint32_t a) { return eeprom[a & 0x1FFF]; }
/* 128 x 64, one byte per pixel */
void emu_lcd(uint8_t *to)
{
    for (unsigned y = 0; y < 64; y++)
        for (unsigned x = 0; x < 128; x++)
            to[y * 128 + x] = lcd[y / 8][x + 4] >> (y % 8) & 1;
}
/* 0 longest main loop round (us), 1 longest interrupt (cycles), 2 stack used (bytes), 3 highest PA
 * bias, 4 EEPROM writes, 5 shortest half clock at the BK4819 (ns), 6 sync words of the FSK receiver,
 * 7 those from noise, 8 share of the time asleep since emu_stat_reset (per mille),
 * 9 interrupts of the FIFO that came twice */
uint32_t emu_stat(int i)
{
    switch (i) {
    case 0: return max_round / 48;
    case 1: return max_isr;
    case 2: return 0x20003FF0u - min_sp;
    case 3: return max_bias;
    case 4: return e.writes;
    case 5: return min_scl * 1000 / 48;
    case 6: return m.syncs;
    case 7: return m.noise_syncs;
    case 9: return m.twice;
    default: return cyc > slept_since ? (uint32_t)(slept * 1000 / (cyc - slept_since)) : 0;
    }
}
void emu_stat_reset(void)
{
    max_round = max_isr = 0;
    slept = 0;
    slept_since = cyc;
}
