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
#ifndef _RADIX_SORT_H_
#define _RADIX_SORT_H_

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* In-place sorts by a 64-bit key, for the import's tables of path hashes:
   an American flag sort by the key's bytes from the highest, runs of
   RADIX_SMALL or fewer by insertion. A byte that all of a run's keys have,
   as the high bytes of an entry's number or a place, is passed over with a
   count, without taking a level. Hashes spread evenly, so 14,000 of them
   take two passes and short runs where qsort() calls its comparison about
   195,000 times; numbers below n take a count for each byte above their
   own and two passes. Only keys alike in every byte its three levels
   looked at, as many equal ones, end in a long run sorted by insertion,
   which costs as many steps as the run is out of order.

   With no two keys equal the order is the only one, qsort()'s too. Equal
   keys come in no particular order, and qsort()'s, which isn't stable,
   can't be told from it: a caller whose results go by their order asks
   NAME_distinct() after, and when it says no, sorts again by qsort() from
   the order the table had, as before.

   RADIX_SORT(NAME, TYPE, KEY, YIELD) makes NAME(TYPE *a, size_t n) and
   NAME_distinct(const TYPE *a, size_t n), KEY(e) being an element's key,
   an expression of the element e, and YIELD() what is done after each of
   the first level's runs, as qsort_yielding() lets the UI run meanwhile.
   The recursion goes RADIX_DEPTH levels deep at most, 2 KB of stack each;
   deeper, as for many equal keys, a run is sorted by insertion. */
#define RADIX_SMALL 24
#define RADIX_DEPTH 3

#define RADIX_SORT(NAME, TYPE, KEY, YIELD)                                  \
static void __attribute__((unused)) NAME##_insert(TYPE *a, size_t n)        \
{                                                                           \
    for (size_t i = 1; i < n; i++)                                          \
    {                                                                       \
        TYPE v = a[i];                                                      \
        const uint64_t k = KEY(v);                                          \
        size_t j = i;                                                       \
        while (j > 0 && KEY(a[j - 1]) > k)                                  \
        {                                                                   \
            a[j] = a[j - 1];                                                \
            j--;                                                            \
        }                                                                   \
        a[j] = v;                                                           \
    }                                                                       \
}                                                                           \
static void __attribute__((unused))                                         \
NAME##_level(TYPE *a, size_t n, int shift, int depth)                       \
{                                                                           \
    uint32_t head[256], tail[256];                                          \
    for (;;)                                                                \
    {                                                                       \
        memset(tail, 0, sizeof(tail));                                      \
        for (size_t i = 0; i < n; i++)                                      \
            tail[(KEY(a[i]) >> shift) & 0xff]++;                            \
        /* a byte they all have: the next, this level not spent on it, */ \
        /* as for the high bytes of an entry's number */                  \
        if (shift == 0 || tail[(KEY(a[0]) >> shift) & 0xff] != n)          \
            break;                                                          \
        shift -= 8;                                                         \
    }                                                                       \
    uint32_t at = 0;                                                        \
    for (int b = 0; b < 256; b++)                                           \
    {                                                                       \
        head[b] = at;                                                       \
        at += tail[b];                                                      \
        tail[b] = at;                                                       \
    }                                                                       \
    for (int b = 0; b < 256; b++)                                           \
    {                                                                       \
        while (head[b] < tail[b])                                           \
        {                                                                   \
            TYPE v = a[head[b]];                                            \
            int d = (KEY(v) >> shift) & 0xff;                               \
            while (d != b)                                                  \
            {                                                               \
                TYPE w = a[head[d]];                                        \
                a[head[d]++] = v;                                           \
                v = w;                                                      \
                d = (KEY(v) >> shift) & 0xff;                               \
            }                                                               \
            a[head[b]++] = v;                                               \
        }                                                                   \
    }                                                                       \
    uint32_t start = 0;                                                     \
    for (int b = 0; b < 256; b++)                                           \
    {                                                                       \
        const size_t len = tail[b] - start;                                 \
        if (len > RADIX_SMALL && shift > 0 && depth + 1 < RADIX_DEPTH)     \
            NAME##_level(a + start, len, shift - 8, depth + 1);             \
        else if (len > 1)                                                   \
            NAME##_insert(a + start, len);                                  \
        start = tail[b];                                                    \
        if (depth == 0)                                                     \
            YIELD();                                                        \
    }                                                                       \
}                                                                           \
static inline void NAME(TYPE *a, size_t n)                                  \
{                                                                           \
    if (n > RADIX_SMALL)                                                    \
        NAME##_level(a, n, 56, 0);                                          \
    else if (n > 1)                                                         \
        NAME##_insert(a, n);                                                \
}                                                                           \
static inline bool NAME##_distinct(const TYPE *a, size_t n)                 \
{                                                                           \
    for (size_t i = 1; i < n; i++)                                          \
    {                                                                       \
        if (KEY(a[i - 1]) == KEY(a[i]))                                     \
            return false;                                                   \
    }                                                                       \
    return true;                                                            \
}

#endif /* _RADIX_SORT_H_ */
