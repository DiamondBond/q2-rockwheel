/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2026 Sergei Sarkisian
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

/* A cover or bytes that aren't one (apps/cover_noise.c): pictures of the
   kinds that fooled a test of brightness, as grain and fine stripes, against
   random bytes, text, a frame overwritten in part, zeros, a slide stored
   column after column, iTunesDB's records, and another artwork file's
   pixels at another width. The thresholds themselves come from real covers: the
   report of item 8 in 2.2.1. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cover_noise.h"
#include "check.h"

#define SIDE 200
static uint16_t px[SIDE * SIDE], turned[SIDE * SIDE];

static uint32_t rnd_state = 2026;
static uint32_t rnd(void)
{
    rnd_state = rnd_state * 1103515245u + 12345u;
    return rnd_state >> 8;
}

static uint16_t rgb(int r, int g, int b)
{
    return (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
}

static int score(const uint16_t *p, int w, int h)
{
    return cover_noise_score(p, w, h, 1, w, 0);
}

/* a picture: a sky to a sea, a sun with a hard edge, a red title */
static void picture(uint16_t *p, int w, int h)
{
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
        {
            int r = 40 + y * 120 / h, g = 80 + y * 100 / h, b = 200 - y * 80 / h;
            const int dx = x - w / 3, dy = y - h / 3;
            if (dx * dx + dy * dy < (w / 6) * (w / 6))
                r = 250, g = 200, b = 40;
            if (y > h * 3 / 4 && y < h * 3 / 4 + 12 && (x / 5) % 3)
                r = 220, g = 20, b = 30;
            p[y * w + x] = rgb(r, g, b);
        }
}

static void test_pictures(void)
{
    check_case = "pictures";
    picture(px, SIDE, SIDE);
    CHECK(score(px, SIDE, SIDE) < COVER_NOISE_FRAME / 2);
    CHECK(!cover_noise_frame(px, SIDE, SIDE, SIDE));
    /* grain of brightness alone, as a photograph's or a print's: strong,
       and noise to a test of brightness */
    for (int i = 0; i < SIDE * SIDE; i++)
    {
        const int v = rnd() % 256;
        px[i] = rgb(v, v, v);
    }
    CHECK(score(px, SIDE, SIDE) < COVER_NOISE_FRAME / 2);
    /* black and white stripes a pixel wide, across and down */
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++)
            px[y * SIDE + x] = (x + y) & 1 ? 0xffff : 0;
    CHECK(score(px, SIDE, SIDE) < COVER_NOISE_FRAME / 2);
    /* red and blue columns a pixel wide: colour that changes one way only */
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++)
            px[y * SIDE + x] = x & 1 ? rgb(255, 0, 0) : rgb(0, 0, 255);
    CHECK_EQ(score(px, SIDE, SIDE), 0);
    /* nor one all of a colour, nor zeros, which itunesdb.c tells apart */
    memset(px, 0, sizeof(px));
    CHECK_EQ(score(px, SIDE, SIDE), 0);
    /* too small to tell */
    CHECK_EQ(cover_noise_score(px, 1, 50, 1, 1, 0), 0);
    CHECK_EQ(cover_noise_score(px, 50, 1, 1, 50, 0), 0);
}

static void test_noise(void)
{
    check_case = "noise";
    for (int i = 0; i < SIDE * SIDE; i++)
        px[i] = (uint16_t)rnd();
    CHECK(score(px, SIDE, SIDE) >= COVER_NOISE_FRAME + 20);
    CHECK(cover_noise_frame(px, SIDE, SIDE, SIDE));
    /* a 100 px frame, by its own threshold */
    CHECK(cover_noise_frame(px, 100, 100, 100));
    /* a stop at the first band of so much */
    const int stopped = cover_noise_score(px, SIDE, SIDE, 1, SIDE, 10);
    CHECK(stopped >= 10);
    /* text, as a log's or a playlist's bytes */
    static const char text[] = "The quick brown fox jumps over the lazy dog, "
                               "#EXTINF:215,Artist - Title\n/Music/F01/ab.mp3\n";
    for (size_t i = 0; i < sizeof(px); i++)
        ((char *)px)[i] = text[i % (sizeof(text) - 1)];
    CHECK(cover_noise_frame(px, SIDE, SIDE, SIDE));
}

/* a picture overwritten in part by 4 KB, the smallest cluster, of random
   bytes: from any byte on */
static void test_part(void)
{
    check_case = "part";
    for (int trial = 0; trial < 50; trial++)
    {
        picture(px, SIDE, SIDE);
        const int from = rnd() % (SIDE * SIDE - 2048);
        for (int i = from; i < from + 2048; i++)
            px[i] = (uint16_t)rnd();
        CHECK(cover_noise_frame(px, SIDE, SIDE, SIDE));
    }
    /* the band told whatever its place: the last rows too */
    picture(px, SIDE, SIDE);
    for (int i = SIDE * SIDE - 2048; i < SIDE * SIDE; i++)
        px[i] = (uint16_t)rnd();
    CHECK(cover_noise_frame(px, SIDE, SIDE, SIDE));
    /* a picture's part of a wider frame, by its pitch, as the large frame's
       240 of 320: the bars beside it, noise here, not looked at */
    static uint16_t wide[240 * 320];
    for (int i = 0; i < 240 * 320; i++)
        wide[i] = (uint16_t)rnd();
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 240; x++)
            wide[y * 320 + 40 + x] = rgb(30 + y / 2, 90, 160 - y / 3);
    CHECK(!cover_noise_frame(wide + 40, 240, 240, 320));
    /* and its rows overwritten, by the pitch */
    for (int i = 100 * 320; i < 100 * 320 + 4096 / 2; i++)
        wide[i] = (uint16_t)rnd();
    CHECK(cover_noise_frame(wide + 40, 240, 240, 320));
}

/* a slide, stored column after column: a band of noise across the picture
   is told by strides, as stored it's a band of columns */
static void test_turned(void)
{
    check_case = "turned";
    const int w = 136, h = 136;
    picture(px, w, h);
    for (int y = 60; y < 72; y++)
        for (int x = 0; x < w; x++)
            px[y * w + x] = (uint16_t)rnd();
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            turned[x * h + y] = px[y * w + x];
    const int upright = cover_noise_score(px, w, h, 1, w, 0);
    const int by_strides = cover_noise_score(turned, w, h, h, 1, 0);
    CHECK_EQ(by_strides, upright);
    CHECK(by_strides >= COVER_NOISE_SLIDE);
    /* the same read as stored rows: the band is down the columns, and the
       bands across meet it only in part */
    CHECK(cover_noise_score(turned, h, w, 1, h, 0) < by_strides);
}

/* bytes of iTunesDB's records, as a frame's clusters may hold them: told by
   their tags, at an even byte, whatever their colours score */
static int put_record(unsigned char *at, const char *tag, uint32_t len,
                      const char *text)
{
    memcpy(at, tag, 4);
    memcpy(at + 4, &len, 4);
    uint32_t total = len + 2 * (uint32_t)strlen(text);
    memcpy(at + 8, &total, 4);
    memset(at + 12, 0, len - 12);
    for (size_t i = 0; text[i]; i++)
    {
        at[len + 2 * i] = (unsigned char)text[i];
        at[len + 2 * i + 1] = 0;
    }
    return (int)total;
}

static void test_records(void)
{
    check_case = "records";
    unsigned char *b = (unsigned char *)px;
    memset(px, 0, sizeof(px));
    int at = 0;
    while (at + 400 < (int)sizeof(px))
        at += put_record(b + at, at % 3 ? "mhod" : "mhit", at % 3 ? 24 : 0x148,
                         "Generated by iTunes");
    CHECK(cover_noise_records(px, SIDE, SIDE, SIDE, 0) > 100);
    CHECK(cover_noise_frame(px, SIDE, SIDE, SIDE));
    /* a picture with one tag by chance: not enough */
    picture(px, SIDE, SIDE);
    put_record(b + 4000, "mhod", 24, "x");
    CHECK_EQ(cover_noise_records(px, SIDE, SIDE, SIDE, 0), 1);
    CHECK(!cover_noise_frame(px, SIDE, SIDE, SIDE));
    /* two make records */
    put_record(b + 8000, "mhit", 0x148, "");
    CHECK(cover_noise_frame(px, SIDE, SIDE, SIDE));
    /* not one at an odd byte, nor of a length no header has, nor of capital
       letters */
    picture(px, SIDE, SIDE);
    put_record(b + 4001, "mhod", 24, "x");
    put_record(b + 6000, "mhod", 26, "x");
    put_record(b + 6400, "mhod", 4096, "");
    put_record(b + 8000, "mHOD", 24, "x");
    CHECK_EQ(cover_noise_records(px, SIDE, SIDE, SIDE, 0), 0);
    /* a stop at so many */
    memset(px, 0, sizeof(px));
    for (at = 0; at < 4000; at += 40)
        put_record(b + at, "mhod", 24, "ab");
    CHECK_EQ(cover_noise_records(px, SIDE, SIDE, SIDE, 2), 2);
}

/* another artwork file's pixels: a picture 56 px a row, as the iPod photo's
   small frames, written over a 140 px frame, as in its own artwork */
static void test_stride(void)
{
    check_case = "stride";
    static const int lags[] = { 56, 176 };
    const int w = 140, h = 140;
    /* the picture itself, at its own width: not */
    picture(px, w, h);
    int own;
    CHECK(cover_noise_stride(px, w * h, w, lags, 2, &own) < COVER_NOISE_STRIDE);
    CHECK(!cover_noise_stride_frame(px, w, h, lags, 2));
    /* small pictures 56 px a row, one after another, read 140 a row */
    for (int i = 0; i < w * h; i++)
    {
        const int x = i % 56, y = (i / 56) % 56, tile = i / (56 * 56);
        px[i] = rgb((x * 4 + tile * 40) & 255, (y * 4) & 255,
                    (x + y) * 2 & 255);
    }
    CHECK(cover_noise_stride(px, w * h, w, lags, 2, &own)
          >= 2 * COVER_NOISE_STRIDE);
    CHECK(own >= COVER_NOISE_STRIDE_OWN);
    CHECK(cover_noise_stride_frame(px, w, h, lags, 2));
    /* and as colour and records see it: a picture */
    CHECK(!cover_noise_frame(px, w, h, w));
    /* a faint, near-blank cover isn't, whatever its ratio */
    for (int i = 0; i < w * h; i++)
        px[i] = rgb(224, 216, 200) - ((i % 56) == 3 ? 0x0841 : 0);
    CHECK(!cover_noise_stride_frame(px, w, h, lags, 2));
    /* no lag, a lag of nothing, too few pixels: no ratio */
    CHECK_EQ(cover_noise_stride(px, w * h, w, lags, 0, &own), 0);
    static const int bad[] = { 0 };
    CHECK_EQ(cover_noise_stride(px, w * h, w, bad, 1, &own), 0);
    CHECK_EQ(cover_noise_stride(px, 100, w, lags, 2, &own), 0);
}

int main(void)
{
    check_time_limit(30);
    test_pictures();
    test_noise();
    test_part();
    test_turned();
    test_records();
    test_stride();
    return check_done("noise");
}
