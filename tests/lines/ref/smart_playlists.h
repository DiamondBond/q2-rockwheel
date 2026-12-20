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

#ifndef _SMART_PLAYLISTS_H_
#define _SMART_PLAYLISTS_H_

#include <stdbool.h>
#include <stdint.h>

#include <stddef.h>

/* The rules of a live smart playlist of iTunesDB (mhod 50 and 51), as far as
   the iPod keeps them up to date itself: by ratings, plays, when last played,
   length and kind, as the stock firmware does */
#define SMART_RULES_MAX 8

struct smart_rule {
    uint32_t field;
    uint32_t action;
    int64_t from, to;           /* values, or dates in Mac time */
    int64_t from_date;          /* "in the last": that many units back, < 0 */
    int64_t from_units;         /* seconds a unit */
};

struct smart_rules {
    uint8_t any;                /* matched by any rule, else by all */
    uint8_t check_rules, check_limits, limit_type;
    uint32_t limit_sort;        /* its top bit: the other way round */
    uint32_t limit_value;
    uint8_t count;
    struct smart_rule rule[SMART_RULES_MAX];
};

/* the import's: before its playlists, for each smart one written, after */
void smart_import_begin(void);
void smart_import_note(const char *file, uint32_t time,
                       const struct smart_rules *rules);
/* or for one the last import wrote, kept as it is: its rules as the last
   import's file has them; false if it has none */
bool smart_import_keep(const char *file);
void smart_import_end(bool complete);
/* whether the iPod can work it out by itself */
bool smart_rules_supported(const struct smart_rules *rules);

/* Their songs, from the database as it is now, into their indexes: those of
   the import, on the database's thread, from memory of its own, and their
   files written too, but for the one the music is from, which goes by places
   in its file; before the menu, those not known to be right; and the one
   opened, if ratings or plays changed since, with Loading meanwhile, true
   if it was shown. */
void smart_update_after_import(void);
void smart_update_at_boot(void);
bool smart_prepare(const char *file);

/* The iPod's own smart playlists, beside Finder's: a playlist of Playlists,
   not the import's, whose file begins with "#EXTM3U" and then SMART_OWN_HEAD
   and its conditions, which may go on over lines beginning SMART_OWN_MORE
   (smart_playlists.c has their form). Their songs worked out as Finder's
   are, by the database and the clock, into their indexes, at the same
   times; their files written from those as Finder's are, the conditions
   kept; a live one whose head has a line longer than the firmware writes,
   as one made by hand may, written in the firmware's lines at Updating
   Library's next whole pass, even with its songs in order. The import takes
   a file for its own by the mark on its second line, or if an older
   version's list of its playlists names it (itunesdb.c). */
#define SMART_OWN_MARK "#RWSMART:"
#define SMART_OWN_HEAD SMART_OWN_MARK "1:"
#define SMART_OWN_MORE "#RWSMART+"
struct fw;
/* Whether a file is one of this version, by its head; with out, "#EXTM3U"
   and its conditions written there again, in lines as the firmware makes
   them, a BOM and each '\r' left out, as a file written again from its
   index (lp_write_file()) keeps them. Through a small block on the
   stack. */
bool smart_own_copy_head(const char *file, struct fw *out);
/* Which they are, kept in a file of them by Updating Library's pass over the
   playlists, a whole one only (lp_index_all()): begin, then seen for each
   playlist of the iPod's own, with its size and time from its folder and a
   block of the pass's for reading its head, then end, whole if the pass
   went through all of them. A file of them lost is made again at the next
   pass, which isn't skipped then. */
void smart_own_begin(void);
void smart_own_seen(const char *file, long size, long time, char *buf,
                    size_t buf_size);
void smart_own_end(bool whole);
/* after that pass: the songs of those it found new or changed, as before
   the menu (smart_update_at_boot()), if there are any */
void smart_update_found(void);

#endif /* _SMART_PLAYLISTS_H_ */
