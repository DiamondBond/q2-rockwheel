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
#ifndef _STEPPED_DIV_H_
#define _STEPPED_DIV_H_

/* n / d rounded down, for n = a, a + step, a + 2 * step... in turn: its
 * quotient q and remainder r (0 to d - 1) taken on by the step's, two
 * divisions for all of them, as the iPods' ARM cores have no divide
 * instruction. d over 0; no sum past a long's range. C's n / d is q where
 * n is 0 or more, and q + 1 where n is less and r isn't 0 */
struct stepped_div {
    long q, r;
    long dq, dr, d;
};

static inline void stepped_div_start(struct stepped_div *s, long a, long step,
                                     long d)
{
    s->d = d;
    s->q = a / d;
    s->r = a % d;
    if (s->r < 0)
    {
        s->r += d;
        s->q--;
    }
    s->dq = step / d;
    s->dr = step % d;
    if (s->dr < 0)
    {
        s->dr += d;
        s->dq--;
    }
}

static inline void stepped_div_next(struct stepped_div *s)
{
    s->q += s->dq;
    s->r += s->dr;
    if (s->r >= s->d)
    {
        s->r -= s->d;
        s->q++;
    }
}

#endif
