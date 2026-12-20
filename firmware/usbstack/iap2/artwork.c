/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * The encoder is PodBox's apps-ipod/draw/jpeg_enc.c (GPLv2+), made to run
 * a row of macroblocks at a time from a picture; the Huffman tables are the
 * JPEG standard's, as apps/recorder/jpeg_load.c has them.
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

/* The playing track's cover for an iAP2 car, as a JPEG, fetched at each
 * change of track (a next, a back, a jump):
 * - the song's own JPEG, as the file has it, when its tags say it is one of
 *   IAP2_COVER_FILE_MAX at most, not behind ID3 unsynchronisation nor in
 *   base 64, and its bytes run from SOI to EOI with a baseline frame (SOF0,
 *   or SOF1 of 8 bits) before the scan: a progressive JPEG is what a car's
 *   decoder may not take, an iPhone sending baseline ones. Its head is read
 *   and checked first, its size known from the tags; then it passes through
 *   a ring of a few pieces in the reserved block, read as the car takes it;
 * - else one made from ArtworkDB: Finder's large frame (240x240 on the
 *   Video, the photo's own), else its 200 px frame; else, for a song with
 *   nothing there, the largest picture the playback buffer holds of it. Made
 *   at the picture's own size, a baseline JPEG, a segment per table, as
 *   libjpeg writes them and a car's decoder is made against (PodBox's car
 *   needed it so); a car scales a cover as it scales a song's own of any
 *   size. The picture is read a band of rows at a time, and the JPEG made in
 *   the reserved block, where it stays while it is sent.
 * The reading and the making are the covers' reader thread's
 * (album_header.c), which may wait for the disk, never the worker's, whose
 * link must go on answering the car: the worker asks, and sends what has
 * come. While a plugin runs the reader is held from a car's cover, as the
 * plugin may want every thread slot: the playback buffer's picture is made
 * into a cover on the worker then, a few bands a tick and no disk, as 2.2.0
 * made every one, and a file's JPEG on its way is cancelled. The reader takes a step at a time (the head and the checks, a piece
 * of the file, a band of the picture) and goes back to its loop between
 * them, which serves an album's header first: a header opened meanwhile
 * gets its cover after one step at most. Nothing is allocated, and nothing
 * of the playback buffer is held.
 *
 * A baseline JPEG, small rather than fast: one 16x16 macroblock at a time,
 * four luminance blocks and one of each chrominance, through a fixed-point
 * DCT, quantisation and the standard Huffman tables. */

#include <stdio.h>
#include <string.h>
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "lcd.h"
#include "audio.h"
#include "metadata.h"
#include "playback.h"
#include "itunesdb.h"
#include "album_header.h"
#include "usb_iap2.h"
#include "iap2.h"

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

/* The making's state, at the head of the reserved block's coder's room: the
 * band of the picture's rows it codes, the tables and the coder, then the
 * JPEG */
struct enc
{
    int w, h;
    const fb_data *px;          /* the band, from row y0 on */
    struct huff tables[2][2];   /* DC and AC, luminance then chrominance */
    uint8_t quant[2][64];
    uint32_t recip[2][64];
    int dc_prev[3];
    int quality;
    int y0;                     /* the next row of macroblocks */
    uint8_t *start, *p, *end;
    uint32_t acc;               /* the low n bits are pending */
    int n;
    bool full;
};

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
    put_word(e, e->h);
    put_word(e, e->w);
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

/* The coder at a quality, its JPEG up to end, for a picture of w by h
 * coded from the band at px, its headers written: false without the room */
static bool enc_begin(struct enc *e, uint8_t *end, int w, int h,
                      const fb_data *px, int quality)
{
    if ((uint8_t *)(e + 1) + 4096 > end)
        return false;
    e->w = w;
    e->h = h;
    e->px = px;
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
    e->start = e->p = (uint8_t *)(e + 1);
    e->end = end;
    e->acc = 0;
    e->n = 0;
    e->full = false;
    put_headers(e);
    return !e->full;
}

#if LCD_DEPTH < 16
/* Never made on a greyscale screen, the iPod 4G's: without the library's
 * covers it has no reader, and a car gets no cover (album_header.c) */
#define RGB_UNPACK_RED(p)   ((void)(p), 0)
#define RGB_UNPACK_GREEN(p) ((void)(p), 0)
#define RGB_UNPACK_BLUE(p)  ((void)(p), 0)
#endif

/* one row of macroblocks, from the band; past the picture's edge, its last
 * row and column repeat */
static void code_row(struct enc *e)
{
    int16_t y_blk[4][64], cb_blk[64], cr_blk[64];
    int32_t cb_sum[64], cr_sum[64];
    const int y0 = e->y0;

    for (int x0 = 0; x0 < e->w; x0 += 16)
    {
        memset(cb_sum, 0, sizeof(cb_sum));
        memset(cr_sum, 0, sizeof(cr_sum));
        for (int j = 0; j < 16; j++)
        {
            const int y = MIN(y0 + j, e->h - 1) - y0;
            for (int i = 0; i < 16; i++)
            {
                const fb_data p = e->px[y * e->w + MIN(x0 + i, e->w - 1)];
                const int r = RGB_UNPACK_RED(p);
                const int g = RGB_UNPACK_GREEN(p);
                const int b = RGB_UNPACK_BLUE(p);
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

/* ---- the cover, fetched ------------------------------------------------- */

enum { SRC_NONE, SRC_FILE, SRC_LARGE, SRC_FRAME, SRC_BUFFER };
static const char *const source_names[] = {
    [SRC_NONE] = "none", [SRC_FILE] = "the file's JPEG",
    [SRC_LARGE] = "ArtworkDB large", [SRC_FRAME] = "ArtworkDB 200",
    [SRC_BUFFER] = "the buffer's picture",
};

/* the reader's steps for an ask */
enum { R_ASKED, R_STREAM, R_ENCODE, R_DONE };

/* the most of the file read in a step */
#define READ_PIECE 4096

/* Between the worker and the reader, each of whose steps runs without a
 * yield but at its reads, on the one core. The worker asks, by a count and
 * the track's path's hash (0 for none, which lets the last cover go); the
 * reader works on the latest ask, letting the one before go, and its
 * answer is the worker's to send once done equals want. A file's JPEG's
 * bytes come as the reader puts them in the ring (filled), and the worker
 * gives their room back as it sends them (taken). */
static struct
{
    volatile unsigned want;     /* asks, counted */
    volatile uint32_t want_hash;
    /* the reader's */
    unsigned doing;             /* the ask worked on */
    int step;                   /* R_* */
    int fd;                     /* the song's file, while its JPEG goes */
    off_t pos;                  /* the JPEG's place in it */
    int quality;
#ifdef ITUNESDB_HAVE_ART
    struct itunesdb_art art;
    struct itunesdb_large_art large;
#endif
    volatile bool reading;      /* the reader in a step */
    /* the answer, once done equals want */
    volatile unsigned done;
    volatile int source;        /* SRC_* */
    volatile size_t size;       /* the JPEG's bytes, 0 for none */
    const char *volatile why;   /* why not the file's own, NULL if it is */
    volatile int w, h;          /* the picture made */
    const uint8_t *volatile made; /* where a JPEG made starts */
    volatile size_t filled, taken;
    volatile bool failed;       /* the file's read failed on its way */
    /* the worker's */
    uint32_t now;               /* the playing track's, as asked for */
    bool told;                  /* its note written */
    bool on_worker;             /* this ask made on the worker, held */
} cv = { .fd = -1 };

static uint32_t path_hash(const char *p)
{
    uint32_t h = 2166136261u;
    while (*p)
        h = (h ^ (uint8_t)*p++) * 16777619u;
    return h ? h : 1;
}

/* the reader on, noted once a cover if it can't be: no thread slot free;
 * not while a plugin runs */
static bool reader_noted;
static bool start_reader(void)
{
    if (album_header_reader_held())
        return false;
    if (album_header_reader_start_beside())
    {
        reader_noted = false;
        return true;
    }
    if (!reader_noted)
        iap2_log("iap2 cover: the reader not started, no thread free");
    reader_noted = true;
    return false;
}

/* the worker's: an ask, and the reader on for it */
static bool ask(uint32_t hash)
{
    cv.want_hash = hash;
    cv.want++;
    cv.on_worker = false;
    return start_reader();
}

bool iap2_cover_waits(void)
{
    return !cv.on_worker && cv.want == cv.doing && cv.step == R_STREAM
           && !cv.failed && cv.filled < cv.size;
}

bool iap2_cover_to_read(void)
{
    if (cv.on_worker)
        return false;
    if (cv.want != cv.doing)
        return true;
    if (cv.step == R_ASKED || cv.step == R_ENCODE)
        return true;
    /* room in the ring for a piece, or the rest */
    return cv.step == R_STREAM && !cv.failed && cv.filled < cv.size
           && IAP2_COVER_RING - (cv.filled - cv.taken)
              >= MIN((size_t)READ_PIECE, cv.size - cv.filled);
}

/* Why the file's own JPEG isn't sent, by its tags, NULL if it may be */
static const char *refused_by_tags(const struct mp3entry *id3)
{
    if (!id3->has_embedded_albumart || id3->albumart.size <= 0)
        return "the file has none";
    const int type = id3->albumart.type;
    if (type & AA_FLAG_ID3_UNSYNC)
        return "the file's is behind ID3 unsynchronisation";
    if (type & AA_FLAG_VORBIS_BASE64)
        return "the file's is in base 64";
    if ((type & AA_CLEAR_FLAGS_MASK) != AA_TYPE_JPG)
        return "the file's is no JPEG";
    if (id3->albumart.size > IAP2_COVER_FILE_MAX)
        return "the file's is too large to send as it is";
    return NULL;
}

static bool read_at(off_t at, void *buf, size_t n)
{
    return lseek(cv.fd, at, SEEK_SET) == at
           && read(cv.fd, buf, n) == (ssize_t)n;
}

/* n bytes of the JPEG at, from its head in the ring, else from the file */
static bool peek(const uint8_t *head, size_t have, size_t at, uint8_t *b,
                 size_t n)
{
    if (at + n <= have)
    {
        memcpy(b, head + at, n);
        return true;
    }
    return read_at(cv.pos + at, b, n);
}

/* Why its bytes aren't sent: SOI first, EOI last, and a baseline frame
 * before the scan, SOF0 or SOF1 of 8 bits, no other frame, within
 * SEGMENTS_MOST segments (a real JPEG has fewer than 20 before its scan,
 * and each past the head is a read of its own). The head the ring has is
 * looked at, the segments past it read from the file. */
#define SEGMENTS_MOST 64
static const char *refused_by_bytes(const uint8_t *head, size_t have,
                                    size_t n)
{
    uint8_t b[5];
    if (n < 4 || head[0] != 0xFF || head[1] != 0xD8
        || !peek(head, have, n - 2, b, 2) || b[0] != 0xFF || b[1] != 0xD9)
        return "the file's is no JPEG by its bytes";
    bool frame = false;
    int segments = 0;
    for (size_t at = 2; at + 4 <= n; )
    {
        if (++segments > SEGMENTS_MOST)
            return "the file's has too many segments before its scan";
        if (!peek(head, have, at, b, 4) || b[0] != 0xFF)
            break;
        const uint8_t marker = b[1];
        if (marker == 0xFF)     /* fill */
        {
            at++;
            continue;
        }
        if (marker == 0xDA)     /* the scan */
            return frame ? NULL : "the file's has no frame before its scan";
        if (marker == 0xC2 || marker == 0xC6 || marker == 0xCA
            || marker == 0xCE)
            return "the file's is progressive";
        if (marker == 0xC0 || marker == 0xC1)
        {
            /* SOF1 of 12 bits is no baseline coding */
            if (at + 5 > n || !peek(head, have, at + 4, b + 4, 1)
                || (marker == 0xC1 && b[4] != 8))
                return "the file's is no baseline JPEG";
            frame = true;
        }
        else if (marker >= 0xC3 && marker <= 0xCF && marker != 0xC4
                 && marker != 0xC8 && marker != 0xCC)
            return "the file's is no baseline JPEG";
        at += 2 + (b[2] << 8 | b[3]);
    }
    return "the file's is no JPEG by its bytes";
}

static void close_file(void)
{
    if (cv.fd >= 0)
        close(cv.fd);
    cv.fd = -1;
}

/* The song's JPEG opened, its head read into the ring and checked: NULL,
 * or why not */
static const char *open_file(const struct mp3entry *id3,
                             struct iap2_cover_mem *mem)
{
    const size_t size = id3->albumart.size;
    cv.pos = id3->albumart.pos;
    cv.fd = open(id3->path, O_RDONLY);
    const size_t head = MIN(size, (size_t)IAP2_COVER_RING);
    const char *why = cv.fd < 0 || !read_at(cv.pos, mem->ring, head)
                      ? "the file's could not be read"
                      : refused_by_bytes(mem->ring, head, size);
    if (why)
    {
        close_file();
        return why;
    }
    cv.filled = head;
    cv.taken = 0;
    if (head >= size)
        close_file();
    return NULL;
}

/* the reader's answer to the ask it works on */
static void answer(int src, size_t size, int step)
{
    cv.source = size ? src : SRC_NONE;
    cv.size = size;
    cv.step = step;
    if (cv.want == cv.doing)
        cv.done = cv.doing;
    iap2_port_wake();
}

/* the picture a cover is made from, if it can be */
static bool find_picture(const struct mp3entry *id3, int *src)
{
#ifdef ITUNESDB_HAVE_ART
    if (itunesdb_find_track_art(id3, id3->path, &cv.art))
    {
        if (itunesdb_find_large_of(id3->path, &cv.art, &cv.large)
            && cv.large.width <= IAP2_BAND_WIDTH)
        {
            *src = SRC_LARGE;
            cv.w = cv.large.width;
            cv.h = cv.large.height;
            return true;
        }
        *src = SRC_FRAME;
        cv.w = cv.art.width;
        cv.h = cv.art.height;
        return cv.w <= IAP2_BAND_WIDTH;
    }
#endif
    const struct bitmap *bmp = playback_largest_art_at(0, id3->path);
    if (!bmp || !bmp->data || bmp->width <= 0 || bmp->width > IAP2_BAND_WIDTH
        || bmp->height <= 0)
        return false;
    *src = SRC_BUFFER;
    cv.w = bmp->width;
    cv.h = bmp->height;
    return true;
}

static bool start_encode(struct iap2_cover_mem *mem, int quality)
{
    cv.quality = quality;
    return enc_begin((struct enc *)mem->out,
                     (uint8_t *)mem->out + sizeof(mem->out), cv.w, cv.h,
                     (const fb_data *)mem->band, quality);
}

/* rows y to y + rows - 1 of the picture into the band */
static bool load_band(struct iap2_cover_mem *mem, int src, int y, int rows)
{
    switch (src)
    {
#ifdef ITUNESDB_HAVE_ART
    case SRC_LARGE:
        return itunesdb_load_large_art_rows(&cv.large, y, rows,
                                            mem->band) > 0;
    case SRC_FRAME:
        return itunesdb_load_art_rows(&cv.art, y, rows, mem->band) > 0;
#endif
    case SRC_BUFFER:
    {
        /* taken and copied without a yield, as the buffer moves */
        const struct bitmap *bmp =
            playback_largest_art_at(0, iap2_reader_id3()->path);
        if (!bmp || !bmp->data || bmp->width != cv.w || bmp->height != cv.h)
            return false;
        memcpy(mem->band, (const fb_data *)bmp->data + y * cv.w,
               (size_t)rows * cv.w * sizeof(fb_data));
        return true;
    }
    }
    return false;
}

static int making;              /* the source being made, SRC_* */

/* the ask's first step: the track, the file's head and its checks, else
 * the picture to make one of */
static void begin(struct iap2_cover_mem *mem)
{
    const unsigned asked = cv.doing;
    struct mp3entry *id3 = iap2_reader_id3();
    if (!id3 || !audio_peek_track(id3, 0) || !id3->path[0]
        || path_hash(id3->path) != cv.want_hash)
    {
        cv.why = "not the track playing";
        answer(SRC_NONE, 0, R_DONE);
        return;
    }
    const char *why = refused_by_tags(id3);
    if (!why)
        why = open_file(id3, mem);
    if (cv.want != asked)
        return;     /* asked again meanwhile: the next step lets it go */
    cv.why = why;
    if (!why)
    {
        answer(SRC_FILE, id3->albumart.size, R_STREAM);
        return;
    }
    if (find_picture(id3, &making) && start_encode(mem, 85))
        cv.step = R_ENCODE;
    else
        answer(SRC_NONE, 0, R_DONE);
}

/* a piece of the file's JPEG into the ring, as far as it has room */
static void stream(struct iap2_cover_mem *mem)
{
    const size_t at = cv.filled % IAP2_COVER_RING;
    const size_t n = MIN(MIN((size_t)READ_PIECE, cv.size - cv.filled),
                         IAP2_COVER_RING - at);
    if (cv.fd < 0 || !n || IAP2_COVER_RING - (cv.filled - cv.taken) < n)
        return;
    if (!read_at(cv.pos + cv.filled, mem->ring + at, n))
    {
        iap2_log("iap2 cover: the file's read failed, at %lu of %lu bytes",
                 (unsigned long)cv.filled, (unsigned long)cv.size);
        cv.failed = true;
        close_file();
    }
    else
    {
        cv.filled += n;
        if (cv.filled >= cv.size)
            close_file();
    }
    /* the worker sends it now */
    iap2_port_wake();
}

/* a band of the picture coded: the cover made after its last */
static void encode_band(struct iap2_cover_mem *mem)
{
    struct enc *e = (struct enc *)mem->out;
    const int rows = MIN(IAP2_BAND_ROWS, cv.h - e->y0);
    if (!load_band(mem, making, e->y0, rows))
    {
#ifdef ITUNESDB_HAVE_ART
        /* the large frame unread, or a band of it noise (cover_noise.h):
           the 200 px one, from the start */
        if (making == SRC_LARGE)
        {
            making = SRC_FRAME;
            cv.w = cv.art.width;
            cv.h = cv.art.height;
            if (cv.w <= IAP2_BAND_WIDTH && start_encode(mem, 85))
                return;
        }
#endif
        cv.why = "its picture could not be read";
        answer(SRC_NONE, 0, R_DONE);
        return;
    }
    if (cv.want != cv.doing)
        return;
    code_row(e);
    if (!e->full && e->y0 >= cv.h)
    {
        if (e->n)
            put_bits(e, 0x7f, 8 - e->n);    /* padded with ones */
        put_word(e, 0xffd9);                /* end of image */
    }
    if (e->full)
    {
        /* too busy a picture for the room at 85: once more at 60 */
        if (cv.quality > 60 && start_encode(mem, 60))
            return;
        cv.why = "too large to make";
        answer(SRC_NONE, 0, R_DONE);
        return;
    }
    if (e->y0 < cv.h)
        return;
    cv.made = e->start;
    answer(making, e->p - e->start, R_DONE);
}

/* the reader's: a step of the latest ask */
static void cover_step(void)
{
    struct iap2_cover_mem *mem = iap2_cover_mem();
    if (cv.want != cv.doing)
    {
        /* asked anew: the cover before let go */
        close_file();
        cv.doing = cv.want;
        cv.size = 0;
        cv.source = SRC_NONE;
        cv.why = NULL;
        cv.failed = false;
        cv.filled = cv.taken = 0;
        cv.step = R_ASKED;
        if (!cv.want_hash || !mem)
            answer(SRC_NONE, 0, R_DONE);
        return;
    }
    if (!mem)
    {
        close_file();
        answer(SRC_NONE, 0, R_DONE);
        return;
    }
    switch (cv.step)
    {
    case R_ASKED:
        begin(mem);
        break;
    case R_STREAM:
        stream(mem);
        break;
    case R_ENCODE:
        encode_band(mem);
        break;
    }
}

void iap2_cover_read(void)
{
    cv.reading = true;
    cover_step();
    cv.reading = false;
}

bool iap2_cover_reading(void)
{
    return cv.reading;
}

/* ---- the worker's side -------------------------------------------------- */

/* the bands made a tick on the worker, as 2.2.0 made its rows */
#define WORKER_BANDS 3

/* Held (a plugin runs), the reader out of its step: the playing track's
 * cover made on the worker from the playback buffer's picture, with no
 * disk. The reader neither runs nor starts meanwhile, so the state is the
 * worker's; a file the reader had open, read-only, is closed here. */
static bool make_on_worker(const struct mp3entry *id3)
{
    struct iap2_cover_mem *mem = iap2_cover_mem();
    struct mp3entry *copy = iap2_reader_id3();
    close_file();
    cv.want_hash = cv.now;
    cv.doing = ++cv.want;
    cv.on_worker = true;
    cv.size = 0;
    cv.source = SRC_NONE;
    cv.failed = false;
    cv.filled = cv.taken = 0;
    cv.why = "a plugin runs";
    if (!mem || !copy)
        return false;
    snprintf(copy->path, sizeof(copy->path), "%s", id3->path);
    const struct bitmap *bmp = playback_largest_art_at(0, id3->path);
    if (!bmp || !bmp->data || bmp->width <= 0
        || bmp->width > IAP2_BAND_WIDTH || bmp->height <= 0)
    {
        answer(SRC_NONE, 0, R_DONE);
        return true;
    }
    making = SRC_BUFFER;
    cv.w = bmp->width;
    cv.h = bmp->height;
    if (start_encode(mem, 85))
        cv.step = R_ENCODE;
    else
        answer(SRC_NONE, 0, R_DONE);
    return true;
}

/* Held and the reader out of its step: what it was asked and can't answer
 * now taken over: the playing track's cover made here, unless it has come
 * already; else the cover before let go, its file closed */
static void take_over(void)
{
    if (!album_header_reader_held() || cv.reading || cv.on_worker)
        return;
    if (cv.now)
    {
        const struct mp3entry *id3 = audio_current_track();
        if ((cv.done != cv.want || cv.want_hash != cv.now) && id3
            && id3->path[0] && path_hash(id3->path) == cv.now)
            make_on_worker(id3);
    }
    else if (cv.fd >= 0 || cv.done != cv.want)
    {
        close_file();
        cv.want_hash = 0;
        cv.doing = ++cv.want;
        cv.on_worker = true;
        answer(SRC_NONE, 0, R_DONE);
    }
}

bool iap2_art_start(void)
{
    const struct mp3entry *id3 = audio_current_track();
    cv.now = id3 && id3->path[0] ? path_hash(id3->path) : 0;
    cv.told = false;
    if (cv.now && album_header_reader_held())
    {
        /* made here, now or once the reader's step is over (the tick) */
        if (!cv.reading)
            return make_on_worker(id3);
        return iap2_cover_mem() != NULL;
    }
    if (!cv.now || !iap2_cover_mem() || !ask(cv.now))
    {
        iap2_log("iap2 cover: none, %s", cv.now ? "the reader not on"
                                                : "no track");
        cv.now = 0;
        /* the ask left to the reader, if it comes on later, lets go */
        cv.want_hash = 0;
        return false;
    }
    return true;
}

bool iap2_art_ready(void)
{
    if (!cv.now || cv.done != cv.want || cv.want_hash != cv.now)
        return false;
    if (!cv.told)
    {
        cv.told = true;
        if (cv.size && cv.source >= SRC_LARGE)
            iap2_log("iap2 cover: %s %dx%d, %lu bytes (%s)",
                     source_names[cv.source], cv.w, cv.h,
                     (unsigned long)cv.size, cv.why ? cv.why : "");
        else if (cv.size)
            iap2_log("iap2 cover: %s, %lu bytes", source_names[cv.source],
                     (unsigned long)cv.size);
        else
            iap2_log("iap2 cover: none (%s)", cv.why ? cv.why : "no picture");
    }
    return true;
}

size_t iap2_art_size(void)
{
    return iap2_art_ready() ? cv.size : 0;
}

long iap2_art_piece(size_t at, size_t most, const uint8_t **data)
{
    struct iap2_cover_mem *mem = iap2_cover_mem();
    if (!iap2_art_ready() || !mem || at >= cv.size)
        return -1;
    if (cv.source != SRC_FILE)
    {
        *data = cv.made + at;
        return MIN(most, cv.size - at);
    }
    if (at != cv.taken || cv.failed)
        return -1;
    const size_t off = at % IAP2_COVER_RING;
    const size_t n = MIN(MIN(cv.filled - at, most), IAP2_COVER_RING - off);
    if (!n)
    {
        /* the next piece not read yet: the reader on for it, but while a
         * plugin runs, which has its thread: the transfer cut */
        if (album_header_reader_held() && cv.filled < cv.size)
        {
            iap2_log("iap2 cover: the file's reading cut, a plugin started");
            return -1;
        }
        if (iap2_cover_to_read())
            start_reader();
        return 0;
    }
    *data = mem->ring + off;
    return n;
}

void iap2_art_taken(size_t upto)
{
    cv.taken = upto;
    if (cv.source == SRC_FILE && iap2_cover_to_read())
        start_reader();
}

const char *iap2_art_source(void)
{
    return source_names[iap2_art_ready() && cv.size ? cv.source : SRC_NONE];
}

void iap2_art_stop(void)
{
    if (!cv.now && cv.done == cv.want && cv.step == R_DONE && cv.fd < 0)
        return;
    cv.now = 0;
    /* the cover let go: the reader closes what it had open; held, the
     * worker does, once the reader's step is over */
    if (album_header_reader_held())
    {
        cv.on_worker = false;
        take_over();
        return;
    }
    ask(0);
}

void iap2_art_work(void)
{
    take_over();
    if (cv.on_worker)
    {
        struct iap2_cover_mem *mem = iap2_cover_mem();
        for (int i = 0; mem && i < WORKER_BANDS && cv.step == R_ENCODE
                        && cv.want == cv.doing; i++)
            encode_band(mem);
        return;
    }
    /* the reader started again if it couldn't be, or has work again */
    if (iap2_cover_to_read())
        start_reader();
}
