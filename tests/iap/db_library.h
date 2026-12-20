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
#ifndef TESTS_IAP_DB_LIBRARY_H
#define TESTS_IAP_DB_LIBRARY_H

#include <stdbool.h>
#include <stdint.h>

/* The database the car's lists are read from, in place of tagcache.c: a
   library made from a seed, its tags' names in sorted files of their own
   whose places are the songs' seeks, as tagcache.c has them, searched as
   tagcache.c searches them, in memory (ram) or from the disk. Its searches
   keep their names given once with tagcache.c's own add_uniqbuf() and its
   bits, taken out of the tree (make_uniq_src.py). */

struct lib_counts {
    long searches;   /* tagcache_search()es */
    long nexts;      /* tagcache_get_next()s that gave a name */
    long scanned;    /* songs a filtered search looked at */
    long holds;      /* searches open now */
};
extern struct lib_counts lib_counts;

/* the library's switches, which the test turns */
extern bool lib_ram;     /* in memory: names' marks, kinds, a song's numbers */
/* the kinds read 0 off memory, as tagcache.c's do (ram_kind()): for the
   load's case, apart from the sections base and tree are compared by */
extern bool lib_kinds_ram_only;
extern bool lib_usable;
extern bool lib_busy;    /* a commit: tagcache_search_would_wait() */
extern int  lib_commitid;
/* the bytes each name of a tag's file takes at least, from the next
   lib_make() */
extern int  lib_spread;
/* a commit, of the same songs, just before that many more tagcache_search()es
   (0: none) */
extern int  lib_commit_in;

/* Made again from the start. huge_artists: a genre with that many artists,
   each of two songs of its own */
void lib_make(unsigned seed, int huge_artists);
int  lib_songs(void);
/* a song's names, -1 if it has none */
const char *lib_name(int idx, int tag);
long lib_number(int idx, int tag);
int  lib_kind(int idx);
bool lib_deleted(int idx);
/* gone, as the UI's Delete leaves it until a commit, which counts in
   tagcache_states_generation() */
void lib_delete(int idx);
/* a song's title changed by a commit: the database made again, the
   commit's id raised */
void lib_retitle(int idx, const char *title);

#endif
