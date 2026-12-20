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
#ifndef _HISTORY_BUILD_H_
#define _HISTORY_BUILD_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "listening_history.h"

/* Listening History's report, made of the plays the logger wrote
   (listening_history.h) and what the database and Finder say of their
   songs: the files of HISTORY_DIR beside the plays (history_cache.h has
   their formats and the readers).

   - Phase A, at a sync's Updating Library, before Finder's import changes
     the database and itunesdb_ids.dat: the songs played that songs.dat
     doesn't know yet are added with their names and Finder's ids, so that
     a song the sync deletes keeps its name.
   - The counts snapshot, after Finder's counts exchange: the Mac's plays
     since the last sync (macplays.dat).
   - Phase B, the report, when Listening History opens with the report
     stale: songs.dat refreshed by the database, firstseen.dat for songs
     not seen before, the indexes, ratios, each year whose sources changed,
     All Time and the art. On the database's thread, in its memory
     (allocate_tempbuf()), with the music stopped.

   Every file is whole at any point: caches are written under ".new" and
   renamed, sources are only appended to, and state.dat, written last,
   records what the caches were made of. */

#ifdef HAVE_LISTENING_HISTORY

/* tagcache.c's, on its thread, in its memory: phase A before a sync's
   import, the snapshot after its counts exchange, phase B on a request.
   stop() says to give way (USB, a power-off, a sync, a cancel);
   progress counts done of total. Each returns at once with the setting
   off. */
void history_phase_a(void *buf, size_t size, bool (*stop)(void));
void history_snapshot(void *buf, size_t size, bool (*stop)(void));
void history_build(void *buf, size_t size, bool (*stop)(void),
                   volatile int *done, volatile int *total);

/* For Listening History's screen, on the UI thread.

   history_report_stale(): whether the report must be made again before it
   is shown: a source changed, a cache is missing or of another size, the
   year turned, or the report was never made. Reads the sources through a
   small buffer on the stack and takes no memory, so it may be asked with
   music playing; it reads about the size of the plays files.

   history_request(): stale, a build is asked for, on the database's thread:
   with music playing or paused it is stopped first, as Stop does, its
   place kept for Play, and *music_stopped says so. The build takes the
   memory once the music has stopped; meanwhile a start, by the dock or a
   car too, is turned away, as during a database commit. */
enum history_request_result
{
    HISTORY_REQUEST_FRESH = 0, /* the report is up to date: show it */
    HISTORY_REQUEST_BUILDING,  /* asked for: history_build_state() */
    HISTORY_REQUEST_OFF,       /* the setting is off */
    HISTORY_REQUEST_BUSY,      /* the music wouldn't stop: ask again */
    HISTORY_REQUEST_FAILED,    /* a source of a later format: none made,
                                  the music as it was */
};
bool history_report_stale(void);
int history_request(bool *music_stopped);

/* The build asked for: HISTORY_BUILD_RUNNING, with done of total steps
   (tagcache_get_import() gives the same as TAGCACHE_IMPORT_HISTORY), until
   it ends. The report is shown only after HISTORY_BUILD_DONE. */
enum history_build_state
{
    HISTORY_BUILD_IDLE = 0,
    HISTORY_BUILD_RUNNING,
    HISTORY_BUILD_DONE,
    HISTORY_BUILD_CANCELLED,   /* by history_build_cancel(), USB, a sync */
    HISTORY_BUILD_FAILED,      /* no memory, a full disk: health.log says */
};
int history_build_state(int *done, int *total);
/* Menu on the screen: the build stops at its next step, every file whole;
   the next request goes on from what was finished */
void history_build_cancel(void);
/* the database's thread inside history_build(), which may write into the
   folder until it returns */
bool history_build_busy(void);

/* tagcache.c's: the state as its thread starts and ends a build, and the
   cancel it checks */
void history_build_began(void);
void history_build_ended(int state);
bool history_build_cancelled(void);
/* at USB, on the database's thread: a request still asked for is let go
   with the queue's other posts, and cancelled */
void history_build_dropped(void);

#endif /* HAVE_LISTENING_HISTORY */
#endif /* _HISTORY_BUILD_H_ */
