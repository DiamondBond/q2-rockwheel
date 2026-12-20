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

/* The firmware the tested sources call, as little of it as they need: the
   kernel does nothing, the database is empty, the covers and the screens
   are left alone. What the tests look at is counted in stubs. */

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "debug.h"
#include "panic.h"
#include "file.h"
#include "disk.h"
#include "storage.h"
#include "ata_idle_notify.h"
#include "settings.h"
#include "misc.h"
#include "tagcache.h"
#include "health_log.h"
#include "itunesdb.h"
#include "audio.h"
#include "smart_playlists.h"
#include "library_playlists.h"
#include "album_copyright.h"
#include "root_menu.h"
#include "synced_covers.h"
#include "album_header.h"
#include "list_covers.h"
#include "skin_engine/skin_engine.h"
#include "skin_engine/cover_palette.h"
#include "skin_engine/menu_cover.h"
#include "stubs.h"

struct stubs stubs;

struct user_settings global_settings;

/* the kernel */

/* the tick, which itunesdb.c's covers steps read: it stays 0 */
volatile long current_tick;

void yield(void)
{
    stubs.yields++;
}

unsigned sleep(unsigned ticks)
{
    (void)ticks;
    stubs.yields++;
    return 0;
}

/* the one thread there is */
unsigned int thread_self(void)
{
    return 1;
}

void mutex_init(struct mutex *m)
{
    (void)m;
}

void mutex_lock(struct mutex *m)
{
    (void)m;
}

void mutex_unlock(struct mutex *m)
{
    (void)m;
}

void register_storage_idle_func(void (*function)(void))
{
    (void)function;
}

void debugf(const char *fmt, ...)
{
    if (!getenv("TESTS_DEBUGF"))
        return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

void panicf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("panicf: ", stderr);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    abort();
}

/* the disk: plenty of room */

void volume_size(IF_MV(int volume,) sector_t *size, sector_t *free)
{
    IF_MV((void)volume;)
    if (size)
        *size = 64 * 1024 * 1024; /* KB */
    if (free)
        *free = 32 * 1024 * 1024;
}

/* apps/misc.c's, as it does them */

void qsort_yielding(void *base, size_t count, size_t size,
                    int (*compare)(const void *, const void *))
{
    qsort(base, count, size, compare);
}

/* a byte at a time, so that, as misc.c's puts back what it read past, the
   rest of a line longer than the buffer is left for the next call */
int read_line(int fd, char *buffer, int buffer_size)
{
    if (!buffer || buffer_size-- <= 0)
    {
        errno = EINVAL;
        return -1;
    }
    int count = 0, num_read = 0;
    ssize_t n = 0;
    while (count < buffer_size)
    {
        unsigned char c;
        n = read(fd, &c, 1);
        if (n <= 0)
            break;
        num_read++;
        if (c == '\n')
            break;
        if (c == '\r')
            continue;
        buffer[count++] = c;
    }
    buffer[count] = '\0';
    return n >= 0 ? num_read : -1;
}

void library_write_failed(void)
{
    stubs.write_failed++;
}

void library_no_room(void)
{
    stubs.no_room++;
}

/* no Updating Library's screen to turn */
void library_update_poll(void)
{
}

void health_note(const char *fmt, ...)
{
    stubs.health_notes++;
    if (!getenv("TESTS_DEBUGF"))
        return;
    va_list ap;
    va_start(ap, fmt);
    fputs("health: ", stderr);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void health_tally(const char *name)
{
    (void)name;
    stubs.health_notes++;
}

int audio_status(void)
{
    return stubs.audio_status;
}

void audio_hard_stop(void)
{
}

/* the database: empty, not restoring */

int tagcache_get_commitid(void)
{
    return 1;
}

void tagcache_raise_commitid(void)
{
}

bool tagcache_restoring(void)
{
    return false;
}

/* the database in memory, as a case's "ram 1" says (itunesdb.c
   metadata_begin()) */
bool stub_ram_loaded;

bool tagcache_is_in_ram(void)
{
    return stub_ram_loaded;
}

bool tagcache_restore_finder(void)
{
    return false;
}

unsigned long tagcache_caches_floor_kb(void)
{
    return 0;
}

int tagcache_path_kind(const char *path)
{
    (void)path;
    return 0;
}

bool tagcache_outside_images(uint32_t *sum)
{
    *sum = 0;
    return true;
}

bool tagcache_update_runtime(int (*update)(const char *filename,
                                           struct tagcache_runtime *rt,
                                           void *data),
                             void *data)
{
    (void)update;
    (void)data;
    return true;
}

/* that pass looked at none */
void tagcache_update_runtime_counts(long *looked, long *set, long *removed)
{
    *looked = *set = *removed = 0;
}

/* none seen, as from the names in memory when the database is there (a
   case's "ram 1"); else false, for the pass above */
bool tagcache_runtime_by_hash(void (*seen)(uint64_t hash,
                                           const struct tagcache_runtime *rt,
                                           void *data),
                              void *data)
{
    (void)seen;
    (void)data;
    return stub_ram_loaded;
}

void tagcache_counts_unsent(bool going)
{
    (void)going;
}

int tagcache_entry_count(void)
{
    return stubs.tracks ? stubs.n_tracks : 0;
}

bool tagcache_finds_entries(void)
{
    return stubs.tracks != NULL;
}

int tagcache_track_kind(int idx_id)
{
    (void)idx_id;
    return 0;
}

/* no song marked part of a compilation, and so no album's marks to set */
bool tagcache_song_compilation(int idx_id)
{
    (void)idx_id;
    return false;
}

bool tagcache_song_albumartist(int idx_id)
{
    (void)idx_id;
    return false;
}

uint32_t tagcache_compilation_songs_hash(void)
{
    return 0;
}

bool tagcache_compilation_albums_ready(void)
{
    return true;
}

void tagcache_compilation_albums_begin(void)
{
}

void tagcache_compilation_album_song(int idx_id, bool merged)
{
    (void)idx_id;
    (void)merged;
}

void tagcache_compilation_albums_done(void)
{
}

/* no database to search: itunesdb.c's slide_album() names none */
bool tagcache_search(struct tagcache_search *tcs, int tag)
{
    (void)tag;
    memset(tcs, 0, sizeof(*tcs));
    return false;
}

bool tagcache_get_next(struct tagcache_search *tcs, char *buf, long size)
{
    (void)tcs;
    (void)buf;
    (void)size;
    return false;
}

bool tagcache_retrieve(struct tagcache_search *tcs, int idxid, int tag,
                       char *buf, long size)
{
    (void)tcs;
    (void)idxid;
    (void)tag;
    (void)buf;
    (void)size;
    return false;
}

void tagcache_search_finish(struct tagcache_search *tcs)
{
    (void)tcs;
}

bool tagcache_for_each_track(void (*f)(int idx_id, const int32_t *tag_seek,
                                       void *data),
                             void *data)
{
    (void)f;
    (void)data;
    return false;
}

bool tagcache_for_each_track_yielding(void (*f)(int idx_id,
                                                const int32_t *tag_seek,
                                                void *data),
                                      void *data)
{
    if (!stubs.tracks)
        return false;
    for (int i = 0; i < stubs.n_tracks; i++)
        f(i, stubs.tracks + (size_t)i * TAG_COUNT, data);
    stubs.audio_status = stubs.audio_status_after_pass;
    return true;
}

/* no database here: nothing to hold */
bool tagcache_hold(void)
{
    return false;
}

void tagcache_release(void)
{
}

bool tagcache_tag_string(int tag, int32_t seek, char *buf, size_t size)
{
    (void)tag;
    if (size)
        buf[0] = '\0';
    if (!stubs.tracks || seek < 0)
        return false;
    snprintf(buf, size, "%ld", (long)seek);
    return true;
}

/* no tag files in memory */
uint64_t tagcache_tag_file_hash(int tag)
{
    (void)tag;
    return 0;
}

/* smart playlists: the rules noted, not worked out */

void smart_import_begin(void)
{
}

void smart_import_note(const char *file, uint32_t time,
                       const struct smart_rules *rules)
{
    (void)file;
    (void)time;
    (void)rules;
    stubs.smart_notes++;
}

bool smart_import_keep(const char *file)
{
    (void)file;
    return false;
}

void smart_import_end(bool complete)
{
    (void)complete;
}

/* the covers and the screens that show them: synced_covers.c's, with no
   artwork set aside, for a test that doesn't link it */

#ifdef HAVE_SYNCED_MENU_COVERS
__attribute__((weak)) bool synced_covers_aside(void)
{
    return false;
}

__attribute__((weak)) bool synced_covers_waiting(void)
{
    return false;
}

__attribute__((weak)) bool synced_covers_put_back(void)
{
    return false;
}

__attribute__((weak)) void synced_covers_aside_unused(void)
{
}
#endif

void album_header_forget_cover(void)
{
}

#ifdef ITUNESDB_HAVE_ART
bool album_header_album_art(const struct mp3entry *id3, const char *path,
                            struct itunesdb_art *art)
{
    (void)id3; (void)path; (void)art;
    return false;
}
#endif

void list_covers_forget(void)
{
}

void lp_files_boot(void)
{
}

void lp_index_forget(const char *file)
{
    (void)file;
}

/* as library_playlists.c's: the columns lp_merge() places songs by */
bool lp_column_orders(uint32_t sort)
{
    switch (sort)
    {
        case ITUNESDB_SORT_ARTIST:
        case ITUNESDB_SORT_ALBUM:
        case ITUNESDB_SORT_TITLE:
        case ITUNESDB_SORT_GENRE:
        case ITUNESDB_SORT_COMPOSER:
            return true;
        default:
            return false;
    }
}

/* the albums' copyright lines Finder's songs give: none kept */

void album_copyright_finder_begin(uint32_t db_size, uint32_t db_mtime)
{
    (void)db_size;
    (void)db_mtime;
}

uint32_t album_copyright_finder_text(const char *text)
{
    (void)text;
    return 0;
}

void album_copyright_finder_song(uint64_t hash, uint32_t text)
{
    (void)hash;
    (void)text;
}

void album_copyright_finder_end(bool ok)
{
    (void)ok;
}

void menu_cover_kept_forget(void)
{
}

void skin_forget_db_art(void)
{
}

uint32_t cover_palette_colour(const fb_data *pixels, int width, int height)
{
    (void)pixels;
    (void)width;
    (void)height;
    return 0;
}

void *plugin_get_buffer(size_t *size)
{
    static void *buf;
    static size_t had;
    if (stubs.plugin_buffer != had)
    {
        free(buf);
        buf = stubs.plugin_buffer ? malloc(stubs.plugin_buffer) : NULL;
        had = buf ? stubs.plugin_buffer : 0;
    }
    *size = had;
    return buf;
}

bool plugin_is_running(void)
{
    return false;
}
