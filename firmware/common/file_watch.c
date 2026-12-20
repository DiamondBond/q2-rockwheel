/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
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
#include "config.h"
#include <string.h>
#include "system.h"
#include "file.h"

/* file_watch_reads(), for the iPod's file layer and the simulator's alike.
   No lock: the threads of the CPU take turns only where one yields, and a
   read is put in without one. */
static int watched_fildes = -1;
static bool watched_failed;
/* one more than are handed out, as a read is put in before two are joined */
static struct file_range ranges[FILE_WATCH_RANGES + 1];
static int range_count;
static int range_last; /* the one the last read went into */

void file_watch_reads(int fildes)
{
    watched_fildes = fildes;
    watched_failed = false;
    range_count = range_last = 0;
}

bool file_watched_reads_failed(void)
{
    return watched_failed;
}

int file_watched_ranges(struct file_range *out)
{
    memcpy(out, ranges, range_count * sizeof(ranges[0]));
    return range_count;
}

bool file_watching(int fildes)
{
    return fildes >= 0 && fildes == watched_fildes;
}

static void range_remove(int i)
{
    memmove(&ranges[i], &ranges[i + 1],
            (--range_count - i) * sizeof(ranges[0]));
    if (range_last > i)
        range_last--;
}

/* range i grown: those after it it reaches or touches taken in */
static void range_join_next(int i)
{
    while (i + 1 < range_count && ranges[i + 1].start <= ranges[i].end)
    {
        if (ranges[i + 1].end > ranges[i].end)
            ranges[i].end = ranges[i + 1].end;
        range_remove(i + 1);
    }
}

void file_watch_read(int fildes, uint64_t at, ssize_t rc)
{
    if (!file_watching(fildes))
        return;
    if (rc < 0 || at + rc > UINT32_MAX)
    {
        watched_failed = true;
        return;
    }
    if (rc == 0)
        return;
    const uint32_t start = at, end = at + rc;
    /* reads going on from the last, as a search a byte at a time */
    struct file_range *r = &ranges[range_last];
    if (range_last < range_count && r->start <= start && start <= r->end)
    {
        if (end > r->end)
        {
            r->end = end;
            range_join_next(range_last);
        }
        return;
    }
    /* the first that ends at or after it: in order and apart, so it is the
       one it reaches or touches, if any, and none before it does */
    int i = 0;
    while (i < range_count && ranges[i].end < start)
        i++;
    range_last = i;
    if (i < range_count && ranges[i].start <= end)
    {
        if (start < ranges[i].start)
            ranges[i].start = start;
        if (end > ranges[i].end)
        {
            ranges[i].end = end;
            range_join_next(i);
        }
        return;
    }
    memmove(&ranges[i + 1], &ranges[i], (range_count - i) * sizeof(ranges[0]));
    ranges[i].start = start;
    ranges[i].end = end;
    if (++range_count <= FILE_WATCH_RANGES)
        return;
    /* one too many: the two nearest joined, with the bytes between them,
       which the bytes read (a health line's "N read") then count too */
    int k = 0;
    for (int j = 1; j + 1 < range_count; j++)
    {
        if (ranges[j + 1].start - ranges[j].end
            < ranges[k + 1].start - ranges[k].end)
            k = j;
    }
    ranges[k].end = ranges[k + 1].end;
    if (range_last == k + 1)
        range_last = k;
    range_remove(k + 1);
}
