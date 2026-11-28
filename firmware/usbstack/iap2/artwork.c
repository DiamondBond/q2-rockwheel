/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * The encoder is PodBox's apps-ipod/draw/jpeg_enc.c (GPLv2+), made to run
 * a row of macroblocks at a time from a scaled cover; the Huffman tables are
 * the JPEG standard's, as apps/recorder/jpeg_load.c has them.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
 * KIND, either express or implied.
 *
 ****************************************************************************/

/* The playing track's cover for an iAP2 car: a 300x300 baseline JPEG, which
 * is what an iPhone sends, a segment per table, as libjpeg writes them and
 * a car's decoder is made against (PodBox's car needed it so).
 *
 * The cover is the largest of the playing track's that the buffer holds
 * (the theme's, or the iAP slot's), scaled to 300x300: nothing is read from
 * the disk while music plays, and nothing is allocated. It is made on the
 * worker a few rows of macroblocks at a tick (their time on the 5G not
 * measured), into the reserved block; a cover that leaves the buffer
 * meanwhile, as at a track change, ends the making with none.
 *
 * A baseline JPEG, small rather than fast: one 16x16 macroblock at a time,
 * four luminance blocks and one of each chrominance, through a fixed-point
 * DCT, quantisation and the standard Huffman tables. */

#include <string.h>
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "lcd.h"
#ifdef HAVE_ALBUMART
#include "playback.h"
#endif

#include "iap2.h"

#define SIDE 300
/* rows of macroblocks a tick, 19 in all: their time on the 5G is not
 * measured */
#define ROWS_A_TICK 3

/* ---- tables ------------------------------------------------------------- */

/* zigzag position -> row-major position in a block */
static const uint8_t zigzag[64] =
{
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

/* the standard's example quantisation tables (Annex K), row-major */
static const uint8_t std_quant[2][64] =
{
    {
        16, 11, 10, 16,  24,  40,  51,  61,
        12, 12, 14, 19,  26,  58,  60,  55,
        14, 13, 16, 24,  40,  57,  69,  56,
        14, 17, 22, 29,  51,  87,  80,  62,
        18, 22, 37, 56,  68, 109, 103,  77,
        24, 35, 55, 64,  81, 104, 113,  92,
        49, 64, 78, 87, 103, 121, 120, 101,
        72, 92, 95, 98, 112, 100, 103,  99,
    },
    {
        17, 18, 24, 47, 99, 99, 99, 99,
        18, 21, 26, 66, 99, 99, 99, 99,
        24, 26, 56, 99, 99, 99, 99, 99,
        47, 66, 99, 99, 99, 99, 99, 99,
        99, 99, 99, 99, 99, 99, 99, 99,
        99, 99, 99, 99, 99, 99, 99, 99,
        99, 99, 99, 99, 99, 99, 99, 99,
        99, 99, 99, 99, 99, 99, 99, 99,
    },
};

/* The standard Huffman tables: 16 counts by length, then the values */
#define DC_LEN 28
#define AC_LEN 178
static const uint8_t luma_dc[DC_LEN] = {
    0x00,0x01,0x05,0x01,0x01,0x01,0x01,0x01,0x01,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B
};
static const uint8_t luma_ac[AC_LEN] = {
    0x00,0x02,0x01,0x03,0x03,0x02,0x04,0x03,0x05,0x05,0x04,0x04,0x00,0x00,
    0x01,0x7D,0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,
    0x13,0x51,0x61,0x07,0x22,0x71,0x14,0x32,0x81,0x91,0xA1,0x08,0x23,0x42,
    0xB1,0xC1,0x15,0x52,0xD1,0xF0,0x24,0x33,0x62,0x72,0x82,0x09,0x0A,0x16,
    0x17,0x18,0x19,0x1A,0x25,0x26,0x27,0x28,0x29,0x2A,0x34,0x35,0x36,0x37,
    0x38,0x39,0x3A,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4A,0x53,0x54,0x55,
    0x56,0x57,0x58,0x59,0x5A,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6A,0x73,
    0x74,0x75,0x76,0x77,0x78,0x79,0x7A,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
    0x8A,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9A,0xA2,0xA3,0xA4,0xA5,
    0xA6,0xA7,0xA8,0xA9,0xAA,0xB2,0xB3,0xB4,0xB5,0xB6,0xB7,0xB8,0xB9,0xBA,
    0xC2,0xC3,0xC4,0xC5,0xC6,0xC7,0xC8,0xC9,0xCA,0xD2,0xD3,0xD4,0xD5,0xD6,
    0xD7,0xD8,0xD9,0xDA,0xE1,0xE2,0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xEA,
    0xF1,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF8,0xF9,0xFA
};
static const uint8_t chroma_dc[DC_LEN] = {
    0x00,0x03,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x00,0x00,0x00,
    0x00,0x00,0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B
};
static const uint8_t chroma_ac[AC_LEN] = {
    0x00,0x02,0x01,0x02,0x04,0x04,0x03,0x04,0x07,0x05,0x04,0x04,0x00,0x01,
    0x02,0x77,0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,
    0x51,0x07,0x61,0x71,0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xA1,0xB1,
    0xC1,0x09,0x23,0x33,0x52,0xF0,0x15,0x62,0x72,0xD1,0x0A,0x16,0x24,0x34,
    0xE1,0x25,0xF1,0x17,0x18,0x19,0x1A,0x26,0x27,0x28,0x29,0x2A,0x35,0x36,
    0x37,0x38,0x39,0x3A,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4A,0x53,0x54,
    0x55,0x56,0x57,0x58,0x59,0x5A,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6A,
    0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7A,0x82,0x83,0x84,0x85,0x86,0x87,
    0x88,0x89,0x8A,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9A,0xA2,0xA3,
    0xA4,0xA5,0xA6,0xA7,0xA8,0xA9,0xAA,0xB2,0xB3,0xB4,0xB5,0xB6,0xB7,0xB8,
    0xB9,0xBA,0xC2,0xC3,0xC4,0xC5,0xC6,0xC7,0xC8,0xC9,0xCA,0xD2,0xD3,0xD4,
    0xD5,0xD6,0xD7,0xD8,0xD9,0xDA,0xE2,0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,
    0xEA,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF8,0xF9,0xFA
};

/* C(u)/2 * cos((2x+1)u*pi/16) in 2.14 fixed point, x = 0..3; x = 4..7
 * mirror them, negated for odd u */
static const int16_t dct_cos[8][4] =
{
    {  5793,  5793,  5793,  5793 },
    {  8035,  6811,  4551,  1598 },
    {  7568,  3135, -3135, -7568 },
    {  6811, -1598, -8035, -4551 },
    {  5793, -5793, -5793,  5793 },
    {  4551, -8035,  1598,  6811 },
    {  3135, -7568,  7568, -3135 },
    {  1598, -4551,  6811, -8035 },
};

struct huff
{
    uint16_t code[256];
    uint8_t len[256];
};

/* The making's state, in the reserved block's JPEG buffer's head: the
 * tables and the coder, then the JPEG itself */
struct enc
{
    struct huff tables[2][2];   /* DC and AC, luminance then chrominance */
    uint8_t quant[2][64];
    uint32_t recip[2][64];
    int dc_prev[3];
    int quality;
    int y0;                     /* the next row of macroblocks */
    int32_t fx[SIDE];           /* each column's place in the cover, 8.8 */
    uint8_t *start, *p, *end;
    uint32_t acc;               /* the low n bits are pending */
    int n;
    bool full;
};

static struct
{
    bool making, ready;
    size_t size;                /* the JPEG's, 0 for none */
    const struct bitmap *bmp;   /* the cover it is made from */
    int w, h;
    const fb_data *px;
    struct enc *e;
} art;

static int place(int x, int n);

/* canonical codes from a JFIF table */
static void huff_build(struct huff *h, const uint8_t *table)
{
    const uint8_t *val = table + 16;
    unsigned code = 0;
    for (int len = 1; len <= 16; len++)
    {
        for (int i = 0; i < table[len - 1]; i++)
        {
            h->code[*val] = code++;
            h->len[*val++] = len;
        }
        code <<= 1;
    }
}

/* ---- bit writer --------------------------------------------------------- */

static void put_byte(struct enc *e, int c)
{
    if (e->p < e->end)
        *e->p++ = c;
    else
        e->full = true;
}

static void put_bits(struct enc *e, uint32_t bits, int len)
{
    e->acc = e->acc << len | (bits & ((1u << len) - 1));
    e->n += len;
    while (e->n >= 8)
    {
        e->n -= 8;
        const int c = (e->acc >> e->n) & 0xff;
        put_byte(e, c);
        if (c == 0xff)
            put_byte(e, 0);    /* stuffed, so data never reads as a marker */
    }
}

static void put_word(struct enc *e, int w)
{
    put_byte(e, w >> 8);
    put_byte(e, w & 0xff);
}

/* ---- DCT and block coder ------------------------------------------------ */

/* blk holds samples less 128, row-major; out the coefficients, row-major,
 * scaled as the standard's DCT. Each pass folds the row in half first:
 * even frequencies need only the sums of mirrored samples, odd ones only
 * the differences. */
static void fdct(const int16_t *blk, int32_t *out)
{
    int32_t tmp[64];    /* [row][u], 3 bits more than the samples */

    for (int y = 0; y < 8; y++)
    {
        const int16_t *f = blk + y * 8;
        int32_t s[4], d[4];
        for (int x = 0; x < 4; x++)
        {
            s[x] = f[x] + f[7 - x];
            d[x] = f[x] - f[7 - x];
        }
        for (int u = 0; u < 8; u++)
        {
            const int32_t *a = (u & 1) ? d : s;
            const int16_t *c = dct_cos[u];
            int32_t sum = a[0] * c[0] + a[1] * c[1] + a[2] * c[2] + a[3] * c[3];
            tmp[y * 8 + u] = (sum + (1 << 10)) >> 11;
        }
    }
    for (int u = 0; u < 8; u++)
    {
        int32_t s[4], d[4];
        for (int y = 0; y < 4; y++)
        {
            s[y] = tmp[y * 8 + u] + tmp[(7 - y) * 8 + u];
            d[y] = tmp[y * 8 + u] - tmp[(7 - y) * 8 + u];
        }
        for (int v = 0; v < 8; v++)
        {
            const int32_t *a = (v & 1) ? d : s;
            const int16_t *c = dct_cos[v];
            int32_t sum = a[0] * c[0] + a[1] * c[1] + a[2] * c[2] + a[3] * c[3];
            out[v * 8 + u] = (sum + (1 << 16)) >> 17;
        }
    }
}

/* bits needed for |v|, the coefficient's category */
static int category(int v)
{
    unsigned a = v < 0 ? -v : v;
    int n = 0;
    while (a)
    {
        n++;
        a >>= 1;
    }
    return n;
}

/* a value as its category's code then its bits: a negative one is sent as
 * its ones' complement */
static void put_value(struct enc *e, const struct huff *h, int sym, int v,
                      int cat)
{
    put_bits(e, h->code[sym], h->len[sym]);
    if (cat)
        put_bits(e, v < 0 ? v - 1 : v, cat);
}

/* recip: 65536 over each divisor, which for a divisor of 1 needs 17 bits */
static void code_block(struct enc *e, const int16_t *blk, int t, int *dc_prev)
{
    const struct huff *dc = &e->tables[t][0], *ac = &e->tables[t][1];
    const uint8_t *quant = e->quant[t];
    const uint32_t *recip = e->recip[t];
    int32_t coef[64];
    int zz[64];

    fdct(blk, coef);
    for (int i = 0; i < 64; i++)
    {
        const int k = zigzag[i];
        const int32_t c = coef[k];
        const int32_t q = ((c < 0 ? -c : c) + quant[k] / 2) * recip[k] >> 16;
        zz[i] = c < 0 ? -q : q;
    }

    const int diff = zz[0] - *dc_prev;
    *dc_prev = zz[0];
    const int dcat = category(diff);
    put_value(e, dc, dcat, diff, dcat);

    int run = 0;
    for (int i = 1; i < 64; i++)
    {
        if (!zz[i])
        {
            run++;
            continue;
        }
        while (run > 15)
        {
            put_bits(e, ac->code[0xf0], ac->len[0xf0]);   /* sixteen zeros */
            run -= 16;
        }
        const int cat = category(zz[i]);
        put_value(e, ac, run << 4 | cat, zz[i], cat);
        run = 0;
    }
    if (run)
        put_bits(e, ac->code[0x00], ac->len[0x00]);       /* end of block */
}

/* ---- headers ------------------------------------------------------------ */

static void put_huff_table(struct enc *e, int class_id, const uint8_t *table,
                           int nvals)
{
    put_word(e, 0xffc4);
    put_word(e, 2 + 1 + 16 + nvals);
    put_byte(e, class_id);
    for (int i = 0; i < 16 + nvals; i++)
        put_byte(e, table[i]);
}

static void put_headers(struct enc *e)
{
    static const uint8_t jfif[] =
    {
        0xff, 0xd8,                                 /* start of image */
        0xff, 0xe0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0x00,
        0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00,
    };
    for (size_t i = 0; i < sizeof(jfif); i++)
        put_byte(e, jfif[i]);

    for (int t = 0; t < 2; t++)                     /* quantisation */
    {
        put_word(e, 0xffdb);
        put_word(e, 2 + 65);
        put_byte(e, t);
        for (int i = 0; i < 64; i++)
            put_byte(e, e->quant[t][zigzag[i]]);
    }

    put_word(e, 0xffc0);                            /* baseline frame */
    put_word(e, 17);
    put_byte(e, 8);
    put_word(e, SIDE);
    put_word(e, SIDE);
    put_byte(e, 3);
    put_byte(e, 1); put_byte(e, 0x22); put_byte(e, 0);  /* Y, 2x2, table 0 */
    put_byte(e, 2); put_byte(e, 0x11); put_byte(e, 1);  /* Cb */
    put_byte(e, 3); put_byte(e, 0x11); put_byte(e, 1);  /* Cr */

    put_huff_table(e, 0x00, luma_dc, DC_LEN - 16);
    put_huff_table(e, 0x10, luma_ac, AC_LEN - 16);
    put_huff_table(e, 0x01, chroma_dc, DC_LEN - 16);
    put_huff_table(e, 0x11, chroma_ac, AC_LEN - 16);

    put_word(e, 0xffda);                            /* start of scan */
    put_word(e, 12);
    put_byte(e, 3);
    put_byte(e, 1); put_byte(e, 0x00);
    put_byte(e, 2); put_byte(e, 0x11);
    put_byte(e, 3); put_byte(e, 0x11);
    put_byte(e, 0); put_byte(e, 63); put_byte(e, 0);
}

/* The coder at a quality, its headers written: false without the room */
static bool enc_begin(int quality)
{
    size_t size;
    uint8_t *buf = iap2_jpeg_buf(&size);
    if (!buf || size < sizeof(struct enc) + 4096)
        return false;
    struct enc *e = (struct enc *)ALIGN_UP((uintptr_t)buf, 4);
    art.e = e;
    huff_build(&e->tables[0][0], luma_dc);
    huff_build(&e->tables[0][1], luma_ac);
    huff_build(&e->tables[1][0], chroma_dc);
    huff_build(&e->tables[1][1], chroma_ac);

    /* the standard's scaling of its tables to a quality */
    e->quality = quality;
    const int scale = quality < 50 ? 5000 / quality : 200 - 2 * quality;
    for (int t = 0; t < 2; t++)
        for (int i = 0; i < 64; i++)
        {
            int q = (std_quant[t][i] * scale + 50) / 100;
            q = q < 1 ? 1 : q > 255 ? 255 : q;
            e->quant[t][i] = q;
            e->recip[t][i] = (65536 + q - 1) / q;
        }
    e->dc_prev[0] = e->dc_prev[1] = e->dc_prev[2] = 0;
    e->y0 = 0;
    for (int x = 0; x < SIDE; x++)
        e->fx[x] = place(x, art.w);
    e->start = e->p = (uint8_t *)(e + 1);
    e->end = buf + size;
    e->acc = 0;
    e->n = 0;
    e->full = false;
    put_headers(e);
    return !e->full;
}

/* ---- the cover, scaled ------------------------------------------------- */

/* a column's or a row's place in the cover, 8.8: no division a pixel */
static int place(int x, int n)
{
    return (x * 2 + 1) * n * 128 / SIDE - 128;
}

/* A pixel of the 300x300 picture, bilinear from the cover's */
static void sample(int fx, int fy, int *r, int *g, int *b)
{
    const int w = art.w, h = art.h;
    int x0 = fx >> 8, y0 = fy >> 8;
    int ax = fx & 0xff, ay = fy & 0xff;
    if (fx < 0) { x0 = 0; ax = 0; }
    if (fy < 0) { y0 = 0; ay = 0; }
    const int x1 = x0 + 1 < w ? x0 + 1 : w - 1;
    const int y1 = y0 + 1 < h ? y0 + 1 : h - 1;
    const fb_data p00 = art.px[y0 * w + x0], p01 = art.px[y0 * w + x1];
    const fb_data p10 = art.px[y1 * w + x0], p11 = art.px[y1 * w + x1];
    const int w00 = (256 - ax) * (256 - ay), w01 = ax * (256 - ay);
    const int w10 = (256 - ax) * ay, w11 = ax * ay;
#define MIX(f) ((f(p00) * w00 + f(p01) * w01 + f(p10) * w10 \
                 + f(p11) * w11 + 32768) >> 16)
    *r = MIX(RGB_UNPACK_RED);
    *g = MIX(RGB_UNPACK_GREEN);
    *b = MIX(RGB_UNPACK_BLUE);
#undef MIX
}

/* one row of macroblocks */
static void code_row(struct enc *e)
{
    int16_t y_blk[4][64], cb_blk[64], cr_blk[64];
    int32_t cb_sum[64], cr_sum[64];
    const int y0 = e->y0;

    for (int x0 = 0; x0 < SIDE; x0 += 16)
    {
        memset(cb_sum, 0, sizeof(cb_sum));
        memset(cr_sum, 0, sizeof(cr_sum));
        for (int j = 0; j < 16; j++)
        {
            /* past the edge, the last row and column repeat */
            const int fy = place(y0 + j < SIDE ? y0 + j : SIDE - 1, art.h);
            for (int i = 0; i < 16; i++)
            {
                int r, g, b;
                sample(e->fx[x0 + i < SIDE ? x0 + i : SIDE - 1], fy,
                       &r, &g, &b);
                const int lum = (19595 * r + 38470 * g + 7471 * b + 32768)
                                >> 16;
                y_blk[(j >> 3) * 2 + (i >> 3)][(j & 7) * 8 + (i & 7)] =
                    lum - 128;
                const int c = (j >> 1) * 8 + (i >> 1);
                cb_sum[c] += -11059 * r - 21709 * g + 32768 * b;
                cr_sum[c] += 32768 * r - 27439 * g - 5329 * b;
            }
        }
        for (int i = 0; i < 64; i++)
        {
            /* four pixels' worth, 16 fraction bits */
            cb_blk[i] = (cb_sum[i] + (1 << 17)) >> 18;
            cr_blk[i] = (cr_sum[i] + (1 << 17)) >> 18;
        }
        for (int k = 0; k < 4; k++)
            code_block(e, y_blk[k], 0, &e->dc_prev[0]);
        code_block(e, cb_blk, 1, &e->dc_prev[1]);
        code_block(e, cr_blk, 1, &e->dc_prev[2]);
        if (e->full)
            return;
    }
    e->y0 += 16;
}

/* ---- the making --------------------------------------------------------- */

static const struct bitmap *current_cover(void)
{
#ifdef HAVE_ALBUMART
    const struct bitmap *bmp = playback_current_largest_art();
    if (bmp && bmp->data && bmp->width > 0 && bmp->height > 0)
        return bmp;
#endif
    return NULL;
}

static void finish(size_t size)
{
    art.making = false;
    art.ready = true;
    art.size = size;
}

bool iap2_art_start(void)
{
    art.making = art.ready = false;
    art.size = 0;
    art.bmp = current_cover();
    if (!art.bmp)
        return false;
    art.w = art.bmp->width;
    art.h = art.bmp->height;
    art.px = (const fb_data *)art.bmp->data;
    if (!enc_begin(85))
        return false;
    art.making = true;
    return true;
}

void iap2_art_work(void)
{
    if (!art.making)
        return;
    struct enc *e = art.e;
    for (int i = 0; i < ROWS_A_TICK && e->y0 < SIDE; i++)
    {
        /* the cover still where it was, the track's */
        const struct bitmap *bmp = current_cover();
        if (bmp != art.bmp || !bmp || bmp->width != art.w
            || bmp->height != art.h
            || (const fb_data *)bmp->data != art.px)
        {
            iap2_log("iap2 cover gone while it was made");
            finish(0);
            return;
        }
        code_row(e);
        if (e->full)
        {
            /* too busy a cover for the room at 85: once more at 60 */
            if (e->quality > 60 && enc_begin(60))
                return;
            iap2_log("iap2 cover too large");
            finish(0);
            return;
        }
    }
    if (e->y0 < SIDE)
        return;
    if (e->n)
        put_bits(e, 0x7f, 8 - e->n);    /* the last byte padded with ones */
    put_word(e, 0xffd9);                /* end of image */
    finish(e->full ? 0 : (size_t)(e->p - e->start));
    if (art.size)
        iap2_log("iap2 cover made: %dx%d to %d, %lu bytes", art.w, art.h,
                 SIDE, (unsigned long)art.size);
}

bool iap2_art_ready(void)
{
    return art.ready;
}

size_t iap2_art_data(const uint8_t **data)
{
    if (!art.ready || !art.size || !art.e)
        return 0;
    *data = art.e->start;
    return art.size;
}

void iap2_art_stop(void)
{
    art.making = false;
}
