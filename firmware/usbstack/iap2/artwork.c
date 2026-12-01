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
 * change of track (a next, a back, a jump) and held only while it is sent:
 * - the song's own JPEG, as the file has it, when its tags say it is one of
 *   IAP2_COVER_FILE_MAX at most, not behind ID3 unsynchronisation nor in
 *   base 64, and its bytes run from SOI to EOI with no frame but a baseline
 *   one: a progressive JPEG is what a car's decoder may not take, an iPhone
 *   sending baseline ones;
 * - else one made from ArtworkDB: Finder's large frame (the Video's 240x240,
 *   the photo's own), else its 200 px frame; else, for a song with nothing
 *   there, the largest picture the playback buffer holds of it. Made at the
 *   picture's own size, a baseline JPEG, a segment per table, as libjpeg
 *   writes them and a car's decoder is made against (PodBox's car needed it
 *   so); a car scales a cover as it scales a song's own of any size.
 * Both are read on the covers' reader thread (album_header.c), which may wait
 * for the disk, never on the worker, whose link must go on answering the
 * car: the worker asks, and sends what has come, a piece at a time. The
 * cover is held in a handle of the playback buffer, as a track's cuesheet
 * is, from its read until it is sent or let go, and the reader closes it
 * then: up to IAP2_COVER_FILE_MAX for a song's JPEG, about 180 KB for
 * ArtworkDB's 240x240 one. Nothing is allocated otherwise.
 *
 * A baseline JPEG, small rather than fast: one 16x16 macroblock at a time,
 * four luminance blocks and one of each chrominance, through a fixed-point
 * DCT, quantisation and the standard Huffman tables, a row of macroblocks
 * at a time, the reader giving the CPU up between them. */

#include <stdio.h>
#include <string.h>
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "lcd.h"
#include "audio.h"
#include "metadata.h"
#include "buffering.h"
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

/* The making's state, at the head of the cover's handle: the picture it is
 * made from (at the handle's end), the tables and the coder, then the JPEG */
struct enc
{
    int w, h;
    const fb_data *px;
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

/* The coder at a quality in buf, for w by h pixels at px, its headers
 * written: false without the room */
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

/* one row of macroblocks; past the picture's edge, its last row and column
 * repeat */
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
            const int y = MIN(y0 + j, e->h - 1);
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
    [SRC_LARGE] = "ArtworkDB 240", [SRC_FRAME] = "ArtworkDB 200",
    [SRC_BUFFER] = "the buffer's picture",
};

/* Between the worker and the reader, each of whose steps runs without a
 * yield on the one core: the worker asks, by a count and the track's path's
 * hash (0 for none, which lets the last cover go); the reader answers the
 * latest ask, closing the cover before, and its answer is the worker's to
 * send from once done equals want */
static struct
{
    volatile unsigned want;     /* asks, counted */
    volatile uint32_t want_hash;
    volatile unsigned done;     /* the ask answered last */
    volatile int hid;           /* the cover's handle, < 0 for none */
    volatile size_t off, size;  /* the JPEG in it */
    volatile int source;        /* SRC_* */
    const char *volatile why;   /* why not the file's own, NULL if it is */
    volatile int w, h;          /* the picture encoded */
    volatile bool reading;      /* the reader in iap2_cover_read() */
    /* the worker's */
    uint32_t now;               /* the playing track's, as asked for */
    bool told;                  /* its note written */
} cv = { .hid = -1 };

static uint32_t path_hash(const char *p)
{
    uint32_t h = 2166136261u;
    while (*p)
        h = (h ^ (uint8_t)*p++) * 16777619u;
    return h ? h : 1;
}

/* the worker's: an ask, and the reader on for it */
static bool ask(uint32_t hash)
{
    cv.want_hash = hash;
    cv.want++;
    return album_header_reader_start_beside();
}

bool iap2_cover_to_read(void)
{
    return cv.done != cv.want;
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

/* Why its bytes aren't sent: SOI first, EOI last, no frame but a baseline
 * one (SOF0, or SOF1 of the same coding) before the scan */
static const char *refused_by_bytes(const uint8_t *p, size_t n)
{
    if (n < 4 || p[0] != 0xFF || p[1] != 0xD8 || p[n - 2] != 0xFF
        || p[n - 1] != 0xD9)
        return "the file's is no JPEG by its bytes";
    for (size_t at = 2; at + 4 <= n; )
    {
        if (p[at] != 0xFF)
            break;
        const uint8_t marker = p[at + 1];
        if (marker == 0xFF)     /* fill */
        {
            at++;
            continue;
        }
        if (marker == 0xDA)     /* the scan, after a baseline frame */
            return NULL;
        if (marker == 0xC2 || marker == 0xC6 || marker == 0xCA
            || marker == 0xCE)
            return "the file's is progressive";
        if (marker >= 0xC3 && marker <= 0xCF && marker != 0xC4
            && marker != 0xC8 && marker != 0xCC)
            return "the file's is no baseline JPEG";
        at += 2 + (p[at + 2] << 8 | p[at + 3]);
    }
    return "the file's is no JPEG by its bytes";
}

/* the handle's bytes, where the buffer has them now: good until a yield */
static uint8_t *handle_data(int hid, size_t size)
{
    void *p;
    return hid >= 0 && bufgetdata(hid, size, &p) == (ssize_t)size ? p : NULL;
}

/* A handle of size bytes, held still while it is written: < 0 for none */
static int take_handle(size_t size)
{
    const int hid = bufalloc(NULL, size, TYPE_CUESHEET);
    if (hid >= 0)
        buf_pin_handle(hid, true);
    return hid;
}

static void drop_handle(int hid)
{
    if (hid >= 0)
        bufclose(hid);
}

/* the song's own JPEG into a handle of its size: the handle, or < 0 and why
 * not */
static int read_file(const struct mp3entry *id3, const char **why)
{
    const size_t size = id3->albumart.size;
    const int hid = take_handle(size);
    if (hid < 0)
    {
        *why = "no room for the file's in the playback buffer";
        return -1;
    }
    uint8_t *p = handle_data(hid, size);
    const int fd = open(id3->path, O_RDONLY);
    const bool ok = p && fd >= 0
        && lseek(fd, id3->albumart.pos, SEEK_SET) == id3->albumart.pos
        && read(fd, p, size) == (ssize_t)size;
    if (fd >= 0)
        close(fd);
    *why = ok ? refused_by_bytes(p, size) : "the file's could not be read";
    if (*why)
    {
        drop_handle(hid);
        return -1;
    }
    buf_pin_handle(hid, false);
    return hid;
}

/* where an encoded cover's picture goes: its handle's end, with the coder at
 * its head and the JPEG between, its headers and a byte a pixel */
static size_t encoded_room(int w, int h)
{
    return sizeof(struct enc) + 4096 + (size_t)w * h
           + (size_t)w * h * sizeof(fb_data) + 8;
}

static fb_data *pixels_of(uint8_t *p, size_t room, int w, int h)
{
    return (fb_data *)ALIGN_DOWN((uintptr_t)(p + room
                                 - (size_t)w * h * sizeof(fb_data)), 4);
}

/* The picture of ArtworkDB or the buffer, in a handle of its own with the
 * room to encode it: the handle, or < 0 */
static int read_picture(const struct mp3entry *id3, int *src, int *w, int *h)
{
    int hid = -1;
    *src = SRC_NONE;
#ifdef ITUNESDB_HAVE_ART
    struct itunesdb_art art;
    struct itunesdb_large_art large;
    if (itunesdb_find_track_art(id3, id3->path, &art))
    {
        if (itunesdb_find_large_of(id3->path, &art, &large))
        {
            const size_t room = encoded_room(large.width, large.height);
            hid = take_handle(room);
            uint8_t *p = handle_data(hid, room);
            if (p && itunesdb_load_large_art(&large, pixels_of(p, room,
                        large.width, large.height)) > 0)
            {
                *src = SRC_LARGE;
                *w = large.width;
                *h = large.height;
                return hid;
            }
            drop_handle(hid);
        }
        const size_t room = encoded_room(art.width, art.height);
        hid = take_handle(room);
        uint8_t *p = handle_data(hid, room);
        struct bitmap bm;
        memset(&bm, 0, sizeof(bm));
        bm.width = art.width;
        bm.height = art.height;
        if (p)
            bm.data = (unsigned char *)pixels_of(p, room, art.width,
                                                 art.height);
        if (p && itunesdb_load_art(&art, &bm, sizeof(bm) + (size_t)art.width
                                   * art.height * sizeof(fb_data)) > 0
            && bm.width == art.width && bm.height == art.height)
        {
            *src = SRC_FRAME;
            *w = bm.width;
            *h = bm.height;
            return hid;
        }
        drop_handle(hid);
        return -1;
    }
#endif
    /* nothing in ArtworkDB: the buffer's, taken and copied without a yield,
     * as it moves */
    const struct bitmap *bmp = playback_largest_art_at(0, id3->path);
    if (!bmp || !bmp->data || bmp->width <= 0 || bmp->height <= 0)
        return -1;
    *w = bmp->width;
    *h = bmp->height;
    const size_t room = encoded_room(*w, *h);
    hid = bufalloc(NULL, room, TYPE_CUESHEET);
    uint8_t *p = handle_data(hid, room);
    bmp = playback_largest_art_at(0, id3->path);
    if (!p || !bmp || bmp->width != *w || bmp->height != *h)
    {
        drop_handle(hid);
        return -1;
    }
    memcpy(pixels_of(p, room, *w, *h), bmp->data,
           (size_t)*w * *h * sizeof(fb_data));
    buf_pin_handle(hid, true);
    *src = SRC_BUFFER;
    return hid;
}

/* That picture encoded in place, a row of macroblocks at a time, giving the
 * CPU up between them: false if it didn't fit, or the ask is old */
static bool encode(int hid, int w, int h, unsigned asked, size_t *off,
                   size_t *size)
{
    const size_t room = encoded_room(w, h);
    for (int quality = 85; ; quality = 60)
    {
        uint8_t *p = handle_data(hid, room);
        if (!p)
            return false;
        const fb_data *px = pixels_of(p, room, w, h);
        struct enc *e = (struct enc *)ALIGN_UP((uintptr_t)p, 4);
        if (!enc_begin(e, (uint8_t *)px, w, h, px, quality))
            return false;
        while (e->y0 < h && !e->full)
        {
            code_row(e);
            yield();
            if (cv.want != asked)
                return false;
        }
        if (!e->full)
        {
            if (e->n)
                put_bits(e, 0x7f, 8 - e->n);    /* padded with ones */
            put_word(e, 0xffd9);                /* end of image */
        }
        if (!e->full)
        {
            *off = e->start - p;
            *size = e->p - e->start;
            return true;
        }
        /* too busy a picture for the room at 85: once more at 60 */
        if (quality == 60)
            return false;
    }
}

/* the reader's: the latest ask answered */
static void cover_read(void);
void iap2_cover_read(void)
{
    cv.reading = true;
    cover_read();
    cv.reading = false;
}

bool iap2_cover_reading(void)
{
    return cv.reading;
}

static void cover_read(void)
{
    const unsigned asked = cv.want;
    const uint32_t hash = cv.want_hash;
    struct mp3entry *id3 = iap2_reader_id3();
    int hid = -1, src = SRC_NONE, w = 0, h = 0;
    size_t off = 0, size = 0;
    const char *why = NULL;

    /* the cover before, let go: the worker sends from it no more */
    drop_handle(cv.hid);
    cv.hid = -1;
    cv.size = 0;

    if (hash && id3 && audio_peek_track(id3, 0) && id3->path[0]
        && path_hash(id3->path) == hash)
    {
        why = refused_by_tags(id3);
        if (!why && (hid = read_file(id3, &why)) >= 0)
        {
            src = SRC_FILE;
            size = id3->albumart.size;
        }
        else if (cv.want == asked
                 && (hid = read_picture(id3, &src, &w, &h)) >= 0)
        {
            if (encode(hid, w, h, asked, &off, &size))
                buf_pin_handle(hid, false);
            else
            {
                drop_handle(hid);
                hid = -1;
                src = SRC_NONE;
                size = 0;
            }
        }
    }
    if (cv.want != asked)
    {
        /* asked again meanwhile: this one is wanted no more */
        drop_handle(hid);
        return;
    }
    cv.hid = hid;
    cv.off = off;
    cv.size = hid >= 0 ? size : 0;
    cv.source = hid >= 0 ? src : SRC_NONE;
    cv.why = why;
    cv.w = w;
    cv.h = h;
    cv.done = asked;
}

/* ---- the worker's side -------------------------------------------------- */

bool iap2_art_start(void)
{
    const struct mp3entry *id3 = audio_current_track();
    cv.now = id3 && id3->path[0] ? path_hash(id3->path) : 0;
    cv.told = false;
    if (!cv.now || !iap2_reader_id3() || !ask(cv.now))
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

size_t iap2_art_data(const uint8_t **data)
{
    if (!iap2_art_ready() || !cv.size)
        return 0;
    uint8_t *p = handle_data(cv.hid, cv.off + cv.size);
    if (!p)
        return 0;
    *data = p + cv.off;
    return cv.size;
}

void iap2_art_stop(void)
{
    if (!cv.now && cv.hid < 0 && cv.done == cv.want)
        return;
    cv.now = 0;
    /* the cover let go: the reader closes its handle */
    ask(0);
}

void iap2_art_work(void)
{
    /* an ask the reader couldn't be started for: again */
    if (cv.done != cv.want)
        album_header_reader_start_beside();
}

const char *iap2_art_source(void)
{
    return source_names[iap2_art_ready() && cv.size ? cv.source : SRC_NONE];
}
