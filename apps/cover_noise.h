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
#ifndef _COVER_NOISE_H_
#define _COVER_NOISE_H_

#include <stdint.h>
#include <stdbool.h>

/* Whether an RGB565 cover is a picture or bytes that aren't one, as a frame
   whose clusters held another file's data when it was read. Three tests,
   each of a kind of such bytes:
   - colour (cover_noise_score()): compressed data, as of music files, and
     text;
   - records (cover_noise_records()): iTunesDB's and ArtworkDB's;
   - stride (cover_noise_stride()): another artwork file's pixels, which are
     a picture at another width.

   Colour: a picture keeps its colour smooth from a pixel to the next, even
   a grainy or striped one, whose grain is of brightness; such bytes don't.
   c1 = 2r - g and c2 = 2b - g, as each channel weighs in 6 bits. The picture
   is cut in bands of COVER_NOISE_BAND rows across its width, as a file's
   clusters lie in a frame; in each band, rows 0 and 2 are sampled at every
   COVER_NOISE_XSTEP'th pixel, each with the pixel after it and the one
   below. A band's score is the mean of |dc1| + |dc2| over its pairs across
   or its pairs down, the lower of the two: a picture's fine stripes change
   colour one way only. The picture's score is its highest band's, so a
   picture overwritten in part, from 4 KB (10 rows of a 200 px frame) up,
   is told by that part.

   The thresholds, from the frames Finder wrote on an iPod Video (25,465 of
   200 px and 25,271 of 100 px), 1,740 covers of a computer's library, and
   an iPod photo's 140, 56 and 176x220 px frames, against frames of other
   files' bytes (the report of item 8 in 2.2.1, and of its review; tests/noise):
   - frames of 200 or 240 px: no real cover above 18; almost all frames of
     MP3, AAC or random bytes 58 and up, of text 47, overwritten in part by
     4 KB of MP3 or AAC data 50 (a part of zeros scores as little as 4);
   - 100 px frames: real covers up to 25, noise as above;
   - Cover Flow's slides: real ones up to 20; a slide scaled from a noisy
     200 px frame 37 and up, from a noisy 100 px one 27 and up.
   One all of zeros, as clusters never written read, scores 0: itunesdb.c
   tells those apart.

   Not told by any: the bytes of the database's own files (.tcd) and of the
   store Spotlight leaves on a disk, which carry no mark, score 0 to 30 by
   colour and are mostly zeros; and a picture of the frame's own width, as
   another cover's frame of the same format. A frame overwritten by them
   shows as it did before these tests. */

#define COVER_NOISE_BAND   4
#define COVER_NOISE_XSTEP  4

/* the thresholds, by what the picture is */
#define COVER_NOISE_FRAME  30   /* a frame of more than 100x100 */
#define COVER_NOISE_SMALL  36   /* a frame of 100x100 or less */
#define COVER_NOISE_SLIDE  26   /* a slide of Cover Flow's */

/* The picture's score: width by height pixels, the pixel at (x, y) at
   pixels[x * xstride + y * ystride], so that a slide, stored column after
   column, is read the right way up. Stops at the first band of stop or more
   (0: never), and returns that band's. */
int cover_noise_score(const uint16_t *pixels, int width, int height,
                      int xstride, int ystride, int stop);

/* The record tags of the iPod's own database files, iTunesDB's and
   ArtworkDB's, in a picture, at most stop of them (0: all): "mh" and two
   lower case letters, as mhit or mhod, at an even byte, its header's length
   after it as those have it (12 to 1024 bytes, a multiple of 4). Bytes of
   those files have one every few dozen bytes, and score 10 to 30 by colour;
   an iPod Video's own artwork held 222 frames of iTunesDB's records, each
   with 2 tags or more; no real frame had any. */
int cover_noise_records(const uint16_t *pixels, int width, int height,
                        int pitch, int stop);
/* that many tags or more is records, not a picture: one could be chance */
#define COVER_NOISE_RECORDS 2

/* noise by the threshold for a frame of that size, or records */
bool cover_noise_frame(const uint16_t *pixels, int width, int height,
                       int pitch);

/* Stride: count pixels stored one after another, a frame width pixels a
   row. Another artwork file's pixels are a picture whose rows are another
   format's width: read at this one, the pixel above is far from each
   pixel, the one a lag of that width before it close. The mean |dl| of
   luma between each pixel and the one a row before it, against the least
   of those at the lags (the widths of the artwork's other formats), as a
   ratio in hundredths; the first mean into *own. Every
   COVER_NOISE_STRIDE_STEP'th pixel is looked at, with each lag, which is
   above 0 and under count. 0 for no lag or too few pixels. */
int cover_noise_stride(const uint16_t *pixels, int count, int width,
                       const int *lags, int nlags, int *own);
#define COVER_NOISE_STRIDE_STEP 8
#define COVER_NOISE_LAGS_MAX    8
/* Another file's pixels at that ratio and a mean of that much or more. Of
   the owner's real frames, those with a mean of 5 or more had a ratio of at
   most 0.94, but 1.34 at 100 px; ratios up to 1.51 are of faint, near-blank
   covers, whose mean is under 5. The iPod photo's 377 frames of other
   frames' pixels, in its 140 px file, had 1.92 and up but for the run's
   first and last, its 56 px ones 2.52 and up; four 100 px frames over a
   200 px one, rows of a width that divides its own, 1.48. */
#define COVER_NOISE_STRIDE       120 /* frames of more than 100x100 */
#define COVER_NOISE_STRIDE_SMALL 200 /* of 100x100 or less */
#define COVER_NOISE_STRIDE_OWN   5

/* noise by stride (as cover_noise_stride()), for a frame of that size */
bool cover_noise_stride_frame(const uint16_t *pixels, int width, int height,
                              const int *lags, int nlags);

#endif /* _COVER_NOISE_H_ */
