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
   whose clusters held another file's data when it was read. A picture keeps
   its colour smooth from a pixel to the next, even a grainy or striped one,
   whose grain is of brightness; such bytes don't. So the test is of colour
   alone: c1 = 2r - g and c2 = 2b - g, as each channel weighs in 6 bits.

   The picture is cut in bands of COVER_NOISE_BAND rows across its width, as
   a file's clusters lie in a frame; in each band, rows 0 and 2 are sampled at
   every COVER_NOISE_XSTEP'th pixel, each with the pixel after it and the one
   below. A band's score is the mean of |dc1| + |dc2| over its pairs across
   or its pairs down, the lower of the two: a picture's fine stripes change
   colour one way only. The picture's score is its highest band's, so a
   picture overwritten in part, from 4 KB (10 rows of a 200 px frame) up,
   is told by that part.

   The thresholds, from 11,385 covers as Finder wrote them on an iPod Video
   and 1,740 more from a computer's library, against frames of other files'
   bytes (the report of item 8 in 2.2.1; tests/noise):
   - frames of 200 or 240 px: no real cover above 18; MP3, AAC and random
     bytes 58 and up, text 47, a frame overwritten in part by 4 KB of MP3 or
     AAC data 50;
   - 100 px frames: real covers up to 23, noise as above;
   - Cover Flow's slides: real ones up to 20; a slide scaled from a noisy
     200 px frame 37 and up, from a noisy 100 px one 27 and up.
   Not told by colour: the bytes of a file of records, which have long runs
   of zeros and score 10 to 30. Those of iTunesDB and ArtworkDB are told by
   their records' tags (cover_noise_records()), as found over 222 frames of
   an iPod Video's own artwork; the database's own (.tcd) and the store
   Spotlight leaves on a disk have no such mark, and a frame overwritten by
   them shows as it did before this test. One all of zeros, as clusters
   never written read, scores 0: itunesdb.c tells those apart. */

#define COVER_NOISE_BAND   4
#define COVER_NOISE_XSTEP  4

/* the thresholds, by what the picture is */
#define COVER_NOISE_FRAME  30   /* a frame of more than 100x100 */
#define COVER_NOISE_SMALL  36   /* a frame of 100x100 or less */
#define COVER_NOISE_SLIDE  26   /* a slide of Cover Flow's */

/* Of two frames of one cover that differ (itunesdb.c, frames_agree()): the
   100 px one taken for bytes that aren't a picture, though under its
   threshold, when it scores this much and this much over the 200 px one.
   A file of records' bytes score 19 to 30 at 100 px; of 1,740 real covers,
   16 of their 100 px frames scored 16 or more, none more than 12 over
   their 200 px frame, and frames of one cover agree anyway. */
#define COVER_NOISE_WORSE_MIN 16
#define COVER_NOISE_WORSE_BY  8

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
   those files, which the test of colour above doesn't tell, have one every
   few dozen bytes; no real cover had any (the report of item 8 in 2.2.1). */
int cover_noise_records(const uint16_t *pixels, int width, int height,
                        int pitch, int stop);
/* that many tags or more is records, not a picture: one could be chance */
#define COVER_NOISE_RECORDS 2

/* noise by the threshold for a frame of that size, or records */
bool cover_noise_frame(const uint16_t *pixels, int width, int height,
                       int pitch);

#endif /* _COVER_NOISE_H_ */
