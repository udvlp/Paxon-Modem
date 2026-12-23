/* SPDX-License-Identifier: Apache-2.0
 *
 * Receiver for FX.25, see fx25.h.
 *
 * The code is Reed-Solomon over GF(2^8) with x^8 + x^4 + x^3 + x^2 + 1 and the roots a^1, a^2, ...
 * A block shorter than 255 bytes leaves out zeros. Senders do not agree where these are: behind the
 * data (Dire Wolf) or in front of them (Paxon NT up to 4.0.4047), so both are tried.
 */
#include "fx25.h"

#include <string.h>

#define CHECK_MAX 64u
#define TAG_WRONG 8u /* bits of a tag; two tags differ in more than twice as many */

/* The tag, low half first, the bytes of data and the check bytes. */
static const struct {
    uint32_t low, high;
    uint8_t data, check;
} tags[] = {
    {0x8A532F3E, 0xB74DB7DF, 239, 16}, {0x00CC8FDE, 0x26FF60A6, 128, 16},
    {0xF3D9B09E, 0xC7DC0508, 64, 16},  {0x369660EE, 0x8F056EB4, 32, 16},
    {0xC5835FAE, 0x6E260B1A, 223, 32}, {0x4F1CFF4E, 0xFF94DC63, 128, 32},
    {0xBC09C00E, 0x1EB7B9CD, 64, 32},  {0x2DBB1776, 0xDBF869BD, 32, 32},
    {0xDEAE2836, 0x3ADB0C13, 191, 64}, {0x543188D6, 0xAB69DB6A, 128, 64},
    {0xA724B796, 0x4A4ABEC4, 64, 64},
};
#define TAGS (sizeof tags / sizeof tags[0])

/* ------------------------------------------------------------------- field ---- */

/* of a; twice, so that the sum of two logarithms needs no modulo */
static const uint8_t power[510] = {
    1, 2, 4, 8, 16, 32, 64, 128, 29, 58, 116, 232, 205, 135, 19, 38, 76, 152, 45, 90,
    180, 117, 234, 201, 143, 3, 6, 12, 24, 48, 96, 192, 157, 39, 78, 156, 37, 74, 148, 53,
    106, 212, 181, 119, 238, 193, 159, 35, 70, 140, 5, 10, 20, 40, 80, 160, 93, 186, 105, 210,
    185, 111, 222, 161, 95, 190, 97, 194, 153, 47, 94, 188, 101, 202, 137, 15, 30, 60, 120, 240,
    253, 231, 211, 187, 107, 214, 177, 127, 254, 225, 223, 163, 91, 182, 113, 226, 217, 175, 67, 134,
    17, 34, 68, 136, 13, 26, 52, 104, 208, 189, 103, 206, 129, 31, 62, 124, 248, 237, 199, 147,
    59, 118, 236, 197, 151, 51, 102, 204, 133, 23, 46, 92, 184, 109, 218, 169, 79, 158, 33, 66,
    132, 21, 42, 84, 168, 77, 154, 41, 82, 164, 85, 170, 73, 146, 57, 114, 228, 213, 183, 115,
    230, 209, 191, 99, 198, 145, 63, 126, 252, 229, 215, 179, 123, 246, 241, 255, 227, 219, 171, 75,
    150, 49, 98, 196, 149, 55, 110, 220, 165, 87, 174, 65, 130, 25, 50, 100, 200, 141, 7, 14,
    28, 56, 112, 224, 221, 167, 83, 166, 81, 162, 89, 178, 121, 242, 249, 239, 195, 155, 43, 86,
    172, 69, 138, 9, 18, 36, 72, 144, 61, 122, 244, 245, 247, 243, 251, 235, 203, 139, 11, 22,
    44, 88, 176, 125, 250, 233, 207, 131, 27, 54, 108, 216, 173, 71, 142, 1, 2, 4, 8, 16,
    32, 64, 128, 29, 58, 116, 232, 205, 135, 19, 38, 76, 152, 45, 90, 180, 117, 234, 201, 143,
    3, 6, 12, 24, 48, 96, 192, 157, 39, 78, 156, 37, 74, 148, 53, 106, 212, 181, 119, 238,
    193, 159, 35, 70, 140, 5, 10, 20, 40, 80, 160, 93, 186, 105, 210, 185, 111, 222, 161, 95,
    190, 97, 194, 153, 47, 94, 188, 101, 202, 137, 15, 30, 60, 120, 240, 253, 231, 211, 187, 107,
    214, 177, 127, 254, 225, 223, 163, 91, 182, 113, 226, 217, 175, 67, 134, 17, 34, 68, 136, 13,
    26, 52, 104, 208, 189, 103, 206, 129, 31, 62, 124, 248, 237, 199, 147, 59, 118, 236, 197, 151,
    51, 102, 204, 133, 23, 46, 92, 184, 109, 218, 169, 79, 158, 33, 66, 132, 21, 42, 84, 168,
    77, 154, 41, 82, 164, 85, 170, 73, 146, 57, 114, 228, 213, 183, 115, 230, 209, 191, 99, 198,
    145, 63, 126, 252, 229, 215, 179, 123, 246, 241, 255, 227, 219, 171, 75, 150, 49, 98, 196, 149,
    55, 110, 220, 165, 87, 174, 65, 130, 25, 50, 100, 200, 141, 7, 14, 28, 56, 112, 224, 221,
    167, 83, 166, 81, 162, 89, 178, 121, 242, 249, 239, 195, 155, 43, 86, 172, 69, 138, 9, 18,
    36, 72, 144, 61, 122, 244, 245, 247, 243, 251, 235, 203, 139, 11, 22, 44, 88, 176, 125, 250,
    233, 207, 131, 27, 54, 108, 216, 173, 71, 142,
};
static const uint8_t logarithm[256] = {
    0, 0, 1, 25, 2, 50, 26, 198, 3, 223, 51, 238, 27, 104, 199, 75, 4, 100, 224, 14,
    52, 141, 239, 129, 28, 193, 105, 248, 200, 8, 76, 113, 5, 138, 101, 47, 225, 36, 15, 33,
    53, 147, 142, 218, 240, 18, 130, 69, 29, 181, 194, 125, 106, 39, 249, 185, 201, 154, 9, 120,
    77, 228, 114, 166, 6, 191, 139, 98, 102, 221, 48, 253, 226, 152, 37, 179, 16, 145, 34, 136,
    54, 208, 148, 206, 143, 150, 219, 189, 241, 210, 19, 92, 131, 56, 70, 64, 30, 66, 182, 163,
    195, 72, 126, 110, 107, 58, 40, 84, 250, 133, 186, 61, 202, 94, 155, 159, 10, 21, 121, 43,
    78, 212, 229, 172, 115, 243, 167, 87, 7, 112, 192, 247, 140, 128, 99, 13, 103, 74, 222, 237,
    49, 197, 254, 24, 227, 165, 153, 119, 38, 184, 180, 124, 17, 68, 146, 217, 35, 32, 137, 46,
    55, 63, 209, 91, 149, 188, 207, 205, 144, 135, 151, 178, 220, 252, 190, 97, 242, 86, 211, 171,
    20, 42, 93, 158, 132, 60, 57, 83, 71, 109, 65, 162, 31, 45, 67, 216, 183, 123, 164, 118,
    196, 23, 73, 236, 127, 12, 111, 246, 108, 161, 59, 82, 41, 157, 85, 170, 251, 96, 134, 177,
    187, 204, 62, 90, 203, 89, 95, 176, 156, 169, 160, 81, 11, 245, 22, 235, 122, 117, 44, 215,
    79, 174, 213, 233, 230, 231, 173, 232, 116, 214, 244, 234, 168, 80, 88, 175,
};

static uint8_t mul(uint8_t a, uint8_t b)
{
    return a && b ? power[logarithm[a] + logarithm[b]] : 0;
}

static uint8_t divide(uint8_t a, uint8_t b)
{
    return a ? power[logarithm[a] + 255u - logarithm[b]] : 0;
}

/* a^e times v */
static uint8_t shifted(uint8_t v, unsigned e)
{
    return v ? power[logarithm[v] + e % 255u] : 0;
}

/* ------------------------------------------------------------- Reed-Solomon ---- */

/* The bytes as a polynomial, the first the highest power, at a^root. */
static uint8_t value_at(const uint8_t *p, unsigned n, unsigned root)
{
    const uint8_t *e = p + n;
    uint8_t v = 0;
    while (p < e)
        v = (uint8_t)((v ? power[logarithm[v] + root] : 0u) ^ *p++);
    return v;
}

/* Too large for the stack. */
static uint8_t of_data[CHECK_MAX], of_check[CHECK_MAX], syndrome[CHECK_MAX];
static uint8_t locator[CHECK_MAX + 1u], before[CHECK_MAX + 1u], last[CHECK_MAX + 1u];
static uint8_t evaluator[CHECK_MAX / 2u];
static uint8_t wrong_at[CHECK_MAX / 2u], wrong_by[CHECK_MAX / 2u];

/* Berlekamp-Massey: the error locator from the syndromes, lowest power first; its degree. */
static unsigned locate(unsigned check)
{
    unsigned degree = 0, gap = 1;
    uint8_t old = 1;
    memset(locator, 0, sizeof locator);
    memset(last, 0, sizeof last);
    locator[0] = last[0] = 1;
    for (unsigned n = 0; n < check; n++) {
        uint8_t d = syndrome[n];
        for (unsigned i = 1; i <= degree; i++)
            d ^= mul(locator[i], syndrome[n - i]);
        if (d == 0) {
            gap++;
            continue;
        }
        uint8_t f = divide(d, old);
        bool longer = 2u * degree <= n;
        if (longer)
            memcpy(before, locator, sizeof before);
        for (unsigned i = 0; i + gap <= check; i++)
            locator[i + gap] ^= mul(f, last[i]);
        if (longer) {
            degree = n + 1u - degree;
            memcpy(last, before, sizeof last);
            old = d;
            gap = 1;
        } else {
            gap++;
        }
    }
    return degree;
}

/* The syndromes with `zeros` left out behind the data (the others in front); false: all are 0. */
static bool combine(unsigned check, unsigned zeros)
{
    uint8_t any = 0;
    for (unsigned j = 0; j < check; j++) {
        syndrome[j] = (uint8_t)(shifted(of_data[j], (j + 1u) * (check + zeros)) ^ of_check[j]);
        any |= syndrome[j];
    }
    return any != 0;
}

/* The bytes to change, from locator and syndromes; -1: too many are wrong. */
static int find_errors(unsigned data, unsigned check, unsigned zeros, unsigned degree)
{
    for (unsigned i = 0; i < degree; i++) {
        evaluator[i] = 0;
        for (unsigned k = 0; k <= i; k++)
            evaluator[i] ^= mul(locator[k], syndrome[i - k]);
    }

    /* From the last byte to the first: is a^-e a root? `term` holds the logarithms of the terms. */
    uint8_t term[CHECK_MAX / 2u + 1u];
    for (unsigned i = 1; i <= degree; i++)
        term[i] = logarithm[locator[i]];
    unsigned found = 0, e = 0;
    for (unsigned at = data + check; at-- > 0u; e++) {
        if (at == data - 1u && zeros) {
            e += zeros;
            for (unsigned i = 1; i <= degree; i++)
                term[i] = (uint8_t)((term[i] + (255u - zeros) * i) % 255u);
        }
        uint8_t odd = 0, even = locator[0];
        for (unsigned i = 1; i <= degree; i++) {
            if (locator[i]) {
                if (i & 1u)
                    odd ^= power[term[i]];
                else
                    even ^= power[term[i]];
            }
            term[i] = (uint8_t)(term[i] >= i ? term[i] - i : term[i] + 255u - i);
        }
        if (odd != even)
            continue;
        /* Forney: the odd terms are x times the derivative */
        if (!odd || found == degree)
            return -1;
        uint8_t v = 0;
        for (unsigned i = degree; i-- > 0u;)
            v = (uint8_t)(shifted(v, 255u - e) ^ evaluator[i]);
        wrong_at[found] = (uint8_t)at;
        wrong_by[found++] = shifted(divide(v, odd), 255u - e);
    }
    return found == degree ? (int)found : -1;
}

/* ---------------------------------------------------------------- receiver ---- */

void fx25_rx_init(fx25_rx_t *x)
{
    x->low = x->high = 0;
    x->tag = x->n = x->byte = x->nbits = 0;
}

bool fx25_rx_busy(const fx25_rx_t *x)
{
    return x->tag != 0;
}

static unsigned ones(uint32_t v)
{
    v -= (v >> 1) & 0x55555555u;
    v = (v & 0x33333333u) + ((v >> 2) & 0x33333333u);
    v = (v + (v >> 4)) & 0x0F0F0F0Fu;
    return (v * 0x01010101u) >> 24;
}

unsigned fx25_rx_bit(fx25_rx_t *x, unsigned bit)
{
    if (!x->tag) {
        x->low = (x->low >> 1) | (x->high << 31);
        x->high = (x->high >> 1) | ((uint32_t)bit << 31);
        for (unsigned i = 0; i < TAGS; i++) {
            unsigned wrong = ones(x->low ^ tags[i].low);
            if (wrong <= TAG_WRONG && wrong + ones(x->high ^ tags[i].high) <= TAG_WRONG) {
                fx25_rx_init(x);
                x->tag = (uint8_t)(i + 1u);
                break;
            }
        }
        return 0;
    }
    x->byte |= (uint8_t)(bit << x->nbits);
    if (++x->nbits < 8u)
        return 0;
    x->buf[x->n++] = x->byte;
    x->byte = x->nbits = 0;
    if (x->n < tags[x->tag - 1u].data + tags[x->tag - 1u].check)
        return 0;
    x->block = x->tag;
    unsigned size = x->n;
    fx25_rx_init(x);
    return 8u * size;
}

/* -------------------------------------------------------------- correction ---- */

/* In steps of a few milliseconds at most: meanwhile the next bits want to be fetched. */
#define ROOTS 8u /* per step */

static struct {
    enum { VALUES, LOCATE, FIND, FRAME } step;
    uint8_t *buf;
    unsigned data, check, zeros, root, degree;
    int wrong;
} work;
static hdlc_rx_t hdlc;

static void change(void)
{
    for (int i = 0; i < work.wrong; i++)
        work.buf[wrong_at[i]] ^= wrong_by[i];
}

static int frame_length(void)
{
    hdlc_rx_init(&hdlc);
    for (unsigned i = 0; i < 8u * work.data; i++) {
        unsigned len = hdlc_rx_bit(&hdlc, (work.buf[i / 8u] >> (i & 7u)) & 1u);
        if (len)
            return (int)len;
    }
    return 0;
}

void fx25_begin(fx25_rx_t *x)
{
    work.step = VALUES;
    work.buf = x->buf;
    work.data = tags[x->block - 1u].data;
    work.check = tags[x->block - 1u].check;
    work.zeros = 255u - work.data - work.check;
    work.root = 0;
}

/* Not with these zeros. */
static int next_try(void)
{
    if (!work.zeros)
        return 0;
    work.zeros = 0;
    work.step = LOCATE;
    return -1;
}

int fx25_step(void)
{
    switch (work.step) {
    case VALUES:
        for (unsigned end = work.root + ROOTS; work.root < end; work.root++) {
            of_data[work.root] = value_at(work.buf, work.data, work.root + 1u);
            of_check[work.root] = value_at(work.buf + work.data, work.check, work.root + 1u);
        }
        if (work.root == work.check)
            work.step = LOCATE;
        return -1;
    case LOCATE:
        work.wrong = 0;
        work.step = FRAME;
        if (combine(work.check, work.zeros)) {
            work.degree = locate(work.check);
            if (work.degree == 0 || 2u * work.degree > work.check)
                return next_try();
            work.step = FIND;
        }
        return -1;
    case FIND:
        work.wrong = find_errors(work.data, work.check, work.zeros, work.degree);
        if (work.wrong < 0)
            return next_try();
        work.step = FRAME;
        return -1;
    default:
        change();
        int len = frame_length();
        if (len)
            return len;
        change(); /* back */
        return next_try();
    }
}

const uint8_t *fx25_frame(void)
{
    return hdlc.buf;
}
