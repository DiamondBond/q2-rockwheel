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

/* A cover or bytes that aren't one: cover_noise.h. No divide in the loops,
   which this CPU hasn't: one a band. Built on the Mac too, by tests/noise. */

#include "cover_noise.h"

/* the pixel's brightness, each channel in 6 bits' scale: 0 to 187 */
#define LUMA(v) ((int)((v) >> 11) * 2 + (int)(((v) >> 5) & 0x3f) \
                 + (int)((v) & 0x1f) * 2)
/* the pixel's colour without its brightness, each in 6 bits' scale */
#define C1(v) ((int)(((v) >> 10) & 0x3e) - (int)(((v) >> 5) & 0x3f))
#define C2(v) ((int)(((v) & 0x1f) << 1) - (int)(((v) >> 5) & 0x3f))

static inline unsigned absdiff(int a, int b)
{
    return a > b ? a - b : b - a;
}

int cover_noise_score(const uint16_t *pixels, int width, int height,
                      int xstride, int ystride, int stop)
{
    int worst = 0;
    if (width < 2 || height < 2)
        return 0;
    for (int y0 = 0; y0 + 1 < height; y0 += COVER_NOISE_BAND)
    {
        uint32_t across = 0, down = 0, n = 0;
        for (int y = y0; y < y0 + COVER_NOISE_BAND && y + 1 < height; y += 2)
        {
            const uint16_t *p = pixels + y * ystride;
            for (int x = 0; x + 1 < width; x += COVER_NOISE_XSTEP,
                 p += COVER_NOISE_XSTEP * xstride)
            {
                const unsigned v = p[0], r = p[xstride], d = p[ystride];
                const int a1 = C1(v), a2 = C2(v);
                across += absdiff(a1, C1(r)) + absdiff(a2, C2(r));
                down += absdiff(a1, C1(d)) + absdiff(a2, C2(d));
                n++;
            }
        }
        const int score = (int)((across < down ? across : down) / n);
        if (score > worst)
            worst = score;
        if (stop && worst >= stop)
            break;
    }
    return worst;
}

static inline bool lower(unsigned c)
{
    return c - 'a' <= 'z' - 'a';
}

/* "mh" at an even byte, little-endian as the files and the pixels are */
#define TAG_MH ('m' | 'h' << 8)

int cover_noise_records(const uint16_t *pixels, int width, int height,
                        int pitch, int stop)
{
    int found = 0;
    for (int y = 0; y < height; y++)
    {
        const uint16_t *p = pixels + y * pitch;
        /* the tag, its two letters and its length's two halves */
        for (int x = 0; x + 3 < width; x++)
        {
            if (p[x] != TAG_MH)
                continue;
            const unsigned name = p[x + 1], len = p[x + 2];
            if (lower(name & 0xff) && lower(name >> 8) && !p[x + 3]
                && len >= 12 && len <= 1024 && !(len & 3)
                && ++found == stop)
                return found;
        }
    }
    return found;
}

bool cover_noise_frame(const uint16_t *pixels, int width, int height,
                       int pitch)
{
    const int threshold = width * height <= 100 * 100 ? COVER_NOISE_SMALL
                                                       : COVER_NOISE_FRAME;
    return cover_noise_score(pixels, width, height, 1, pitch, threshold)
           >= threshold
           || cover_noise_records(pixels, width, height, pitch,
                                  COVER_NOISE_RECORDS) >= COVER_NOISE_RECORDS;
}

int cover_noise_stride(const uint16_t *pixels, int count, int width,
                       const int *lags, int nlags, int *own)
{
    uint32_t sum_own = 0, sum[COVER_NOISE_LAGS_MAX] = { 0 }, n = 0;
    int top = width;
    *own = 0;
    if (nlags < 1 || nlags > COVER_NOISE_LAGS_MAX || width < 1)
        return 0;
    for (int k = 0; k < nlags; k++)
    {
        if (lags[k] < 1)
            return 0;
        if (lags[k] > top)
            top = lags[k];
    }
    for (int i = top; i < count; i += COVER_NOISE_STRIDE_STEP, n++)
    {
        const int l = LUMA(pixels[i]);
        sum_own += absdiff(l, LUMA(pixels[i - width]));
        for (int k = 0; k < nlags; k++)
            sum[k] += absdiff(l, LUMA(pixels[i - lags[k]]));
    }
    if (!n)
        return 0;
    /* the least, at half a step of luma at least: a frame flat at a lag
       isn't taken for another's pixels for that alone */
    uint32_t best = sum[0];
    for (int k = 1; k < nlags; k++)
    {
        if (sum[k] < best)
            best = sum[k];
    }
    if (best < (n + 1) / 2)
        best = (n + 1) / 2;
    *own = (int)(sum_own / n);
    /* under 2^32: 187 a pixel, a frame's 7,200 looked at at most (240x240) */
    return (int)(sum_own * 100 / best);
}

bool cover_noise_stride_frame(const uint16_t *pixels, int width, int height,
                              const int *lags, int nlags)
{
    const int threshold = width * height <= 100 * 100
                          ? COVER_NOISE_STRIDE_SMALL : COVER_NOISE_STRIDE;
    int own;
    return cover_noise_stride(pixels, width * height, width, lags, nlags,
                              &own) >= threshold
           && own >= COVER_NOISE_STRIDE_OWN;
}
