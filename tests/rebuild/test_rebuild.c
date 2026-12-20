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

/* Rebuild Synced Covers from the choice to the last sync: synced_covers.c
   and itunesdb.c as they are, over make_rebuild.py's iPod and what each
   computer's sync writes on it. Which cover a song shows is told by its
   frame's pixels: the old one's or the new one's. Each scenario runs in a
   copy of the iPod of its own, each boot in a process of its own, as the
   iPod keeps nothing else between boots. With --listed <ArtworkDB>…, the
   images each file lists by artworkdb_listed(), and by read_images(). */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <utime.h>
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "dir.h"
#include "core_alloc.h"
#include "pathfuncs.h"
#include "tagcache.h"
#include "itunesdb.h"
#include "synced_covers.h"
#include "health_log.h"
#include "skin_engine/skin_engine.h"
#include "album_header.h"
#include "list_covers.h"
#include "check.h"
#include "stubs.h"

/* as test_itunesdb.c: the iPod's 32-bit file offsets; and its allocations
   through rebuild_core_alloc(), which can refuse one */
static int rebuild_core_alloc(size_t size);
static int rebuild_core_free(int handle);
static bool rebuild_core_shrink(int handle, void *start, size_t size);

/* itunesdb.c's sorts of more than least elements of size bytes, counted
   while size isn't 0: the songs' whole sorts a making does */
static struct {
    size_t size, least;
    int sorts;
} sort_count;

static void counted_qsort(void *base, size_t n, size_t size,
                          int (*cmp)(const void *, const void *))
{
    if (sort_count.size && size == sort_count.size && n > sort_count.least)
        sort_count.sorts++;
    qsort(base, n, size, cmp);
}

#define off_t int32_t
#define core_alloc rebuild_core_alloc
#define core_free rebuild_core_free
#define core_shrink rebuild_core_shrink
#define qsort counted_qsort
#include "itunesdb.c"
#undef qsort
#undef core_shrink
#undef core_free
#undef core_alloc
#undef off_t

/* While on: read_images()'s allocation of more images than the computer's
   ArtworkDB lists, the room for those set aside behind them, refused, as
   with too little memory for both sets; refused counts them */
static struct {
    bool on;
    int listed;
    int refused;
} short_of_memory;

/* --compare's account of the memory itunesdb.c holds: at most at once,
   and the largest piece asked for, while on */
static struct {
    bool on;
    size_t now, most, largest;
    size_t of[1 << 16]; /* each handle's */
} watch;

static void watch_set(int handle, size_t size)
{
    if (handle <= 0 || handle >= (int)ARRAYLEN(watch.of))
        return;
    watch.now = watch.now - watch.of[handle] + size;
    watch.of[handle] = size;
    watch.most = MAX(watch.most, watch.now);
}

static int rebuild_core_free(int handle)
{
    watch_set(handle, 0);
    return core_free(handle);
}

static bool rebuild_core_shrink(int handle, void *start, size_t size)
{
    const bool done = core_shrink(handle, start, size);
    if (done)
        watch_set(handle, size);
    return done;
}

/* the core's allocations of this many bytes or more refused, as for a
   making's block that doesn't fit, while not 0 */
static size_t refused_from;

static int rebuild_core_alloc(size_t size)
{
    if (refused_from && size >= refused_from)
        return -1;
    if (short_of_memory.on && size % sizeof(struct art_image) == 1
        && size / sizeof(struct art_image) > (size_t)short_of_memory.listed)
    {
        short_of_memory.refused++;
        return -1;
    }
    const int handle = core_alloc(size);
    watch_set(handle, size);
    if (watch.on && handle > 0)
        watch.largest = MAX(watch.largest, size);
    return handle;
}

#undef dirent
#undef opendir
#undef readdir
#undef closedir
#undef mkdir
#undef rmdir
#undef remove
#undef rename
#undef open
#undef close
#undef read
#undef write

#define CASE_CPU_SECONDS 10

#define ASIDE           SYNCED_COVERS_ASIDE_DIR
#define OLD_FILL        0x1100
#define NEW_FILL        0x2200
#define NONE            (-1)

static const char *const songs[] = {
    "/iPod_Control/Music/F01/AAAA.mp3",
    "/iPod_Control/Music/F01/AAAB.m4a",
    "/iPod_Control/Music/F02/AAAC.m4a",
};
static const char podcast[] = "/iPod_Control/Music/F03/AAAD.mp3";

static const char *fixtures;    /* make_rebuild.py's folder */
static char ipod[MAX_PATH];     /* the scenario's copy */

/* ---- the Mac's files ---- */

static void copy_tree(const char *from, const char *to)
{
    mkdir(to, 0777);
    DIR *d = opendir(from);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d)))
    {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        char src[MAX_PATH * 2], dst[MAX_PATH * 2];
        snprintf(src, sizeof(src), "%s/%s", from, e->d_name);
        snprintf(dst, sizeof(dst), "%s/%s", to, e->d_name);
        struct stat st;
        if (stat(src, &st))
            continue;
        if (S_ISDIR(st.st_mode))
        {
            copy_tree(src, dst);
            continue;
        }
        FILE *in = fopen(src, "rb"), *out = fopen(dst, "wb");
        char buf[65536];
        size_t n;
        while (in && out && (n = fread(buf, 1, sizeof(buf), in)) > 0)
            fwrite(buf, 1, n, out);
        if (in)
            fclose(in);
        if (out)
            fclose(out);
        /* the time the computer wrote it, which is each sync's own */
        const struct timeval times[2] = { { st.st_atime, 0 },
                                          { st.st_mtime, 0 } };
        utimes(dst, times);
    }
    closedir(d);
}

static void remove_tree(const char *path)
{
    struct stat st;
    if (lstat(path, &st))
        return;
    if (S_ISDIR(st.st_mode))
    {
        DIR *d = opendir(path);
        struct dirent *e;
        while (d && (e = readdir(d)))
        {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
                continue;
            char sub[MAX_PATH * 2];
            snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
            remove_tree(sub);
        }
        if (d)
            closedir(d);
        rmdir(path);
    }
    else
        unlink(path);
}

/* the iPod's path on the Mac */
static const char *host(const char *path)
{
    static char buf[4][MAX_PATH * 2];
    static int at;
    at = (at + 1) % 4;
    return simfs_path(path, buf[at], sizeof(buf[at]));
}

/* what a computer's sync writes, laid over the iPod */
static void sync_lays(const char *name)
{
    char from[MAX_PATH * 2];
    snprintf(from, sizeof(from), "%s/%s", fixtures, name);
    copy_tree(from, ipod);
}

static void put_file(const char *path, const void *data, size_t n)
{
    FILE *f = fopen(host(path), "wb");
    if (f)
    {
        fwrite(data, 1, n, f);
        fclose(f);
    }
    CHECK(f != NULL);
}

static long file_size(const char *path)
{
    struct stat st;
    return stat(host(path), &st) ? -1 : (long)st.st_size;
}

static bool is_dir(const char *path)
{
    struct stat st;
    return !stat(host(path), &st) && S_ISDIR(st.st_mode);
}

/* ---- the firmware's steps, as the iPod takes them ---- */

/* The end of a sync's import, its counts pass after the scan: iTunesDB's
   stamp in itunesdb.dat (stamp_state()), by which itunesdb_changed() knows
   the sync taken in. The header alone: no count is these tests'. */
static void sync_imported(void)
{
    struct state_header hdr = { STATE_MAGIC, STATE_VERSION, 0, 0, 0 };
    if (db_stamp(&hdr.db_size, &hdr.db_mtime))
        CHECK(whole_file_write(STATE_FILE, &hdr, sizeof(hdr)));
}

/* A sync's files laid while USB has the disk, its import not run yet, as
   when USB ends in Settings: iTunesDB newer than the stamp, and than the
   sync's before */
static void sync_waits(void)
{
    struct stat st;
    CHECK(!stat(host(ITUNESDB_FILE), &st));
    const time_t later = MAX(time(NULL), st.st_mtime) + 100;
    const struct utimbuf t = { later, later };
    CHECK(!utime(host(ITUNESDB_FILE), &t));
    CHECK(itunesdb_changed());
}

/* Folders of Finder's whose reads fail at a scan, as one with a bad sector:
   the sums tagcache.c gives the import's mark (synced_failed_add()) */
#define F00 "/iPod_Control/Music/F00"
#define F01 "/iPod_Control/Music/F01"

static uint64_t failed_sum(const char *path)
{
    return path ? itunesdb_path_hash(path) : 0;
}

/* A sync's import as tagcache.c's Q_IMPORT_ITUNES takes it: iTunesDB read,
   the scan and its commit, the mark of Finder's songs it left as they were
   (dropped: its commit dropped for want of memory; failed: where its scan
   failed in Finder's folder, NULL for nowhere), then the counts' stamp.
   Without the mark written, no stamp: the import isn't done. */
static void import_lag(bool dropped, const char *failed)
{
    volatile int done = 0, total = 0;
    itunesdb_import_tracks(true, NULL, &done, &total);
    if (itunesdb_covers_old_lag(dropped, failed_sum(failed),
                                failed ? failed : ""))
        sync_imported();
}

static void import_sync(bool dropped)
{
    import_lag(dropped, NULL);
}

static void import(bool synced)
{
    volatile int done = 0, total = 0;
    if (synced)
        import_sync(false);
    else
        itunesdb_import_tracks(false, NULL, &done, &total);
}

/* a boot's: the covers' folders (synced_covers_boot()), then the tracks
   as tagcache's start has them: a sync's import if iTunesDB changed since
   the last, else the load, with the import it asks for */
static void boot(void)
{
    synced_covers_boot();
    if (itunesdb_changed())
        import(true);
    else if (!itunesdb_load_tracks())
        import(false);
}

/* Rebuild Synced Covers' Yes, and the pass it asks for */
static void rebuild(void)
{
    CHECK(synced_covers_set_aside());
    import(false);
}

/* a USB session after which iTunesDB changed: the sync's import */
static void synced_with(const char *name)
{
    sync_lays(name);
    import(true);
}

/* the fill of the frame the song's cover shows, NONE for none; aside set
   if it is of the folder set aside */
static int shown(const char *path, bool *aside)
{
    struct itunesdb_art art;
    if (aside)
        *aside = false;
    if (!itunesdb_find_art(path, &art))
        return NONE;
    if (aside)
        *aside = !strncmp(art.path, ASIDE "/", sizeof(ASIDE));
    FILE *f = fopen(host(art.path), "rb");
    uint16_t px = 0;
    const bool ok = f && !fseek(f, art.offset, SEEK_SET)
                    && fread(&px, 2, 1, f) == 1;
    if (f)
        fclose(f);
    return ok ? px : NONE;
}

/* every song shows these fills, each from the folder set aside or not */
static void check_shown(const char *what, const int fills[3],
                        const bool from_aside[3])
{
    const char *saved = check_case;
    char name[256];
    for (int i = 0; i < 3; i++)
    {
        bool aside;
        const int got = shown(songs[i], &aside);
        snprintf(name, sizeof(name), "%s: %s, song %d", saved, what, i);
        check_case = name;
        CHECK_EQ(got, fills[i]);
        if (got != NONE && fills[i] != NONE)
            CHECK_EQ(aside, from_aside[i]);
    }
    check_case = saved;
    CHECK_EQ(shown(podcast, NULL), NONE);
}

static const int old_fills[3] = { OLD_FILL, OLD_FILL + 1, OLD_FILL + 2 };
static const int new_fills[3] = { NEW_FILL, NEW_FILL + 1, NEW_FILL + 2 };
static const bool all_aside[3] = { true, true, true };
static const bool none_aside[3] = { false, false, false };

/* the old artwork in Artwork, nothing set aside, nothing waited for */
static void check_old_in_place(void)
{
    CHECK(!is_dir(ASIDE));
    CHECK_EQ(artworkdb_listed(ARTWORKDB_FILE), 3);
    CHECK(!file_exists(COVERS_WAITING));
    CHECK(!synced_covers_aside());
    CHECK_EQ(itunesdb_covers_waiting(), 0);
    CHECK_EQ(itunesdb_covers_old(), 0);
    check_shown("old in place", old_fills, none_aside);
}

/* State A: the old artwork set aside and shown, the empty ArtworkDB in
   Artwork, no message */
static void check_state_a(void)
{
    CHECK(synced_covers_aside());
    CHECK(synced_covers_waiting());
    CHECK_EQ(artworkdb_listed(ARTWORKDB_FILE), 0);
    CHECK_EQ(artworkdb_listed(ASIDE "/ArtworkDB"), 3);
    CHECK_EQ(itunesdb_covers_waiting(), 0);
    CHECK_EQ(itunesdb_covers_old(), 3);
    check_shown("state A", old_fills, all_aside);
}

/* The database's reading cache, as db_load() takes it, for read_images()
   without an import; db_unload() frees it */
static void reader_begin(void)
{
    memset(&db, 0, sizeof(db));
    db.fd = -1;
    size_t cache_size = STORAGE_PAD(CACHE_SIZE + 4);
    cache_handle = db_alloc(cache_size);
    CHECK(cache_handle > 0);
    core_pin(cache_handle);
    void *cache = core_get_data(cache_handle);
    STORAGE_ALIGN_BUFFER(cache, cache_size);
    db.cache = cache;
    memset(&art_hdr, 0, sizeof(art_hdr));
    memset(&large_hdr, 0, sizeof(large_hdr));
    ithmb_count = 0;
}

/* the images read_images() reads of ArtworkDB, -1 for none read */
static int images_read(void)
{
    struct art_image *images = NULL;
    int count = 0;
    reader_begin();
    int extra = 0;
    const int handle = read_images(&images, &count, &extra, false);
    if (handle > 0)
    {
        core_unpin(handle);
        core_free(handle);
    }
    db_unload();
    return handle > 0 ? count : -1;
}

/* ---- the scenarios ---- */

/* Rebuild's ArtworkDB, byte by byte, and as RockWheel's reader takes it */
static void empty_db(void)
{
    CHECK(synced_covers_set_aside());
    CHECK_EQ(file_size(ARTWORKDB_FILE), EMPTY_SIZE);
    unsigned char b[EMPTY_SIZE];
    FILE *f = fopen(host(ARTWORKDB_FILE), "rb");
    CHECK(f && fread(b, 1, sizeof(b), f) == sizeof(b));
    if (f)
        fclose(f);
    CHECK(!memcmp(b, "mhfd", 4));
    CHECK_EQ(le32(b + 4), 132);
    CHECK_EQ(le32(b + 8), EMPTY_SIZE);
    CHECK_EQ(le32(b + 0x0c), 0);
    /* the old ArtworkDB's, Finder's */
    CHECK_EQ(le32(b + 0x10), 6);
    CHECK_EQ(le32(b + 0x14), 3);
    CHECK_EQ(le32(b + 0x1c), 107);
    CHECK_EQ(le32(b + 0x20) | le32(b + 0x24) | le32(b + 0x28) | le32(b + 0x2c),
             0);
    CHECK_EQ(le32(b + 0x30), 1);
    static const char lists[3][5] = { "mhli", "mhla", "mhlf" };
    for (int i = 0; i < 3; i++)
    {
        const unsigned char *set = b + 132 + i * 188;
        CHECK(!memcmp(set, "mhsd", 4));
        CHECK_EQ(le32(set + 4), 96);
        CHECK_EQ(le32(set + 8), 188);
        CHECK_EQ(le32(set + 12), i + 1);
        CHECK(!memcmp(set + 96, lists[i], 4));
        CHECK_EQ(le32(set + 100), 92);
        CHECK_EQ(le32(set + 104), 0);
    }
    /* no cover to the reader, which reads it whole */
    CHECK_EQ(artworkdb_listed(ARTWORKDB_FILE), 0);
    CHECK(itunesdb_art_none());
    CHECK_EQ(images_read(), 0);
    /* not by its size: one as big that lists an image is a cover, and one
       cut short is no one's empty one */
    sync_lays("sync-same");
    CHECK_EQ(file_size(ARTWORKDB_FILE), EMPTY_SIZE);
    CHECK_EQ(artworkdb_listed(ARTWORKDB_FILE), 1);
    CHECK(!itunesdb_art_none());
    put_file(ARTWORKDB_FILE, b, 400);
    CHECK_EQ(artworkdb_listed(ARTWORKDB_FILE), -2);
    CHECK(!itunesdb_art_none());
    /* none in the old one: the defaults, a next number of 100 */
    put_file(ASIDE "/ArtworkDB", "mhfd", 4);
    CHECK(itunesdb_art_empty_write());
    f = fopen(host(ARTWORKDB_FILE), "rb");
    CHECK(f && fread(b, 1, sizeof(b), f) == sizeof(b));
    if (f)
        fclose(f);
    CHECK_EQ(le32(b + 0x10), 6);
    CHECK_EQ(le32(b + 0x1c), 100);
    CHECK_EQ(le32(b + 0x30), 1);
}

/* P4 A, and no sync: the old covers from the moment of the choice, through
   a connection that changes nothing and a boot */
static void no_sync(void)
{
    rebuild();
    check_state_a();
    /* only to charge, or a sync with nothing to do: iTunesDB as it was */
    import(true);
    check_state_a();
}

static void no_sync_boot(void)
{
    boot();
    check_state_a();
}

/* P1: a sync that brought none, the Mac's leavings in the folder */
static void nothing_came(void)
{
    rebuild();
    put_file(ARTWORK_DIR "/._ArtworkDB", "x", 1);
    put_file(ARTWORK_DIR "/.DS_Store", "x", 1);
    synced_with("sync-none");
    check_old_in_place();
}

/* P1 isn't fooled by a computer's ArtworkDB as small as ours */
static void small_db(void)
{
    rebuild();
    synced_with("sync-same");
    CHECK(is_dir(ASIDE));
    CHECK(synced_covers_aside());
    CHECK(!synced_covers_waiting());
    /* its one image has no frame: every song from the old set, by dbid */
    check_shown("small", old_fills, all_aside);
}

/* P2 then the rest, as Finder brings them in two syncs: the songs left out
   by their dbids, though their links name each other's old images */
static void part_then_rest(void)
{
    rebuild();
    synced_with("sync-part");
    const int fills[3] = { OLD_FILL, OLD_FILL + 1, NEW_FILL + 2 };
    const bool aside[3] = { true, true, false };
    check_shown("part", fills, aside);
    CHECK(is_dir(ASIDE));
    CHECK_EQ(itunesdb_covers_waiting(), 2);
    CHECK_EQ(itunesdb_covers_old(), 2);
    /* Rebuild again: the computer's new ones stay */
    CHECK(!synced_covers_waiting());
    CHECK(!synced_covers_put_back());
    CHECK(is_dir(ASIDE));
    synced_with("sync-all");
    check_shown("rest", new_fills, none_aside);
    CHECK(!is_dir(ASIDE));
    CHECK(!file_exists(COVERS_WAITING));
    CHECK_EQ(itunesdb_covers_waiting(), 0);
    CHECK_EQ(itunesdb_covers_old(), 0);
}

/* one sync that brings them all: Finder's, iOpenPod's */
static void all_at_once(void)
{
    rebuild();
    synced_with("sync-all");
    check_shown("all", new_fills, none_aside);
    CHECK(!is_dir(ASIDE));
    CHECK(!file_exists(COVERS_WAITING));
    CHECK_EQ(itunesdb_covers_waiting(), 0);
}

static void all_at_once_boot(void)
{
    boot();
    check_shown("all, after a boot", new_fills, none_aside);
}

/* a making begun as Cover Flow's plugin begins one, its songs' first window
   open: with no song of the database counted, every song is in it */
static bool making_begin(void)
{
    static const uint32_t by_hash[ITUNESDB_COVERS_BUCKETS];
    uint64_t lo, hi;
    return itunesdb_covers_begin(4, 8, false, by_hash, NULL, 0) >= 0
           && itunesdb_covers_songs_next(&lo, &hi) == 1 && !lo && !hi;
}

/* every window of songs looked at, as the plugin does before the rounds */
static void windows_decided(void)
{
    uint64_t lo, hi;
    while (itunesdb_covers_songs_next(&lo, &hi) > 0)
        itunesdb_covers_songs_decided();
}

static uint64_t gap_key(int i)
{
    return (uint64_t)(i + 1) << 40;
}

/* covers.dat's albums, said whole; -1 for none or one cut short */
static int covers_whole_count(void)
{
    struct covers_header h;
    FILE *f = fopen(host(COVERS_FILE), "rb");
    const bool ok = f && fread(&h, sizeof(h), 1, f) == 1
                    && h.magic == COVERS_MAGIC && h.commitid == 0;
    if (f)
        fclose(f);
    return ok ? (int)h.count : -1;
}

/* More of covers.dat's albums between two of the database's than a round
   holds, as after most copied albums moved to Finder or were deleted: the
   rounds, made smaller as pictureflow.c's prepare_covers() makes them
   (covers_round_halve()), go on past them, and the file keeps the two */
static void rounds_gap(void)
{
    enum { FILE_N = 700, ROUND = 256 };
    static const uint32_t by_hash[ITUNESDB_COVERS_BUCKETS];
    boot();
    CHECK(itunesdb_covers_begin(FILE_N, 0, false, by_hash, NULL, 0) >= 0);
    windows_decided();
    CHECK(itunesdb_covers_round(0, 0, FILE_N));
    for (int i = 0; i < FILE_N; i++)
        CHECK_EQ(itunesdb_cover_put(gap_key(i), 1, NULL), 1);
    itunesdb_covers_end(COVERS_WHOLE);
    CHECK_EQ(covers_whole_count(), FILE_N);

    /* the core refusing the block, which takes Cover Flow's room then, of
       rounds of ROUND */
    static char lend[1 << 18];
    const size_t lend_size = making_layout(covers_pictures_room(64), 64, ROUND);
    CHECK(lend_size <= sizeof(lend));
    refused_from = 64 * 1024;
    CHECK(itunesdb_covers_begin(2, 0, false, by_hash, lend, lend_size) >= 0);
    refused_from = 0;
    CHECK(mk.lent != NULL);
    CHECK_EQ(work_room, ROUND);
    windows_decided();
    const uint64_t db[2] = { gap_key(0), gap_key(FILE_N - 1) };
    int rounds = 0;
    for (uint64_t from = 0;;)
    {
        uint64_t jobs[2], to = 0;
        int count = 0;
        for (int i = 0; i < 2; i++)
        {
            if (db[i] >= from)
                jobs[count++] = db[i];
        }
        while (count >= 0 && !itunesdb_covers_round(from, to, count))
            count = covers_round_halve(count, from, &to,
                                       count ? jobs[count / 2] : 0);
        CHECK(count >= 0);
        if (count < 0)
            break;
        for (int k = 0; k < count; k++)
            CHECK_EQ(itunesdb_cover_known(jobs[k], 1), -1);
        if (!to || ++rounds > 16)
            break;
        CHECK(to > from);
        from = to;
    }
    CHECK(rounds <= 16);
    itunesdb_covers_end(COVERS_WHOLE);
    CHECK_EQ(covers_whole_count(), 2);
}

/* A first making of many songs, each one's code asked as the plugin asks it
   after the song is made: the window sorted whole once as its room runs
   short and once as it's written, not for each song, and each found with
   TAIL_MERGED at most looked at one by one */
static void songs_sorted_once(void)
{
    enum { N = 3000 };
    static const uint32_t by_hash[ITUNESDB_COVERS_BUCKETS];
    static uint64_t paths[N];
    boot();
    CHECK(itunesdb_covers_begin(1, N, false, by_hash, NULL, 0) >= 0);
    uint64_t lo, hi;
    CHECK_EQ(itunesdb_covers_songs_next(&lo, &hi), 1);
    CHECK(!lo && !hi);
    itunesdb_covers_songs_decided();
    sort_count.size = sizeof(struct song_record);
    sort_count.least = TAIL_MERGED;
    sort_count.sorts = 0;
    int tail = 0;
    uint64_t x = 0x9e3779b97f4a7c15ull;
    for (int i = 0; i < N; i++)
    {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        paths[i] = x;
        const struct itunesdb_song_cover song = {
            .path = paths[i], .size = 5000, .mtime = 1000 };
        CHECK_EQ(itunesdb_song_put(&song, NULL, ITUNESDB_COVER_UNREADABLE), 1);
        itunesdb_song_cover_code(paths[i]);
        tail = MAX(tail, songs_count - songs_old);
    }
    const int sorts = sort_count.sorts;
    for (int i = 0; i < N; i++)
        CHECK(song_find(paths[i]) >= 0);
    CHECK(tail <= TAIL_MERGED);
    CHECK(sorts <= 1);
    itunesdb_covers_end(COVERS_WHOLE);
    printf("songs' sorts: %d songs made in a window of %d, %d whole sorts "
           "while making, %d at its end; %d at most looked at one by one\n",
           N, songs_room, sorts, sort_count.sorts - sorts, tail);
    fflush(stdout); /* the phase ends in _exit() */
    CHECK(sort_count.sorts - sorts <= 1);
    sort_count.size = 0;
}

/* the songs' making in Updating Library, as Cover Flow's plugin makes
   those shown from the old set (pictureflow.c, collect_song_job()): none
   has a picture of its own here. At most most made; the song fail's frame
   not read, its room too small, as for a read that failed (-1 none). */
static int make_old_failing(int how, int most, int fail)
{
    static fb_data buf[240 * 240];
    int made = 0;
    CHECK(making_begin());
    for (int i = 0; i < 3; i++)
    {
        struct itunesdb_art art;
        const uint64_t hash = itunesdb_path_hash(songs[i]);
        if (!itunesdb_find_art(songs[i], &art)
            || !itunesdb_old_cover(hash, 1000))
            continue;
        struct itunesdb_song_cover song = {
            .path = hash, .size = 5000, .mtime = 1000,
            .album = itunesdb_album_key("Test Album", "Test Band", songs[i]),
        };
        const size_t room = i == fail ? 16 : sizeof(buf);
        CHECK_EQ(itunesdb_old_cover_take(&song, buf, room), i != fail);
        made += i != fail;
        if (made == most)
            break;
    }
    itunesdb_covers_end(how);
    return made;
}

static int make_old_most(int how, int most)
{
    return make_old_failing(how, most, -1);
}

/* cut after the first */
static int make_old(int how)
{
    return make_old_most(how, how == COVERS_CUT ? 1 : 3);
}

/* the fill of the cover made on the iPod for the song, NONE for none */
static int made_fill(const char *path)
{
    struct itunesdb_art art;
    if (!itunesdb_find_track_art(NULL, path, &art)
        || !strncmp(art.path, ARTWORK_DIR, sizeof(ARTWORK_DIR) - 1)
        || !strncmp(art.path, ASIDE, sizeof(ASIDE) - 1))
        return NONE;
    FILE *f = fopen(host(art.path), "rb");
    uint16_t px = 0;
    const bool ok = f && !fseek(f, art.offset, SEEK_SET)
                    && fread(&px, 2, 1, f) == 1;
    if (f)
        fclose(f);
    return ok ? px : NONE;
}

/* A sync that wrote the others' covers and cleared the first's link, as
   iOpenPod does for a song it has no picture of: its old cover shown, as
   it waits for nothing, made on the iPod; never lost */
static void link_cleared(void)
{
    rebuild();
    synced_with("sync-zero");
    const int fills[3] = { OLD_FILL, NEW_FILL + 1, NEW_FILL + 2 };
    const bool aside[3] = { true, false, false };
    check_shown("link cleared", fills, aside);
    CHECK_EQ(itunesdb_covers_waiting(), 0);
    CHECK(!file_exists(COVERS_WAITING));
    CHECK(is_dir(ASIDE));
    CHECK_EQ(itunesdb_covers_old(), 1);
    CHECK_EQ(make_old(COVERS_WHOLE), 1);
    CHECK(!is_dir(ASIDE));
    CHECK_EQ(made_fill(songs[0]), OLD_FILL);
    CHECK_EQ(shown(songs[1], NULL), NEW_FILL + 1);
}

/* P1 after a sync that cleared two links and wrote no cover: each song
   its old cover by its dbid, at that import and at the next ones */
static void p1_cleared(void)
{
    rebuild();
    synced_with("sync-cleared");
    check_old_in_place();
    import(false);
    check_old_in_place();
}

static void p1_cleared_boot(void)
{
    itunesdb_art_due();
    boot();
    check_old_in_place();
}

/* P1 after a sync that gave two links each other's old numbers and the
   third one the empty ArtworkDB's next, and wrote no cover */
static void p1_relinked(void)
{
    rebuild();
    synced_with("sync-other");
    check_old_in_place();
}

/* Rebuild again after that P1: nothing hidden, the cleared too; then a
   sync that brings them all */
static void rebuild_after_cleared(void)
{
    rebuild();
    synced_with("sync-cleared");
    rebuild();
    CHECK(synced_covers_waiting());
    check_shown("Rebuild again", old_fills, all_aside);
    CHECK_EQ(itunesdb_covers_old(), 3);
    synced_with("sync-all");
    check_shown("then all", new_fills, none_aside);
    CHECK(!is_dir(ASIDE));
}

/* A wait not listed, as on a disk full at Rebuild, and a sync that cleared
   two links: no P1, the old covers still shown from the set aside; then
   "Keep the old covers instead?", which puts them back */
static void unlisted_cleared(void)
{
    stubs.full_for = COVERS_WAITING;
    rebuild();
    stubs.full_for = NULL;
    CHECK(!file_exists(COVERS_WAITING));
    synced_with("sync-cleared");
    CHECK(synced_covers_waiting());
    check_shown("not listed", old_fills, all_aside);
    CHECK(synced_covers_put_back());
    import(false);
    check_old_in_place();
}

/* the same links cleared with nothing set aside: the image that names the
   song, as the import after a put back finds it */
static void cleared_in_place(void)
{
    synced_with("sync-cleared");
    check_old_in_place();
}

/* P3: a sync after which none of those waiting came ends the wait; the
   making makes them of their old frames, and the old set goes after a
   whole making that made them all */
static void wait_ends(void)
{
    rebuild();
    synced_with("sync-part");
    CHECK_EQ(itunesdb_covers_waiting(), 2);
    synced_with("sync-other");
    CHECK(!file_exists(COVERS_WAITING));
    CHECK_EQ(itunesdb_covers_waiting(), 0);
    const int fills[3] = { OLD_FILL, OLD_FILL + 1, NEW_FILL + 2 };
    const bool aside[3] = { true, true, false };
    check_shown("wait over", fills, aside);
    CHECK_EQ(itunesdb_covers_old(), 2);
    /* cut short after one: the set stays */
    CHECK_EQ(make_old(COVERS_CUT), 1);
    CHECK(is_dir(ASIDE));
    check_shown("making cut", fills, aside);
    /* whole: the one made kept, the other made */
    CHECK_EQ(make_old(COVERS_WHOLE), 1);
    CHECK(!is_dir(ASIDE));
    CHECK_EQ(shown(songs[0], NULL), NONE);
    CHECK_EQ(shown(songs[1], NULL), NONE);
    CHECK_EQ(shown(songs[2], NULL), NEW_FILL + 2);
    CHECK_EQ(made_fill(songs[0]), OLD_FILL);
    CHECK_EQ(made_fill(songs[1]), OLD_FILL + 1);
}

/* Rebuild chosen after a sync that left some out: "make them on this
   iPod", and the making, as P3's */
static void part_then_make(void)
{
    rebuild();
    synced_with("sync-part");
    CHECK_EQ(itunesdb_covers_waiting(), 2);
    itunesdb_covers_wait_end();
    CHECK(!file_exists(COVERS_WAITING));
    CHECK_EQ(make_old(COVERS_WHOLE), 2);
    CHECK(!is_dir(ASIDE));
    CHECK_EQ(made_fill(songs[0]), OLD_FILL);
    CHECK_EQ(made_fill(songs[1]), OLD_FILL + 1);
    CHECK_EQ(shown(songs[2], NULL), NEW_FILL + 2);
}

static void wait_ends_boot(void)
{
    boot();
    CHECK(!is_dir(ASIDE));
    CHECK_EQ(made_fill(songs[0]), OLD_FILL);
    CHECK_EQ(made_fill(songs[1]), OLD_FILL + 1);
    CHECK_EQ(shown(songs[2], NULL), NEW_FILL + 2);
    /* the next sync's import: nothing of the old set */
    synced_with("sync-all");
    check_shown("after the making", new_fills, none_aside);
}

/* Rebuild again before a sync: the old covers back in their place */
static void put_back(void)
{
    rebuild();
    put_file(ARTWORK_DIR "/._ArtworkDB", "x", 1);
    CHECK(synced_covers_waiting());
    CHECK(synced_covers_put_back());
    import(false);
    check_old_in_place();
    CHECK(!file_exists(ARTWORK_DIR "/._ArtworkDB"));
}

/* An older firmware's wait: the old artwork set aside, an empty Artwork
   folder, the wait's list of Rebuild's import, and no index of covers nor
   record of them */
static void old_firmware_wait(void)
{
    rebuild();
    remove(host(ARTWORKDB_FILE));
    remove(host(ART_FILE));
    remove(host(LARGE_FILE));
    remove(host(COVERS_OLD));
}

static void old_firmware_boot(void)
{
    boot();
    check_state_a();
}

/* the same, after a sync that wrote no cover (iOpenPod's): P1 at the first
   boot's import */
static void old_firmware_synced(void)
{
    old_firmware_wait();
    sync_lays("sync-none");
}

static void old_firmware_synced_boot(void)
{
    boot();
    check_old_in_place();
}

/* an older firmware's wait, then a sync that cleared two links and wrote
   no cover: P1 at the first boot's import, each song its old cover */
static void old_firmware_cleared(void)
{
    old_firmware_wait();
    sync_lays("sync-cleared");
}

/* What a cut leaves, each put right by the next boot */
static void cut_before_folder(void)
{
    itunesdb_old_covers_begin();
    itunesdb_art_due();
    CHECK(!rename(host(ARTWORK_DIR), host(ASIDE)));
    itunesdb_covers_wait_begin();
}

static void cut_in_empty_db(void)
{
    cut_before_folder();
    mkdir(host(ARTWORK_DIR), 0777);
    put_file(ARTWORKDB_FILE ".tmp", "mhfd", 4);
}

static void cut_boot(void)
{
    boot();
    check_state_a();
    CHECK(!file_exists(ARTWORKDB_FILE ".tmp"));
}

/* without the wait's file, as a cut before it was written */
static void cut_before_wait(void)
{
    CHECK(synced_covers_set_aside());
    remove(host(COVERS_WAITING));
}

/* the put back cut after the empty ArtworkDB went, before the folder did;
   and after the old one was in place, before the wait ended */
static void cut_in_put_back(void)
{
    rebuild();
    remove(host(ARTWORKDB_FILE));
}

static void cut_after_put_back(void)
{
    rebuild();
    remove(host(ARTWORKDB_FILE));
    rmdir(host(ARTWORK_DIR));
    itunesdb_art_due();
    CHECK(!rename(host(ASIDE), host(ARTWORK_DIR)));
}

static void cut_after_put_back_boot(void)
{
    boot();
    check_old_in_place();
}

/* the old set's removal cut short after its ArtworkDB went */
static void cut_in_removal(void)
{
    rebuild();
    synced_with("sync-all");
    copy_tree(host(ARTWORK_DIR), host(ASIDE));
    remove(host(ASIDE "/ArtworkDB"));
}

static void cut_in_removal_boot(void)
{
    boot();
    CHECK(!is_dir(ASIDE));
    check_shown("removal cut", new_fills, none_aside);
}

/* A full disk at Rebuild: no empty ArtworkDB, the old covers shown; the
   boot writes it once there's room, with no import */
static void full_at_rebuild(void)
{
    stubs.full_for = ARTWORKDB_FILE;
    rebuild();
    CHECK(!file_exists(ARTWORKDB_FILE));
    CHECK(synced_covers_waiting());
    check_shown("full at Rebuild", old_fills, all_aside);
}

static void full_at_rebuild_boot(void)
{
    stubs.full_for = ARTWORKDB_FILE;
    boot();
    check_shown("full at boot", old_fills, all_aside);
    stubs.full_for = NULL;
    boot();
    CHECK_EQ(artworkdb_listed(ARTWORKDB_FILE), 0);
    check_state_a();
}

/* a sync whose index can't be written: the old set stays, and the next
   import shows both */
static void full_at_sync(void)
{
    rebuild();
    stubs.full_for = ART_FILE;
    synced_with("sync-part");
    CHECK(is_dir(ASIDE));
    CHECK_EQ(artworkdb_listed(ASIDE "/ArtworkDB"), 3);
    stubs.full_for = NULL;
    import(true);
    const int fills[3] = { OLD_FILL, OLD_FILL + 1, NEW_FILL + 2 };
    const bool aside[3] = { true, true, false };
    check_shown("full at sync", fills, aside);
}

/* the slide of the song's album in the index on the disk: its place from
   1 (0 for none), its key, and whether it is made of the old set */
struct slide_seen {
    int slot;
    uint64_t key;
    bool aside;
};

static struct slide_seen slide_of_song(const char *path)
{
    struct slide_seen seen = { 0, 0, false };
    const uint64_t hash = itunesdb_path_hash(path);
    struct art_header h;
    struct art_entry e;
    FILE *f = fopen(host(ART_FILE), "rb");
    if (!f || fread(&h, sizeof(h), 1, f) != 1 || h.version != ART_VERSION)
        goto out;
    for (uint32_t i = 0; i < h.count && fread(&e, sizeof(e), 1, f) == 1; i++)
    {
        if (e.hash == hash)
            seen.slot = e.slide;
    }
    if (!seen.slot || (uint32_t)seen.slot > h.nslides)
        goto out;
    const long keys = sizeof(h) + (long)h.count * sizeof(e);
    struct art_slide slide;
    if (fseek(f, keys + (seen.slot - 1) * sizeof(uint64_t), SEEK_SET)
        || fread(&seen.key, sizeof(seen.key), 1, f) != 1
        || fseek(f, keys + h.nslides * sizeof(uint64_t)
                    + (seen.slot - 1) * sizeof(slide), SEEK_SET)
        || fread(&slide, sizeof(slide), 1, f) != 1)
        goto out;
    seen.aside = slide.source[0].large.file & ART_ASIDE;
out:
    if (f)
        fclose(f);
    return seen;
}

/* Cover Flow's slides: kept through Rebuild, as they are of the same
   frames, set aside; made again in their places of the computer's new
   frames, under the album's other key; then kept */
static void slides(void)
{
    import(false);
    const struct slide_seen before = slide_of_song(songs[0]);
    const struct slide_seen single = slide_of_song(songs[2]);
    CHECK(before.slot > 0 && !before.aside);
    CHECK(single.slot > 0 && single.slot != before.slot);
    rebuild();
    struct slide_seen now = slide_of_song(songs[0]);
    CHECK_EQ(now.slot, before.slot);
    CHECK(now.key == before.key);
    CHECK(now.aside);
    /* the second album's alone comes */
    synced_with("sync-part");
    now = slide_of_song(songs[0]);
    CHECK_EQ(now.slot, before.slot);
    CHECK(now.key == before.key);
    CHECK(now.aside);
    now = slide_of_song(songs[2]);
    CHECK_EQ(now.slot, single.slot);
    CHECK(now.key == (single.key ^ SLIDE_REBUILT));
    CHECK(!now.aside);
    synced_with("sync-all");
    now = slide_of_song(songs[0]);
    CHECK_EQ(now.slot, before.slot);
    CHECK(now.key == (before.key ^ SLIDE_REBUILT));
    CHECK(!now.aside);
    CHECK(!is_dir(ASIDE));
    /* the next import's: kept, the single's too */
    import(false);
    now = slide_of_song(songs[0]);
    CHECK_EQ(now.slot, before.slot);
    CHECK(now.key == (before.key ^ SLIDE_REBUILT));
    now = slide_of_song(songs[2]);
    CHECK(now.key == (single.key ^ SLIDE_REBUILT));
    /* and a Rebuild after it: kept under that key, then made again under
       the first */
    rebuild();
    CHECK(slide_of_song(songs[0]).key == (before.key ^ SLIDE_REBUILT));
    CHECK(slide_of_song(songs[0]).aside);
    synced_with("sync-same");
    CHECK(slide_of_song(songs[0]).key == (before.key ^ SLIDE_REBUILT));
    synced_with("sync-all");
    CHECK(slide_of_song(songs[0]).key == before.key);
    CHECK_EQ(slide_of_song(songs[0]).slot, before.slot);
}

/* put back: the slides of the old frames kept as they are */
static void slides_put_back(void)
{
    import(false);
    const struct slide_seen before = slide_of_song(songs[0]);
    rebuild();
    CHECK(synced_covers_put_back());
    import(false);
    const struct slide_seen now = slide_of_song(songs[0]);
    CHECK_EQ(now.slot, before.slot);
    CHECK(now.key == before.key);
    CHECK(!now.aside);
    /* and nothing came: the same */
    rebuild();
    synced_with("sync-none");
    CHECK(slide_of_song(songs[0]).key == before.key);
    CHECK(!is_dir(ASIDE));
}

/* made on the iPod, the old set gone: the computer's new frames still made
   again in the slides of it */
static void slides_made_here(void)
{
    import(false);
    const struct slide_seen before = slide_of_song(songs[0]);
    rebuild();
    synced_with("sync-part");
    itunesdb_covers_wait_end();
    CHECK_EQ(make_old(COVERS_WHOLE), 2);
    CHECK(!is_dir(ASIDE));
    synced_with("sync-all");
    const struct slide_seen now = slide_of_song(songs[0]);
    CHECK_EQ(now.slot, before.slot);
    CHECK(now.key == (before.key ^ SLIDE_REBUILT));
    CHECK(!now.aside);
}

/* P1 after a sync that cleared the song's link: its album's slide kept,
   as it is of the same frames again */
static void slides_p1_cleared(void)
{
    import(false);
    const struct slide_seen before = slide_of_song(songs[0]);
    rebuild();
    synced_with("sync-cleared");
    const struct slide_seen now = slide_of_song(songs[0]);
    CHECK_EQ(now.slot, before.slot);
    CHECK(now.key == before.key);
    CHECK(!now.aside);
}

/* the index made due where it is, its slides kept by the import after a
   cut, of this version only */
static void index_due(void)
{
    import(false);
    const long size = file_size(ART_FILE);
    const struct slide_seen before = slide_of_song(songs[0]);
    itunesdb_art_due();
    CHECK_EQ(file_size(ART_FILE), size);
    CHECK(!itunesdb_art_indexed());
    itunesdb_art_due();
    CHECK_EQ(file_size(ART_FILE), size);
    uint32_t count = 0;
    const int handle = read_old_slides(&count);
    CHECK(handle > 0 && count > 0);
    if (handle > 0)
        core_free(handle);
    import(false);
    CHECK(itunesdb_art_indexed());
    CHECK(slide_of_song(songs[0]).key == before.key);
    /* one of another version: the stub of none */
    FILE *f = fopen(host(ART_FILE), "r+b");
    const uint32_t other = ART_VERSION + 1;
    CHECK(f && !fseek(f, 4, SEEK_SET) && fwrite(&other, 4, 1, f) == 1);
    if (f)
        fclose(f);
    itunesdb_art_due();
    CHECK_EQ(file_size(ART_FILE), 8);
}

/* ---- the shapes real writers leave (make_rebuild.py's old-shared and
   old-finder): images shared, a stale one, small numbers ---- */

/* the scenario's iPod made a copy of that old one, and its index */
static void start_with(const char *name)
{
    char from[MAX_PATH * 2];
    snprintf(from, sizeof(from), "%s/%s", fixtures, name);
    remove_tree(ipod);
    copy_tree(from, ipod);
    sync_imported();
    boot();
}

/* old-finder's covers: the second song the first's, the third its own,
   not the stale one */
static const int finder_fills[3] = { OLD_FILL, OLD_FILL, OLD_FILL + 2 };

/* before Rebuild, and in state A, each song the same */
static void shared_image(void)
{
    start_with("old-shared");
    check_shown("before Rebuild", finder_fills, none_aside);
    rebuild();
    check_shown("state A", finder_fills, all_aside);
}

/* P2: a song with no old cover whose link names an image not written:
   none, not an old one numbered so */
static void listed_not_written(void)
{
    rebuild();
    synced_with("sync-pod");
    const int fills[3] = { OLD_FILL, OLD_FILL + 1, NEW_FILL + 2 };
    const bool aside[3] = { true, true, false };
    check_shown("P2", fills, aside);
}

static void finder_state_a(void)
{
    start_with("old-finder");
    check_shown("before Rebuild", finder_fills, none_aside);
    rebuild();
    CHECK(file_exists(COVERS_OLD));
    check_shown("state A", finder_fills, all_aside);
    CHECK_EQ(itunesdb_covers_old(), 3);
    /* a connection that changes nothing */
    import(true);
    check_shown("state A, after USB", finder_fills, all_aside);
}

static void finder_state_a_boot(void)
{
    boot();
    check_shown("state A, after a boot", finder_fills, all_aside);
}

/* P2 with the podcast's image listed, not written; then P3: the shared
   song made of the image it showed */
static void finder_part_then_end(void)
{
    start_with("old-finder");
    rebuild();
    synced_with("sync-finder-part");
    const int fills[3] = { OLD_FILL, OLD_FILL, NEW_FILL + 2 };
    const bool aside[3] = { true, true, false };
    check_shown("P2", fills, aside);
    CHECK_EQ(itunesdb_covers_waiting(), 3);
    CHECK_EQ(itunesdb_covers_old(), 2);
    synced_with("sync-finder-other");
    CHECK(!file_exists(COVERS_WAITING));
    check_shown("wait over", fills, aside);
    CHECK_EQ(make_old(COVERS_WHOLE), 2);
    CHECK(!is_dir(ASIDE));
    CHECK_EQ(made_fill(songs[0]), OLD_FILL);
    CHECK_EQ(made_fill(songs[1]), OLD_FILL);
    CHECK_EQ(shown(songs[2], NULL), NEW_FILL + 2);
}

/* P1 after a sync that gave each song another's old number: each the
   cover it showed, by the record, at every import after */
static void finder_p1(void)
{
    start_with("old-finder");
    rebuild();
    synced_with("sync-finder-none");
    CHECK(!is_dir(ASIDE));
    check_shown("P1", finder_fills, none_aside);
    import(false);
    check_shown("P1, the next import", finder_fills, none_aside);
}

static void finder_p1_boot(void)
{
    itunesdb_art_due();
    boot();
    check_shown("P1, after a boot", finder_fills, none_aside);
}

/* Rebuild again after that P1, then a sync that brings them all: the
   record goes with the old set */
static void finder_again_then_all(void)
{
    start_with("old-finder");
    rebuild();
    synced_with("sync-finder-none");
    rebuild();
    check_shown("Rebuild again", finder_fills, all_aside);
    synced_with("sync-finder-all");
    const int fills[3] = { NEW_FILL, NEW_FILL, NEW_FILL + 2 };
    check_shown("all", fills, none_aside);
    CHECK(!is_dir(ASIDE));
    import(false);
    CHECK(!file_exists(COVERS_OLD));
    check_shown("all, the next import", fills, none_aside);
}

/* a sync before Rebuild's import, with the links of others: not those of
   Rebuild, so no song by its link; then P1 */
static void finder_synced_first(void)
{
    start_with("old-finder");
    CHECK(synced_covers_set_aside());
    synced_with("sync-finder-none");
    CHECK_EQ(shown(songs[0], NULL), OLD_FILL);
    CHECK_EQ(shown(songs[1], NULL), NONE);
    const int third = shown(songs[2], NULL);
    CHECK(third == OLD_FILL + 2 || third == OLD_FILL + 3);
    synced_with("sync-finder-again");
    CHECK(!is_dir(ASIDE));
    CHECK_EQ(shown(songs[0], NULL), OLD_FILL);
    CHECK_EQ(shown(songs[1], NULL), NONE);
    CHECK_EQ(shown(songs[2], NULL), third);
}

/* Rebuild cut before the folder moved on: the boot's import records the
   covers, under the same iTunesDB */
static void finder_cut(void)
{
    start_with("old-finder");
    cut_before_folder();
}

static void finder_cut_boot(void)
{
    boot();
    check_shown("cut, after a boot", finder_fills, all_aside);
}

/* an older firmware's wait, which has no record: by the images naming the
   songs, the link's where it names the song */
static void finder_old_firmware(void)
{
    start_with("old-finder");
    old_firmware_wait();
}

static void finder_old_firmware_boot(void)
{
    boot();
    const int fills[3] = { OLD_FILL, NONE, OLD_FILL + 2 };
    check_shown("older firmware's wait", fills, all_aside);
}

/* ---- power off and on between the steps, with no sync: a boot that
   loads what is there and imports nothing, so that what only an import
   knows must come from the disk ---- */

static void boot_quiet(void)
{
    synced_covers_boot();
    CHECK(itunesdb_load_tracks());
}

/* the wait's end as the menu's "Make them on this iPod" has it */
static int make_here(void)
{
    itunesdb_covers_wait_end();
    CHECK(!file_exists(COVERS_WAITING));
    return make_old(COVERS_WHOLE);
}

static const int finder_part_fills[3] = { OLD_FILL, OLD_FILL, NEW_FILL + 2 };
static const bool finder_part_aside[3] = { true, true, false };

static void reboot_state_a(void)
{
    start_with("old-finder");
    rebuild();
}

/* state A as it was; then P2 */
static void reboot_state_a_boot(void)
{
    boot_quiet();
    check_shown("state A, a boot", finder_fills, all_aside);
    synced_with("sync-finder-part");
    check_shown("P2", finder_part_fills, finder_part_aside);
    CHECK_EQ(itunesdb_covers_waiting(), 3);
}

/* make-here in a later boot: the folder goes, the shared song made of the
   frame it showed, and nothing is left for the menu to offer */
static void reboot_p2_boot(void)
{
    boot_quiet();
    check_shown("P2, a boot", finder_part_fills, finder_part_aside);
    CHECK_EQ(make_here(), 2);
    CHECK(!is_dir(ASIDE));
    CHECK_EQ(made_fill(songs[0]), OLD_FILL);
    CHECK_EQ(made_fill(songs[1]), OLD_FILL);
    CHECK_EQ(shown(songs[2], NULL), NEW_FILL + 2);
    CHECK(!synced_covers_aside());
    CHECK_EQ(itunesdb_covers_waiting(), 0);
    CHECK_EQ(itunesdb_covers_old(), 0);
}

static void reboot_made_boot(void)
{
    boot_quiet();
    CHECK(!is_dir(ASIDE));
    CHECK_EQ(made_fill(songs[0]), OLD_FILL);
    CHECK_EQ(made_fill(songs[1]), OLD_FILL);
    CHECK_EQ(shown(songs[2], NULL), NEW_FILL + 2);
}

/* the wait's end, its making cut after one song: the menu offers the
   other alone */
static void reboot_p3_cut(void)
{
    start_with("old-finder");
    rebuild();
    synced_with("sync-finder-part");
    synced_with("sync-finder-other");
    CHECK(!file_exists(COVERS_WAITING));
    CHECK_EQ(make_old(COVERS_CUT), 1);
    CHECK(is_dir(ASIDE));
    CHECK_EQ(itunesdb_covers_old(), 1);
}

/* the making finished in a later boot */
static void reboot_p3_cut_boot(void)
{
    boot_quiet();
    CHECK_EQ(itunesdb_covers_old(), 1);
    CHECK_EQ(make_old(COVERS_WHOLE), 1);
    CHECK(!is_dir(ASIDE));
    CHECK_EQ(made_fill(songs[0]), OLD_FILL);
    CHECK_EQ(made_fill(songs[1]), OLD_FILL);
    CHECK_EQ(itunesdb_covers_old(), 0);
}

/* P1's put back, then a boot: each song by the record */
static void reboot_put_back(void)
{
    start_with("old-finder");
    rebuild();
    synced_with("sync-finder-none");
    CHECK(!is_dir(ASIDE));
}

static void reboot_put_back_boot(void)
{
    boot_quiet();
    check_shown("P1, a boot", finder_fills, none_aside);
    CHECK_EQ(itunesdb_covers_old(), 0);
}

/* the menu's put back before any sync, and its pass; then a boot */
static void reboot_menu_put_back(void)
{
    start_with("old-finder");
    rebuild();
    CHECK(synced_covers_put_back());
    import(false);
    check_shown("put back", finder_fills, none_aside);
}

static void reboot_menu_put_back_boot(void)
{
    boot_quiet();
    check_shown("put back, a boot", finder_fills, none_aside);
}

/* A sync that brings every cover, its import's index placed and the power
   cut before the folder, of which it shows nothing, went */
static void reboot_unused(void)
{
    static const char kept[] = "/aside-kept";
    start_with("old-finder");
    rebuild();
    synced_with("sync-finder-part");
    copy_tree(host(ASIDE), host(kept));
    synced_with("sync-finder-all");
    CHECK(!is_dir(ASIDE));
    copy_tree(host(kept), host(ASIDE));
    remove_tree(host(kept));
}

static void reboot_unused_boot(void)
{
    boot_quiet();
    CHECK(!is_dir(ASIDE));
    const int fills[3] = { NEW_FILL, NEW_FILL, NEW_FILL + 2 };
    check_shown("all, a boot", fills, none_aside);
}

/* an index that couldn't look for every song in all of the folder: the
   making makes what it shows, the folder stays, and the menu offers
   nothing more to make */
static void reboot_not_whole(void)
{
    start_with("old-finder-over");
    rebuild();
    check_shown("state A", finder_fills, all_aside);
    synced_with("sync-finder-part");
    synced_with("sync-finder-other");
    CHECK_EQ(make_old(COVERS_WHOLE), 2);
    CHECK(is_dir(ASIDE));
    CHECK_EQ(itunesdb_covers_old(), -1);
}

static void reboot_not_whole_boot(void)
{
    boot_quiet();
    CHECK_EQ(itunesdb_covers_old(), -1);
    CHECK_EQ(make_old(COVERS_WHOLE), 0);
    CHECK(is_dir(ASIDE));
}

/* the menu's Rebuild past "Database is not ready", as rebuild_covers()
   has it: with the folder set aside, none while the database may lack the
   last sync's files */
static bool menu_ready(void)
{
    return synced_covers_waiting() || !synced_covers_aside()
           || !itunesdb_covers_old_wait();
}

/* the menu's Rebuild while nothing waits, as rebuild_covers() has it, to
   its Yes: the old covers not made here by their slots; with none, the
   folder goes if the index shows nothing of it, else it stays for the
   making that comes first, which the phase makes */
static int menu_old(void)
{
    const int n = itunesdb_covers_old();
    if (n == 0 && !itunesdb_covers_old_unused())
        itunesdb_covers_wait_end();
    return n;
}

/* P3's making cut once it had made them all: the folder stays; the menu,
   with none left to make, has the making come first, whose end has it go,
   and the made covers show */
static void all_made_cut(void)
{
    start_with("old-finder");
    rebuild();
    synced_with("sync-finder-part");
    synced_with("sync-finder-other");
    CHECK_EQ(make_old_most(COVERS_CUT, 3), 2);
    CHECK(is_dir(ASIDE));
}

static void check_made_shown(void)
{
    CHECK(!is_dir(ASIDE));
    CHECK(!synced_covers_aside());
    CHECK_EQ(made_fill(songs[0]), OLD_FILL);
    CHECK_EQ(made_fill(songs[1]), OLD_FILL);
    bool aside;
    CHECK_EQ(shown(songs[2], &aside), NEW_FILL + 2);
}

/* the menu's making first, each file as it was: none to make again */
static void menu_makes_first(void)
{
    CHECK_EQ(menu_old(), 0);
    CHECK(is_dir(ASIDE));
    CHECK_EQ(make_old(COVERS_WHOLE), 0);
}

static void reboot_all_made(void)
{
    all_made_cut();
    menu_makes_first();
    check_made_shown();
}

static void reboot_all_made_boot(void)
{
    boot_quiet();
    check_made_shown();
    CHECK_EQ(itunesdb_covers_old(), 0);
}

static void reboot_all_made_later(void)
{
    all_made_cut();
}

static void reboot_all_made_later_boot(void)
{
    boot_quiet();
    CHECK(is_dir(ASIDE));
    menu_makes_first();
    check_made_shown();
}

/* All made, cut; a sync then changes song 0's file, which has no picture
   of its own, and the making after it, which finds song 0 to make again,
   is cut before it does: the menu has the making come first, which makes
   it of its old frame (the reviewer's F4, review-r3.txt) */
static void stale_menu(void)
{
    static fb_data buf[240 * 240];
    all_made_cut();
    const uint64_t h0 = itunesdb_path_hash(songs[0]);
    CHECK(making_begin());
    CHECK(itunesdb_old_cover(h0, 2000));
    itunesdb_covers_end(COVERS_CUT);
    CHECK_EQ(menu_old(), 0);
    CHECK(is_dir(ASIDE));
    /* that making, song 0's file as it is now */
    CHECK(making_begin());
    itunesdb_song_known(h0, 2000, 0);
    struct itunesdb_song_cover song = {
        .path = h0, .size = 6000, .mtime = 2000,
        .album = itunesdb_album_key("Test Album", "Test Band", songs[0]),
    };
    const bool old = itunesdb_old_cover(h0, 2000);
    CHECK(old);
    const int took = old ? itunesdb_old_cover_take(&song, buf, sizeof(buf))
                         : 0;
    CHECK_EQ(took, 1);
    if (!took)
        itunesdb_song_put(&song, NULL, ITUNESDB_COVER_SHOWN);
    itunesdb_covers_end(COVERS_WHOLE);
    CHECK_EQ(made_fill(songs[0]), OLD_FILL);
    CHECK(!is_dir(ASIDE));
}

/* the same, the cut making having collected song 0 as collect_song_job()
   does: the menu counts it as one to make */
static void stale_menu_collected(void)
{
    all_made_cut();
    const uint64_t h0 = itunesdb_path_hash(songs[0]);
    CHECK(making_begin());
    CHECK(itunesdb_old_cover(h0, 2000));
    itunesdb_song_known(h0, 2000, ~0u);
    itunesdb_covers_end(COVERS_CUT);
    CHECK_EQ(itunesdb_covers_old(), 1);
    CHECK_EQ(menu_old(), 1);
    CHECK(is_dir(ASIDE));
}

/* a folder this boot's index doesn't show, as a boot's whose load stopped
   before the index: the menu can't say none is needed, and keeps it */
static void aside_not_shown(void)
{
    start_with("old-finder");
    rebuild();
    synced_with("sync-finder-part");
    art_aside_shown = false;
    CHECK_EQ(itunesdb_covers_old(), -1);
    CHECK(!itunesdb_covers_old_unused());
    CHECK(is_dir(ASIDE));
}

/* Too little memory for both sets at every import (short_of_memory): none
   of the old covers shown, the folder kept, until a sync leaves no song
   out of the computer's covers; then it goes, and the menu doesn't stay
   at "can't" */
static void short_import(bool synced)
{
    const int listed = artworkdb_listed(ARTWORKDB_FILE);
    short_of_memory.on = true;
    short_of_memory.listed = listed > 0 ? listed : 0;
    short_of_memory.refused = 0;
    import(synced);
    short_of_memory.on = false;
    CHECK(short_of_memory.refused > 0);
}

static void synced_short(const char *name)
{
    sync_lays(name);
    short_import(true);
}

static const int none_fills[3] = { NONE, NONE, NONE };

static void short_all_came(void)
{
    CHECK(synced_covers_set_aside());
    short_import(false);
    CHECK(is_dir(ASIDE));
    check_shown("no memory, state A", none_fills, none_aside);
    synced_short("sync-all");
    CHECK(!is_dir(ASIDE));
    check_shown("no memory, all came", new_fills, none_aside);
    CHECK_EQ(itunesdb_covers_old(), 0);
}

static void short_all_came_boot(void)
{
    boot_quiet();
    CHECK(!is_dir(ASIDE));
    check_shown("no memory, all came, a boot", new_fills, none_aside);
}

static void short_cannot_then_all(void)
{
    CHECK(synced_covers_set_aside());
    short_import(false);
    synced_short("sync-part");
    CHECK_EQ(itunesdb_covers_waiting(), 2);
    synced_short("sync-other");
    CHECK(!file_exists(COVERS_WAITING));
    CHECK(is_dir(ASIDE));
    CHECK_EQ(itunesdb_covers_old(), -1);
    synced_short("sync-all");
    CHECK(!is_dir(ASIDE));
    CHECK_EQ(itunesdb_covers_old(), 0);
    check_shown("no memory, can't, then all", new_fills, none_aside);
}

/* the same in the old iPod's shapes: make-here, and a making cut, each
   finished in a later boot */
static void later_make_here(void)
{
    rebuild();
    synced_with("sync-part");
    CHECK_EQ(itunesdb_covers_waiting(), 2);
}

static void later_make_here_boot(void)
{
    boot();
    CHECK_EQ(itunesdb_covers_waiting(), 2);
    CHECK_EQ(make_here(), 2);
    CHECK(!is_dir(ASIDE));
    CHECK_EQ(made_fill(songs[0]), OLD_FILL);
    CHECK_EQ(made_fill(songs[1]), OLD_FILL + 1);
    CHECK_EQ(itunesdb_covers_old(), 0);
}

static void later_p3_cut(void)
{
    rebuild();
    synced_with("sync-part");
    synced_with("sync-other");
    CHECK(!file_exists(COVERS_WAITING));
    CHECK_EQ(make_old(COVERS_CUT), 1);
    CHECK(is_dir(ASIDE));
}

static void later_p3_cut_boot(void)
{
    boot();
    CHECK_EQ(make_old(COVERS_WHOLE), 1);
    CHECK(!is_dir(ASIDE));
    CHECK_EQ(itunesdb_covers_old(), 0);
}

/* REVIEW F5 (review-r4.txt, repro-r5.diff): all made, the making cut; a
   USB session's sync then changes iTunesDB and song 0's file, and the
   check after it waits for the main menu, as it does in Settings: the
   menu's making runs on the database of before the sync */
static void review_window(void)
{
    static fb_data buf[240 * 240];
    all_made_cut();
    /* the sync laid, its import not run yet */
    struct utimbuf t = { time(NULL) + 100, time(NULL) + 100 };
    CHECK(!utime(host(ITUNESDB_FILE), &t));
    CHECK(itunesdb_changed());
    CHECK_EQ(menu_old(), 0);
    CHECK(is_dir(ASIDE));
    /* that making: each song's time as the database still has it */
    CHECK_EQ(make_old(COVERS_WHOLE), 0);
    fprintf(stderr, "window making: folder %s\n",
            is_dir(ASIDE) ? "stays" : "gone");
    CHECK(is_dir(ASIDE));
    /* the main menu's check: the sync's import, then its making, song 0's
       file of the sync's time, with no picture */
    import(true);
    const uint64_t h0 = itunesdb_path_hash(songs[0]);
    CHECK(making_begin());
    itunesdb_song_known(h0, 2000, 0);
    struct itunesdb_song_cover song = {
        .path = h0, .size = 6000, .mtime = 2000,
        .album = itunesdb_album_key("Test Album", "Test Band", songs[0]),
    };
    const bool old = itunesdb_old_cover(h0, 2000);
    const int took = old ? itunesdb_old_cover_take(&song, buf, sizeof(buf))
                         : 0;
    if (!took)
        itunesdb_song_put(&song, NULL, ITUNESDB_COVER_SHOWN);
    itunesdb_covers_end(COVERS_WHOLE);
    fprintf(stderr, "after the import's making: song 0 made %x\n",
            made_fill(songs[0]));
    CHECK_EQ(made_fill(songs[0]), OLD_FILL);
}

/* A making after the sync's import, song 0's file changed by it and with
   no picture of its own: made again of its old frame, the folder gone
   after it, as every one is made */
static void make_changed_song0(void)
{
    static fb_data buf[240 * 240];
    const uint64_t h0 = itunesdb_path_hash(songs[0]);
    CHECK(making_begin());
    CHECK_EQ(itunesdb_song_known(h0, 2000, 0), 0);
    CHECK(itunesdb_old_cover(h0, 2000));
    struct itunesdb_song_cover song = {
        .path = h0, .size = 6000, .mtime = 2000,
        .album = itunesdb_album_key("Test Album", "Test Band", songs[0]),
    };
    CHECK_EQ(itunesdb_old_cover_take(&song, buf, sizeof(buf)), 1);
    itunesdb_covers_end(COVERS_WHOLE);
    CHECK_EQ(made_fill(songs[0]), OLD_FILL);
    CHECK(!is_dir(ASIDE));
}

/* F5's window, then a boot before the main menu: the menu says the
   database isn't ready, a making counts and removes nothing, and the
   boot's import takes the sync in first */
static void window_boot(void)
{
    all_made_cut();
    sync_waits();
    CHECK(!menu_ready());
    CHECK_EQ(make_old(COVERS_WHOLE), 0);
    CHECK(is_dir(ASIDE));
    CHECK_EQ(itunesdb_covers_old(), 0);
}

static void window_boot_boot(void)
{
    boot();
    CHECK(!itunesdb_changed());
    CHECK(menu_ready());
    CHECK(is_dir(ASIDE));
    make_changed_song0();
}

/* P2, then a sync waits for its import: make-here's making makes none of
   the old covers there, nor counts them, and the folder stays; after the
   import it makes them */
static void window_make_here(void)
{
    rebuild();
    synced_with("sync-part");
    CHECK_EQ(itunesdb_covers_waiting(), 2);
    sync_waits();
    CHECK(!menu_ready());
    CHECK_EQ(make_here(), 0);
    CHECK(is_dir(ASIDE));
    CHECK_EQ(made_fill(songs[0]), NONE);
    CHECK_EQ(made_fill(songs[1]), NONE);
    import(true);
    CHECK(menu_ready());
    fprintf(stderr, "after the import: waiting %d, covers_old %d\n",
            itunesdb_covers_waiting(), itunesdb_covers_old());
    CHECK_EQ(make_here(), 2);
    CHECK(!is_dir(ASIDE));
    CHECK_EQ(made_fill(songs[0]), OLD_FILL);
    CHECK_EQ(made_fill(songs[1]), OLD_FILL + 1);
}

/* A whole making that can't make one old cover: the folder stays, and the
   menu has make-here for it, whose making then has it go (review-r4's
   N4) */
static void one_not_made(void)
{
    rebuild();
    synced_with("sync-part");
    itunesdb_covers_wait_end();
    CHECK_EQ(make_old_failing(COVERS_WHOLE, 3, 1), 1);
    CHECK(is_dir(ASIDE));
    CHECK_EQ(itunesdb_covers_old(), 1);
    CHECK_EQ(make_here(), 1);
    CHECK(!is_dir(ASIDE));
    CHECK_EQ(made_fill(songs[1]), OLD_FILL + 1);
}

/* REVIEW F6 (review-r5.txt, repro-r6.diff): all made, the making cut; a
   sync changes song 0's file, and its import's commit is dropped for want
   of memory (tagcache.c, commit_put_off_for_memory()): the import is
   stamped, but the database keeps song 0's entry of before the sync, with
   its old time. The making after it, then the next sync's, whose scan gives
   song 0 its new time, and whose file has no picture: song 0 keeps its old
   cover */
static void review_dropped_commit(void)
{
    static fb_data buf[240 * 240];
    all_made_cut();
    sync_waits();
    import_sync(true);
    CHECK(!itunesdb_changed());
    CHECK(!menu_ready());
    /* the making on the database the dropped commit left: song 0 at 1000 */
    make_old(COVERS_WHOLE);
    fprintf(stderr, "dropped commit's making: folder %s\n",
            is_dir(ASIDE) ? "stays" : "gone");
    CHECK(is_dir(ASIDE));
    /* the next sync, whose commit goes through: song 0 at 2000 */
    sync_waits();
    import(true);
    const uint64_t h0 = itunesdb_path_hash(songs[0]);
    CHECK(making_begin());
    itunesdb_song_known(h0, 2000, 0);
    struct itunesdb_song_cover song = {
        .path = h0, .size = 6000, .mtime = 2000,
        .album = itunesdb_album_key("Test Album", "Test Band", songs[0]),
    };
    const bool old = itunesdb_old_cover(h0, 2000);
    const int took = old ? itunesdb_old_cover_take(&song, buf, sizeof(buf))
                         : 0;
    if (!took)
        itunesdb_song_put(&song, NULL, ITUNESDB_COVER_SHOWN);
    itunesdb_covers_end(COVERS_WHOLE);
    fprintf(stderr, "after the next sync's making: song 0 made %x\n",
            made_fill(songs[0]));
    CHECK_EQ(made_fill(songs[0]), OLD_FILL);
    CHECK(!is_dir(ASIDE));
}

/* the old covers held, as a database without the last sync's files has
   them: the menu says it isn't ready, a whole making makes and counts none
   and removes nothing */
static void check_held(void)
{
    CHECK(!menu_ready());
    CHECK_EQ(make_old(COVERS_WHOLE), 0);
    CHECK(is_dir(ASIDE));
    CHECK_EQ(itunesdb_covers_old(), 0);
}

/* the next sync, whose commit takes every song: the mark gone before the
   stamp, a making due after it, the menu ready, and the making removes the
   old set */
static void sync_fits(void)
{
    CHECK(file_exists(COVERS_OLD_LAG));
    sync_waits();
    import(true);
    CHECK(!file_exists(COVERS_OLD_LAG));
    CHECK(itunesdb_covers_stale());
    CHECK(!itunesdb_changed());
    CHECK(menu_ready());
    make_changed_song0();
}

/* F6: the dropped commit's sync, then boots before the next sync: each
   keeps the hold */
static void dropped_boot(void)
{
    all_made_cut();
    sync_waits();
    import_sync(true);
    CHECK(file_exists(COVERS_OLD_LAG));
    check_held();
}

static void dropped_boot_boot(void)
{
    boot();
    CHECK(!itunesdb_changed());
    CHECK(file_exists(COVERS_OLD_LAG));
    check_held();
    boot();
    check_held();
    sync_fits();
}

/* F6: syncs that don't fit, one after another, then one that does: the
   mark stays through each, and goes at the one that fits */
static void dropped_twice(void)
{
    all_made_cut();
    sync_waits();
    import_sync(true);
    check_held();
    sync_waits();
    import_sync(true);
    CHECK(file_exists(COVERS_OLD_LAG));
    CHECK(!itunesdb_changed());
    check_held();
    sync_fits();
}

/* F6: a cut in the mark's write, before its rename (file_write.c): no mark,
   its .tmp left, and no stamp. Held as a sync still to import; the boot
   imports it again, its commit dropped again */
static void cut_in_mark(void)
{
    volatile int done = 0, total = 0;
    all_made_cut();
    sync_waits();
    itunesdb_import_tracks(true, NULL, &done, &total);
    put_file(COVERS_OLD_LAG ".tmp", "\1", 1);
    CHECK(!file_exists(COVERS_OLD_LAG));
    CHECK(itunesdb_changed());
    check_held();
}

static void cut_in_mark_boot(void)
{
    synced_covers_boot();
    CHECK(itunesdb_changed());
    import_sync(true);
    CHECK(file_exists(COVERS_OLD_LAG));
    CHECK(!itunesdb_changed());
    check_held();
    sync_fits();
}

/* F6: a cut after the mark, before the stamp: held; the boot's import,
   whose commit takes every song, clears the mark, and its making removes
   the old set */
static void cut_after_mark(void)
{
    volatile int done = 0, total = 0;
    all_made_cut();
    sync_waits();
    itunesdb_import_tracks(true, NULL, &done, &total);
    CHECK(itunesdb_covers_old_lag(true, 0, ""));
    CHECK(itunesdb_changed());
    check_held();
}

static void cut_after_mark_boot(void)
{
    boot();
    CHECK(!file_exists(COVERS_OLD_LAG));
    CHECK(itunesdb_covers_stale());
    CHECK(!itunesdb_changed());
    CHECK(menu_ready());
    make_changed_song0();
}

/* F6: a cut in the mark's clear at the import of the sync that fits,
   before the stamp: the making said cut short (as itunesdb_covers_wait_end()
   says it), the mark still there. Held; the boot's import clears the mark,
   and its making removes the old set */
static void cut_in_clear(void)
{
    volatile int done = 0, total = 0;
    all_made_cut();
    sync_waits();
    import_sync(true);
    check_held();
    CHECK(!itunesdb_covers_stale());
    sync_waits();
    itunesdb_import_tracks(true, NULL, &done, &total);
    itunesdb_covers_wait_end();
    CHECK(itunesdb_covers_stale());
    CHECK(file_exists(COVERS_OLD_LAG));
    CHECK(!menu_ready());
}

static void cut_in_clear_boot(void)
{
    boot();
    CHECK(!file_exists(COVERS_OLD_LAG));
    CHECK(itunesdb_covers_stale());
    CHECK(!itunesdb_changed());
    CHECK(menu_ready());
    make_changed_song0();
}

/* F6: no room for the mark: the import isn't stamped, and the old covers
   are held as for a sync still to import; with room again, the next
   import's dropped commit marks it */
static void mark_not_written(void)
{
    all_made_cut();
    sync_waits();
    stubs.full_for = "covers_old_lag";
    import_sync(true);
    stubs.full_for = NULL;
    CHECK(!file_exists(COVERS_OLD_LAG));
    CHECK(itunesdb_changed());
    check_held();
    import_sync(true);
    CHECK(file_exists(COVERS_OLD_LAG));
    CHECK(!itunesdb_changed());
    check_held();
    sync_fits();
}

/* REVIEW F7 (review-r6.txt, repro-r7.diff): the same failure in Finder's
   folder at every sync's scan, as a folder there with a bad sector:
   import_lag(false, F00) stands for tagcache.c's import whose scan failed
   at F00. After the old covers' making was cut, three such syncs. By P3
   the wait ends: at the latest the second import that meets the same
   failure takes those songs as left out, and a making then removes the old
   set. */
static void review_same_failure(void)
{
    all_made_cut();
    for (int n = 1; n <= 3; n++)
    {
        sync_waits();
        import_lag(false, F00);
        fprintf(stderr, "same failure, sync %d: mark %d, menu ready %d,"
                " folder %s\n", n, file_exists(COVERS_OLD_LAG),
                menu_ready(), is_dir(ASIDE) ? "stays" : "gone");
        make_old(COVERS_WHOLE);
        fprintf(stderr, "same failure, sync %d, its making: folder %s\n",
                n, is_dir(ASIDE) ? "stays" : "gone");
    }
    CHECK(menu_ready());
    CHECK(!is_dir(ASIDE));
}

/* the wait over, the mark kept for the failures taken as left out: a
   making due, the menu ready, and a whole making, whose songs behind the
   failure have their entries of before (1000), removes the old set */
static void wait_over(void)
{
    CHECK(file_exists(COVERS_OLD_LAG));
    CHECK(!itunesdb_covers_old_wait());
    CHECK(itunesdb_covers_stale());
    CHECK(!itunesdb_changed());
    CHECK(menu_ready());
    CHECK_EQ(make_old(COVERS_WHOLE), 0);
    CHECK(!is_dir(ASIDE));
}

/* F7: a failure at F00, held; the same at the next sync ends the wait; and
   at the one after, its making having been cut, it still holds nothing */
static void same_failure_stays(void)
{
    all_made_cut();
    sync_waits();
    import_lag(false, F00);
    CHECK(file_exists(COVERS_OLD_LAG));
    check_held();
    sync_waits();
    import_lag(false, F00);
    CHECK(file_exists(COVERS_OLD_LAG));
    CHECK(itunesdb_covers_stale());
    CHECK(menu_ready());
    CHECK_EQ(make_old(COVERS_CUT), 0);
    CHECK(is_dir(ASIDE));
    sync_waits();
    import_lag(false, F00);
    CHECK(!itunesdb_covers_old_wait());
    wait_over();
}

/* F7: failures at F00, then at F01: held; F01's again ends the wait */
static void other_failures(void)
{
    all_made_cut();
    sync_waits();
    import_lag(false, F00);
    check_held();
    sync_waits();
    import_lag(false, F01);
    CHECK(file_exists(COVERS_OLD_LAG));
    check_held();
    sync_waits();
    import_lag(false, F01);
    wait_over();
}

/* F7: a failure, then a dropped commit with the same: held; the same
   failure with a whole commit ends the wait */
static void dropped_same_failure(void)
{
    all_made_cut();
    sync_waits();
    import_lag(false, F00);
    check_held();
    sync_waits();
    import_lag(true, F00);
    CHECK(file_exists(COVERS_OLD_LAG));
    check_held();
    sync_waits();
    import_lag(false, F00);
    wait_over();
}

/* F7: a dropped commit whose scan failed, then the same failure with a
   whole commit: the wait ends */
static void dropped_then_failure(void)
{
    all_made_cut();
    sync_waits();
    import_lag(true, F00);
    check_held();
    sync_waits();
    import_lag(false, F00);
    wait_over();
}

/* F7: the failures taken as left out, then a dropped commit holds again;
   the failure again ends it; a sync without it removes the mark */
static void taken_then_dropped(void)
{
    all_made_cut();
    sync_waits();
    import_lag(false, F00);
    sync_waits();
    import_lag(false, F00);
    CHECK(!itunesdb_covers_old_wait());
    sync_waits();
    import_lag(true, F00);
    check_held();
    sync_waits();
    import_lag(false, F00);
    CHECK(!itunesdb_covers_old_wait());
    sync_waits();
    import(true);
    CHECK(!file_exists(COVERS_OLD_LAG));
    CHECK(menu_ready());
    CHECK_EQ(make_old(COVERS_WHOLE), 0);
    CHECK(!is_dir(ASIDE));
}

/* F7: held for F00; the next sync's scan fails at F01, cut in the mark's
   write before its rename (file_write.c): F00's mark stays, no stamp. The
   boot's import meets F01: held; the next sync's F01 ends the wait */
static void cut_in_rewrite(void)
{
    volatile int done = 0, total = 0;
    all_made_cut();
    sync_waits();
    import_lag(false, F00);
    sync_waits();
    itunesdb_import_tracks(true, NULL, &done, &total);
    put_file(COVERS_OLD_LAG ".tmp", "\1", 1);
    CHECK(file_exists(COVERS_OLD_LAG));
    CHECK(itunesdb_changed());
    check_held();
}

static void cut_in_rewrite_boot(void)
{
    synced_covers_boot();
    CHECK(itunesdb_changed());
    import_lag(false, F01);
    CHECK(!itunesdb_changed());
    check_held();
    sync_waits();
    import_lag(false, F01);
    wait_over();
}

/* F7: the mark of F00's failure written, cut before the stamp: held; the
   boot's import meets F00 again, which ends the wait */
static void cut_after_failure_mark(void)
{
    volatile int done = 0, total = 0;
    all_made_cut();
    sync_waits();
    itunesdb_import_tracks(true, NULL, &done, &total);
    CHECK(itunesdb_covers_old_lag(false, failed_sum(F00), F00));
    CHECK(itunesdb_changed());
    check_held();
}

static void failure_boot(void)
{
    synced_covers_boot();
    CHECK(itunesdb_changed());
    import_lag(false, F00);
    wait_over();
}

/* F7: held for F00; the next sync's import meets F00 again and is cut
   after the making said cut short (itunesdb_covers_wait_end() says it
   so), before the mark changed: held; the boot's import ends the wait */
static void cut_in_wait_end(void)
{
    volatile int done = 0, total = 0;
    all_made_cut();
    sync_waits();
    import_lag(false, F00);
    check_held();
    CHECK(!itunesdb_covers_stale());
    sync_waits();
    itunesdb_import_tracks(true, NULL, &done, &total);
    itunesdb_covers_wait_end();
    CHECK(itunesdb_covers_stale());
    CHECK(itunesdb_covers_old_wait());
    CHECK(!menu_ready());
}

/* F7: the wait's end written, cut before the stamp: held by the import
   still to come, and a whole making then, held, makes the covers' file
   current. The boot's import meets F00 again: a making due, which removes
   the old set */
static void cut_after_wait_end(void)
{
    volatile int done = 0, total = 0;
    all_made_cut();
    sync_waits();
    import_lag(false, F00);
    check_held();
    sync_waits();
    itunesdb_import_tracks(true, NULL, &done, &total);
    CHECK(itunesdb_covers_old_lag(false, failed_sum(F00), F00));
    CHECK(itunesdb_changed());
    check_held();
    CHECK(!itunesdb_covers_stale());
}

/* F7: a mark that can't be read, as r7's single byte: it holds, with a
   sum none has, so that a failure after it holds too; the same failure
   again ends the wait */
static void mark_unread(void)
{
    all_made_cut();
    put_file(COVERS_OLD_LAG, "\1", 1);
    check_held();
    sync_waits();
    import_lag(false, F00);
    CHECK(file_exists(COVERS_OLD_LAG));
    check_held();
    sync_waits();
    import_lag(false, F00);
    wait_over();
}

/* F7: a mark that can't be read holds once: a sync whose import met no
   failure removes it, and the making then due removes the old set */
static void mark_unread_clean(void)
{
    all_made_cut();
    put_file(COVERS_OLD_LAG, "\1", 1);
    check_held();
    sync_fits();
}

/* the iTunesDB with its list of tracks one longer than it is, its size the
   same: no import reads all of it (read_tracks()) */
static void tracks_over_listed(void)
{
    static unsigned char b[64 * 1024];
    FILE *f = fopen(host(ITUNESDB_FILE), "r+b");
    const size_t n = f ? fread(b, 1, sizeof(b), f) : 0;
    size_t at = 0;
    while (at + 12 <= n && memcmp(b + at, "mhlt", 4))
        at++;
    CHECK(n < sizeof(b) && at + 12 <= n);
    if (at + 12 <= n)
    {
        const uint32_t count = le32(b + at + 8) + 1;
        const unsigned char le[4] = { count, count >> 8, count >> 16,
                                      count >> 24 };
        CHECK(!fseek(f, (long)at + 8, SEEK_SET)
              && fwrite(le, 1, sizeof(le), f) == sizeof(le));
    }
    if (f)
        fclose(f);
}

/* F7: the files iTunesDB doesn't list, by the import's digests of all of
   it (itunesdb_not_listed()): a song it lists isn't one, a file it doesn't
   is; none can be told once iTunesDB changes or the digests go, as for a
   dropped commit (itunesdb_tags_hold()) */
static void not_listed(void)
{
    volatile int done = 0, total = 0;
    const uint64_t orphan = itunesdb_path_hash(F00 "/ZZZZ.mp3");
    sync_waits();
    itunesdb_import_tracks(true, NULL, &done, &total);
    for (int i = 0; i < 3; i++)
        CHECK(!itunesdb_not_listed(itunesdb_path_hash(songs[i])));
    CHECK(itunesdb_not_listed(orphan));
    itunesdb_tags_forget(songs[0]);
    CHECK(!itunesdb_not_listed(itunesdb_path_hash(songs[0])));
    CHECK(itunesdb_not_listed(orphan));
    sync_waits();
    CHECK(!itunesdb_not_listed(orphan));
    itunesdb_import_tracks(true, NULL, &done, &total);
    CHECK(itunesdb_not_listed(orphan));
    itunesdb_tags_hold();
    CHECK(!itunesdb_not_listed(orphan));
}

/* F7: none told unlisted after an import of an iTunesDB it couldn't read
   whole, whose digests would lack the tracks not read
   (write_tags_pending()) */
static void not_listed_unread(void)
{
    volatile int done = 0, total = 0;
    const uint64_t orphan = itunesdb_path_hash(F00 "/ZZZZ.mp3");
    sync_waits();
    itunesdb_import_tracks(true, NULL, &done, &total);
    CHECK(itunesdb_not_listed(orphan));
    tracks_over_listed();
    sync_waits();
    itunesdb_import_tracks(true, NULL, &done, &total);
    CHECK(!itunesdb_not_listed(orphan));
}

struct phase {
    const char *name;
    void (*run)(void);
    bool fresh;     /* a copy of the old iPod, else the one before's */
};

static const struct phase phases[] = {
    { "empty ArtworkDB", empty_db, true },
    { "no sync", no_sync, true },
    { "no sync: boot", no_sync_boot, false },
    { "P1 nothing came", nothing_came, true },
    { "P1 small ArtworkDB", small_db, true },
    { "P2 part then rest", part_then_rest, true },
    { "all at once", all_at_once, true },
    { "all at once: boot", all_at_once_boot, false },
    { "P3 wait ends", wait_ends, true },
    { "P3 wait ends: boot", wait_ends_boot, false },
    { "P2, then made on the iPod", part_then_make, true },
    { "a link cleared by the sync", link_cleared, true },
    { "P1, links cleared", p1_cleared, true },
    { "P1, links cleared: boot", p1_cleared_boot, false },
    { "P1, links given to other songs", p1_relinked, true },
    { "Rebuild again after P1, links cleared", rebuild_after_cleared, true },
    { "a wait not listed, links cleared, put back", unlisted_cleared, true },
    { "links cleared, nothing set aside", cleared_in_place, true },
    { "Cover Flow's slides", slides, true },
    { "Cover Flow's slides, put back", slides_put_back, true },
    { "Cover Flow's slides, made on the iPod", slides_made_here, true },
    { "Cover Flow's slides, P1 with links cleared", slides_p1_cleared, true },
    { "the index made due", index_due, true },
    { "put back", put_back, true },
    { "older firmware's wait", old_firmware_wait, true },
    { "older firmware's wait: boot", old_firmware_boot, false },
    { "older firmware's wait, synced", old_firmware_synced, true },
    { "older firmware's wait, synced: boot", old_firmware_synced_boot, false },
    { "older firmware's wait, links cleared", old_firmware_cleared, true },
    { "older firmware's wait, links cleared: boot", old_firmware_synced_boot,
      false },
    { "cut before the folder", cut_before_folder, true },
    { "cut before the folder: boot", cut_boot, false },
    { "cut in the empty ArtworkDB", cut_in_empty_db, true },
    { "cut in the empty ArtworkDB: boot", cut_boot, false },
    { "cut before the wait", cut_before_wait, true },
    { "cut before the wait: boot", cut_boot, false },
    { "cut in the put back", cut_in_put_back, true },
    { "cut in the put back: boot", cut_boot, false },
    { "cut after the put back", cut_after_put_back, true },
    { "cut after the put back: boot", cut_after_put_back_boot, false },
    { "cut in the removal", cut_in_removal, true },
    { "cut in the removal: boot", cut_in_removal_boot, false },
    { "full disk at Rebuild", full_at_rebuild, true },
    { "full disk at Rebuild: boots", full_at_rebuild_boot, false },
    { "full disk at a sync", full_at_sync, true },
    { "a song sharing another's image", shared_image, true },
    { "P2, an image listed, not written", listed_not_written, true },
    { "Finder's shapes: state A", finder_state_a, true },
    { "Finder's shapes: state A: boot", finder_state_a_boot, false },
    { "Finder's shapes: P2, then the wait ends", finder_part_then_end, true },
    { "Finder's shapes: P1, links of others", finder_p1, true },
    { "Finder's shapes: P1, links of others: boot", finder_p1_boot, false },
    { "Finder's shapes: Rebuild again after P1, then all",
      finder_again_then_all, true },
    { "Finder's shapes: a sync before Rebuild's import", finder_synced_first,
      true },
    { "Finder's shapes: cut before the folder", finder_cut, true },
    { "Finder's shapes: cut before the folder: boot", finder_cut_boot, false },
    { "Finder's shapes: older firmware's wait", finder_old_firmware, true },
    { "Finder's shapes: older firmware's wait: boot",
      finder_old_firmware_boot, false },
    { "reboots: state A", reboot_state_a, true },
    { "reboots: state A: boot, then P2", reboot_state_a_boot, false },
    { "reboots: P2: boot, then make here", reboot_p2_boot, false },
    { "reboots: made here: boot", reboot_made_boot, false },
    { "reboots: P3 cut", reboot_p3_cut, true },
    { "reboots: P3 cut: boot", reboot_p3_cut_boot, false },
    { "reboots: after a put back", reboot_put_back, true },
    { "reboots: after a put back: boot", reboot_put_back_boot, false },
    { "reboots: the menu's put back", reboot_menu_put_back, true },
    { "reboots: the menu's put back: boot", reboot_menu_put_back_boot,
      false },
    { "reboots: the old set unused, cut before it went", reboot_unused,
      true },
    { "reboots: the old set unused: boot", reboot_unused_boot, false },
    { "reboots: an index not of all the folder", reboot_not_whole, true },
    { "reboots: an index not of all the folder: boot",
      reboot_not_whole_boot, false },
    { "reboots: all made, the making cut", reboot_all_made, true },
    { "reboots: all made, the making cut: boot", reboot_all_made_boot,
      false },
    { "reboots: all made, cut, the menu later", reboot_all_made_later,
      true },
    { "reboots: all made, cut, the menu later: boot",
      reboot_all_made_later_boot, false },
    { "F4: the menu after a file changed", stale_menu, true },
    { "F4: the menu after a file changed, collected", stale_menu_collected,
      true },
    { "a folder the index doesn't show", aside_not_shown, true },
    { "no memory for both sets: every cover came", short_all_came, true },
    { "no memory for both sets: every cover came: boot", short_all_came_boot,
      false },
    { "no memory for both sets: can't, then every cover came",
      short_cannot_then_all, true },
    { "make here in a later boot", later_make_here, true },
    { "make here in a later boot: boot", later_make_here_boot, false },
    { "P3's making cut, then a later boot", later_p3_cut, true },
    { "P3's making cut, then a later boot: boot", later_p3_cut_boot, false },
    { "REVIEW F5: the menu before a sync's import", review_window, true },
    { "F5: a sync waits for its import, then a boot", window_boot, true },
    { "F5: a sync waits for its import, then a boot: boot", window_boot_boot,
      false },
    { "F5: make here while a sync waits for its import", window_make_here,
      true },
    { "a whole making that can't make one old cover", one_not_made, true },
    { "REVIEW F6: a sync's commit dropped for memory", review_dropped_commit,
      true },
    { "F6: a dropped commit, then boots", dropped_boot, true },
    { "F6: a dropped commit, then boots: boot", dropped_boot_boot, false },
    { "F6: two dropped commits, then a sync that fits", dropped_twice, true },
    { "F6: a cut in the mark's write", cut_in_mark, true },
    { "F6: a cut in the mark's write: boot", cut_in_mark_boot, false },
    { "F6: a cut after the mark, before the stamp", cut_after_mark, true },
    { "F6: a cut after the mark, before the stamp: boot",
      cut_after_mark_boot, false },
    { "F6: a cut in the mark's clear, before the stamp", cut_in_clear, true },
    { "F6: a cut in the mark's clear, before the stamp: boot",
      cut_in_clear_boot, false },
    { "F6: no room for the mark", mark_not_written, true },
    { "REVIEW F7: the same scan failure at every sync", review_same_failure,
      true },
    { "F7: the same failure ends the wait, and it stays ended",
      same_failure_stays, true },
    { "F7: another failure holds, then it again ends the wait",
      other_failures, true },
    { "F7: a dropped commit with the same failure holds",
      dropped_same_failure, true },
    { "F7: a dropped commit's failure, then the same alone",
      dropped_then_failure, true },
    { "F7: the failure taken, a dropped commit, then none",
      taken_then_dropped, true },
    { "F7: a cut in the mark's rewrite", cut_in_rewrite, true },
    { "F7: a cut in the mark's rewrite: boot", cut_in_rewrite_boot, false },
    { "F7: a cut after the failure's mark, before the stamp",
      cut_after_failure_mark, true },
    { "F7: a cut after the failure's mark, before the stamp: boot",
      failure_boot, false },
    { "F7: a cut in the wait's end, before the stamp", cut_in_wait_end,
      true },
    { "F7: a cut in the wait's end, before the stamp: boot", failure_boot,
      false },
    { "F7: a cut after the wait's end, before the stamp",
      cut_after_wait_end, true },
    { "F7: a cut after the wait's end, before the stamp: boot",
      failure_boot, false },
    { "F7: a mark that can't be read", mark_unread, true },
    { "F7: a mark that can't be read, then a clean import", mark_unread_clean,
      true },
    { "F7: the files iTunesDB doesn't list", not_listed, true },
    { "F7: the files iTunesDB doesn't list, by an iTunesDB not read whole",
      not_listed_unread, true },
    { "rounds past covers.dat's albums no longer in the database",
      rounds_gap, true },
    { "a first making's songs, sorted once", songs_sorted_once, true },
};

/* a phase in a process of its own: its checks' count and failures to the
   parent through fd */
static void run_phase(const struct phase *p, int n, int fd)
{
    char log[MAX_PATH * 2];
    snprintf(log, sizeof(log), "%s/phase-%02d.log", fixtures, n);
    if (!freopen(log, "w", stderr))
        _exit(2);
    setvbuf(stderr, NULL, _IONBF, 0);
    check_time_limit(CASE_CPU_SECONDS);
    check_case = p->name;
    simfs_root(ipod);
    core_allocator_init();
    /* the old iPod's last sync imported */
    if (p->fresh)
        sync_imported();
    p->run();
    const int counts[2] = { check_count, check_failed };
    write(fd, counts, sizeof(counts));
    _exit(check_failed ? 1 : 0);
}

/* The images an ArtworkDB lists, by its headers (artworkdb_listed()), and
   those read_images() reads with their frames' files: in an iPod's folder
   made for it, the file linked into its Artwork, with no frames there */
static int listed(int argc, char **argv)
{
    core_allocator_init();
    char root[] = "/tmp/test_rebuild.XXXXXX";
    if (!mkdtemp(root))
        return 2;
    char dir[MAX_PATH], link[MAX_PATH];
    snprintf(dir, sizeof(dir), "%s/iPod_Control", root);
    mkdir(dir, 0777);
    snprintf(dir, sizeof(dir), "%s" ARTWORK_DIR, root);
    mkdir(dir, 0777);
    snprintf(link, sizeof(link), "%s/ArtworkDB", dir);
    simfs_root(root);
    for (int i = 0; i < argc; i++)
    {
        unlink(link);
        if (symlink(argv[i], link))
        {
            perror(argv[i]);
            return 2;
        }
        printf("%s: listed %d, art_none %d, read with frames %d\n", argv[i],
               artworkdb_listed(ARTWORKDB_FILE), itunesdb_art_none(),
               images_read());
    }
    unlink(link);
    rmdir(dir);
    snprintf(dir, sizeof(dir), "%s/iPod_Control", root);
    rmdir(dir);
    rmdir(root);
    return 0;
}

/* a song's cover in the index on the disk */
struct seen_cover {
    uint64_t hash;
    uint32_t format, file, offset;
    bool aside;
};

/* the index's entries, in its order (by path hash); -1 without one */
static int seen_covers(struct seen_cover **out)
{
    struct art_header h;
    FILE *f = fopen(host(ART_FILE), "rb");
    *out = NULL;
    if (!f || fread(&h, sizeof(h), 1, f) != 1 || h.version != ART_VERSION)
    {
        if (f)
            fclose(f);
        return -1;
    }
    *out = calloc(h.count + 1, sizeof(**out));
    uint32_t n = 0;
    struct art_entry e;
    while (n < h.count && fread(&e, sizeof(e), 1, f) == 1)
    {
        (*out)[n++] = (struct seen_cover){
            e.hash, h.formats[e.format].format, e.file & ART_FILE_MAX,
            e.offset, (e.file & ART_ASIDE) != 0
        };
    }
    fclose(f);
    return n;
}

/* With --compare <iPod folder>: over a computer's real iTunesDB and
   ArtworkDB (W/scripts/finder_sample_ipod.py), the cover of each song
   before Rebuild and in state A, which are to be the same frame */
static int compare(const char *root)
{
    core_allocator_init();
    simfs_root(root);
    sync_imported();
    boot();
    struct seen_cover *before, *after;
    const int nb = seen_covers(&before);
    rebuild();
    const int na = seen_covers(&after);
    int same = 0, other = 0, gone = 0, gained = 0, not_aside = 0;
    for (int i = 0, j = 0; i < nb || j < na; )
    {
        if (j >= na || (i < nb && before[i].hash < after[j].hash))
        {
            gone++;
            i++;
        }
        else if (i >= nb || after[j].hash < before[i].hash)
        {
            gained++;
            j++;
        }
        else
        {
            const bool eq = before[i].format == after[j].format
                            && before[i].file == after[j].file
                            && before[i].offset == after[j].offset;
            same += eq;
            other += !eq;
            not_aside += !after[j].aside;
            i++;
            j++;
        }
    }
    struct old_header h = { 0 };
    FILE *f = fopen(host(COVERS_OLD), "rb");
    if (f)
    {
        if (fread(&h, sizeof(h), 1, f) != 1)
            h.count = 0;
        fclose(f);
    }
    printf("covers before Rebuild %d, in state A %d: the same frame %d, "
           "another %d, none %d, one gained %d, not of the set aside %d; "
           "the record lists %lu songs\n", nb, na, same, other, gone, gained,
           not_aside, (unsigned long)h.count);
    free(before);
    free(after);
    return nb > 0 && same == nb && na == nb && !not_aside ? 0 : 1;
}

static void watch_begin(void)
{
    watch.on = true;
    watch.most = watch.now;
    watch.largest = 0;
}

static void watch_say(const char *what)
{
    watch.on = false;
    printf("%s: itunesdb.c's memory at most %lu KB at once (%lu KB held "
           "after), the largest piece %lu KB\n", what,
           (unsigned long)watch.most / 1024, (unsigned long)watch.now / 1024,
           (unsigned long)watch.largest / 1024);
}

/* --compare-sync: Rebuild, then a sync that writes every cover again as it
   was (the frames' files linked, ArtworkDB and iTunesDB written anew), with
   the memory each import takes; short: no room for both sets then */
static int compare_sync(const char *root, bool short_room)
{
    core_allocator_init();
    simfs_root(root);
    sync_imported();
    watch_begin();
    boot();
    watch_say("the first import");
    watch_begin();
    rebuild();
    watch_say("Rebuild's import");
    const char *dirs[2] = { host(ASIDE), host(ARTWORK_DIR) };
    char aside[MAX_PATH * 2], art[MAX_PATH * 2];
    strlcpy(aside, dirs[0], sizeof(aside));
    strlcpy(art, dirs[1], sizeof(art));
    DIR *d = opendir(aside);
    struct dirent *e;
    while (d && (e = readdir(d)))
    {
        char from[MAX_PATH * 3], to[MAX_PATH * 3];
        snprintf(from, sizeof(from), "%s/%s", aside, e->d_name);
        snprintf(to, sizeof(to), "%s/%s", art, e->d_name);
        if (strstr(e->d_name, ".ithmb"))
            link(from, to);
    }
    if (d)
        closedir(d);
    /* a time of the sync's own */
    sleep(1);
    char cmd[MAX_PATH * 8];
    snprintf(cmd, sizeof(cmd), "cp '%s/ArtworkDB' '%s/ArtworkDB' && touch '%s'",
             aside, art, host(ITUNESDB_FILE));
    if (system(cmd))
        return 2;
    if (short_room)
    {
        short_of_memory.on = true;
        short_of_memory.listed = artworkdb_listed(ARTWORKDB_FILE);
    }
    watch_begin();
    import(true);
    watch_say("the sync's import, every cover again");
    short_of_memory.on = false;
    printf("its room for the old set %s; the folder set aside %s, "
           "covers_old() %d\n",
           short_room ? (short_of_memory.refused ? "refused" : "NOT refused")
                      : "given",
           is_dir(ASIDE) ? "stays" : "gone", itunesdb_covers_old());
    return is_dir(ASIDE) || (short_room && !short_of_memory.refused);
}

int main(int argc, char **argv)
{
    if (argc >= 3 && !strcmp(argv[1], "--listed"))
        return listed(argc - 2, argv + 2);
    if (argc == 3 && !strcmp(argv[1], "--compare"))
        return compare(argv[2]);
    if (argc >= 3 && !strcmp(argv[1], "--compare-sync"))
        return compare_sync(argv[2], argc == 4 && !strcmp(argv[3], "short"));
    if (argc != 2)
    {
        fprintf(stderr, "usage: %s <make_rebuild.py's folder>\n"
                        "       %s --listed <ArtworkDB>...\n"
                        "       %s --compare <iPod folder>\n"
                        "       %s --compare-sync <iPod folder> [short]\n",
                argv[0], argv[0], argv[0], argv[0]);
        return 2;
    }
    fixtures = argv[1];
    int checks = 0, failed = 0, failed_phases = 0;
    for (size_t i = 0; i < ARRAYLEN(phases); i++)
    {
        const struct phase *p = &phases[i];
        if (p->fresh)
        {
            snprintf(ipod, sizeof(ipod), "%s/ipod-%02d", fixtures, (int)i);
            remove_tree(ipod);
            char old[MAX_PATH * 2];
            snprintf(old, sizeof(old), "%s/old", fixtures);
            copy_tree(old, ipod);
        }
        int fds[2];
        if (pipe(fds))
            return 2;
        fflush(NULL);
        const pid_t pid = fork();
        if (pid == 0)
        {
            close(fds[0]);
            run_phase(p, (int)i, fds[1]);
        }
        close(fds[1]);
        int counts[2] = { 0, 0 }, st = 0;
        const bool got = read(fds[0], counts, sizeof(counts))
                         == sizeof(counts);
        close(fds[0]);
        waitpid(pid, &st, 0);
        checks += counts[0];
        failed += counts[1];
        if (!got || !WIFEXITED(st) || WEXITSTATUS(st) != 0)
        {
            failed_phases++;
            printf("FAIL %s (%s)\n", p->name,
                   !WIFEXITED(st) ? "crashed"
                   : WEXITSTATUS(st) == CHECK_TIMED_OUT ? "timed out"
                   : got ? "checks" : "no result");
            char log[MAX_PATH * 2], line[1024];
            snprintf(log, sizeof(log), "%s/phase-%02d.log", fixtures, (int)i);
            FILE *lf = fopen(log, "r");
            for (int k = 0; lf && k < 40 && fgets(line, sizeof(line), lf); k++)
                printf("    %s", line);
            if (lf)
                fclose(lf);
        }
    }
    printf("%-10s %d phases, %d failed; %d checks, %d failed\n", "rebuild",
           (int)ARRAYLEN(phases), failed_phases, checks, failed);
    return failed_phases ? 1 : 0;
}
