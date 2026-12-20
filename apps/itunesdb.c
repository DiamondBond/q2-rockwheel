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

/* The iTunesDB that Finder writes when it syncs the iPod, read after each
   sync like the stock firmware does: its playlists become .m3u8 files, and
   its ratings and play counts go into the database. The file is too big to
   load, so it is read a record at a time. The layout is libgpod's. */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "ata_idle_notify.h"
#include "file.h"
#include "dir.h"
#include "mv.h"
#include "core_alloc.h"
#include "rbunicode.h"
#include "string-extra.h"
#include "pathfuncs.h"
#include "settings.h"
#include "misc.h"
#include "file_write.h"
#include "on_the_go.h"
#include "applimits.h"
#include "rbpaths.h"
#include "tagcache.h"
#include <ctype.h>
#include <errno.h>
#include "logf.h"
#include "audio.h"
#include "lcd.h"
#include "metadata.h"
#include "fixedpoint.h"
#include "itunesdb.h"
#include "covers_table.h"
#include "cover_noise.h"
#include "synced_covers.h"
#include "health_log.h"
#include "crc32.h"
#include "sortkey.h"
#include "mh_walk.h"
#include "radix_sort.h"
#ifdef ITUNESDB_HAVE_ART
#include "skin_engine/cover_palette.h"
#include "skin_engine/skin_engine.h"
#ifdef HAVE_TAGCACHE
#include "album_header.h"
#include "list_covers.h"
#include "skin_engine/menu_cover.h"
#endif
#endif

#ifdef HAVE_DIRCACHE
#include "dircache.h"
#endif
#include "smart_playlists.h"
#include "library_playlists.h"
#include "album_copyright.h"

/* core_alloc(), and once more after the dircache is built if that fails:
   building it at boot takes all the free memory for a while, and an import
   then could read nothing of iTunesDB. For a room that has a smaller one to
   fall back on. */
static int db_alloc_spare(size_t size)
{
    int handle = core_alloc(size);
#ifdef HAVE_DIRCACHE
    if (handle <= 0)
    {
        dircache_wait();
        handle = core_alloc(size);
    }
#endif
    return handle;
}

/* An import given memory (itunesdb_import_tracks(), itunesdb_import(),
   itunesdb_import_playlists()), from its start to where its tables are let
   go: what gives it memory when there is none, the database's own, and the
   thread it runs on, the only one it gives to. Not within a search of the
   database: room() waits for the searches to end, as a commit does. */
static bool (*import_room)(void);
static unsigned int import_thread;
/* the times db_alloc() found none on the import's thread, for a step of
   the import to tell it failed for that */
static unsigned int memory_failures;

/* db_alloc_spare(), then on the importing thread with the memory the import
   is given, as much as it takes */
static int db_alloc(size_t size)
{
    int handle = db_alloc_spare(size);
    const bool importing = thread_self() == import_thread;
    while (handle <= 0 && import_room && importing && import_room())
        handle = core_alloc(size);
    if (handle <= 0 && importing)
        memory_failures++;
    return handle;
}

/* No memory for iTunesDB's songs (db_load()), as when the boot takes it all
   for a moment (the menus' parse in tagtree_init()), or in the boot's pass
   of the playlists for the old list or the folders (write_playlists()):
   that pass tries again in a moment (itunesdb_import_playlists()). An
   import without the songs leaves what it would write as it was. */
static bool memory_short;


/* what the last import was made from, and the tracks in iTunesDB order with
   the counts they had then, which Play Counts entries are made against */
#define STATE_FILE      ROCKBOX_DIR "/itunesdb.dat"
#define STATE_MAGIC     0x54494252 /* "RBIT" */
/* A new version re-imports the same iTunesDB leaving the counts (counts_kept);
   the header's start is fixed for good. */
#define STATE_VERSION   1
#define STATE_OLD_FILE  ITUNESDB_OLD_STATE
/* the database's commit id when the last import had gone through all of it,
   then which pass that was and the sum of iTunesDB's dates it went by, the
   pending file's (struct imported): an older firmware wrote and reads the
   commit id alone */
#define IMPORTED_FILE   ROCKBOX_DIR "/itunesdb_imported.dat"
/* 2: the pass sets every song's dates from iTunesDB (update_entry());
   3: the import before it has the explicit songs' records made, and their
   flags set by the scan (track_digest()), and the copyrights' file written:
   a firmware updated from an older one does it once over the same iTunesDB,
   with room for the records of all of them (metadata_room()) */
#define IMPORT_PASS     3
/* how far an import after a sync has got, until it's done: it waited once for
   a record of the plays Finder hasn't had, or its pass has begun */
#define PROGRESS_FILE   ROCKBOX_DIR "/itunesdb_progress.dat"
#define IMPORT_WAITED   0x01
#define IMPORT_PASSING  0x02
/* the playlists made from iTunesDB, removed again on the next import */
#define PLAYLISTS_FILE  ITUNESDB_PLAYLISTS_LIST

/* the folder where Finder keeps the music */
#define MUSIC_DIR       ITUNESDB_MUSIC_DIR

/* where an mhit has the track's content advisory, a byte (ID3_ADVISORY_*,
   and 4 for explicit too); iTunes 7's records and later, all that are read */
#define ITUNESDB_ADVISORY_AT 0x92

/* media types, which a track can have more than one of */
#define MEDIA_PODCAST   0x04
#define MEDIA_AUDIOBOOK 0x08
/* a movie, a music video or a TV show, which Rockbox can't play */
#define MEDIA_VIDEO     (0x02 | 0x20 | 0x40)

/* A track with a cover but, in a database without image ids, only its 64-bit
   dbid, by which ArtworkDB's image names it: its art until the images are
   read, which give it the image's id */
#define ART_BY_SONG 0xffffffffu
/* and such a track whose image ArtworkDB hasn't: none, which find_image()
   finds, but one Finder is yet to write (waiting_note()) */
#define ART_MISSING 0xfffffffeu

/* Records start anywhere in a sector. Read from where the sector starts
   into an aligned buffer, the storage driver takes it all in one go;
   otherwise it goes a sector at a time through a buffer of its own */
#if defined(MAX_PHYS_SECTOR_SIZE) && MAX_PHYS_SECTOR_SIZE > 2048
#define READ_ALIGN      MAX_PHYS_SECTOR_SIZE /* the classic's 4 KB sectors */
#else
#define READ_ALIGN      2048  /* the largest sector there is */
#endif
#define CACHE_SIZE      65536 /* a multiple of READ_ALIGN */
/* reads of files read through: 1 KB reads of the state and ids files took
   400 disk commands a sync */
#define READ_BLOCK      16384
/* bytes of path a track takes without a sample of them (pool_estimate()),
   and the tracks the sample reads: Finder's paths all take 34 or 35 */
#define POOL_PER_TRACK  64
#define POOL_SAMPLE     64
#define WRITE_BUF_SIZE  32768
/* more than any file of ours or Finder's should count: a damaged count would
   wrap around when multiplied by the size of an entry, on this 32-bit CPU */
#define COUNT_MAX       (1 << 20)

struct state_header {
    uint32_t magic;
    uint32_t version;
    uint32_t db_size;
    uint32_t db_mtime;
    uint32_t count;
};
#define STATE_STAMP_SIZE offsetof(struct state_header, count)
_Static_assert(offsetof(struct state_header, magic) == 0
               && offsetof(struct state_header, version) == 4
               && offsetof(struct state_header, db_size) == 8
               && offsetof(struct state_header, db_mtime) == 12,
               "the start of itunesdb.dat's header is kept for good");

struct state_entry {
    uint64_t hash;
    uint32_t playcount;
    uint8_t rating;  /* 0..100, 20 a star */
    uint8_t media;   /* the media type's low byte, which has the video kinds */
    uint8_t flags;   /* ITUNESDB_* */
    uint8_t played;  /* a podcast's or a book's mark on the Mac: 1 played, 2 not */
};

/* ITUNESDB_ALBUMARTIST, in a track's st.flags while it is imported: the
   value of a mark its flags never have there, which only spoken_marks()
   gives the flags' file; neither file has it */
#define TRACK_ALBUMARTIST ITUNESDB_PLACE_FROM_MAC

struct track {
    uint32_t id;     /* what playlists refer to */
    uint32_t path;   /* offset in the path pool, 0 for none */
    uint32_t art;    /* the ArtworkDB image id of its cover, 0 for none;
                        ART_BY_SONG, ART_MISSING */
    uint32_t album;  /* its album and the album's artist hashed, 0 for none */
    union {
        uint32_t pos;       /* of its mhit in iTunesDB, as it's read */
        uint32_t notes_end; /* then where the notes' file ends after its
                               notes: where the one before it ends, if it
                               has none */
    };
    uint32_t sound_check; /* Finder's, 0 for none */
    uint32_t lastplayed;  /* Mac time, 0 for never */
    uint32_t bookmark;    /* a podcast's or a book's place on the Mac, ms */
    uint32_t added;       /* as tag_dateadded, 0 for none */
    uint32_t released;    /* track_released()'s */
    uint32_t digest;      /* of its tags (track_digest()) as the database has
                             them after this import, 0 for not known */
    uint32_t copyright;   /* where its copyright's text is in the file of
                             them (album_copyright.h), 0 for none */
    struct state_entry st;
    uint64_t dbid;   /* the song's, the same under another path after a sync */
};

static struct {
    int fd;
    unsigned char *cache;
    off_t cache_pos;
    int cache_len;
    struct track *tracks;
    int count;
    int capacity;      /* of tracks[], the count iTunesDB gives */
    int shows;
    uint32_t *by_id;   /* indexes of tracks[], by id */
    uint32_t *by_hash; /* and by path hash */
    /* the paths, then room for a playlist's tracks (items_room()) */
    char *pool;
    size_t pool_size, pool_used;
    bool paths_lost;   /* a track's path cut short, or with no room left */
    bool pool_short;   /* no memory for the pool to grow (pool_grow()) */
    bool complete;     /* every track listed was read, with its path */
} db;
static uint32_t db_size, db_mtime; /* of the iTunesDB read */

/* inline everywhere, as -Os would call it: a few dozen times a track */
static FORCE_INLINE uint32_t le32(const unsigned char *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

/* the bytes of the string of an iTunesDB mhod, at least 40 of it read: as
   many as it says, but within its record, which its total length ends */
static uint32_t mhod_string_size(const unsigned char *p)
{
    const uint32_t total = le32(p + 8);
    return total > 40 ? MIN(le32(p + 28), total - 40) : 0;
}

/* seconds from 1904 to 1970, for the times of iTunesDB */
#define MAC_EPOCH_OFFSET 2082844800u
/* last played values from here on are times, below they are serials */
#define LASTPLAYED_TIME  0x40000000L

/* tag_date of a track: its mhit's date at 0x8C, Mac seconds, if of its year
   at 52 or there's no year; else 0. The day as Music shows it, without a time
   zone: the iTunes Store's dates are at midnight in California, 07:00 or
   08:00, the others at 00:00 or 12:00, each that day. */
static uint32_t track_date(uint32_t year, uint32_t released)
{
    if (released == 0 || released == 0xffffffff)
        return 0;
    /* the date of a day counted from 1 March of the year 0, as Howard
       Hinnant's civil_from_days() has it: 1 January 1904 is day 695361 */
    const uint32_t days = released / 86400 + 695361;
    const uint32_t era = days / 146097, of_era = days % 146097;
    const uint32_t year_of_era = (of_era - of_era / 1460 + of_era / 36524
                                  - of_era / 146096) / 365;
    const uint32_t of_year = of_era - (365 * year_of_era + year_of_era / 4
                                       - year_of_era / 100);
    const uint32_t from_march = (5 * of_year + 2) / 153;
    const uint32_t day = of_year - (153 * from_march + 2) / 5 + 1;
    const uint32_t month = from_march < 10 ? from_march + 3 : from_march - 9;
    const uint32_t y = era * 400 + year_of_era + (month <= 2);
    if (y < 1000 || y > 2999 || (year != 0 && year != y))
        return 0;
    return y * 10000 + month * 100 + day;
}

/* A track's tag_date and tag_year in one, as add_metadata() takes them from
   its mhit: the date, whose year is the year's; without one the year alone,
   below this; 0 for neither */
#define RELEASED_DATE 10000
static uint32_t track_released(const unsigned char *mhit)
{
    const uint32_t year = MIN(le32(mhit + 52), 0xffff);
    const uint32_t date = track_date(year, le32(mhit + 0x8c));
    return date ? date : MIN(year, RELEASED_DATE - 1);
}

/* db_get() of what isn't in the cache: filled from pos */
static const unsigned char * NO_INLINE db_fill(off_t pos, size_t len)
{
    if (len > CACHE_SIZE - READ_ALIGN || pos < 0 || pos > 0x7fffffff - (off_t)len)
        return NULL;
    off_t start = pos & ~(off_t)(READ_ALIGN - 1);
    if (lseek(db.fd, start, SEEK_SET) != start)
        return NULL;
    db.cache_pos = start;
    db.cache_len = read(db.fd, db.cache, CACHE_SIZE);
    if (db.cache_len < (int)(pos - start + len))
    {
        db.cache_len = 0;
        return NULL;
    }
    return db.cache + (pos - db.cache_pos);
}

/* len bytes at pos, NULL if they can't be read. Inline where the cache has
   them, as for every part of a track once its record is in it
   (read_track()): no call for each of its few dozen fields and strings.
   FORCE_INLINE, as -Os calls a plain inline function. */
static FORCE_INLINE const unsigned char *db_get(off_t pos, size_t len)
{
    /* db_fill()'s bounds first, then the cache's, with no sum that can pass
       2 GB, off_t being 32 bits on the iPod: pos past cache_pos by less
       than 2 GB, len by less than 64 KB, and cache_len never below 0 */
    if (len <= CACHE_SIZE - READ_ALIGN && pos <= 0x7fffffff - (off_t)len
        && pos >= db.cache_pos
        && (size_t)(pos - db.cache_pos) + len <= (size_t)db.cache_len)
        return db.cache + (pos - db.cache_pos);
    return db_fill(pos, len);
}

/* the record with this tag at pos, at least len bytes of it */
static FORCE_INLINE const unsigned char *db_record(off_t pos, const char *tag,
                                                   size_t len)
{
    const unsigned char *p = db_get(pos, len);
    return (p && !memcmp(p, tag, 4)) ? p : NULL;
}

/* The string of the mhod at pos as UTF-8, iTunesDB's strings being UTF-16:
   of its first most units, as many whole characters as size has room for.
   False if it couldn't be read; *whole, if given, says whether that was all
   of it, with no nil in it */
static bool mhod_decode(off_t pos, char *buf, size_t size, size_t most,
                        bool *whole)
{
    const unsigned char *p = db_record(pos, "mhod", 40);
    if (!p)
        return false;
    const size_t all = mhod_string_size(p) / 2;
    size_t units = MIN(all, most);
    p = db_get(pos + 40, units * 2);
    if (!p)
        return false;
    /* not a pair's first half last: the decoder would read its second half
       past what was read */
    if (units > 0 && p[units * 2 - 1] >= 0xd8 && p[units * 2 - 1] < 0xdc)
        units--;
    /* ASCII without a nil, as Finder's paths are: a byte a unit, as the
       decoder would make them, and all of them taken (most < size) */
    size_t ascii = 0;
    while (ascii < units && !p[ascii * 2 + 1] && p[ascii * 2] - 1u < 0x7f)
        ascii++;
    if (ascii == units)
    {
        for (size_t i = 0; i < units; i++)
            buf[i] = p[i * 2];
        buf[units] = '\0';
        if (whole)
            *whole = units == all;
        return true;
    }
    char *end = (char *)utf16decode(p, (unsigned char *)buf, units, size - 1,
                                    true);
    *end = '\0';
    if (whole)
    {
        /* It took every unit if it had room left for any character after
           them; else they're counted in what it made */
        const size_t len = end - buf;
        *whole = units == all && strlen(buf) == len
                 && (len + 4 < size
                     || utf16len_utf8((const unsigned char *)buf) == units);
    }
    return true;
}

/* A tag's string as the imports before took it, of as many units as would
   fit at 3 bytes each: the songs they gave the database have their names
   cut so, and an album's new songs with a longer name would be another
   album */
static bool mhod_string(off_t pos, char *buf, size_t size)
{
    return mhod_decode(pos, buf, size, (size - 1) / 3, NULL);
}

/* A name or a path: as much of it as size has room for, a unit taking a
   byte at least */
static bool mhod_text(off_t pos, char *buf, size_t size, bool *whole)
{
    return mhod_decode(pos, buf, size, size - 1, whole);
}

/* the mhod at pos has a string that isn't empty */
static bool mhod_filled(off_t pos)
{
    const unsigned char *p = db_record(pos, "mhod", 40);
    return p && mhod_string_size(p) >= 2;
}

/* the string of the mhod at pos hashed as it is, 0 for an empty one */
static uint32_t mhod_hash(off_t pos)
{
    const unsigned char *p = db_record(pos, "mhod", 40);
    if (!p)
        return 0;
    size_t len = MIN(mhod_string_size(p), 1024);
    p = len ? db_get(pos + 40, len) : NULL;
    if (!p)
        return 0;
    /* FNV-1a */
    uint32_t hash = 0x811c9dc5;
    for (size_t i = 0; i < len; i++)
        hash = (hash ^ p[i]) * 0x01000193;
    return hash;
}

/* the path without its volume: Rockbox has "/<HDD0>/iPod_Control/..." where
   iTunesDB has "/iPod_Control/..." */
static const char *strip_volume(const char *path)
{
#ifdef HAVE_MULTIVOLUME
    path_strip_volume(path, &path, false);
#endif
    return path;
}

/* in Finder's folder, whose files iTunesDB lists */
bool itunesdb_synced_path(const char *path)
{
    return !strncasecmp(strip_volume(path), MUSIC_DIR "/", sizeof(MUSIC_DIR));
}

/* FNV-1a of more of a path, after the character before it, last: as
   itunesdb_path_hash() goes on */
static uint64_t path_hash_on(uint64_t hash, const char *s, unsigned char *last)
{
    for (const unsigned char *p = (const unsigned char *)s; *p; p++)
    {
        unsigned char c = *p;
        const bool doubled = c == '/' && *last == '/';
        *last = c;
        if (doubled)
            continue;
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        hash = (hash ^ c) * 0x100000001b3ull;
    }
    return hash;
}

uint64_t itunesdb_path_hash(const char *path)
{
    /* FNV-1a, ignoring ASCII case like FAT does, and a separator doubled, as
       the browser gives one back in a folder ("/Playlists//Sub") */
    unsigned char last = '\0';
    return path_hash_on(0xcbf29ce484222325ull, strip_volume(path), &last);
}

uint64_t itunesdb_path_hash_in(const char *dir, const char *name)
{
    unsigned char last = '\0';
    const uint64_t hash = path_hash_on(0xcbf29ce484222325ull, strip_volume(dir),
                                       &last);
    return path_hash_on(path_hash_on(hash, "/", &last), name, &last);
}

uint64_t itunesdb_path_hash_name(uint64_t dir_hash, const char *name)
{
    unsigned char last = '/'; /* the separator that dir_hash ends with */
    return path_hash_on(dir_hash, name, &last);
}

/* the size and time of a file of a folder, as the disk has them */
static bool file_stamp_in(const char *folder, const char *name, uint32_t *size,
                          uint32_t *mtime)
{
    DIR *dir = opendir(folder);
    if (!dir)
        return false;
    bool found = false;
    struct dirent *entry;
    while (!found && (entry = readdir(dir)))
    {
        if (strcasecmp(entry->d_name, name))
            continue;
        struct dirinfo info = dir_get_info(dir, entry);
        *size = info.size;
        *mtime = info.mtime;
        found = true;
    }
    closedir(dir);
    return found;
}

/* of iTunesDB's folder, whose iTunesDB changes with every sync */
static bool dir_file_stamp(const char *name, uint32_t *size, uint32_t *mtime)
{
    return file_stamp_in(ITUNESDB_DIR, name, size, mtime);
}

/* iTunesDB was found in this boot, whether or not it was read then */
static bool db_seen;

static bool db_stamp(uint32_t *size, uint32_t *mtime)
{
    const bool found = dir_file_stamp("iTunesDB", size, mtime);
    if (found)
        db_seen = true;
    return found;
}

bool itunesdb_sync_date(struct tm *tm)
{
    uint32_t size, mtime;
    if (!db_stamp(&size, &mtime) || mtime == 0)
        return false;
    const time_t when = mtime;
    gmtime_r(&when, tm);
    return true;
}

static bool read_state_header(const char *file, struct state_header *hdr)
{
    int fd = open(file, O_RDONLY);
    if (fd < 0)
        return false;
    bool ok = read(fd, hdr, sizeof(*hdr)) == sizeof(*hdr)
        && hdr->magic == STATE_MAGIC && hdr->version == STATE_VERSION
        && hdr->count <= COUNT_MAX;
    close(fd);
    return ok;
}

bool itunesdb_changed(void)
{
    uint32_t size, mtime;
    struct state_header hdr;
    if (!db_stamp(&size, &mtime))
        return false;
    return !read_state_header(STATE_FILE, &hdr) || hdr.db_size != size
        || hdr.db_mtime != mtime;
}

bool itunesdb_stamp(uint32_t *size, uint32_t *mtime)
{
    return db_stamp(size, mtime);
}

bool itunesdb_imported_stamp(uint32_t *size, uint32_t *mtime)
{
    struct state_header hdr;
    int fd = open(STATE_FILE, O_RDONLY);
    if (fd < 0 && tagcache_restoring())
        fd = open(STATE_OLD_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    const bool ok = read(fd, &hdr, STATE_STAMP_SIZE) == STATE_STAMP_SIZE
                    && hdr.magic == STATE_MAGIC;
    close(fd);
    if (ok)
    {
        *size = hdr.db_size;
        *mtime = hdr.db_mtime;
    }
    return ok;
}

/* The name given to the iPod in Finder is that of the first playlist, the hidden
   one with the whole library. It's near the middle of a file of 30 MB, reached
   here by a few short reads: at the end of Updating Library, while the disk
   spins (itunesdb_device_name_refresh()), and when it's shown before that.
   Not found, as on an iPod Finder never synced, it isn't looked for again
   until then. */
static char device_name[128];
static bool device_name_read = false;

static bool read_at(int fd, off_t pos, void *buf, size_t size)
{
    /* lseek()'s -1 for a failure would pass for a pos of -1 */
    return pos >= 0 && lseek(fd, pos, SEEK_SET) == pos
           && read(fd, buf, size) == (ssize_t)size;
}

static void read_device_name(void)
{
    unsigned char h[44];
    unsigned char text[2 * (sizeof(device_name) / 3)];
    int fd = open(ITUNESDB_DIR "/iTunesDB", O_RDONLY);

    device_name[0] = '\0';
    if (fd < 0)
        return;

    off_t pos = 0, end;
    if (!read_at(fd, pos, h, 24) || memcmp(h, "mhbd", 4))
        goto done;
    int sections = le32(h + 20);
    end = record_end(pos, h, MH_FILE_END);
    pos = next_record(pos, le32(h + 4), end);

    /* the list of playlists, among mhbd's sections as db_load() counts them */
    for (int i = 0; ; i++)
    {
        if (i >= sections || !read_at(fd, pos, h, 16) || memcmp(h, "mhsd", 4))
            goto done;
        const off_t next = record_end(pos, h, end);
        if (next < 0)
            goto done;
        if (le32(h + 12) == 2)
        {
            end = next;
            break;
        }
        pos = next;
    }
    pos = next_record(pos, le32(h + 4), end);
    if (!read_at(fd, pos, h, 16) || memcmp(h, "mhlp", 4))
        goto done;
    pos = next_record(pos, le32(h + 4), end);

    /* the first of them, if it's the hidden one */
    if (!read_at(fd, pos, h, 44) || memcmp(h, "mhyp", 4) || le32(h + 20) == 0)
        goto done;
    int mhods = le32(h + 12);
    end = record_end(pos, h, end);
    pos = next_record(pos, le32(h + 4), end);

    for (int i = 0; i < mhods; i++)
    {
        if (!read_at(fd, pos, h, 40) || memcmp(h, "mhod", 4))
            goto done;
        const off_t next = record_end(pos, h, end);
        if (next < 0)
            goto done;
        if (le32(h + 12) == 1)
        {
            size_t units = MIN(mhod_string_size(h), sizeof(text)) / 2;
            if (read_at(fd, pos + 40, text, units * 2))
            {
                /* not half of a pair: the decoder would take both */
                if (units > 0 && text[units * 2 - 1] >= 0xd8
                    && text[units * 2 - 1] < 0xe0)
                    units--;
                *utf16LEdecode(text, (unsigned char *)device_name, units) = '\0';
            }
            break;
        }
        pos = next;
    }
done:
    close(fd);
}

const char *itunesdb_device_name(void)
{
    if (!device_name_read)
    {
        read_device_name();
        device_name_read = true;
    }
#ifdef SHANLING_Q2
    return device_name[0] ? device_name : MODEL_NAME;
#else
    return device_name[0] ? device_name : "iPod";
#endif
}

void itunesdb_device_name_refresh(void)
{
    device_name_read = false;
    itunesdb_device_name();
}

bool itunesdb_exists(void)
{
    uint32_t size, mtime;
    return db_stamp(&size, &mtime);
}

/* tracks */

/* What iTunesDB says of the tracks Finder added since the last import, for
   the scan to take instead of each file's tags: reading those took the iPod
   13 ms a song. The records are made as the tracks are read and kept until
   the scan is done. So are those of the tracks whose tags changed in
   iTunesDB alone since the import before, as a program other than Finder
   edits them (iOpenPod by default, gtkpod) and the stock firmware shows:
   the scan compares each with the database and adds it again with them
   where they differ (tagcache.c add_tagcache()). */

#define META_PER_TRACK 256 /* bytes a record takes on average, at most */

/* the strings of a record, in its order, and their mhod types */
enum { META_TITLE, META_ARTIST, META_ALBUM, META_GENRE, META_COMPOSER,
       META_COMMENT, META_ALBUMARTIST, META_GROUPING, META_STRINGS };
static const uint8_t meta_mhods[META_STRINGS] = { 1, 4, 3, 5, 12, 8, 22, 13 };

struct meta_record {
    uint64_t hash;
    uint32_t length;    /* ms */
    uint16_t bitrate;   /* kbit/s */
    uint16_t year;
    uint16_t tracknum;
    uint16_t discnum;
    uint16_t size;      /* with the strings after it, a multiple of 8 */
    uint8_t rating;     /* 0..100 */
    uint8_t advisory;   /* ID3_ADVISORY_* */
    uint32_t playcount;
    uint32_t date;      /* of release, track_date()'s */
    uint32_t added;     /* as tag_dateadded, 0 for none */
    /* then the strings, each ended by a zero, ID3V2_BUF_SIZE in all */
};
/* The digest of each track's tags in iTunesDB as the database has them, by
   path hash, of the last import that went through (itunesdb_import()): an
   import makes records only of the tracks whose digest differs. Written as
   the tracks are read, beside it, and put in its place once the import is
   done, as the database then has them. A track it has no digest of, 0 or
   none, as all of them without the file, is compared at the next import with
   the database in memory (meta.compare_all), all such tracks in one but for
   those a pool of records halved for memory leaves to later imports, a
   track whose digest differs at any import. Without the database in memory,
   as with Load to RAM off, those not known are never compared. */
#define TAGS_FILE       ROCKBOX_DIR "/itunesdb_tags.dat"
#define TAGS_PENDING    ROCKBOX_DIR "/itunesdb_tags_pending.dat"
#define TAGS_MAGIC      0x47544252 /* "RBTG" */
#define TAGS_VERSION    1

struct tags_header {
    uint32_t magic;
    uint32_t version;
    uint32_t db_size;   /* of the iTunesDB they are from */
    uint32_t db_mtime;
    uint32_t count;
    uint32_t unused[3]; /* the entries after it aligned for their hash */
};

struct tags_entry {
    uint64_t hash;
    uint32_t digest;    /* track_digest()'s, 0 for not known */
    uint32_t unused;
};

static struct {
    int handle;
    int count, capacity;
    uint32_t *by_hash;  /* offsets of the records in the pool, by hash */
    char *pool;
    size_t pool_size, pool_used;
    /* while iTunesDB is read: the path hashes of the last import, sorted */
    bool reading;
    int known_handle;
    int known;
    bool full;          /* no room for more records */
    /* and the digests of the import before (TAGS_FILE), sorted by hash */
    bool digesting;     /* the tracks' digests made, for an import's file */
    int tags_handle;
    int tags_count;     /* < 0 for no file */
    int tags_unknown;   /* the tracks known with no digest in it, 0 or none */
    bool tags_unread;   /* a file there, but not read: kept as it is */
    /* a track not known as the database has it, records for those too: the
       scan compares each with the database in memory */
    bool compare_all;
    int retags, retag_room; /* the records of tracks whose digest differs,
                               and how many may be, the new ones' kept */
    bool catch_up;      /* the import a pass before IMPORT_PASS 3 owes */
    int fresh_left;     /* new ones still to come, about: their room kept */
    /* the tracks read not known to the last import, and those known whose
       digest isn't the one it had, recorded or not (songs_compare()) */
    int fresh_seen, differ;
    /* the paths whose song is the last sync's by its dbid, sorted, then
       those another song or none has now (note_moved_songs()), for the scan
       to give a file's statistics only to the same song */
    int songs_handle;
    int songs_same, songs_other;
} meta;

/* the bytes of the table before the pool: a multiple of 8, so that the
   records, which start with a uint64_t, are aligned as far as the allocation
   is (on the host and the simulator; buflib gives the iPod 4, where ARMv4
   reads a uint64_t as two words) */
static size_t meta_table_size(int count)
{
    return ALIGN_UP(count * sizeof(uint32_t), 8);
}

void itunesdb_forget_metadata(void)
{
    if (meta.handle > 0)
    {
        core_unpin(meta.handle);
        core_free(meta.handle);
    }
    if (meta.known_handle > 0)
    {
        core_unpin(meta.known_handle);
        core_free(meta.known_handle);
    }
    if (meta.tags_handle > 0)
    {
        core_unpin(meta.tags_handle);
        core_free(meta.tags_handle);
    }
    if (meta.songs_handle > 0)
        core_free(meta.songs_handle);
    memset(&meta, 0, sizeof(meta));
}

static int cmp_u64(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

/* the UI let run once a tick while a table is sorted, as by
   qsort_yielding() */
static void sort_yield(void)
{
    static long tick;
    if (current_tick != tick)
    {
        tick = current_tick;
        yield();
    }
}

/* Path hashes and the tables of tracks by them, sorted in linear time
   (radix_sort.h). Values come out as qsort() orders them, equal ones
   too; a table of indexes or entries, only when its keys are distinct. */
#define KEY_SELF(e) (e)
RADIX_SORT(sort_u64, uint64_t, KEY_SELF, sort_yield)

static int cmp_meta(const void *a, const void *b)
{
    uint64_t x = ((struct meta_record *)(meta.pool + *(const uint32_t *)a))->hash;
    uint64_t y = ((struct meta_record *)(meta.pool + *(const uint32_t *)b))->hash;
    return (x > y) - (x < y);
}

/* the path hashes of the last import, sorted; their count, 0 for none */
static int load_known_hashes(int *handle)
{
    struct state_header hdr;
    *handle = 0;
    if (!read_state_header(STATE_FILE, &hdr) || hdr.count == 0)
        return 0;
    int fd = open(STATE_FILE, O_RDONLY);
    if (fd < 0)
        return 0;
    /* with a block behind the hashes to read into, given back after */
    size_t block = READ_BLOCK;
    *handle = db_alloc_spare(hdr.count * sizeof(uint64_t) + block);
    if (*handle <= 0)
    {
        block = 0;
        *handle = db_alloc(hdr.count * sizeof(uint64_t));
    }
    if (*handle <= 0)
    {
        *handle = 0;
        close(fd);
        return -1;
    }
    core_pin(*handle);
    uint64_t *hashes = core_get_data(*handle);
    struct state_entry small[64];
    struct state_entry *chunk = block ? (struct state_entry *)(hashes + hdr.count)
                                      : small;
    const size_t per = block ? block / sizeof(*chunk) : ARRAYLEN(small);
    uint32_t n = 0;
    lseek(fd, sizeof(hdr), SEEK_SET);
    while (n < hdr.count)
    {
        size_t want = MIN(hdr.count - n, per);
        if (read(fd, chunk, want * sizeof(chunk[0]))
            != (ssize_t)(want * sizeof(chunk[0])))
            break;
        for (size_t i = 0; i < want; i++)
            hashes[n++] = chunk[i].hash;
    }
    close(fd);
    if (block)
    {
        core_unpin(*handle);
        core_shrink(*handle, hashes, hdr.count * sizeof(uint64_t));
        core_pin(*handle);
        hashes = core_get_data(*handle);
    }
    sort_u64(hashes, n);
    return n;
}

static bool known_hash(const uint64_t *hashes, int count, uint64_t hash)
{
    int lo = 0, hi = count - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        if (hashes[mid] == hash)
            return true;
        if (hashes[mid] < hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return false;
}

/* The import's file in place of the last one's, a cut having come between
   the two in tags_promote(): only if that import went through, as the state
   it wrote says */
static void tags_recover(void)
{
    struct tags_header pending;
    struct state_header state;
    if (file_exists(TAGS_FILE) || !read_state_header(STATE_FILE, &state))
        return;
    const int fd = open(TAGS_PENDING, O_RDONLY);
    if (fd < 0)
        return;
    const bool ok = read(fd, &pending, sizeof(pending)) == sizeof(pending)
        && pending.magic == TAGS_MAGIC && pending.version == TAGS_VERSION
        && pending.db_size == state.db_size
        && pending.db_mtime == state.db_mtime;
    close(fd);
    if (ok)
        rename(TAGS_PENDING, TAGS_FILE);
}

/* the digests of the last import (TAGS_FILE) into memory, sorted by hash:
   their count, -1 for none to go by; *unread when the file is there and
   whole but couldn't be read into memory */
static int load_tags(int *handle, bool *unread)
{
    struct tags_header hdr;
    *handle = 0;
    *unread = false;
    tags_recover();
    const int fd = open(TAGS_FILE, O_RDONLY);
    if (fd < 0)
        return -1;
    const size_t size = ffilesize(fd);
    bool ok = read(fd, &hdr, sizeof(hdr)) == sizeof(hdr)
        && hdr.magic == TAGS_MAGIC && hdr.version == TAGS_VERSION
        && hdr.count <= COUNT_MAX
        && size == sizeof(hdr) + hdr.count * sizeof(struct tags_entry);
    if (ok && hdr.count > 0)
    {
        *handle = db_alloc(hdr.count * sizeof(struct tags_entry));
        ok = *handle > 0;
        if (ok)
        {
            core_pin(*handle);
            const ssize_t bytes = hdr.count * sizeof(struct tags_entry);
            ok = read(fd, core_get_data(*handle), bytes) == bytes;
        }
        *unread = !ok;
    }
    close(fd);
    if (!ok)
    {
        if (*handle > 0)
        {
            core_unpin(*handle);
            core_free(*handle);
        }
        *handle = 0;
        return -1;
    }
    return hdr.count;
}

/* the tracks of the last import (meta.known's hashes) the digests don't
   know, 0 or none: both sorted by hash */
static int tags_unknown(void)
{
    if (meta.known <= 0)
        return 0;
    if (meta.tags_handle <= 0)
        return meta.known;
    const uint64_t *known = core_get_data(meta.known_handle);
    const struct tags_entry *e = core_get_data(meta.tags_handle);
    int unknown = 0, j = 0;
    for (int i = 0; i < meta.known; i++)
    {
        while (j < meta.tags_count && e[j].hash < known[i])
            j++;
        if (j == meta.tags_count || e[j].hash != known[i] || !e[j].digest)
            unknown++;
    }
    return unknown;
}

/* the digest the last import had for the track, 0 for none */
static uint32_t old_digest(uint64_t hash)
{
    if (meta.tags_handle <= 0)
        return 0;
    const struct tags_entry *e = core_get_data(meta.tags_handle);
    int lo = 0, hi = meta.tags_count - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (e[mid].hash == hash)
            return e[mid].digest;
        if (e[mid].hash < hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return 0;
}

/* The tags of a track that a record has, as iTunesDB has them: its strings'
   mhods (meta_mhods[], at 0 for none) hashed as they are, and its track and
   disc numbers; and its explicit mark (mhit+0x92), which changes the digest
   only of a track that has it, so that the others' stayed as an older
   firmware made them. Never 0. A change it can't see, as one past a
   string's first 1024 bytes, is past what a record takes too. */
static uint32_t track_digest(const off_t *tags_at, uint32_t tracknum,
                             uint32_t discnum, const uint32_t *hashed,
                             bool explicit)
{
    uint32_t words[META_STRINGS + 2];
    for (int k = 0; k < META_STRINGS; k++)
    {
        /* the album's, the artist's and the album artist's as read_track()
           hashed them, of the same mhods */
        if (k == META_ALBUM || k == META_ARTIST || k == META_ALBUMARTIST)
            words[k] = hashed[k];
        else
            words[k] = tags_at[k] ? mhod_hash(tags_at[k]) : 0;
    }
    words[META_STRINGS] = MIN(tracknum, 0xffff);
    words[META_STRINGS + 1] = MIN(discnum, 0xffff);
    /* FNV-1a over their bytes */
    uint32_t digest = 0x811c9dc5;
    for (size_t i = 0; i < ARRAYLEN(words); i++)
    {
        for (int b = 0; b < 32; b += 8)
            digest = (digest ^ ((words[i] >> b) & 0xff)) * 0x01000193;
    }
    if (explicit)
        digest = (digest ^ 'E') * 0x01000193;
    return digest ? digest : 1;
}

/* the record of a track into the pool, false when it doesn't fit; its mhit
   ends at end */
static bool add_metadata(const struct track *t, off_t end)
{
    static char strings[ID3V2_BUF_SIZE];
    off_t mhods_at[META_STRINGS] = { 0 };
    struct meta_record r;
    memset(&r, 0, sizeof(r));

    const unsigned char *p = db_record(t->pos, "mhit", 0x9c);
    if (!p)
        return true;
    uint32_t header_len = le32(p + 4);
    int mhods = le32(p + 12);
    r.hash = t->st.hash;
    r.playcount = t->st.playcount;
    r.rating = t->st.rating;
    r.length = le32(p + 40);
    r.tracknum = MIN(le32(p + 44), 0xffff);
    r.year = MIN(le32(p + 52), 0xffff);
    r.bitrate = MIN(le32(p + 56), 0xffff);
    r.discnum = MIN(le32(p + 92), 0xffff);
    /* a byte: the next one is another field (purchased AAC) */
    r.advisory = id3_advisory_of(p[ITUNESDB_ADVISORY_AT]);
    if (header_len >= 0x90)
    {
        r.date = track_date(r.year, le32(p + 0x8c));
        /* a Mac time, as the last play's at 0x58 */
        const uint32_t added = le32(p + 0x68);
        r.added = added > MAC_EPOCH_OFFSET ? added - MAC_EPOCH_OFFSET : 0;
    }
    if (!r.year)
        r.year = r.date / 10000;

    off_t child = next_record(t->pos, header_len, end);
    for (int i = 0; i < mhods; i++)
    {
        p = db_record(child, "mhod", 16);
        const off_t next = p ? record_end(child, p, end) : -1;
        if (next < 0)
            break;
        const uint32_t type = le32(p + 12);
        for (int k = 0; k < META_STRINGS; k++)
        {
            if (meta_mhods[k] == type)
                mhods_at[k] = child;
        }
        child = next;
    }

    size_t used = 0;
    for (int k = 0; k < META_STRINGS; k++)
    {
        size_t room = MIN(sizeof(strings) - used - (META_STRINGS - k),
                          ID3V2_MAX_ITEM_SIZE);
        strings[used] = '\0';
        if (mhods_at[k] && room > 1)
            mhod_string(mhods_at[k], strings + used, room);
        used += strlen(strings + used) + 1;
    }

    r.size = ALIGN_UP(sizeof(r) + used, 8);
    if (meta.pool_used + r.size > meta.pool_size)
        return false;
    memcpy(meta.pool + meta.pool_used, &r, sizeof(r));
    memcpy(meta.pool + meta.pool_used + sizeof(r), strings, used);
    meta.by_hash[meta.count++] = meta.pool_used;
    meta.pool_used += r.size;
    return true;
}

static uint32_t imported_pass(void);

/* before iTunesDB is read for an import */
static void metadata_begin(void)
{
    itunesdb_forget_metadata();
    meta.known = load_known_hashes(&meta.known_handle);
    meta.reading = meta.known >= 0;
    meta.digesting = meta.reading;
    meta.tags_count = load_tags(&meta.tags_handle, &meta.tags_unread);
    meta.tags_unknown = tags_unknown();
    /* the scan that follows finds the database's tags in memory, as after
       a sync over USB; at boot it is loaded after the scan, and a track not
       known waits for such an import, the disk read for each too slow */
#ifdef HAVE_TC_RAMCACHE
    meta.compare_all = tagcache_is_in_ram();
#endif
    meta.catch_up = imported_pass() < 3;
}

/* once the number of tracks is known: room for the records of all of them,
   less if there isn't enough memory, until metadata_end() gives back what
   the new ones didn't take */
static void metadata_room(int tracks)
{
    if (!meta.reading)
        return;
    const int fresh = MIN(MAX(tracks - meta.known, 0), tracks);
    /* the new ones and as many replaced, or all when none are known; the
       rest are read from the files. All of them too for a comparison of
       every track, as without the digests of the import before */
    int count = MIN(tracks, fresh * 2 + 256);
    /* and those the digests don't know, all compared at once */
    if (meta.compare_all)
        count = MIN(tracks, count + meta.tags_unknown);
    /* all of them, once, for the import that catches up on the explicit
       marks of a firmware before (IMPORT_PASS 3): the records only of those
       whose digest changed, the explicit ones, but as many as they are */
    if (meta.catch_up)
        count = tracks;
    /* those whose tags changed, after the new ones' room */
    meta.retag_room = count - fresh;
    meta.fresh_left = fresh;
    size_t pool = count * META_PER_TRACK;
    while (1)
    {
        meta.handle = db_alloc_spare(meta_table_size(count) + pool);
        if (meta.handle > 0 || pool < 64*1024)
            break;
        pool /= 2;
    }
    if (meta.handle <= 0)
    {
        meta.handle = 0;
        meta.reading = false;
        return;
    }
    core_pin(meta.handle);
    meta.by_hash = core_get_data(meta.handle);
    meta.pool = (char *)meta.by_hash + meta_table_size(count);
    meta.pool_size = pool;
    meta.capacity = count;
}

/* A track just read, its mhit, which ends at end, still in the cache, and
   t->digest that of its tags now, explicit its mark: a record of it if it's
   new, or if its tags changed since the last import or aren't known as the
   database has them; t->digest then what the database will have after this
   import's scan: the old one, or 0, for one with no record */
static void new_track_metadata(struct track *t, off_t end, bool explicit)
{
    if (!meta.digesting)
        return;
    const uint64_t *hashes = meta.known_handle > 0 ?
                             core_get_data(meta.known_handle) : NULL;
    const bool known = known_hash(hashes, meta.known, t->st.hash);
    const uint32_t old = known ? old_digest(t->st.hash) : 0;
    if (known && old == t->digest)
        return; /* the database has its tags as they are */
    if (known)
        meta.differ++;
    else
        meta.fresh_seen++;
    /* a known one whose tags in the database aren't known waits for the
       database in memory, each compared from the disk too slow; but not an
       explicit one at the import that catches up on the marks (catch_up),
       which are few: marked at once */
    bool record = meta.reading && !meta.full && meta.handle > 0
                  && (!known || old || meta.compare_all
                      || (meta.catch_up && explicit));
    /* not in the room of the new ones still to come, which would be read
       from their files: the next import's */
    if (record && known
        && (meta.retags >= meta.retag_room
            || meta.pool_used + (size_t)(meta.fresh_left + 1) * META_PER_TRACK
               > meta.pool_size))
        record = false;
    else if (record && (meta.count >= meta.capacity
                        || !add_metadata(t, end)))
    {
        /* no more new ones either; a known one leaves them the rest */
        if (!known)
            meta.full = true;
        record = false;
    }
    if (!known && meta.fresh_left > 0)
        meta.fresh_left--;
    if (!record)
        t->digest = old; /* a new one read from its file: not known */
    else if (known)
        meta.retags++;
}

/* after iTunesDB was read */
static void metadata_end(void)
{
    if (meta.known_handle > 0)
    {
        core_unpin(meta.known_handle);
        core_free(meta.known_handle);
    }
    meta.known_handle = 0;
    if (meta.tags_handle > 0)
    {
        core_unpin(meta.tags_handle);
        core_free(meta.tags_handle);
    }
    meta.tags_handle = 0;
    meta.reading = false;
    meta.digesting = false;
    if (meta.handle <= 0)
        return;
    if (meta.count == 0)
    {
        itunesdb_forget_metadata();
        return;
    }
    qsort(meta.by_hash, meta.count, sizeof(uint32_t), cmp_meta);
    core_unpin(meta.handle);
    core_shrink(meta.handle, meta.by_hash,
                meta_table_size(meta.capacity) + meta.pool_used);
    core_pin(meta.handle);
    meta.by_hash = core_get_data(meta.handle);
    meta.pool = (char *)meta.by_hash + meta_table_size(meta.capacity);
    meta.pool_size = meta.pool_used;
}

/* What the scan after a sync's reading has to do with iTunesDB's songs:
   NULL when nothing, iTunesDB listing by path the songs the last import that
   went through had, each with the digest it had; else why it has. Of the
   reading just done, and of none until a sync's (itunesdb_songs_changed()).
   With the sum of their paths' hashes, for any whole reading of a sync. */
static const char *sync_songs_changed = "no sync read";
static uint64_t sync_songs_sum;
static bool sync_songs_summed;

/* before metadata_end(), with the tracks read and sorted by hash */
static const char *songs_compare(bool loaded)
{
    sync_songs_summed = false;
    if (!loaded || !db.complete)
        return "iTunesDB not read whole";
    /* the distinct paths, in the order of their hashes: a path twice, as in
       a damaged iTunesDB, once */
    uint64_t sum = 0xcbf29ce484222325ull;
    int paths = 0;
    for (int i = 0; i < db.count; i++)
    {
        const uint64_t h = db.tracks[db.by_hash[i]].st.hash;
        if (!h || (i > 0 && db.tracks[db.by_hash[i - 1]].st.hash == h))
            continue;
        paths++;
        for (int b = 0; b < 64; b += 8)
            sum = (sum ^ ((h >> b) & 0xff)) * 0x100000001b3ull;
    }
    sync_songs_sum = sum ^ (uint64_t)paths;
    sync_songs_summed = true;
    if (!meta.digesting || meta.known <= 0)
        return "the last import's songs not known";
    if (meta.tags_count < 0 || meta.tags_unread)
        return "the last import's tags not known";
    if (meta.catch_up)
        return "explicit marks to take in";
    if (meta.fresh_seen > 0)
        return "songs new to the last import";
    if (meta.differ > 0 || meta.count > 0)
        return "songs' tags changed or not known";
    /* none new: the same songs, if as many */
    const uint64_t *known = core_get_data(meta.known_handle);
    int was = 0;
    for (int i = 0; i < meta.known; i++)
    {
        if (known[i] && (i == 0 || known[i] != known[i - 1]))
            was++;
    }
    return was == paths ? NULL : "songs gone";
}

const char *itunesdb_songs_changed(void)
{
    return sync_songs_changed;
}

bool itunesdb_songs_sum(uint64_t *sum)
{
    *sum = sync_songs_summed ? sync_songs_sum : 0;
    return sync_songs_summed;
}

/* the record of the file of this path hash, NULL for none */
static const struct meta_record *find_record(uint64_t hash)
{
    if (meta.count == 0)
        return NULL;
    int lo = 0, hi = meta.count - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        const struct meta_record *m =
            (const struct meta_record *)(meta.pool + meta.by_hash[mid]);
        if (m->hash == hash)
            return m;
        if (m->hash < hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

bool itunesdb_has_record(uint64_t hash)
{
    return find_record(hash) != NULL;
}

bool itunesdb_get_metadata(uint64_t hash, struct mp3entry *id3,
                           struct tagcache_runtime *rt, long *date,
                           long *added)
{
    const struct meta_record *r = find_record(hash);
    if (!r)
        return false;

    memset(id3, 0, sizeof(*id3));
    const char *src = (const char *)(r + 1);
    size_t size = r->size - sizeof(*r);
    memcpy(id3->id3v2buf, src, MIN(size, sizeof(id3->id3v2buf)));
    char **tags[META_STRINGS] = {
        &id3->title, &id3->artist, &id3->album, &id3->genre_string,
        &id3->composer, &id3->comment, &id3->albumartist, &id3->grouping
    };
    char *c = id3->id3v2buf;
    for (int k = 0; k < META_STRINGS; k++)
    {
        *tags[k] = *c ? c : NULL;
        c += strlen(c) + 1;
    }
    id3->length = r->length;
    id3->bitrate = r->bitrate;
    id3->year = r->year;
    id3->tracknum = r->tracknum;
    id3->discnum = r->discnum;
    id3->advisory = r->advisory;
    /* the counts as itunesdb_import() would set them right after; its pass
       gives the last play (take_lastplayed()) */
    rt->playcount = r->playcount;
    rt->rating = r->rating / 10;
    rt->lastplayed = 0;
    *date = r->date;
    *added = r->added;
    return true;
}

/* Finder's Sort fields (tagcache.h), from each track as it's read for an
   import: a pair for each of its names whose Sort field sorts it otherwise,
   as it comes. The songs of an album come together, and the pairs they share
   go once, by the last few remembered; a pair written twice anyway is taken
   once by the commit. The Sort mhods, each with the one of the name it's
   of. */
enum { SORT_ARTIST, SORT_ALBUMARTIST, SORT_ALBUM, SORT_TITLE, SORT_COMPOSER,
       SORTS };
static const uint8_t sort_mhods[SORTS] = { 23, 29, 28, 27, 30 };
static const uint8_t sorted_mhods[SORTS] = { 4, 22, 3, 1, 12 };
#define SORT_RECENT 16

static struct {
    bool writing;   /* into out, with the tracks read */
    struct tagcache_sort_header hdr;
    uint32_t recent[SORT_RECENT]; /* hashes of the last pairs written */
    int next;
} sorts;

static void track_sort_fields(const off_t *name_at, const off_t *sort_at);

/* The notes of Now Playing: a podcast's or an audiobook's description, and
   a song's Comments, which Album Notes shows. A header, the texts as UTF-8,
   NOTES_MAX bytes each at most, then an index by path hash. None kept in
   memory. Version 2 has the songs' Comments too: one of 1 is made again by
   the boot's import (itunesdb_load_tracks()). */
#define NOTES_FILE      ROCKBOX_DIR "/itunesdb_notes.dat"
#define NOTES_MAGIC     0x4e494252 /* "RBIN" */
#define NOTES_VERSION   2
#define NOTES_MAX       ITUNESDB_NOTES_MAX

struct notes_header {
    uint32_t magic;
    uint32_t version;
    uint32_t count;
    uint32_t db_size;   /* of the iTunesDB they are from */
    uint32_t db_mtime;
    uint32_t index;     /* where the entries are, after the texts */
};

struct notes_entry {
    uint64_t hash;
    uint32_t offset;    /* of its text in the file */
    uint32_t length;
};

static struct {
    struct fw w;        /* through the room, if there is one */
    uint32_t end;       /* of the file so far */
    unsigned char *room; /* lent, while the file is written */
    bool ok;
} notes_out = { .w.fd = -1 };

static unsigned char *notes_room(size_t *size);
static void notes_room_done(void);

/* Through the room, each block of it filled to its end: a sector at a time
   was a command to the disk for each */
static void notes_write(const void *data, size_t len)
{
    if (notes_out.ok)
        notes_out.ok = fw_put(&notes_out.w, data, len);
}

static void notes_begin(void)
{
    const struct notes_header blank = { 0 };
    size_t size = 0;
    notes_out.end = sizeof(blank);
    notes_out.room = notes_room(&size);
    notes_out.ok = fw_open(&notes_out.w, NOTES_FILE, FW_KEEP, notes_out.room,
                           size);
    if (!notes_out.ok && notes_out.room)
    {
        notes_room_done();
        notes_out.room = NULL;
    }
    notes_write(&blank, sizeof(blank));
}

/* The string of the mhod at pos, 0 for none, to the file as UTF-8: where the
   file ends after it. A nil in it would end the text shown: a space. */
static uint32_t notes_put(off_t pos)
{
    const unsigned char *p = pos && notes_out.ok ? db_record(pos, "mhod", 40)
                                                 : NULL;
    if (!p)
        return notes_out.end;
    uint32_t units = mhod_string_size(p) / 2;
    off_t at = pos + 40;
    size_t total = 0;
    bool whole = false;
    while (units > 0 && !whole && notes_out.ok)
    {
        unsigned char buf[512];
        size_t used = 0;
        const uint32_t n = MIN(units, 160);
        uint32_t i = 0;
        p = db_get(at, n * 2);
        if (!p)
            break;
        while (i < n)
        {
            unsigned long c = p[2 * i] | p[2 * i + 1] << 8;
            uint32_t took = 1;
            if (c >= 0xd800 && c < 0xdc00)
            {
                /* a pair, whose other half may be in the next read */
                if (i + 1 >= n)
                {
                    if (n == units)
                        i = n; /* cut off by the string's end: left out */
                    break;
                }
                const unsigned long low = p[2 * i + 2] | p[2 * i + 3] << 8;
                const bool pair = low >= 0xdc00 && low < 0xe000;
                c = pair ? 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00)
                         : 0xfffd;
                took = pair ? 2 : 1;
            }
            else if (c >= 0xdc00 && c < 0xe000)
                c = 0xfffd; /* a second half without its first */
            if (!c)
                c = ' ';
            const size_t len = utf8encode(c, buf + used) - (buf + used);
            if (total + used + len > NOTES_MAX)
            {
                whole = true;
                break;
            }
            used += len;
            i += took;
        }
        /* a lone first half before more of the string: read on from it */
        if (i == 0 && !whole)
            i = 1;
        if (used)
            notes_write(buf, used);
        total += used;
        units -= i;
        at += 2 * i;
    }
    notes_out.end += total;
    return notes_out.end;
}

/* The index and the header, and the file takes its name: or none of it. An
   old file stays until then, and after a failure, when the next boot reads
   again (itunesdb_notes_ready()); without iTunesDB there is none. */
static void notes_end(bool loaded)
{
    bool ok = loaded && notes_out.ok;
    struct notes_header hdr = {
        NOTES_MAGIC, NOTES_VERSION, 0, db_size, db_mtime, notes_out.end
    };
    struct notes_entry batch[32];
    int filled = 0;
    for (int i = 0; ok && i <= db.count; i++)
    {
        if (i < db.count)
        {
            const uint32_t k = db.by_hash[i];
            const struct track *t = &db.tracks[k];
            const uint32_t start = k ? db.tracks[k - 1].notes_end : sizeof(hdr);
            if (!t->path || t->notes_end <= start)
                continue;
            batch[filled++] = (struct notes_entry){
                t->st.hash, start, t->notes_end - start
            };
            hdr.count++;
        }
        if (filled == (int)ARRAYLEN(batch) || (i == db.count && filled))
        {
            notes_write(batch, filled * sizeof(batch[0]));
            ok = notes_out.ok;
            filled = 0;
        }
    }
    if (notes_out.w.fd >= 0)
    {
        ok = ok && notes_out.ok && fw_seek(&notes_out.w, 0)
             && fw_put(&notes_out.w, &hdr, sizeof(hdr));
        fw_close(&notes_out.w, ok);
    }
    if (notes_out.room)
        notes_room_done();
    notes_out.room = NULL;
    if (!loaded && !itunesdb_exists())
        remove(NOTES_FILE);
}

bool itunesdb_notes_ready(void)
{
    uint32_t size, mtime;
    if (!db_stamp(&size, &mtime))
        return true;
    struct notes_header hdr;
    const int fd = open(NOTES_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    const bool ready = read(fd, &hdr, sizeof(hdr)) == sizeof(hdr)
        && hdr.magic == NOTES_MAGIC && hdr.version == NOTES_VERSION
        && hdr.db_size == size && hdr.db_mtime == mtime;
    close(fd);
    return ready;
}

/* The entry of hash in the index, searched in windows read into room, the
   first where its hash would be if they were spread evenly: for a library's
   worth of notes, one read */
static bool notes_find(int fd, const struct notes_header *hdr, uint64_t hash,
                       struct notes_entry *found, void *room, size_t size)
{
    const int per = size / sizeof(*found);
    int lo = 0, hi = (int)hdr->count - 1;
    int at = (int)(((hash >> 32) * (uint64_t)hdr->count) >> 32);
    while (lo <= hi && per > 0)
    {
        const int first = MAX(lo, MIN(at - per / 2, hi - per + 1));
        const int n = MIN(per, hi - first + 1);
        const off_t pos = hdr->index + (off_t)first * sizeof(*found);
        const ssize_t bytes = n * sizeof(*found);
        if (lseek(fd, pos, SEEK_SET) != pos || read(fd, room, bytes) != bytes)
            return false;
        int low = 0, high = n - 1;
        while (low <= high)
        {
            const int mid = (low + high) / 2;
            memcpy(found, (const char *)room + mid * sizeof(*found),
                   sizeof(*found));
            if (found->hash == hash)
                return true;
            if (found->hash < hash)
                low = mid + 1;
            else
                high = mid - 1;
        }
        /* before the window, after it, or in it and not there */
        if (low == 0)
            hi = first - 1;
        else if (low == n)
            lo = first + n;
        else
            return false;
        at = (lo + hi) / 2;
    }
    return false;
}

int itunesdb_read_notes(const char *path, char *buf, size_t size)
{
    struct notes_header hdr;
    struct notes_entry entry;
    int len = 0;
    const int fd = open(NOTES_FILE, O_RDONLY);
    if (fd < 0)
        return 0;
    if (read(fd, &hdr, sizeof(hdr)) == sizeof(hdr) && hdr.magic == NOTES_MAGIC
        && hdr.version == NOTES_VERSION && hdr.count <= COUNT_MAX
        && notes_find(fd, &hdr, itunesdb_path_hash(path), &entry, buf, size)
        && lseek(fd, entry.offset, SEEK_SET) == (off_t)entry.offset)
        len = read(fd, buf, MIN(entry.length, size));
    close(fd);
    return MAX(len, 0);
}

/* the track at pos read, its mhit ending at end; where its notes are in
   iTunesDB, an episode's or a book's description or else its subtitle, a
   song's Comments, 0 for none */
/* an import reads iTunesDB: the tracks' copyrights to their file */
static bool copyrights_writing;

/* iTunesDB's cache, and the tracks' tables and paths, pinned while loaded */
static int cache_handle, table_handle, pool_handle;

/* the room the pool keeps behind the paths for a playlist's tracks
   (items_room()): one as long as iTunesDB's list */
static size_t items_bytes(void)
{
    return ((size_t)db.capacity + 1) * sizeof(uint32_t);
}

/* The paths' pool, too small for a path of len bytes: in a larger one, with
   room for the tracks still to come at the most a path has taken on average
   or this one does, an eighth more, and items_bytes() behind them. False
   with no memory for it, the old one kept. */
static bool pool_grow(size_t len)
{
    const size_t before = MAX(db.count - 1, 1);
    const size_t per = MAX((db.pool_used + before - 1) / before, len);
    const size_t left = MAX(db.capacity - db.count, 0) + 1;
    const size_t size = db.pool_used + left * per + left * per / 8
                        + items_bytes();
    const int handle = db_alloc(size);
    if (handle <= 0)
    {
        db.pool_short = true;
        return false;
    }
    core_pin(handle);
    char *pool = core_get_data(handle);
    memcpy(pool, db.pool, db.pool_used);
    core_unpin(pool_handle);
    core_free(pool_handle);
    pool_handle = handle;
    db.pool = pool;
    db.pool_size = size;
    return true;
}

/* the playlists written: the room after the paths given back */
static void pool_trim(void)
{
    if (pool_handle > 0 && core_shrink(pool_handle, db.pool, db.pool_used))
        db.pool_size = db.pool_used;
}

static off_t read_track(off_t pos, off_t end, struct track *track)
{
    char path[MAX_PATH];
    /* the whole record in the cache at once, its strings and the notes and
       tags read after it (notes_put(), add_metadata()) with it: read from
       its start, rather than again for a part past the cache's end and back
       for one before its start */
    if (end - pos <= CACHE_SIZE - READ_ALIGN)
        db_get(pos, end - pos);
    const unsigned char *p = db_record(pos, "mhit", 12);
    memset(track, 0, sizeof(*track));
    track->pos = pos;
    if (!p)
        return 0;
    uint32_t header_len = le32(p + 4);
    p = db_get(pos, MIN(header_len, 356));
    if (!p || header_len < 0x9c)
        return 0;
    int mhods = le32(p + 12);
    /* for its digest, the record's numbers in it, and its explicit mark: a
       byte, 1 or 4 (iTunes' older value) explicit, 2 clean; the next byte is
       another field (purchased AAC), which a 16-bit read would take in */
    const uint32_t tracknum = le32(p + 44), discnum = le32(p + 92);
    const bool explicit =
        id3_advisory_of(p[ITUNESDB_ADVISORY_AT]) == ID3_ADVISORY_EXPLICIT;
    track->id = le32(p + 16);
    track->st.rating = p[31];
    track->sound_check = le32(p + 76);
    track->st.playcount = le32(p + 80);
    track->lastplayed = le32(p + 0x58);
    const uint32_t added = le32(p + 0x68);
    track->added = added > MAC_EPOCH_OFFSET ? added - MAC_EPOCH_OFFSET : 0;
    track->released = track_released(p);
    uint32_t media = 0;
    if (header_len >= 212)
    {
        media = le32(p + 208);
        /* its low byte, which has the video kinds: the ones above it, such
           as ringtones and voice memos, are sound */
        track->st.media = media & 0xff;
        /* a book's too: Play Counts gives them back as they are */
        if (media & (MEDIA_PODCAST | MEDIA_AUDIOBOOK))
        {
            track->st.played = p[0xb2];
            track->bookmark = le32(p + 0x6c);
        }
    }
    /* The stock firmware remembers the place and leaves the track out of
       Shuffle Songs where iTunes says to, as it does for podcasts and
       audiobooks; those always are, in case Finder leaves it to the media
       type */
    bool spoken = media & (MEDIA_PODCAST | MEDIA_AUDIOBOOK);
    if ((header_len > 166 && p[166]) || spoken)
        track->st.flags |= ITUNESDB_REMEMBERS_PLACE;
    if ((header_len > 165 && p[165]) || spoken)
        track->st.flags |= ITUNESDB_SKIP_SHUFFLE;
    if (media & MEDIA_AUDIOBOOK)
        track->st.flags |= ITUNESDB_AUDIOBOOK;
    else if (media & MEDIA_PODCAST)
        track->st.flags |= ITUNESDB_PODCAST;
    if (p[30])
        track->st.flags |= ITUNESDB_COMPILATION;
    track->dbid = le32(p + 0x70) | (uint64_t)le32(p + 0x74) << 32;
    if (header_len >= 356 && le32(p + 352))
        track->art = le32(p + 352);
    else if (p[0x7c] | p[0x7d] << 8)
        /* a cover, but no image id: the image in ArtworkDB names the track
           by its dbid instead. So before iTunes 7's longer record, as
           iOpenPod writes them for an iPod whose database is that old, and
           in iTunes' long records for the iPod Photo, the id left 0 */
        track->art = ART_BY_SONG;

    /* the album, by its name and the album's artist, or the track's where
       none is given, for the covers of Cover Flow: as UTF-16, unread */
    uint32_t album = 0, album_artist = 0, artist = 0;
    off_t name_at[SORTS] = { 0 }, sort_at[SORTS] = { 0 };
    bool sorted = false;
    off_t notes_at = 0, subtitle_at = 0, copyright_at = 0;
    /* the strings a record has, the last of each type as add_metadata()
       takes them */
    off_t tags_at[META_STRINGS] = { 0 };
    off_t child = next_record(pos, header_len, end);
    for (int i = 0; i < mhods; i++)
    {
        p = db_record(child, "mhod", 16);
        const off_t next = p ? record_end(child, p, end) : -1;
        if (next < 0)
            break;
        const uint32_t type = le32(p + 12);
        for (int k = 0; meta.digesting && k < META_STRINGS; k++)
        {
            if (type == meta_mhods[k])
                tags_at[k] = child;
        }
        for (int k = 0; sorts.writing && k < SORTS; k++)
        {
            if (type == sorted_mhods[k])
                name_at[k] = child;
            else if (type == sort_mhods[k])
            {
                sort_at[k] = child;
                sorted = true;
            }
        }
        if (type == 3 || type == 4 || type == 22)
        {
            uint32_t h = mhod_hash(child);
            *(type == 3 ? &album : type == 4 ? &artist : &album_artist) = h;
        }
        else if (spoken && (type == 14 || type == 18) && mhod_filled(child))
            *(type == 14 ? &notes_at : &subtitle_at) = child;
        /* a song's Comments, for Album Notes: the whole of it, as the
           import's records of its tags keep 500 bytes (add_metadata()) */
        else if (!spoken && type == 8 && mhod_filled(child))
            notes_at = child;
        else if (type == 39 && copyrights_writing)
            copyright_at = child;
        else if (type == 2 && !track->path)
        {
            /* one cut short, or with no room left for it, would name no
               file, or another's: the track is left without, and iTunesDB
               isn't taken as read whole (read_tracks()) */
            bool whole = false;
            const size_t len = mhod_text(child, path, sizeof(path), &whole)
                               && whole ? strlen(path) + 1 : 0;
            if (len > 0 && db.pool_used + len > db.pool_size)
                pool_grow(len);
            if (len > 0 && db.pool_used + len <= db.pool_size)
            {
                /* ":iPod_Control:Music:F07:CWZV.m4a" */
                for (char *c = path; *c; c++)
                    if (*c == ':')
                        *c = '/';
                track->path = db.pool_used;
                memcpy(db.pool + db.pool_used, path, len);
                db.pool_used += len;
                track->st.hash = itunesdb_path_hash(path);
            }
            else
                db.paths_lost = true;
        }
        child = next;
    }
    if (album)
        track->album = (album * 31 + (album_artist ? album_artist : artist))
                       | 1;
    if (album_artist && (track->st.flags & ITUNESDB_COMPILATION))
        track->st.flags |= TRACK_ALBUMARTIST;
    if (track->st.hash)
    {
        if (meta.digesting)
        {
            uint32_t hashed[META_STRINGS];
            hashed[META_ALBUM] = album;
            hashed[META_ARTIST] = artist;
            hashed[META_ALBUMARTIST] = album_artist;
            track->digest = track_digest(tags_at, tracknum, discnum, hashed,
                                         explicit);
        }
        new_track_metadata(track, end, explicit);
        if (copyright_at)
        {
            static char text[ALBUM_COPYRIGHT_MAX];
            if (mhod_text(copyright_at, text, sizeof(text), NULL))
                track->copyright = album_copyright_finder_text(text);
        }
    }
    if (sorted)
        track_sort_fields(name_at, sort_at);
    return !track->st.hash ? 0 : notes_at ? notes_at : subtitle_at;
}

/* how far itunesdb_import_tracks() has read, for its progress screen: the
   tracks are the first half and the covers the second */
static volatile int *read_done, *read_total;

static void reading(int part, int done, int of)
{
    if (read_done && of > 0)
    {
        *read_total = 2000;
        *read_done = part * 1000 + done * 1000 / of;
    }
}

/* the list of tracks at list, in the section that ends at end */
static bool read_tracks(off_t list, off_t end)
{
    const unsigned char *p = db_record(list, "mhlt", 12);
    if (!p)
        return false;
    off_t pos = next_record(list, le32(p + 4), end);
    int listed = le32(p + 8);
    int count = MIN(listed, db.count);
    db.count = 0;
    db.paths_lost = false;
    for (int i = 0; i < count; i++)
    {
        p = db_record(pos, "mhit", 12);
        const off_t next = p ? record_end(pos, p, end) : -1;
        if (next < 0)
            break;
        struct track *track = &db.tracks[db.count++];
        /* its notes to their file, last: its place in iTunesDB, which
           shares its field, isn't asked for again */
        track->notes_end = notes_put(read_track(pos, next, track));
        pos = next;
        /* not read for nothing: db_load() fails for the memory */
        if (db.pool_short)
            break;
        if ((i & 255) == 0)
        {
            reading(0, i, count);
            yield();
        }
    }
    /* and the last ending where the section does: a count damaged down, as
       by a bit, would pass for all of them, and the import take the rest out
       of the database. So would a track whose path it doesn't know. */
    db.complete = db.count == listed && pos == end && !db.paths_lost;
    /* an iTunesDB of no songs is read whole too: after the last song is taken
       off, the import takes them all out of the database */
    return db.count > 0 || db.complete;
}

static int cmp_id(const void *a, const void *b)
{
    uint32_t x = db.tracks[*(const uint32_t *)a].id;
    uint32_t y = db.tracks[*(const uint32_t *)b].id;
    return (x > y) - (x < y);
}

static int cmp_hash(const void *a, const void *b)
{
    uint64_t x = db.tracks[*(const uint32_t *)a].st.hash;
    uint64_t y = db.tracks[*(const uint32_t *)b].st.hash;
    return (x > y) - (x < y);
}

#define KEY_TRACK_HASH(e) (db.tracks[e].st.hash)
RADIX_SORT(sort_track_hash, uint32_t, KEY_TRACK_HASH, sort_yield)

static struct track *find_by_id(uint32_t id)
{
    int lo = 0, hi = db.count - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        struct track *t = &db.tracks[db.by_id[mid]];
        if (t->id == id)
            return t;
        if (t->id < id)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

/* playlists */

static void playlist_dir(char *buf, size_t size)
{
    const char *dir = PLAYLIST_CATALOG_DEFAULT_DIR;
    if (global_settings.playlist_catalog_dir[0] != '\0')
        dir = global_settings.playlist_catalog_dir;
    strmemccpy(buf, dir, size);
}

/* The playlists file lists those of the last import, a line each, after
   "version <n>" and the stamp of the iTunesDB they're of: "<hash> <size>
   <time> <file>" with the hash and size of what was written and the time the
   playlist was last changed in the library, which the file has as its own,
   followed by "smart <file>" for a smart one; and "dir <folder>" for each
   folder it made. Each file costs the iPod's flash a good part of a second
   to remove and write again, so those that would come out the same are
   left. Playlists goes by the stamp (ip_synced_load()): a list of another
   iTunesDB, as when an import couldn't write all of it, leaves the files'
   own marks to be looked at. Readers before 2.1.0 pass over its line, which
   has no path where a playlist's has one. */

/* What the list has, which the lists go by: 2, the smart ones' lines, and
   Music's folders apart from the user's of the same name (1.4.1); 3, files
   in iTunesDB's order (2.2.0). A list of an older version, or of none as
   1.4.0 and before wrote it, has the playlists made again at each boot
   without a sync until one of this version is written
   (itunesdb_playlists_due()). The version's line is too short for a
   playlist's, and 1.4.0's readers pass over it. */
#define PLAYLISTS_VERSION 3
/* A list before 3 is of files an older firmware wrote again in their
   column's order as lp_column_orders() takes it, over iTunesDB's: the same
   lines, as large, which the list can't tell from those it wrote. Those
   written again from iTunesDB, once; one that can't be leaves the new list
   at the version before (pls.order_lost) */
#define PLAYLISTS_STORED_ORDER 3
/* that version's line written over this one's: of one digit each */
#if PLAYLISTS_VERSION > 9
#error "the version's line written again over its place grows"
#endif
/* The size and time of the iTunesDB whose playlists the boot's pass
   (itunesdb_import_playlists()) couldn't read, or whose songs found no memory
   at any of its tries: not tried again over it, as it would fail the same
   way; the next sync's import makes them. A write of it cut short leaves it
   short, and the pass is tried again. */
#define PLAYLISTS_FAILED ROCKBOX_DIR "/itunesdb_playlists_failed.dat"

/* Folders in folders this deep at most, as the browser goes no further: one
   that iTunes has deeper, or in itself, isn't made, and its playlists go
   into the top folder */
#define MAX_FOLDER_DEPTH (MAX_DIR_LEVELS - 4)
/* An older firmware wrote each playlist, and the playlists file, here
   first: removed as a pass begins. Now each is written beside its own name
   (file_write.c). */
#define PLAYLIST_TEMP   ROCKBOX_DIR "/itunesdb_playlist.tmp"
#define PLAYLISTS_TEMP  ROCKBOX_DIR "/itunesdb_playlists.tmp"

static struct {
    int handle;
    int count, capacity;
    struct old_playlist {
        uint64_t file_hash;     /* itunesdb_path_hash() of the file */
        uint64_t hash;          /* of what it holds, 0 if not known */
        uint32_t size;
        uint32_t time;          /* the file's, 0 if not set */
        uint32_t file;          /* offset of its name in the buffer */
        bool older;             /* listed by a version that didn't mark its files */
        bool smart;             /* with a smart one's line after it */
    } *lists;
    char *names;
    /* the folders made, as offsets of their names */
    int dir_count, dir_capacity;
    uint32_t *dirs;
    /* the files written this time, one a playlist of iTunesDB's at most */
    int written_count, written_capacity;
    uint64_t *written;
    bool list_failed;           /* a line of the new list didn't write */
    /* a record of the playlists in iTunesDB couldn't be read, as of one cut
       short by a sync left off: the playlists after it would have looked gone */
    bool read_failed;
    uint32_t version;           /* of the old list, 0 for none */
    /* one of iTunesDB's couldn't be written, as with the disk full: its old
       one may be any of those not written again, under its old name or in its
       old folder, so none of them goes this time (remove_old_playlists()). The
       file in its place, if any, stays as it was, though it's another's. */
    bool lost;
    /* of those, one by a column, of a list before PLAYLISTS_STORED_ORDER:
       still in an older firmware's order, so the new list says the version
       before, for the boot's pass to come again */
    bool order_lost;
} pls;

/* the last import's list as found */
enum old_list { LIST_NONE, LIST_READ, LIST_NO_ROOM };

/* A line of a list file, or none for one too long for the buffer, whose rest
   is passed over too: a part of it could look like a path */
static int read_list_line(int fd, char *line, size_t size)
{
    int n = read_line(fd, line, size);
    if (n > 0 && strlen(line) >= size - 1)
    {
        char rest[64];
        while (read_line(fd, rest, sizeof(rest)) > 0
               && strlen(rest) >= sizeof(rest) - 1)
            ;
        line[0] = '\0';
    }
    return n;
}

/* the lines of a list file, the last with a newline or without: as many as
   it's given room for */
static int count_lines(int fd)
{
    char block[512];
    int lines = 0;
    char last = '\n';
    ssize_t n;
    while ((n = read(fd, block, sizeof(block))) > 0)
    {
        for (ssize_t i = 0; i < n; i++)
            lines += block[i] == '\n';
        last = block[n - 1];
    }
    lseek(fd, 0, SEEK_SET);
    /* as many as anyone has, and the sizes from it in range, of a broken file */
    return MIN(lines + (last != '\n'), 1 << 16);
}

/* the old ones by their files' hashes, and as listed among the same: the
   offsets of their names go in the list's order */
static int cmp_old_by_hash(const void *a, const void *b)
{
    const struct old_playlist *x = a, *y = b;
    if (x->file_hash != y->file_hash)
        return x->file_hash < y->file_hash ? -1 : 1;
    return (x->file > y->file) - (x->file < y->file);
}

static int cmp_old_by_place(const void *a, const void *b)
{
    const struct old_playlist *x = a, *y = b;
    return (x->file > y->file) - (x->file < y->file);
}

/* The playlists file of the last import, if there is one to go by, and room
   for those of iTunesDB written this time */
static enum old_list load_old_playlists(int playlists)
{
    memset(&pls, 0, sizeof(pls));
    remove(PLAYLIST_TEMP);
    remove(PLAYLISTS_TEMP);
    int fd = open(PLAYLISTS_FILE, O_RDONLY);
    char line[MAX_PATH + 48];
    const int lines = fd >= 0 ? count_lines(fd) : 0;
    const off_t size = fd >= 0 ? ffilesize(fd) : 0;
    pls.written_capacity = MAX(0, MIN(playlists, 1 << 16)); /* as iTunesDB says */
    pls.capacity = pls.dir_capacity = lines;
    pls.handle = db_alloc(pls.written_capacity * sizeof(uint64_t)
                          + lines * sizeof(struct old_playlist)
                          + lines * sizeof(uint32_t) + size + 1);
    if (pls.handle <= 0)
    {
        /* the playlists are left as they are, and the list, for the next */
        pls.handle = 0;
        if (fd >= 0)
            close(fd);
        return LIST_NO_ROOM;
    }
    core_pin(pls.handle);
    pls.written = core_get_data(pls.handle);
    pls.lists = (struct old_playlist *)(pls.written + pls.written_capacity);
    pls.dirs = (uint32_t *)(pls.lists + lines);
    pls.names = (char *)(pls.dirs + lines);
    if (fd < 0)
        return LIST_NONE;
    size_t used = 0;
    while (read_list_line(fd, line, sizeof(line)) > 0)
    {
        char *file = line;
        /* none of one too long, nor the version's */
        if (line[0] == '\0')
            continue;
        if (!strncmp(line, "version ", 8))
        {
            pls.version = strtoul(line + 8, NULL, 10);
            continue;
        }
        if (!strncmp(line, "smart /", 7))
        {
            /* the mark of the playlist on the line before */
            if (pls.count > 0
                && !strcasecmp(pls.names + pls.lists[pls.count - 1].file, line + 6))
                pls.lists[pls.count - 1].smart = true;
            continue;
        }
        if (!strncmp(line, "dir /", 5))
        {
            size_t len = strlen(line + 4) + 1;
            if (pls.dir_count < pls.dir_capacity && used + len <= (size_t)size + 1)
            {
                memcpy(pls.names + used, line + 4, len);
                pls.dirs[pls.dir_count++] = used;
                used += len;
            }
            continue;
        }
        /* nor a playlist's line too short to hold what it should; not
           before the marks' and the folders' lines, which can be shorter, as
           a folder's of two letters is, or one at the disk's top: those were
           passed over, their folders taken for the user's and never removed
           when left empty */
        if (line[0] != '/' && strlen(line) < 18)
            continue;
        if (pls.count >= pls.capacity)
            continue; /* on to the folders, listed after them */
        struct old_playlist *o = &pls.lists[pls.count];
        o->hash = 0;
        o->size = 0;
        o->time = 0;
        o->older = true;
        o->smart = false;
        if (line[0] != '/')
        {
            /* not from an older version, which listed only the files */
            char *end, high[9];
            strmemccpy(high, line, sizeof(high));
            o->hash = (uint64_t)strtoul(high, NULL, 16) << 32
                      | (uint32_t)strtoul(line + 8, &end, 16);
            o->size = strtoul(end, &end, 10);
            /* and the time, but in the version before, whose files had no mark */
            if (*end == ' ' && end[1] != '/')
            {
                o->time = strtoul(end + 1, &end, 10);
                o->older = false;
            }
            file = end + 1;
            if (*end != ' ' || file[0] != '/')
                continue;
        }
        size_t len = strlen(file) + 1;
        if (used + len > (size_t)size + 1)
            break;
        memcpy(pls.names + used, file, len);
        o->file = used;
        o->file_hash = itunesdb_path_hash(file);
        used += len;
        pls.count++;
    }
    close(fd);
    qsort(pls.lists, pls.count, sizeof(*pls.lists), cmp_old_by_hash);
    return LIST_READ;
}

/* a line of the list being written, a write() each: one that doesn't write
   spoils it, and the old list stays */
static void list_line(struct fw *list, const char *fmt, ...)
{
    char line[MAX_PATH + 48];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n < 0 || n >= (int)sizeof(line) || !fw_put(list, line, n))
        pls.list_failed = true;
}

/* the first of a key or past it, in records sorted by that key: a uint64_t
   at offset in each of size bytes */
static int first_u64_at(const void *records, size_t size, size_t offset,
                        int count, uint64_t key)
{
    int lo = 0, hi = count;
    while (lo < hi)
    {
        const int mid = lo + (hi - lo) / 2;
        const char *r = (const char *)records + mid * size + offset;
        if (*(const uint64_t *)r < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

/* the first listed of this file, as the old ones are by hash until they go
   (remove_old_playlists()) */
static struct old_playlist *find_old_playlist(const char *file)
{
    const uint64_t h = itunesdb_path_hash(file);
    for (int i = first_u64_at(pls.lists, sizeof(*pls.lists),
                              offsetof(struct old_playlist, file_hash),
                              pls.count, h);
         i < pls.count && pls.lists[i].file_hash == h; i++)
    {
        if (!strcasecmp(pls.names + pls.lists[i].file, file))
            return &pls.lists[i];
    }
    return NULL;
}

static bool written_playlist(uint64_t file_hash)
{
    const int i = first_u64_at(pls.written, sizeof(*pls.written), 0,
                               pls.written_count, file_hash);
    return i < pls.written_count && pls.written[i] == file_hash;
}

/* kept in order, for written_playlist() */
static void note_written(uint64_t file_hash)
{
    const int i = first_u64_at(pls.written, sizeof(*pls.written), 0,
                               pls.written_count, file_hash);
    memmove(pls.written + i + 1, pls.written + i,
            (pls.written_count - i) * sizeof(*pls.written));
    pls.written[i] = file_hash;
    pls.written_count++;
}

/* The second line of each file written, by which the import knows its own
   when the playlists file is gone, as with a new .rockbox: they are written
   again in place, not as "Name 2", and those Finder removed go */
#define PLAYLIST_HEAD ITUNESDB_PLAYLIST_HEAD
#define PLAYLIST_MARK ITUNESDB_PLAYLIST_MARK

static bool own_playlist(const char *file);
bool itunesdb_own_playlist(const char *file)
{
    return own_playlist(file);
}

static bool own_playlist(const char *file)
{
    static const char head[] = PLAYLIST_HEAD PLAYLIST_MARK "\n";
    char buf[sizeof(head) - 1];
    int fd = open(file, O_RDONLY);
    if (fd < 0)
        return false;
    bool own = read(fd, buf, sizeof(buf)) == (ssize_t)sizeof(buf)
               && !memcmp(buf, head, sizeof(buf));
    close(fd);
    return own;
}

/* one of ours from the list, which may go or be written again: the user's own
   file of the same name, put there since, stays */
static bool listed_own(const struct old_playlist *o)
{
    const char *file = pls.names + o->file;
    const char *ext = strrchr(file, '.');
    return ext && !strcasecmp(ext, ".m3u8") && (o->older || own_playlist(file));
}

/* our files in a folder and those in it, not written again; with one of
   iTunesDB's lost, kept and listed, what they hold not known */
static void remove_own_files(const char *dir, int depth, struct fw *list)
{
    DIR *d = opendir(dir);
    if (!d)
        return;
    char file[MAX_PATH];
    struct dirent *entry;
    while ((entry = readdir(d)))
    {
        if (entry->d_name[0] == '.')
            continue;
        if ((size_t)snprintf(file, sizeof(file), "%s/%s", dir,
                             entry->d_name) >= sizeof(file))
            continue;
        if (dir_get_info(d, entry).attribute & ATTR_DIRECTORY)
        {
            if (depth < MAX_FOLDER_DEPTH)
                remove_own_files(file, depth + 1, list);
            continue;
        }
        const char *ext = strrchr(entry->d_name, '.');
        if (ext && !strcasecmp(ext, ".m3u8")
            && !written_playlist(itunesdb_path_hash(file)) && own_playlist(file))
        {
            if (pls.lost)
                list_line(list, "0000000000000000 0 0 %s\n", file);
            else
                remove(file);
        }
    }
    closedir(d);
}

/* One of ours in the folder at path, or in one in it; the path as it was
   after */
static bool own_file_in(char *path, size_t len, int depth)
{
    DIR *d = opendir(path);
    if (!d)
        return false;
    bool found = false;
    struct dirent *entry;
    while (!found && (entry = readdir(d)))
    {
        if (entry->d_name[0] == '.'
            || (size_t)snprintf(path + len, MAX_PATH - len, "/%s",
                                entry->d_name) >= MAX_PATH - len)
            continue;
        if (dir_get_info(d, entry).attribute & ATTR_DIRECTORY)
            found = depth < MAX_FOLDER_DEPTH
                    && own_file_in(path, strlen(path), depth + 1);
        else
        {
            const char *ext = strrchr(entry->d_name, '.');
            found = ext && !strcasecmp(ext, ".m3u8") && own_playlist(path);
        }
    }
    closedir(d);
    path[len] = '\0';
    return found;
}

/* Something in the folder at path, or in one in it, that isn't a playlist:
   a song, a picture, a folder too deep, or with too long a path, to look
   into. Such a folder is never the import's, whatever made or listed it:
   one a firmware before 2.1.0 took over at an import without a list, as a
   Finder folder named "Music" with the catalogue at the disk's top or at a
   folder of songs, is the user's again. Dot files, the Mac's ._ ones among
   them, and bookmarks count for nothing, and so does a folder that can't be
   read. The path is as it was after. */
static bool foreign_in(char *path, size_t size, int depth)
{
    DIR *d = opendir(path);
    if (!d)
        return false;
    const size_t len = strlen(path);
    bool found = false;
    struct dirent *entry;
    while (!found && (entry = readdir(d)))
    {
        if (entry->d_name[0] == '.')
            continue;
        if (!(dir_get_info(d, entry).attribute & ATTR_DIRECTORY))
        {
            const char *ext = strrchr(entry->d_name, '.');
            found = !ext || (strcasecmp(ext, ".m3u8") && strcasecmp(ext, ".m3u")
                             && strcasecmp(ext, ".bmark"));
        }
        else
            found = depth >= MAX_FOLDER_DEPTH
                    || (size_t)snprintf(path + len, size - len, "/%s",
                                        entry->d_name) >= size - len
                    || foreign_in(path, size, depth + 1);
        path[len] = '\0';
    }
    closedir(d);
    return found;
}

bool itunesdb_holds_foreign(const char *folder)
{
    char path[MAX_PATH];
    strmemccpy(path, folder, sizeof(path));
    return foreign_in(path, sizeof(path), 0);
}

/* A folder at path whose content is all the import's own, as a pass cut
   short leaves one unlisted: its playlists with the mark, and folders of the
   same; not an empty one, as the user makes, nor one with anything else. A
   Mac's dot files don't count. The path is as it was after. */
static bool imports_only(char *path, size_t size, int depth)
{
    DIR *d = opendir(path);
    if (!d)
        return false;
    const size_t len = strlen(path);
    bool any = false, only = true;
    struct dirent *entry;
    while (only && (entry = readdir(d)))
    {
        if (entry->d_name[0] == '.')
            continue;
        any = true;
        if ((size_t)snprintf(path + len, size - len, "/%s", entry->d_name)
            >= size - len)
            only = false;
        else if (dir_get_info(d, entry).attribute & ATTR_DIRECTORY)
            only = depth < MAX_FOLDER_DEPTH
                   && imports_only(path, size, depth + 1);
        else
        {
            const char *ext = strrchr(entry->d_name, '.');
            only = ext && !strcasecmp(ext, ".m3u8") && own_playlist(path);
        }
        path[len] = '\0';
    }
    closedir(d);
    return any && only;
}

static int cmp_dir_depth(const void *a, const void *b)
{
    const char *x = pls.names + *(const uint32_t *)a;
    const char *y = pls.names + *(const uint32_t *)b;
    return (int)strlen(y) - (int)strlen(x);
}

/* One of the last import's that stays as it is, with one of iTunesDB's lost:
   listed again as it was, a smart one with its mark and rules, to go once an
   import has written them all. Smart by its line, or by the rules the last
   import noted, as a list of 1.4.0 has no such lines */
static void keep_old_playlist(const struct old_playlist *o, struct fw *list)
{
    const char *file = pls.names + o->file;
    const unsigned long high = (unsigned long)(o->hash >> 32);
    const unsigned long low = (unsigned long)(uint32_t)o->hash;
    if (o->older)
    {
        /* without a time, as that version listed it: ours without the mark */
        if (file_exists(file))
            list_line(list, "%08lx%08lx %lu %s\n", high, low,
                      (unsigned long)o->size, file);
        return;
    }
    list_line(list, "%08lx%08lx %lu %lu %s\n", high, low,
              (unsigned long)o->size, (unsigned long)o->time, file);
    if (smart_import_keep(file) || o->smart)
        list_line(list, "smart %s\n", file);
}

/* The old ones not written again go, as Finder removed them; when there was no
   list to go by, any of ours found. With one of iTunesDB's lost, they stay.
   Then the folders made for them that are left empty, the deepest first: one
   that can't go yet, as something is in it, is listed again to be tried the
   next time. */
static void remove_old_playlists(const char *dir, bool listed, const char *made,
                                 size_t made_len, struct fw *list)
{
    /* in the old list's order again, as they're listed when kept */
    qsort(pls.lists, pls.count, sizeof(*pls.lists), cmp_old_by_place);
    for (int i = 0; i < pls.count; i++)
    {
        const struct old_playlist *o = &pls.lists[i];
        if (written_playlist(o->file_hash) || !listed_own(o))
            continue;
        if (pls.lost)
            keep_old_playlist(o, list);
        else
            remove(pls.names + o->file);
    }
    if (!listed)
        remove_own_files(dir, 0, list);
    qsort(pls.dirs, pls.dir_count, sizeof(uint32_t), cmp_dir_depth);
    for (int i = 0; i < pls.dir_count; i++)
    {
        const char *old = pls.names + pls.dirs[i];
        bool kept = false;
        for (size_t k = 0; k < made_len && !kept; k += strlen(made + k) + 1)
            kept = !strcasecmp(made + k, old);
        /* only if it's empty; nor listed again if it holds what isn't a
           playlist, so that an old line of a folder of the user's that an
           older firmware took for its own goes */
        if (!kept && rmdir(old) < 0 && dir_exists(old)
            && !itunesdb_holds_foreign(old))
            list_line(list, "dir %s\n", old);
    }
}

static void forget_old_playlists(void)
{
    if (pls.handle > 0)
    {
        core_unpin(pls.handle);
        core_free(pls.handle);
    }
    memset(&pls, 0, sizeof(pls));
}

/* a name as FAT takes it for a file or a folder: cut where a character starts,
   and the characters it doesn't take as _ */
static void clean_name(char *clean, size_t size, const char *name, const char *empty)
{
    size_t n = 0;
    for (const char *c = name; *c && n < size - 1; c++)
    {
        const unsigned char b = *c;
        clean[n++] = (b < 0x20 || b == 0x7f || strchr("/\\:*?\"<>|", b)) ? '_' : b;
    }
    /* not in the middle of a character: back to where the one cut starts */
    while (n > 0 && ((unsigned char)name[n] & 0xc0) == 0x80)
        n--;
    /* nor a dot or a space at the end */
    while (n > 0 && (clean[n - 1] == '.' || clean[n - 1] == ' '))
        n--;
    clean[n] = '\0';
    if (n == 0)
        strmemccpy(clean, empty, size);
}

/* A playlist name as a file name that FAT takes, cut to the room its folder
   leaves it with " 99", the extension and the ".tmp" it's written as first
   (file_write.c); false if it leaves none */
static bool playlist_file(char *buf, size_t size, const char *dir,
                          const char *name)
{
    char clean[MAX_PATH];
    const size_t used = strlen(dir) + sizeof("/ 99.m3u8.tmp") - 1;
    if (used + 1 >= size)
        return false;
    /* and a name of FAT's 255 units at most with the same after it: 243
       bytes, a unit taking a byte at least */
    const size_t most = 255 - (sizeof(" 99.m3u8.tmp") - 1);
    clean_name(clean, MIN(MIN(sizeof(clean), size - used), most + 1), name,
               "Playlist");

    /* taken by another playlist of this import, or by a file that isn't
       one of ours */
    if ((size_t)snprintf(buf, size, "%s/%s.m3u8", dir, clean) >= size)
        return false;
    for (int i = 2; ; i++)
    {
        const struct old_playlist *o;
        if (!written_playlist(itunesdb_path_hash(buf))
            && (!file_exists(buf) || own_playlist(buf)
                || ((o = find_old_playlist(buf)) && o->older)))
            return true;
        /* none, rather than over a file of the user's */
        if (i == 100
            || (size_t)snprintf(buf, size, "%s/%s %d.m3u8", dir, clean, i) >= size)
            return false;
    }
}

/* Files are written through this a block at a time (file_write.c): a
   write() costs the iPod about as much for 16 bytes as for 4 KB. One file at
   a time. */
static struct fw out;
/* behind a bool it wasn't on a word, and all of it went without DMA */
static char out_buf[WRITE_BUF_SIZE] STORAGE_ALIGN_ATTR;

static bool out_open(const char *file, enum fw_policy policy)
{
    return fw_open(&out, file, policy, out_buf, sizeof(out_buf));
}

/* a line into the block, which goes to the disk as it fills, each write
   starting and ending at a sector's edge; one longer than the buffer is
   left out */
static void writer_line(struct fw *w, const char *line)
{
    size_t len = strlen(line);
    if (len + 1 > w->size)
        return;
    fw_put(w, line, len);
    fw_put(w, "\n", 1);
}

static void playlist_line(struct fw *w, const char *line, uint64_t *hash,
                          uint32_t *size)
{
    for (const char *c = line; ; c++)
    {
        unsigned char b = *c ? *c : '\n';
        *hash = (*hash ^ b) * 0x100000001b3ULL;
        if (!*c)
            break;
    }
    *size += strlen(line) + 1;
    if (w)
        writer_line(w, line);
}

/* The tracks of the lines the pass without a file found, for the one that
   writes it right after: not read from iTunesDB again. In the room the
   paths' pool has left, which nothing takes while the playlists are
   written; -1 when they didn't fit. */
static int items_kept = -1;

static uint32_t *items_room(int *room)
{
    const uintptr_t at = ALIGN_UP((uintptr_t)(db.pool + db.pool_used),
                                  sizeof(uint32_t));
    const uintptr_t end = (uintptr_t)(db.pool + db.pool_size);
    *room = at < end ? (end - at) / sizeof(uint32_t) : 0;
    return (uint32_t *)at;
}

static void playlist_head(struct fw *w, uint32_t sort, uint64_t *hash,
                          uint32_t *size)
{
    *hash = 0xcbf29ce484222325ULL;
    *size = 0;
    playlist_line(w, "#EXTM3U", hash, size);
    playlist_line(w, PLAYLIST_MARK, hash, size);
    if (sort > ITUNESDB_SORT_MANUAL)
    {
        char line[32];
        snprintf(line, sizeof(line), ITUNESDB_PLAYLIST_SORT "%lu",
                 (unsigned long)sort);
        playlist_line(w, line, hash, size);
    }
}

/* the lines of a playlist's items from child on, to its end at end, into w
   if there is one, and their hash and size; the videos are left out. How many
   are written, and how many videos there were. The column the Mac shows it
   by, if not its own order, on a line of the head. Without w, their tracks
   are kept (items_kept) if there's room. */
static int playlist_items(off_t child, off_t end, int items, uint32_t sort,
                          struct fw *w, uint64_t *hash, uint32_t *size,
                          int *videos)
{
    const unsigned char *p;
    int written = 0;
    int room = 0;
    uint32_t *kept = w ? NULL : items_room(&room);
    *videos = 0;
    playlist_head(w, sort, hash, size);
    for (int i = 0; i < items; i++)
    {
        p = db_record(child, "mhip", 28);
        const off_t next = p ? record_end(child, p, end) : -1;
        if (next < 0)
        {
            pls.read_failed = true;
            break;
        }
        struct track *t = find_by_id(le32(p + 24));
        if (t && (t->st.media & MEDIA_VIDEO))
            (*videos)++;
        else if (t && t->path)
        {
            playlist_line(w, db.pool + t->path, hash, size);
            if (written < room)
                kept[written] = t - db.tracks;
            written++;
        }
        child = next;
    }
    items_kept = !w && written <= room ? written : -1;
    return written;
}

/* those lines written again from the tracks kept: as playlist_items()
   would, iTunesDB the same and read the same */
static void playlist_kept(struct fw *w, uint32_t sort, uint64_t *hash,
                          uint32_t *size)
{
    int room;
    const uint32_t *kept = items_room(&room);
    playlist_head(w, sort, hash, size);
    for (int i = 0; i < items_kept; i++)
        playlist_line(w, db.pool + db.tracks[kept[i]].path, hash, size);
}

/* The folders the playlists are in on the computer, which Finder leaves out of
   an iPod Video's iTunesDB: written by the installer from Music, by the
   persistent IDs that iTunesDB has for the playlists too. A line each:
   "folder <id> <parent id or -> <name>" and "playlist <id> <parent id>". They
   are read at each import, so they show after the sync that follows. */
#define FOLDERS_FILE ROCKBOX_DIR "/playlist_folders.txt"

static struct {
    int handle;
    int folder_count, placed_count;
    int capacity;               /* of each, a line of the file each */
    struct folder {
        uint64_t id, parent;
        uint32_t name;          /* in names */
        uint32_t made_at;       /* its place this time, 1 past its offset in
                                   made, 0 until its first playlist's */
    } *folders;
    struct placed {
        uint64_t id, parent;
    } *placed;
    char *names;
    /* the folders made, or kept, this time, end to end */
    char *made;
    size_t made_len, made_size;
    int made_count;
} fld;

/* the room for the folders made, by so much a folder: one past it isn't
   noted, and stays when it's left empty */
#define MADE_PER_FOLDER 96

/* 16 hex digits, or none for "-" */
static uint64_t parse_id(const char *s, const char **end)
{
    uint64_t id = 0;
    while (*s == ' ')
        s++;
    for (; *s && *s != ' '; s++)
    {
        const char c = *s | 0x20;
        if (c >= '0' && c <= '9')
            id = id << 4 | (c - '0');
        else if (c >= 'a' && c <= 'f')
            id = id << 4 | (c - 'a' + 10);
    }
    *end = s;
    return id;
}

/* the folders by id, and in the file's order among the same: the offsets of
   their names go in it */
static int cmp_folder(const void *a, const void *b)
{
    const struct folder *x = a, *y = b;
    if (x->id != y->id)
        return x->id < y->id ? -1 : 1;
    return (x->name > y->name) - (x->name < y->name);
}

/* a playlist's line, and where it was in the file */
struct placed_at {
    struct placed placed;
    uint32_t at;
};

static int cmp_placed_at(const void *a, const void *b)
{
    const struct placed_at *x = a, *y = b;
    if (x->placed.id != y->placed.id)
        return x->placed.id < y->placed.id ? -1 : 1;
    return (x->at > y->at) - (x->at < y->at);
}

/* The folders and the playlists' lines by id, the first of one in the file
   first: the playlists' through the room for the folders made, not used yet
   and of MADE_PER_FOLDER bytes a line */
static void sort_folders(void)
{
    qsort(fld.folders, fld.folder_count, sizeof(*fld.folders), cmp_folder);
    struct placed_at *t = (struct placed_at *)fld.made;
    for (int i = 0; i < fld.placed_count; i++)
        t[i] = (struct placed_at){ fld.placed[i], i };
    qsort(t, fld.placed_count, sizeof(*t), cmp_placed_at);
    for (int i = 0; i < fld.placed_count; i++)
        fld.placed[i] = t[i].placed;
}

/* false if there was no memory for them */
static bool load_folders(void)
{
    memset(&fld, 0, sizeof(fld));
    int fd = open(FOLDERS_FILE, O_RDONLY);
    if (fd < 0)
        return true;
    const off_t size = ffilesize(fd);
    const int lines = count_lines(fd);
    fld.capacity = lines;
    fld.made_size = lines * MADE_PER_FOLDER + MAX_PATH;
    fld.handle = db_alloc(lines * sizeof(struct folder) + lines * sizeof(struct placed)
                          + fld.made_size + size + 1);
    if (fld.handle <= 0)
    {
        fld.handle = 0;
        close(fd);
        return false;
    }
    core_pin(fld.handle);
    fld.folders = core_get_data(fld.handle);
    fld.placed = (struct placed *)(fld.folders + lines);
    fld.made = (char *)(fld.placed + lines);
    fld.names = fld.made + fld.made_size;
    size_t used = 0;
    char line[MAX_PATH];
    while (read_list_line(fd, line, sizeof(line)) > 0)
    {
        const char *rest;
        if (!strncmp(line, "folder ", 7) && fld.folder_count < fld.capacity)
        {
            struct folder *f = &fld.folders[fld.folder_count];
            f->id = parse_id(line + 7, &rest);
            f->parent = parse_id(rest, &rest);
            while (*rest == ' ')
                rest++;
            const size_t len = strlen(rest) + 1;
            if (!f->id || used + len > (size_t)size + 1)
                continue;
            memcpy(fld.names + used, rest, len);
            f->name = used;
            f->made_at = 0;
            used += len;
            fld.folder_count++;
        }
        else if (!strncmp(line, "playlist ", 9) && fld.placed_count < fld.capacity)
        {
            struct placed *pl = &fld.placed[fld.placed_count];
            pl->id = parse_id(line + 9, &rest);
            pl->parent = parse_id(rest, &rest);
            if (pl->id && pl->parent)
                fld.placed_count++;
        }
    }
    close(fd);
    sort_folders();
    return true;
}

static void forget_folders(void)
{
    if (fld.handle > 0)
    {
        core_unpin(fld.handle);
        core_free(fld.handle);
    }
    fld.handle = 0;
    fld.folder_count = fld.placed_count = 0;
    fld.made = NULL;
    fld.made_len = 0;
    fld.made_count = 0;
}

/* the first of this id in the file, none for 0 */
static struct folder *find_folder(uint64_t id)
{
    const int i = first_u64_at(fld.folders, sizeof(*fld.folders),
                               offsetof(struct folder, id), fld.folder_count, id);
    return id && i < fld.folder_count && fld.folders[i].id == id
           ? &fld.folders[i] : NULL;
}

/* a folder an import made, by the list of the last one */
static bool made_before(const char *path)
{
    for (int i = 0; i < pls.dir_count; i++)
    {
        if (!strcasecmp(pls.names + pls.dirs[i], path))
            return true;
    }
    return false;
}

/* a folder noted as made, or kept, this time: 1 past its offset in made, 0
   if it isn't */
static uint32_t made_now(const char *path)
{
    for (size_t k = 0; k < fld.made_len; k += strlen(fld.made + k) + 1)
    {
        if (!strcasecmp(fld.made + k, path))
            return k + 1;
    }
    return 0;
}

/* another of Music's folders beside this one, in the same folder, by this
   name as its own on the disk would be */
static bool sibling_named(const struct folder *f, const char *name)
{
    for (int i = 0; i < fld.folder_count; i++)
    {
        const struct folder *o = &fld.folders[i];
        if (o == f || o->parent != f->parent)
            continue;
        char clean[MAX_PATH / 4];
        clean_name(clean, sizeof(clean), fld.names + o->name, "Folder");
        if (!strcasecmp(clean, name))
            return true;
    }
    return false;
}

/* The folder in the playlists' one of the folder with this id, made if it isn't
   there, with those it's in: false if it's too deep, in itself, too long or
   can't be made. Each folder's place is chosen once an import, by its first
   playlist, and its others go there */
static bool folder_dir(char *buf, size_t size, const char *dir, uint64_t id)
{
    struct folder *chain[MAX_FOLDER_DEPTH];
    int depth = 0;
    for (struct folder *f = find_folder(id); f; f = find_folder(f->parent))
    {
        if (depth == MAX_FOLDER_DEPTH)
            return false;
        for (int i = 0; i < depth; i++)
        {
            if (chain[i] == f)
                return false;
        }
        chain[depth++] = f;
    }
    strmemccpy(buf, dir, size);
    for (int i = depth - 1; i >= 0; i--)
    {
        if (chain[i]->made_at)
        {
            strmemccpy(buf, fld.made + chain[i]->made_at - 1, size);
            continue;
        }
        char clean[MAX_PATH / 4];
        clean_name(clean, sizeof(clean), fld.names + chain[i]->name, "Folder");
        const size_t len = strlen(buf);
        if ((size_t)snprintf(buf + len, size - len, "/%s", clean) >= size - len)
            return false;
        bool made = mkdir(buf) == 0;
        if (!made && !dir_exists(buf))
            return false;
        /* one that was there already, and no import made, is the user's, in
           Unsynced, and is never written into: this one beside it as
           "Name 2", the first of those free or one an import made before,
           as a playlist does by a file of the user's; and none another
           folder of Music's has this time. One that holds only the
           import's, unlisted, as an import cut short or a lost list leaves
           it, is the import's. Not one that holds anything else, with no
           list either: with the catalogue at the disk's top, a Finder
           folder named "Music" or "iPod_Control" took the folder of that
           name, whose folders Updating Library then moved out of it
           (ip_gather_own()). Nor one listed by a firmware before that
           took one so: holding what isn't a playlist, it is the user's. */
        int num = 1;
        while (!made && (made_now(buf) || itunesdb_holds_foreign(buf)
                         || (!made_before(buf)
                             && !imports_only(buf, size, 0))))
        {
            /* the next name, but none another folder of Music's beside it
               has: its "Name 2" keeps its own */
            do
            {
                if (++num == 100 || (size_t)snprintf(buf + len, size - len, "/%s %d",
                                                     clean, num) >= size - len)
                    return false;
            } while (sibling_named(chain[i], buf + len + 1));
            made = mkdir(buf) == 0;
            if (!made && !dir_exists(buf))
                return false;
        }
        /* noted once, to be removed when it's left empty; and its place for
           the folder's other playlists */
        const size_t n = strlen(buf) + 1;
        if (fld.made_count < fld.capacity && fld.made_len + n <= fld.made_size)
        {
            memcpy(fld.made + fld.made_len, buf, n);
            chain[i]->made_at = fld.made_len + 1;
            fld.made_len += n;
            fld.made_count++;
        }
    }
    return true;
}

/* the folder a playlist is in by its first line, 0 for none */
static uint64_t playlist_parent(uint64_t id)
{
    const int i = first_u64_at(fld.placed, sizeof(*fld.placed),
                               offsetof(struct placed, id), fld.placed_count, id);
    return i < fld.placed_count && fld.placed[i].id == id
           ? fld.placed[i].parent : 0;
}

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static int64_t be64(const unsigned char *p)
{
    return (int64_t)((uint64_t)be32(p) << 32 | be32(p + 4));
}

/* A smart playlist's mhod 50: whether it's live, and its limits. As libgpod
   reads it: after the mhod's 24 bytes, a byte each for live, the rules, the
   limits, their kind and their order, the limit at 8, and at 13 the order the
   other way round. */
static bool smart_prefs(off_t pos, uint32_t total, struct smart_rules *r)
{
    if (total < 24 + 14)
        return false;
    const unsigned char *p = db_get(pos, 24 + 14);
    if (!p)
        return false;
    const unsigned char *d = p + 24;
    if (!d[0])
        return false; /* not live: Finder's list, as it is */
    r->check_rules = d[1];
    r->check_limits = d[2];
    r->limit_type = d[3];
    r->limit_sort = d[4] | (d[13] ? 0x80000000u : 0);
    r->limit_value = le32(d + 8);
    return true;
}

/* Its mhod 51, the rules: big-endian after "SLst", their count at 8 and
   whether any one will do at 12, and from 136 on each with its field, its
   action, the length of what follows at 52, and that: for a number or a
   date, its from, its units back, how long a unit is and its to */
static bool smart_rule_list(off_t pos, uint32_t total, struct smart_rules *r)
{
    if (total < 24 + 136)
        return false;
    const unsigned char *p = db_get(pos, total);
    if (!p || memcmp(p + 24, "SLst", 4))
        return false;
    const unsigned char *d = p + 24;
    const uint32_t n = be32(d + 8);
    r->any = be32(d + 12) == 1;
    r->count = MIN(n, SMART_RULES_MAX + 1); /* more can't be worked out */
    size_t off = 24 + 136;
    for (uint32_t i = 0; i < n && i < SMART_RULES_MAX; i++)
    {
        if (off + 56 > total)
            return false;
        const unsigned char *q = p + off;
        struct smart_rule *s = &r->rule[i];
        s->field = be32(q);
        s->action = be32(q + 4);
        const uint32_t len = be32(q + 52);
        if (len > total - off - 56)
            return false;
        if (len >= 0x44 && !(s->action & 0x01000000))
        {
            s->from = be64(q + 56);
            s->from_date = be64(q + 64);
            s->from_units = be64(q + 72);
            s->to = be64(q + 80);
        }
        off += 56 + len;
    }
    return true;
}

/* the mhyp at pos, which ends at end, as a playlist file, listed in the
   playlists file; alone, at boot without a sync (itunesdb_import_playlists()) */
static void write_playlist(off_t pos, off_t end, const char *dir,
                           struct fw *list, struct fw *w, bool alone)
{
    char name[MAX_PATH], file[MAX_PATH], folder[MAX_PATH];
    /* as before this playlist: a read of its own that failed sets it */
    const bool read_failed = pls.read_failed;
    const unsigned char *p = db_record(pos, "mhyp", 0x5c);
    const bool whole = p != NULL;
    if (!p)
        p = db_record(pos, "mhyp", 44);
    if (!p)
    {
        pls.read_failed = true;
        return;
    }
    uint32_t header_len = le32(p + 4);
    int mhods = le32(p + 12);
    int items = le32(p + 16);
    /* the column the Mac shows it by, which places the songs a live smart
       one gains on the iPod: its songs go in iTunesDB's order */
    const uint32_t sort = whole ? le32(p + 0x2c) : ITUNESDB_SORT_MANUAL;
    bool hidden = le32(p + 20) != 0;   /* the library itself */
    bool podcasts = (p[42] | p[43] << 8) != 0;
    if (hidden || podcasts)
        return;
    const uint64_t id = le32(p + 0x1c) | (uint64_t)le32(p + 0x20) << 32;
    /* when it was last changed in the library, or else first written here */
    uint32_t changed = header_len >= 0x5c ? le32(p + 0x58) : 0;
    if (changed == 0)
        changed = le32(p + 0x18);
    const uint32_t time = changed > MAC_EPOCH_OFFSET ? changed - MAC_EPOCH_OFFSET : 0;

    name[0] = '\0';
    struct smart_rules smart;
    memset(&smart, 0, sizeof(smart));
    bool live = false, ruled = false;
    bool by_rules = false; /* a smart one, live or not */
    off_t child = next_record(pos, header_len, end);
    for (int i = 0; i < mhods; i++)
    {
        p = db_record(child, "mhod", 16);
        const off_t next = p ? record_end(child, p, end) : -1;
        if (next < 0)
        {
            pls.read_failed = true;
            return;
        }
        uint32_t total = le32(p + 8);
        const uint32_t type = le32(p + 12);
        if (type == 1)
            mhod_text(child, name, sizeof(name), NULL);
        else if (type == 50)
        {
            live = smart_prefs(child, total, &smart);
            by_rules = true;
        }
        else if (type == 51)
            ruled = smart_rule_list(child, total, &smart);
        child = next;
    }

    /* what it would hold, then the file only if that changed; none for one of
       videos alone, such as Finder's Movies */
    uint64_t hash;
    uint32_t size;
    int videos;
    if (playlist_items(child, end, items, sort, NULL, &hash, &size, &videos) == 0
        && videos > 0)
        return;
    /* in its folder, if the folders are known */
    const uint64_t parent = playlist_parent(id);
    if (!parent || !folder_dir(folder, sizeof(folder), dir, parent))
        strmemccpy(folder, dir, sizeof(folder));
    if (!playlist_file(file, sizeof(file), folder, name)
        || pls.written_count >= pls.written_capacity)
        return;
    struct old_playlist *o = find_old_playlist(file);
    bool same = false;
    /* not by a column an older firmware wrote it again in
       (PLAYLISTS_STORED_ORDER) */
    if (o && o->hash == hash && o->size == size
        && (pls.version >= PLAYLISTS_STORED_ORDER || !lp_column_orders(sort)))
    {
        int fd = open(file, O_RDONLY);
        if (fd >= 0)
        {
            /* or, alone, as the iPod has written it since, as a live smart
               one by its own ratings and songs: iTunesDB's isn't new, and a
               sync's import writes it */
            same = alone || ffilesize(fd) == (off_t)size;
            close(fd);
        }
    }
    if (!same)
    {
        /* the old one stays whole until the new one is all written, and as it
           is if that can't be, to be written the next time; one elsewhere, as
           under the playlist's old name, too (pls.lost). Kept over a cut, as
           a playlist made on the iPod is: the iPod's own changes to it are
           written in it until the next sync. */
        bool ok = fw_open(w, file, FW_KEEP, out_buf, sizeof(out_buf));
        if (ok)
        {
            if (items_kept >= 0)
                playlist_kept(w, sort, &hash, &size);
            else
                playlist_items(child, end, items, sort, w, &hash, &size,
                               &videos);
            /* its list of songs is of the file before: one the same size,
               of the same database, still looked like it. Gone first, as
               the file may be new without it being so. */
            lp_index_forget(file);
        }
        /* not one cut short in place of the whole one, nor without its
           name, for which its folder may have no room */
        if (!fw_close(w, ok && pls.read_failed == read_failed))
        {
            pls.lost = true;
            if (pls.version < PLAYLISTS_STORED_ORDER && lp_column_orders(sort))
                pls.order_lost = true;
            if (!file_exists(file))
                return;
            hash = 0;
        }
    }
    /* its time as the file's: when it was last changed in the library */
    if (time && (!same || o->time != time))
        modtime(file, time);
    note_written(itunesdb_path_hash(file));
    /* a live smart one, to be kept up to date as the iPod's ratings change */
    if (live && (ruled || !smart.check_rules))
        smart_import_note(file, time, &smart);
    list_line(list, "%08lx%08lx %lu %lu %s\n", (unsigned long)(hash >> 32),
              (unsigned long)(uint32_t)hash, (unsigned long)size,
              (unsigned long)time, file);
    /* and a line of its own if it's a smart one, which Playlists lists
       first: a line a version before passes over */
    if (by_rules)
        list_line(list, "smart %s\n", file);
}

/* alone: all that's taken in, at boot without a sync
   (itunesdb_import_playlists()), into the bar's second half as they're
   written. False when iTunesDB's playlists couldn't all be read, as they
   wouldn't the next time either */
static bool write_playlists(off_t list, off_t end, bool alone)
{
    char dir[MAX_PATH];
    const unsigned char *p = list >= 0 ? db_record(list, "mhlp", 12) : NULL;
    bool readable = p != NULL;
    const enum old_list old = load_old_playlists(p ? (int)le32(p + 8) : 0);
    /* the boot's pass tried again, given memory at its last try */
    if (old == LIST_NO_ROOM)
    {
        memory_short |= alone;
        return readable;
    }
    const bool listed = old == LIST_READ;
    /* the pass with no memory for the folders would put their playlists in
       the top one: they're left as they are instead, for the next boot, as
       with no room for the old list. A sync's import goes on, as before. */
    if (!load_folders() && alone)
    {
        memory_short = true;
        forget_old_playlists();
        forget_folders();
        return readable;
    }
    playlist_dir(dir, sizeof(dir));
    /* made again by the next import if lost (FW_CACHE): without it, that
       one goes by the mark in the files */
    struct fw list_out;
    const bool opened = fw_open(&list_out, PLAYLISTS_FILE, FW_CACHE, NULL, 0);
    if (p && opened)
    {
        list_line(&list_out, "version %d\n", PLAYLISTS_VERSION);
        list_line(&list_out, ITUNESDB_PLAYLISTS_STAMP "%lu %lu\n",
                  (unsigned long)db_size, (unsigned long)db_mtime);
        smart_import_begin();
        off_t pos = next_record(list, le32(p + 4), end);
        int count = le32(p + 8);

        mkdir(dir);
        for (int i = 0; i < count; i++)
        {
            p = db_record(pos, "mhyp", 12);
            const off_t next = p ? record_end(pos, p, end) : -1;
            if (next < 0)
            {
                pls.read_failed = true;
                break;
            }
            write_playlist(pos, next, dir, &list_out, &out, alone);
            pos = next;
            if (alone)
                reading(1, i + 1, count);
            yield();
        }
        /* A folder is made for a playlist in it, or in one in it, and not for
           nothing: one left empty after this goes, as do those of the last
           import that have nothing now */
        for (size_t k = 0; k < fld.made_len; k += strlen(fld.made + k) + 1)
            list_line(&list_out, "dir %s\n", fld.made + k);
        /* only once this import's are written, and all of iTunesDB's were
           read: nothing goes if they weren't */
        if (!pls.read_failed)
            remove_old_playlists(dir, listed, fld.made, fld.made_len,
                                 &list_out);
        /* a list that didn't all write, or of the part read, leaves the old
           one */
        /* the rules of all, or the old ones */
        smart_import_end(!pls.read_failed);
        readable = !pls.read_failed;
        /* a column's file of an older list left in its old order: the
           version before, over the first line, as the next boot's pass is
           due then (itunesdb_playlists_due()); all else as this one's */
        if (pls.order_lost && fw_seek(&list_out, 0))
            list_line(&list_out, "version %d\n", PLAYLISTS_STORED_ORDER - 1);
        if (fw_close(&list_out, !pls.list_failed && !pls.read_failed))
            remove(PLAYLISTS_FAILED); /* of an iTunesDB before */
    }
    else if (opened)
        fw_close(&list_out, false);
    forget_old_playlists();
    forget_folders();
    return readable;
}

/* Ratings and play counts. iTunesDB is read once, at boot after a sync,
   and the tracks' counts are kept in a file until the database has the
   files Finder added, then go into it. */

#define PENDING_FILE    ROCKBOX_DIR "/itunesdb_pending.dat"
#define PENDING_MAGIC   0x50494252 /* "RBIP" */
#define PENDING_VERSION 3

struct pending_header {
    uint32_t magic;
    uint32_t version;
    uint32_t db_size;   /* of the iTunesDB they are from */
    uint32_t db_mtime;
    uint32_t count;
    uint32_t complete;  /* every track listed was read */
    uint32_t dates_sum; /* of the last plays and the dates after them */
};

static struct {
    int handle;
    struct pending_header hdr;
    struct state_entry *tracks; /* in iTunesDB order */
    uint32_t *by_hash;          /* their indexes, by path hash */
    uint32_t *lastplayed;       /* of each, Mac time */
    int dates_handle;           /* for the pass alone (load_pending_dates()) */
    uint32_t *added;            /* of each, struct track's */
    uint32_t *released;
} pend;

/* The tracks, then an empty entry for each podcast show, as Finder counts
   them: it drops a Play Counts with an entry fewer or more than it has
   tracks. Then the time each was last played, then when each was added,
   then when each was released. */
static void write_pending(void)
{
    struct pending_header hdr = {
        PENDING_MAGIC, PENDING_VERSION, db_size, db_mtime,
        db.count + db.shows, db.complete, 2166136261u
    };
    const struct state_entry show = { 0 };
    const uint32_t never = 0;
    /* the last plays too, as the pass takes them (take_lastplayed()): a
       sync that changed only those has something to set. An older
       firmware's sum, without them, differs, so the first sync after an
       update to this takes the last plays of all songs but those whose
       plays wait */
    for (int i = 0; i < db.count; i++)
        hdr.dates_sum = (((hdr.dates_sum ^ db.tracks[i].lastplayed) * 16777619u
                          ^ db.tracks[i].added) * 16777619u
                         ^ db.tracks[i].released) * 16777619u;
    if (!out_open(PENDING_FILE, FW_KEEP))
        return;
    fw_put(&out, &hdr, sizeof(hdr));
    for (int i = 0; i < db.count; i++)
    {
        struct state_entry st = db.tracks[i].st;
        st.flags &= ~TRACK_ALBUMARTIST;
        fw_put(&out, &st, sizeof(st));
    }
    for (int i = 0; i < db.shows; i++)
        fw_put(&out, &show, sizeof(show));
    for (int i = 0; i < db.count; i++)
        fw_put(&out, &db.tracks[i].lastplayed, sizeof(uint32_t));
    for (int i = 0; i < db.shows; i++)
        fw_put(&out, &never, sizeof(never));
    for (int i = 0; i < db.count; i++)
        fw_put(&out, &db.tracks[i].added, sizeof(uint32_t));
    for (int i = 0; i < db.shows; i++)
        fw_put(&out, &never, sizeof(never));
    for (int i = 0; i < db.count; i++)
        fw_put(&out, &db.tracks[i].released, sizeof(uint32_t));
    for (int i = 0; i < db.shows; i++)
        fw_put(&out, &never, sizeof(never));
    /* none rather than one of an iTunesDB before, as when this was written
       in its place */
    if (!fw_close(&out, true))
        remove(PENDING_FILE);
}

/* The tracks' digests as the database will have them once this import is
   done (new_track_metadata()), by hash, for tags_promote(). Only from all of
   iTunesDB: those of the tracks not read would be lost, and their changes
   with them; the last import's file stays, and so do its candidates. */
static void write_tags_pending(void)
{
    remove(TAGS_PENDING);
    if (!db.complete)
        return;
    struct tags_header hdr = {
        TAGS_MAGIC, TAGS_VERSION, db_size, db_mtime, 0, { 0 }
    };
    for (int i = 0; i < db.count; i++)
    {
        const struct track *t = &db.tracks[db.by_hash[i]];
        /* a path twice, as in a damaged iTunesDB: once */
        if (t->st.hash && (i == 0
                           || db.tracks[db.by_hash[i - 1]].st.hash != t->st.hash))
            hdr.count++;
    }
    if (!out_open(TAGS_PENDING, FW_CACHE))
        return;
    fw_put(&out, &hdr, sizeof(hdr));
    for (int i = 0; i < db.count; i++)
    {
        const struct track *t = &db.tracks[db.by_hash[i]];
        if (!t->st.hash || (i > 0
                            && db.tracks[db.by_hash[i - 1]].st.hash == t->st.hash))
            continue;
        const struct tags_entry e = { t->st.hash, t->digest, 0 };
        fw_put(&out, &e, sizeof(e));
    }
    fw_close(&out, true);
}

/* The digest of the Finder song at path as not known, in the import's file
   and the last one's: the scan has added it again from its file's tags, not
   from iTunesDB, which an import with the database in memory then compares
   it with (meta.compare_all) */
void itunesdb_tags_forget(const char *path)
{
    static const char *const files[] = { TAGS_PENDING, TAGS_FILE };
    const uint64_t hash = itunesdb_path_hash(path);
    for (unsigned f = 0; f < ARRAYLEN(files); f++)
    {
        struct tags_header hdr;
        struct tags_entry e;
        const int fd = open(files[f], O_RDWR);
        if (fd < 0)
            continue;
        if (read(fd, &hdr, sizeof(hdr)) == sizeof(hdr)
            && hdr.magic == TAGS_MAGIC && hdr.version == TAGS_VERSION
            && hdr.count <= COUNT_MAX)
        {
            int lo = 0, hi = (int)hdr.count - 1;
            while (lo <= hi)
            {
                const int mid = (lo + hi) / 2;
                const off_t at = sizeof(hdr) + (off_t)mid * sizeof(e);
                if (lseek(fd, at, SEEK_SET) != at
                    || read(fd, &e, sizeof(e)) != sizeof(e))
                    break;
                if (e.hash == hash)
                {
                    if (e.digest)
                    {
                        e.digest = 0;
                        if (lseek(fd, at, SEEK_SET) == at)
                            write(fd, &e, sizeof(e));
                    }
                    break;
                }
                if (e.hash < hash)
                    lo = mid + 1;
                else
                    hi = mid - 1;
            }
        }
        close(fd);
    }
}

/* by the import's digests (write_tags_pending()), of all of the iTunesDB
   there is now */
bool itunesdb_not_listed(uint64_t hash)
{
    struct tags_header hdr;
    uint32_t size, mtime;
    const int fd = open(TAGS_PENDING, O_RDONLY);
    if (fd < 0)
        return false;
    bool none = read(fd, &hdr, sizeof(hdr)) == sizeof(hdr)
        && hdr.magic == TAGS_MAGIC && hdr.version == TAGS_VERSION
        && hdr.count <= COUNT_MAX && db_stamp(&size, &mtime)
        && hdr.db_size == size && hdr.db_mtime == mtime;
    int lo = 0, hi = none ? (int)hdr.count - 1 : -1;
    while (lo <= hi)
    {
        struct tags_entry e;
        const int mid = (lo + hi) / 2;
        const off_t at = sizeof(hdr) + (off_t)mid * sizeof(e);
        if (lseek(fd, at, SEEK_SET) != at
            || read(fd, &e, sizeof(e)) != sizeof(e) || e.hash == hash)
        {
            none = false;
            break;
        }
        if (e.hash < hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    close(fd);
    return none;
}

void itunesdb_tags_hold(void)
{
    remove(TAGS_PENDING);
}

/* The digests of this import's tracks in place of the last one's, now that
   the database has their tags: only those of the iTunesDB just imported. A
   cut between the removal and the rename leaves the import's file, which
   the next import puts in place first (tags_recover()) */
static void tags_promote(void)
{
    struct tags_header hdr;
    const int fd = open(TAGS_PENDING, O_RDONLY);
    if (fd < 0)
        return;
    const bool ok = read(fd, &hdr, sizeof(hdr)) == sizeof(hdr)
        && hdr.magic == TAGS_MAGIC && hdr.version == TAGS_VERSION
        && hdr.db_size == pend.hdr.db_size && hdr.db_mtime == pend.hdr.db_mtime;
    close(fd);
    if (ok)
    {
        remove(TAGS_FILE);
        if (rename(TAGS_PENDING, TAGS_FILE) == 0)
            return;
    }
    remove(TAGS_PENDING);
}

static void unload_pending(void)
{
    if (pend.handle > 0)
    {
        core_unpin(pend.handle);
        core_free(pend.handle);
    }
    if (pend.dates_handle > 0)
    {
        core_unpin(pend.dates_handle);
        core_free(pend.dates_handle);
    }
    memset(&pend, 0, sizeof(pend));
}

/* The dates of the pending file loaded, for the pass: a sync with nothing new
   goes by their sum and doesn't read them. False without them: no pass. */
static bool load_pending_dates(void)
{
    const size_t dates = pend.hdr.count * sizeof(uint32_t);
    const int fd = open(PENDING_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    pend.dates_handle = db_alloc(MAX(2 * dates, sizeof(uint32_t)));
    bool ok = pend.dates_handle > 0;
    if (ok)
    {
        core_pin(pend.dates_handle);
        pend.added = core_get_data(pend.dates_handle);
        pend.released = pend.added + pend.hdr.count;
        const off_t at = sizeof(pend.hdr) + pend.hdr.count
                         * (sizeof(struct state_entry) + sizeof(uint32_t));
        ok = lseek(fd, at, SEEK_SET) == at
             && read(fd, pend.added, 2 * dates) == (ssize_t)(2 * dates);
    }
    else
        pend.dates_handle = 0;
    close(fd);
    return ok;
}

static int cmp_pending_hash(const void *a, const void *b)
{
    uint64_t x = pend.tracks[*(const uint32_t *)a].hash;
    uint64_t y = pend.tracks[*(const uint32_t *)b].hash;
    return (x > y) - (x < y);
}

/* what was read from the iTunesDB that is there now */
static bool load_pending(void)
{
    uint32_t size = 0, mtime = 0;
    const char *step = "header"; /* the one that fails, for the health log */
    memset(&pend, 0, sizeof(pend));
    int fd = open(PENDING_FILE, O_RDONLY);
    if (fd < 0)
    {
        /* a library without iTunesDB has none to open */
        if (db_seen)
            health_note("import not completed: pending not loaded (open): rc"
                        " %d, errno %d; iTunesDB read %lu/%lx", fd, errno,
                        (unsigned long)db_size, (unsigned long)db_mtime);
        return false;
    }
    bool ok = read(fd, &pend.hdr, sizeof(pend.hdr)) == sizeof(pend.hdr)
        && pend.hdr.magic == PENDING_MAGIC
        && pend.hdr.version == PENDING_VERSION
        && pend.hdr.count <= COUNT_MAX;
    if (ok)
    {
        step = "stamp";
        ok = db_stamp(&size, &mtime) && pend.hdr.db_size == size
            && pend.hdr.db_mtime == mtime;
    }
    if (ok)
    {
        size_t entries = pend.hdr.count * sizeof(struct state_entry);
        size_t times = pend.hdr.count * sizeof(uint32_t);
        step = "alloc";
        pend.handle = db_alloc(MAX(entries + 2 * times, sizeof(uint32_t)));
        ok = pend.handle > 0;
        if (ok)
        {
            step = "read";
            core_pin(pend.handle);
            pend.tracks = core_get_data(pend.handle);
            pend.by_hash = (uint32_t *)((char *)pend.tracks + entries);
            pend.lastplayed = pend.by_hash + pend.hdr.count;
            ok = read(fd, pend.tracks, entries) == (ssize_t)entries
                 && read(fd, pend.lastplayed, times) == (ssize_t)times;
        }
    }
    /* errno is the last error set anywhere: this step's only when "at" is
       short of "needed" */
    if (!ok)
        health_note("import not completed: pending not loaded (%s): at %ld of"
                    " %ld, %lu needed, errno %d; magic %lx version %lu, %lu"
                    " songs, handle %d; iTunesDB %lu/%lx, now %lu/%lx",
                    step, (long)lseek(fd, 0, SEEK_CUR), (long)ffilesize(fd),
                    (unsigned long)(sizeof(pend.hdr) + pend.hdr.count
                        * (sizeof(struct state_entry) + sizeof(uint32_t))),
                    errno, (unsigned long)pend.hdr.magic,
                    (unsigned long)pend.hdr.version,
                    (unsigned long)pend.hdr.count, pend.handle,
                    (unsigned long)pend.hdr.db_size,
                    (unsigned long)pend.hdr.db_mtime,
                    (unsigned long)size, (unsigned long)mtime);
    close(fd);
    if (!ok)
    {
        unload_pending();
        return false;
    }
    return true;
}

#define KEY_PENDING_HASH(e) (pend.tracks[e].hash)
RADIX_SORT(sort_pending_hash, uint32_t, KEY_PENDING_HASH, sort_yield)

static void index_pending(void)
{
    for (uint32_t i = 0; i < pend.hdr.count; i++)
        pend.by_hash[i] = i;
    /* a path twice: by qsort() from their order, as before */
    sort_pending_hash(pend.by_hash, pend.hdr.count);
    if (sort_pending_hash_distinct(pend.by_hash, pend.hdr.count))
        return;
    for (uint32_t i = 0; i < pend.hdr.count; i++)
        pend.by_hash[i] = i;
    qsort_yielding(pend.by_hash, pend.hdr.count, sizeof(uint32_t), cmp_pending_hash);
}

/* what IMPORTED_FILE holds */
struct imported {
    int32_t commitid;
    uint32_t pass;      /* IMPORT_PASS */
    uint32_t dates_sum; /* the pending header's */
};

/* The pass of the last import that went through all of iTunesDB: 0 for an
   older firmware's file, which has the commit id alone; IMPORT_PASS without
   one, as when the database is made anew, whose songs are all new */
static uint32_t imported_pass(void)
{
    struct imported was;
    const int fd = open(IMPORTED_FILE, O_RDONLY);
    if (fd < 0)
        return IMPORT_PASS;
    const bool ok = read(fd, &was, sizeof(was)) == sizeof(was);
    close(fd);
    return ok ? was.pass : 0;
}

/* Whether the tracks and their counts are those of the last import, and the database
   is the one it went through. Compares in the room of the index, not made yet. */
static bool pending_is_imported(void)
{
    struct imported was;
    int fd = open(IMPORTED_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    /* and its dates: one changed on the Mac alone is new, though no count
       is */
    bool ok = read(fd, &was, sizeof(was)) == sizeof(was)
        && was.commitid == tagcache_get_commitid()
        && was.pass == IMPORT_PASS && was.dates_sum == pend.hdr.dates_sum;
    close(fd);
    if (!ok)
        return false;

    struct state_header hdr;
    fd = open(STATE_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    ok = read(fd, &hdr, sizeof(hdr)) == sizeof(hdr) && hdr.magic == STATE_MAGIC
        && hdr.version == STATE_VERSION && hdr.count == pend.hdr.count;
    const size_t total = pend.hdr.count * sizeof(struct state_entry);
    const size_t room = pend.hdr.count * sizeof(uint32_t);
    for (size_t at = 0; ok && at < total; at += room)
    {
        const size_t part = MIN(room, total - at);
        ok = read(fd, pend.by_hash, part) == (ssize_t)part
            && !memcmp(pend.by_hash, (const char *)pend.tracks + at, part);
    }
    close(fd);
    return ok;
}

static const struct state_entry *find_pending(uint64_t hash)
{
    int lo = 0, hi = pend.hdr.count - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        const struct state_entry *t = &pend.tracks[pend.by_hash[mid]];
        if (t->hash == hash)
            return t;
        if (t->hash < hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

/* What Play Counts has offered Finder, which takes a file whole or drops
   it: written as USB connects, before Play Counts, for each song whose plays
   or rating differ from itunesdb.dat, and resolved by the next import, which
   keeps what Finder didn't take. */
#define UNSENT_FILE    ROCKBOX_DIR "/itunesdb_unsent.dat"
#define UNSENT_MAGIC   0x55494252 /* "RBIU" */
#define UNSENT_VERSION 1

struct unsent_header {
    uint32_t magic;
    uint32_t version;
    uint32_t db_size;   /* of the iTunesDB of the itunesdb.dat counted from */
    uint32_t db_mtime;
    uint32_t count;
    uint8_t written;    /* a Play Counts of them by the last connection */
    uint8_t went;       /* one of them went from the disk: Finder read it */
    uint8_t made;       /* by an import, from the database: made again until
                           its pass begins, with what was played since */
    uint8_t unused;
};

struct unsent_entry {
    uint64_t hash;
    uint32_t base;      /* plays in itunesdb.dat */
    uint32_t played;    /* in the database at the connection */
    uint32_t went;      /* of them, in files that went from the disk */
    uint32_t out;       /* in the file on the disk */
    uint32_t last;      /* last played in the last file that went, Mac time */
    uint32_t out_last;  /* in the file on the disk */
    uint8_t base_rating; /* 0..100, itunesdb.dat's */
    uint8_t rating;     /* the database's */
    uint8_t unused[6];
};

static struct {
    int handle;
    struct unsent_header hdr;
    struct unsent_entry *e;     /* by hash */
    bool taken;                 /* Finder took what went */
} uns;

static bool playcounts_left(void);
static bool unsent_make(void);

static void unload_unsent(void)
{
    if (uns.handle > 0)
    {
        core_unpin(uns.handle);
        core_free(uns.handle);
    }
    memset(&uns, 0, sizeof(uns));
}

static int cmp_unsent(const void *a, const void *b)
{
    return cmp_u64(&((const struct unsent_entry *)a)->hash,
                   &((const struct unsent_entry *)b)->hash);
}

/* a Play Counts written and gone from the disk went to Finder: out becomes
   went */
static bool load_unsent(void)
{
    memset(&uns, 0, sizeof(uns));
    const int fd = open(UNSENT_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    bool ok = read(fd, &uns.hdr, sizeof(uns.hdr)) == sizeof(uns.hdr)
        && uns.hdr.magic == UNSENT_MAGIC && uns.hdr.version == UNSENT_VERSION
        && uns.hdr.count > 0 && uns.hdr.count <= COUNT_MAX;
    if (ok)
    {
        const size_t bytes = uns.hdr.count * sizeof(struct unsent_entry);
        uns.handle = db_alloc(bytes);
        ok = uns.handle > 0;
        if (ok)
        {
            core_pin(uns.handle);
            uns.e = core_get_data(uns.handle);
            ok = read(fd, uns.e, bytes) == (ssize_t)bytes;
        }
    }
    close(fd);
    if (!ok)
    {
        unload_unsent();
        return false;
    }
    if (uns.hdr.written && !playcounts_left())
    {
        uns.hdr.went = true;
        for (uint32_t i = 0; i < uns.hdr.count; i++)
        {
            struct unsent_entry *u = &uns.e[i];
            u->went += u->out;
            if (u->out)
                u->last = u->out_last;
            u->out = u->out_last = 0;
        }
    }
    return true;
}

static const struct unsent_entry *find_unsent(uint64_t hash)
{
    int lo = 0, hi = (int)uns.hdr.count - 1;
    while (uns.handle > 0 && lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (uns.e[mid].hash == hash)
            return &uns.e[mid];
        if (uns.e[mid].hash < hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

/* The songs a sync moved, by their old paths' hashes (sort_moved_list()),
   and for each new path, the old entry's numbers: the pass removes an old
   entry before it comes to the new one, which the scan added at the end */
struct moved_song {
    uint64_t hash;              /* of the new path */
    struct tagcache_runtime rt; /* of the old entry */
    bool kept;
};

static struct {
    int handle;
    int count;
    struct itunesdb_moved *by_old;
    struct moved_song *by_new;
} moves;

static int cmp_moved_song(const void *a, const void *b)
{
    return cmp_u64(&((const struct moved_song *)a)->hash,
                   &((const struct moved_song *)b)->hash);
}

static void load_moves(void)
{
    memset(&moves, 0, sizeof(moves));
    const int fd = open(ITUNESDB_MOVED_LIST, O_RDONLY);
    if (fd < 0)
        return;
    const int n = ffilesize(fd) / sizeof(struct itunesdb_moved);
    if (n > 0 && n <= COUNT_MAX)
        moves.handle = db_alloc(n * (sizeof(struct itunesdb_moved)
                                     + sizeof(struct moved_song)));
    if (moves.handle > 0)
    {
        core_pin(moves.handle);
        moves.by_old = core_get_data(moves.handle);
        moves.by_new = (struct moved_song *)(moves.by_old + n);
        if (read(fd, moves.by_old, n * sizeof(*moves.by_old))
            == (ssize_t)(n * sizeof(*moves.by_old)))
        {
            moves.count = n;
            memset(moves.by_new, 0, n * sizeof(*moves.by_new));
            for (int i = 0; i < n; i++)
            {
                char *path = moves.by_old[i].path;
                path[sizeof(moves.by_old[i].path) - 1] = '\0';
                moves.by_new[i].hash = itunesdb_path_hash(path);
            }
            qsort(moves.by_new, n, sizeof(*moves.by_new), cmp_moved_song);
        }
    }
    close(fd);
}

static void unload_moves(void)
{
    if (moves.handle > 0)
    {
        core_unpin(moves.handle);
        core_free(moves.handle);
    }
    memset(&moves, 0, sizeof(moves));
}

/* the hash of the path a song moved to from this one's, 0 for none */
static uint64_t moved_to(uint64_t old_hash)
{
    int lo = 0, hi = moves.count - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (moves.by_old[mid].old_hash == old_hash)
            return itunesdb_path_hash(moves.by_old[mid].path);
        if (moves.by_old[mid].old_hash < old_hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return 0;
}

static struct moved_song *find_moved(uint64_t hash)
{
    int lo = 0, hi = moves.count - 1;
    while (hash && lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (moves.by_new[mid].hash == hash)
            return &moves.by_new[mid];
        if (moves.by_new[mid].hash < hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

/* the entries under their songs' new paths */
static void unsent_moved(void)
{
    for (uint32_t i = 0; i < uns.hdr.count; i++)
    {
        const uint64_t hash = moved_to(uns.e[i].hash);
        if (hash)
            uns.e[i].hash = hash;
    }
    qsort(uns.e, uns.hdr.count, sizeof(*uns.e), cmp_unsent);
}

/* Whether the track votes in unsent_taken(): a podcast or an audiobook can't
   say, as Finder leaves an episode's count at 0 though it's played, which
   read as a file dropped at every sync after */
static bool votes(const struct state_entry *t)
{
    return !(t->media & (MEDIA_PODCAST | MEDIA_AUDIOBOOK));
}

/* Whether Finder took the files that went, by the new iTunesDB: a file
   taken gives each song the last play sent, to the second, and no fewer plays
   than sent. Finder takes or drops a file whole, so the songs vote; with none
   to say, taken, as a play counted twice on the Mac can't be taken back. */
static bool unsent_taken(void)
{
    int took = 0, dropped = 0;
    for (uint32_t i = 0; i < uns.hdr.count; i++)
    {
        const struct unsent_entry *u = &uns.e[i];
        const struct state_entry *t = find_pending(u->hash);
        if (!t || !votes(t))
            continue;
        const uint32_t last = pend.lastplayed[t - pend.tracks];
        if (u->went)
        {
            if (u->last && last == u->last)
                took++;
            else if (t->playcount < u->base + u->went || last < u->last)
                dropped++;
        }
        else if (u->rating != u->base_rating)
        {
            if (t->rating == u->rating)
                took++;
            else if (t->rating == u->base_rating)
                dropped++;
        }
    }
    return uns.hdr.went && took >= dropped;
}

/* the last import's, for health.log (itunesdb_import_parts()) */
static struct itunesdb_import_parts import_parts;

/* after a sync: the offers made against the iTunesDB the last import was
   of; false when they can't be known, and the import waits */
static bool unsent_begin(bool passing)
{
    uint32_t size, mtime;
    const bool usable = load_unsent()
        && (uns.hdr.db_size != pend.hdr.db_size
            || uns.hdr.db_mtime != pend.hdr.db_mtime)
        && (!itunesdb_imported_stamp(&size, &mtime)
            || (size == uns.hdr.db_size && mtime == uns.hdr.db_mtime))
        && (!uns.hdr.made || passing);
    import_parts.offers = ITUNESDB_OFFERS_READ;
    if (!usable)
    {
        unload_unsent();
        if (!unsent_make())
            return false;
        if (!load_unsent())
            return !file_exists(UNSENT_FILE);
    }
    unsent_moved();
    uns.taken = unsent_taken();
    return true;
}

/* counts already from this iTunesDB with the unsynced plays (a restore, a
   new STATE_VERSION, or the pass made again over the same iTunesDB,
   itunesdb_pass_due()): leave them */
static bool counts_kept;

static bool counts_of_this_itunesdb(void)
{
    uint32_t size, mtime;
    return tagcache_restore_finder()
        || (itunesdb_imported_stamp(&size, &mtime)
            && size == pend.hdr.db_size && mtime == pend.hdr.db_mtime);
}

/* the Mac's places the pass takes, which the flags have (below) */
static bool place_from_mac(uint64_t hash, struct tagcache_runtime *rt);
static bool flags_places_wait(void);
static void flags_places_taken(void);

/* When iTunesDB says the track was last played, where that is later than
   the database's or the database has a serial, which tells no time; never
   earlier, as a play here may be later still. Only a time the database
   holds as one: from LASTPLAYED_TIME, within its 32 bits. Not while the
   database has plays the Mac hasn't had: Play Counts would send them with
   the Mac's own date, which a file Finder drops leaves in iTunesDB, and the
   track would vote that file taken (unsent_taken()); the pass after Finder
   has them takes it. So a date taken here goes back to the Mac only with a
   podcast's or a book's plays, which don't vote. */
static void take_lastplayed(const struct state_entry *t,
                            struct tagcache_runtime *rt)
{
    const uint32_t mac = pend.lastplayed[t - pend.tracks];
    if (mac < MAC_EPOCH_OFFSET + LASTPLAYED_TIME
        || mac - MAC_EPOCH_OFFSET > INT32_MAX
        || (votes(t) && rt->playcount > (long)t->playcount))
        return;
    const long last = (long)(mac - MAC_EPOCH_OFFSET);
    if (rt->lastplayed < LASTPLAYED_TIME || last > rt->lastplayed)
        rt->lastplayed = last;
}

/* 1 to set the counts and the dates, 0 to leave the entry, -1 to remove it */
static int update_entry(const char *path, struct tagcache_runtime *rt,
                        void *data)
{
    (void)data;
    const uint64_t hash = itunesdb_path_hash(path);
    const struct state_entry *t = find_pending(hash);
    if (!t)
    {
        /* Finder renames and removes the files in its folder as it syncs,
           so one that iTunesDB doesn't list is left from an older sync.
           Only trusted when all of iTunesDB could be read. */
        if (!pend.hdr.complete || !itunesdb_synced_path(path))
            return 0;
        struct moved_song *m = find_moved(moved_to(hash));
        if (m)
        {
            m->rt = *rt;
            m->kept = true;
        }
        return -1;
    }
    /* its dates are iTunesDB's whatever became of its file: the scan takes
       them only for a new path, and not for all of those (metadata_room()) */
    const size_t track = t - pend.tracks;
    if (pend.added[track])
        rt->dateadded = pend.added[track];
    const uint32_t released = pend.released[track];
    rt->date = released >= RELEASED_DATE ? released : 0;
    rt->year = released >= RELEASED_DATE ? released / 10000 : released;
    /* the counts stay; the Mac's place is still taken, and a later last
       play unless plays wait */
    if (counts_kept)
    {
        take_lastplayed(t, rt);
        place_from_mac(hash, rt);
        return 1;
    }
    /* a moved song's new entry keeps its old entry's numbers */
    const struct moved_song *m = find_moved(hash);
    if (m && m->kept)
    {
        rt->lastplayed = m->rt.lastplayed;
        rt->playtime = m->rt.playtime;
        rt->commitid = m->rt.commitid;
        rt->lastelapsed = m->rt.lastelapsed;
        rt->lastoffset = m->rt.lastoffset;
    }
    rt->playcount = t->playcount;
    rt->rating = t->rating / 10; /* the database counts half stars */
    const struct unsent_entry *u = find_unsent(hash);
    if (u)
    {
        /* taken: what went, as far as the Mac's count has it, as another
           file of the same iTunesDB may have been dropped */
        const uint32_t had = uns.taken ? MIN(u->base + u->went, t->playcount)
                                       : u->base;
        if (u->played > had)
            rt->playcount += u->played - had;
        if (!uns.taken && u->rating != u->base_rating)
            rt->rating = u->rating / 10;
    }
    /* once the plays the Mac hasn't had are counted in */
    take_lastplayed(t, rt);
    place_from_mac(hash, rt);
    return 1;
}

/* the counts the plays on the iPod are counted from */
static bool write_state(void)
{
    struct state_header hdr = {
        STATE_MAGIC, STATE_VERSION, pend.hdr.db_size, pend.hdr.db_mtime,
        pend.hdr.count
    };
    /* The state is of this iTunesDB already, the pass made again over it: a
       reading that fell short doesn't replace a whole one, and the one there
       is this pass's. Its counts were kept (counts_kept), and nothing was
       taken out (update_entry()). Not left for the next boot, whose reading
       would fall short again, and the pass come again at every boot. */
    if (!pend.hdr.complete && !itunesdb_changed())
        return true;
    /* not over the old one: Rockbox truncates a file on its close, so a
       cut there left the new header on the old tracks, whose counts Play
       Counts would then give to others */
    if (!out_open(STATE_FILE, FW_KEEP))
        return false;
    fw_put(&out, &hdr, sizeof(hdr));
    for (uint32_t i = 0; i < pend.hdr.count; i++)
        fw_put(&out, &pend.tracks[i], sizeof(struct state_entry));
    return fw_close(&out, true);
}

/* iTunesDB and its tracks, for the import and for the covers */

/* the list of playlists (section 2) in iTunesDB, and its section's end */
static off_t playlists_list, playlists_end;

/* after every db_load(), loaded or not */
static void db_unload(void)
{
    if (db.fd >= 0)
        close(db.fd);
    const int handles[] = { pool_handle, table_handle, cache_handle };
    for (size_t i = 0; i < ARRAYLEN(handles); i++)
    {
        if (handles[i] > 0)
        {
            core_unpin(handles[i]);
            core_free(handles[i]);
        }
    }
    cache_handle = table_handle = pool_handle = 0;
    memset(&db, 0, sizeof(db));
    db.fd = -1;
    cpu_boost(false);
}

/* Finder counts each podcast show as a track: the shows are the groups of
   the podcasts' playlist in the third section, which has them as a header
   item each above its episodes */
static int count_shows(off_t list, off_t end)
{
    const unsigned char *p = list >= 0 ? db_record(list, "mhlp", 12) : NULL;
    if (!p)
        return 0;
    const int lists = le32(p + 8);
    off_t pos = next_record(list, le32(p + 4), end);
    int shows = 0;
    for (int i = 0; i < lists; i++)
    {
        p = db_record(pos, "mhyp", 44);
        const off_t next = p ? record_end(pos, p, end) : -1;
        if (next < 0)
            break;
        if (p[42] | p[43] << 8)
        {
            const int mhods = le32(p + 12), items = le32(p + 16);
            off_t child = next_record(pos, le32(p + 4), next);
            for (int k = 0; k < (int64_t)mhods + items; k++)
            {
                p = db_record(child, k < mhods ? "mhod" : "mhip", 20);
                const off_t after = p ? record_end(child, p, next)
                                      : -1;
                if (after < 0)
                    break;
                if (k >= mhods && le32(p + 16) == 0x100)
                    shows++;
                child = after;
            }
        }
        pos = next;
    }
    return shows;
}

/* The bytes of path the count tracks of the list at list take, from the
   longest of the first POOL_SAMPLE that have one, a sixteenth more for
   longer ones after them; POOL_PER_TRACK each where none has. With the
   offset 0, which is no path's. */
static size_t pool_estimate(off_t list, off_t end, int count)
{
    char path[MAX_PATH];
    const unsigned char *p = db_record(list, "mhlt", 12);
    off_t pos = p ? next_record(list, le32(p + 4), end) : -1;
    size_t most = 0;
    for (int i = 0; pos >= 0 && i < MIN(count, POOL_SAMPLE); i++)
    {
        p = db_record(pos, "mhit", 16);
        const off_t next = p ? record_end(pos, p, end) : -1;
        if (next < 0)
            break;
        const int mhods = le32(p + 12);
        off_t child = next_record(pos, le32(p + 4), next);
        for (int k = 0; child >= 0 && k < mhods; k++)
        {
            p = db_record(child, "mhod", 16);
            const off_t after = p ? record_end(child, p, next) : -1;
            if (after < 0)
                break;
            bool whole = false;
            if (le32(p + 12) == 2)
            {
                if (mhod_text(child, path, sizeof(path), &whole) && whole)
                    most = MAX(most, strlen(path) + 1);
                break;
            }
            child = after;
        }
        pos = next;
    }
    const size_t per = most ? most : POOL_PER_TRACK;
    return (size_t)count * per + (size_t)count * per / 16 + 1;
}

static bool db_load(void)
{
    off_t tracks_list = -1, tracks_end = -1, podcast_lists = -1;
    off_t podcasts_end = -1, pos, end;
    const unsigned char *p;
    int sections;

    memset(&db, 0, sizeof(db));
    /* fd 0 is a file on the iPod */
    db.fd = -1;
    playlists_list = playlists_end = -1;
    /* before anything can fail, as db_unload() undoes it */
    cpu_boost(true);
    if (!db_stamp(&db_size, &db_mtime))
        return false;
    db.fd = open(ITUNESDB_FILE, O_RDONLY);
    if (db.fd < 0)
        return false;

    /* 4 more bytes for the second half of a surrogate pair at the end */
    size_t cache_size = STORAGE_PAD(CACHE_SIZE + 4);
    cache_handle = db_alloc(cache_size);
    if (cache_handle <= 0)
    {
        memory_short = true;
        return false;
    }
    core_pin(cache_handle);
    void *cache = core_get_data(cache_handle);
    STORAGE_ALIGN_BUFFER(cache, cache_size);
    db.cache = cache;

    /* the sections: tracks are index 1, playlists index 2 */
    p = db_record(0, "mhbd", 24);
    if (!p)
        return false;
    end = record_end(0, p, MH_FILE_END);
    pos = next_record(0, le32(p + 4), end);
    sections = le32(p + 20);
    for (int i = 0; i < sections; i++)
    {
        p = db_record(pos, "mhsd", 16);
        const off_t next = p ? record_end(pos, p, end) : -1;
        if (next < 0)
            break;
        const off_t list = next_record(pos, le32(p + 4), next);
        const uint32_t index = le32(p + 12);
        if (index == 1)
        {
            tracks_list = list;
            tracks_end = next;
        }
        else if (index == 2)
        {
            playlists_list = list;
            playlists_end = next;
        }
        else if (index == 3)
        {
            podcast_lists = list;
            podcasts_end = next;
        }
        pos = next;
    }
    if (tracks_list < 0 || !(p = db_record(tracks_list, "mhlt", 12)))
        return false;

    db.count = db.capacity = le32(p + 8);
    if ((uint32_t)db.count > COUNT_MAX)
        return false;
    const size_t table_size =
        db.count * (sizeof(struct track) + 2 * sizeof(uint32_t));
    table_handle = db_alloc(MAX(table_size, sizeof(uint32_t)));
    if (table_handle <= 0)
    {
        memory_short = true;
        return false;
    }
    core_pin(table_handle);
    db.tracks = core_get_data(table_handle);
    db.by_id = (uint32_t *)(db.tracks + db.count);
    db.by_hash = db.by_id + db.count;
    /* the paths' pool by those of the first tracks, larger for longer ones
       after them (pool_grow()) */
    db.pool_size = pool_estimate(tracks_list, tracks_end, db.count)
                   + items_bytes();
    pool_handle = db_alloc(db.pool_size);
    if (pool_handle <= 0)
    {
        memory_short = true;
        return false;
    }
    core_pin(pool_handle);
    db.pool = core_get_data(pool_handle);
    db.pool_used = 1; /* offset 0 means no path */
    metadata_room(db.count);

    if (!read_tracks(tracks_list, tracks_end))
        return false;
    if (db.pool_short)
    {
        memory_short = true;
        return false;
    }
    db.shows = count_shows(podcast_lists, podcasts_end);
    for (int i = 0; i < db.count; i++)
        db.by_id[i] = db.by_hash[i] = i;
    /* behind the UI, 13000 tracks kept it waiting 190 ms; the table is
       pinned meanwhile */
    qsort_yielding(db.by_id, db.count, sizeof(uint32_t), cmp_id);
    /* in linear time; a path twice, as in a damaged iTunesDB, by qsort()
       from the tracks' order as before, whose order of the two the
       lookups go by */
    sort_track_hash(db.by_hash, db.count);
    if (!sort_track_hash_distinct(db.by_hash, db.count))
    {
        for (int i = 0; i < db.count; i++)
            db.by_hash[i] = i;
        qsort_yielding(db.by_hash, db.count, sizeof(uint32_t), cmp_hash);
    }
    return true;
}

/* Only the new iTunesDB's stamp, over the old one: the file's size stays and so do its
   tracks, so a cut leaves it whole */
static bool stamp_state(void)
{
    struct state_header hdr = {
        STATE_MAGIC, STATE_VERSION, pend.hdr.db_size, pend.hdr.db_mtime,
        pend.hdr.count
    };
    const int fd = open(STATE_FILE, O_WRONLY);
    if (fd < 0)
        return false;
    const bool ok = write(fd, &hdr, sizeof(hdr)) == sizeof(hdr);
    return close(fd) == 0 && ok;
}

/* this boot's import waited for its record */
static bool waited;

static int import_progress(void)
{
    uint8_t flags = 0;
    const int fd = open(PROGRESS_FILE, O_RDONLY);
    if (fd >= 0)
    {
        if (read(fd, &flags, 1) != 1)
            flags = 0;
        close(fd);
    }
    return flags;
}

/* a cut leaves the flags before, none, or these, as one in place did */
static bool import_progress_set(int flags)
{
    const uint8_t b = flags;
    return whole_file_write(PROGRESS_FILE, &b, 1);
}

static void note_imported(void)
{
    const struct imported now = {
        tagcache_get_commitid(), IMPORT_PASS, pend.hdr.dates_sum
    };
    /* none rather than one cut short, nor the one before */
    if (!whole_file_write(IMPORTED_FILE, &now, sizeof(now)))
        remove(IMPORTED_FILE);
}

void itunesdb_imported_recommitted(int32_t from, int32_t to)
{
    struct imported was;
    const int fd = open(IMPORTED_FILE, O_RDONLY);
    if (fd < 0)
        return;
    const bool ok = read(fd, &was, sizeof(was)) == sizeof(was);
    close(fd);
    if (!ok || was.commitid != from)
        return;
    was.commitid = to;
    if (!whole_file_write(IMPORTED_FILE, &was, sizeof(was)))
        remove(IMPORTED_FILE);
}

bool itunesdb_pass_due(void)
{
    uint32_t size, mtime;
    struct imported was;
    if (!db_stamp(&size, &mtime))
        return false;
    /* one over this iTunesDB that didn't finish, of any version's file */
    struct pending_header left;
    int fd = open(PENDING_FILE, O_RDONLY);
    if (fd >= 0)
    {
        const ssize_t stamp = offsetof(struct pending_header, count);
        const bool this_db = read(fd, &left, stamp) == stamp
            && left.magic == PENDING_MAGIC && left.db_size == size
            && left.db_mtime == mtime;
        close(fd);
        if (this_db)
            return true;
    }
    /* none: iTunesDB couldn't be read whole, and wouldn't be now */
    fd = open(IMPORTED_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    const bool ok = read(fd, &was, sizeof(was)) == sizeof(was)
                    && was.pass >= IMPORT_PASS;
    close(fd);
    return !ok;
}

static void import_counts(void)
{
    if (!load_pending())
        return; /* the next boot reads iTunesDB again */
    if (pending_is_imported() && !flags_places_wait())
    {
        /* A sync with nothing new: nothing to set and nothing to remove. Plays that
           Finder hasn't taken stay, to go in Play Counts next time. A place
           moved on the Mac alone is new, though the counts aren't. */
        import_parts.kind = ITUNESDB_IMPORT_NOTHING_NEW;
        if (stamp_state())
        {
            import_parts.stamped = true;
            tags_promote();
            remove(PENDING_FILE);
            remove(PROGRESS_FILE);
            /* what was offered before this sync: none of it was taken, or
               the counts would differ, and it is all offered again */
            if (load_unsent() ? (uns.hdr.db_size != pend.hdr.db_size
                                 || uns.hdr.db_mtime != pend.hdr.db_mtime)
                              : file_exists(UNSENT_FILE))
                remove(UNSENT_FILE);
            unload_unsent();
        }
        else
            health_note("import not completed: nothing new to set, state not"
                        " stamped");
    }
    else
    {
        /* not the same as what went through all of it, if cut short */
        remove(IMPORTED_FILE);
        index_pending();
        /* the pending file stays: the next boot's import (itunesdb_pass_due()) */
        if (!load_pending_dates())
        {
            unload_pending();
            return;
        }
        import_parts.kind = ITUNESDB_IMPORT_PASS;
        counts_kept = counts_of_this_itunesdb();
        const int progress = import_progress();
        /* a pass begun before and cut short: what it had changed is under
           the commit id of before it */
        if (progress & IMPORT_PASSING)
            tagcache_raise_commitid();
        bool go = true;
        if (!counts_kept)
        {
            load_moves();
            const long offers_start = current_tick;
            go = unsent_begin(progress & IMPORT_PASSING);
            import_parts.offers_ticks = current_tick - offers_start;
            if (!go)
                import_parts.offers = ITUNESDB_OFFERS_UNKNOWN;
        }
        /* a boot at most, its tries again in it too: a sync's songs wait for
           the import, and would for good with the memory short each time */
        if (!go && (progress & IMPORT_WAITED) && !waited)
        {
            unload_unsent();
            go = true;
        }
        if (!go)
        {
            waited = true;
            /* with the disk full, the pass rather than a wait at every boot */
            if (!import_progress_set(progress | IMPORT_WAITED))
            {
                unload_unsent();
                go = true;
            }
        }
        if (go)
            import_progress_set(progress | IMPORT_PASSING);
        const long pass_start = current_tick;
        const bool set = go && tagcache_update_runtime(update_entry, NULL);
        if (go)
        {
            import_parts.pass_ticks = current_tick - pass_start;
            tagcache_update_runtime_counts(&import_parts.looked,
                                           &import_parts.set,
                                           &import_parts.removed);
        }
        const long state_start = current_tick;
        const bool written = set && write_state();
        if (set)
            import_parts.state_ticks = current_tick - state_start;
        if (written)
        {
            tags_promote();
            remove(PENDING_FILE);
            remove(STATE_OLD_FILE);
            remove(PROGRESS_FILE);
            flags_places_taken();
            if (!counts_kept)
                remove(UNSENT_FILE);
            /* one that couldn't read all of iTunesDB has removed nothing */
            if (pend.hdr.complete)
                note_imported();
        }
        else
            health_note("import not completed: %s", !go ?
                        "put off a boot, the plays offered to Finder not known"
                        : !set ? "counts not set in the database"
                        : "state not written");
        unload_unsent();
        unload_moves();
    }
    logf("itunesdb: %lu tracks imported", (unsigned long)pend.hdr.count);
    unload_pending();
}

void itunesdb_import(bool (*room)(void))
{
    const long start = current_tick;
    memset(&import_parts, 0, sizeof(import_parts));
    import_parts.offers_ticks = import_parts.pass_ticks = -1;
    import_parts.state_ticks = -1;
    import_room = room;
    import_thread = thread_self();
    import_counts();
    import_room = NULL;
    import_parts.ticks = current_tick - start;
}

void itunesdb_import_parts(struct itunesdb_import_parts *parts)
{
    *parts = import_parts;
}

/* The database is going, and its counts and ratings with it: Play Counts must not
   give Finder those as new. The next boot imports them again, and knows every track
   as new, whose tags it then has from iTunesDB and needn't read from the files. */
void itunesdb_forget_state(void)
{
    remove(STATE_FILE);
    remove(IMPORTED_FILE);
    /* of the tags the database had. The pending file stays: of the import
       under way, as a database made anew by its scan has them, and made
       again by each import before it can take the name */
    remove(TAGS_FILE);
    /* as a rebuild sets the database aside, its own go after its import */
    if (!tagcache_restoring())
    {
        remove(STATE_OLD_FILE);
        remove(UNSENT_FILE);
        remove(PROGRESS_FILE);
    }
}

void itunesdb_state_aside(void)
{
    rename(STATE_FILE, STATE_OLD_FILE);
    remove(IMPORTED_FILE);
}

/* Play Counts: a header, then for every track in iTunesDB's order the plays
   Finder hasn't had, when it was last played, and its rating; then an empty
   entry for each podcast show. Finder adds the plays to the library, takes
   the ratings and removes the file. */

#define PLAYCOUNTS_FILE  ITUNESDB_DIR "/Play Counts"
/* Of the Play Counts written here last: its size and time, and the iTunesDB it
   was made against. With nothing new to tell, only that one is removed, and
   only once Finder has synced since: one of an older firmware's, as left by an
   update between its sync and the next, held the only count of its plays */
#define PLAYCOUNTS_MARK  ROCKBOX_DIR "/itunesdb_playcounts.dat"
struct playcounts_mark {
    uint32_t size, mtime;       /* of Play Counts */
    uint32_t db_size, db_mtime; /* of iTunesDB */
};

static void playcounts_mark_write(void)
{
    struct playcounts_mark m;
    if (!dir_file_stamp("Play Counts", &m.size, &m.mtime)
        || !db_stamp(&m.db_size, &m.db_mtime))
        return;
    /* none rather than one cut short, nor the one before */
    if (!whole_file_write(PLAYCOUNTS_MARK, &m, sizeof(m)))
        remove(PLAYCOUNTS_MARK);
}

/* the Play Counts written here last is still on the disk, as Finder hasn't
   read it */
static bool playcounts_mark_left(struct playcounts_mark *m)
{
    uint32_t size, mtime;
    const int fd = open(PLAYCOUNTS_MARK, O_RDONLY);
    if (fd < 0)
        return false;
    const bool read_ok = read(fd, m, sizeof(*m)) == sizeof(*m);
    close(fd);
    return read_ok && dir_file_stamp("Play Counts", &size, &mtime)
           && size == m->size && mtime == m->mtime;
}

static bool playcounts_left(void)
{
    struct playcounts_mark m;
    return playcounts_mark_left(&m);
}

/* nothing new to tell Finder: ours, left unread from before the last sync,
   whose import has had its plays */
static void playcounts_remove_taken(void)
{
    struct playcounts_mark m;
    uint32_t db_size, db_mtime;
    if (playcounts_mark_left(&m) && db_stamp(&db_size, &db_mtime)
        && (db_size != m.db_size || db_mtime != m.db_mtime))
    {
        remove(PLAYCOUNTS_FILE);
        remove(PLAYCOUNTS_MARK);
    }
}
#define PLAYCOUNTS_HDR   0x60
#define PLAYCOUNTS_ENTRY 0x1c
/* seconds from 1904, which iTunes counts from, to 1970 */
#define MAC_EPOCH        2082844800UL

/* what the database has now for an iTunesDB track */
struct played {
    uint32_t playcount;
    uint32_t lastplayed;
    uint8_t rating;     /* 0..10 */
    bool found;
};

static struct {
    int handle;
    struct state_entry *state;   /* in iTunesDB order */
    uint32_t *by_hash;
    struct played *now;
    int count;
    int at;                      /* in by_hash, of walk_played() */
    bool every;                  /* pc_load() passed over every entry */
} pc;

static int cmp_state_hash(const void *a, const void *b)
{
    uint64_t x = pc.state[*(const uint32_t *)a].hash;
    uint64_t y = pc.state[*(const uint32_t *)b].hash;
    return (x > y) - (x < y);
}

#define KEY_STATE_HASH(e) (pc.state[e].hash)
RADIX_SORT(sort_state_hash, uint32_t, KEY_STATE_HASH, sort_yield)

static void played_put(uint32_t i, const struct tagcache_runtime *rt)
{
    pc.now[i].playcount = rt->playcount;
    pc.now[i].lastplayed = rt->lastplayed;
    pc.now[i].rating = MIN(rt->rating, 10);
    pc.now[i].found = true;
}

/* the state's entry of the hash, -1 for none */
static int find_state(uint64_t hash)
{
    int lo = 0, hi = pc.count - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        uint32_t i = pc.by_hash[mid];
        if (pc.state[i].hash == hash)
            return i;
        if (pc.state[i].hash < hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

static int read_played(const char *path, struct tagcache_runtime *rt,
                       void *data)
{
    (void)data;
    const int i = find_state(itunesdb_path_hash(path));
    if (i >= 0)
        played_put(i, rt);
    return 0; /* only reading */
}

/* tagcache_runtime_by_hash()'s, the hashes rising: the state's met as they
   come */
static void walk_played(uint64_t hash, const struct tagcache_runtime *rt,
                        void *data)
{
    (void)data;
    while (pc.at < pc.count && pc.state[pc.by_hash[pc.at]].hash < hash)
        pc.at++;
    if (pc.at < pc.count && pc.state[pc.by_hash[pc.at]].hash == hash)
        played_put(pc.by_hash[pc.at], rt);
}

/* the tracks of a state file, and what the database has of each */
static bool pc_load(const char *file, uint32_t count)
{
    pc.count = count;
    pc.every = false;
    pc.handle = db_alloc(pc.count * (sizeof(struct state_entry)
                           + sizeof(uint32_t) + sizeof(struct played)));
    if (pc.handle <= 0)
        return false;
    core_pin(pc.handle);
    pc.state = core_get_data(pc.handle);
    pc.by_hash = (uint32_t *)(pc.state + pc.count);
    pc.now = (struct played *)(pc.by_hash + pc.count);
    memset(pc.now, 0, pc.count * sizeof(struct played));

    const int fd = open(file, O_RDONLY);
    if (fd < 0)
        return false;
    const ssize_t bytes = pc.count * sizeof(struct state_entry);
    const bool ok = lseek(fd, sizeof(struct state_header), SEEK_SET)
                    == sizeof(struct state_header)
                    && read(fd, pc.state, bytes) == bytes;
    close(fd);
    if (!ok)
        return false;
    for (int i = 0; i < pc.count; i++)
        pc.by_hash[i] = i;
    /* a path twice: by qsort() from their order, as before */
    sort_state_hash(pc.by_hash, pc.count);
    const bool distinct = sort_state_hash_distinct(pc.by_hash, pc.count);
    if (!distinct)
    {
        for (int i = 0; i < pc.count; i++)
            pc.by_hash[i] = i;
        qsort(pc.by_hash, pc.count, sizeof(uint32_t), cmp_state_hash);
    }
    /* Both in the order of the hashes, the database's from its table of
       names in memory: matched in one walk, no path read or hashed. Not
       with a hash twice, whose binary search finds one by where it is, nor
       with the empty path's, which an entry without a path gives the pass */
    pc.at = 0;
    if (distinct && find_state(itunesdb_path_hash("")) < 0
        && tagcache_runtime_by_hash(walk_played, NULL))
        return true;
    pc.every = true;
    return tagcache_update_runtime(read_played, NULL);
}

static void pc_free(void)
{
    if (pc.handle > 0)
    {
        core_unpin(pc.handle);
        core_free(pc.handle);
    }
    memset(&pc, 0, sizeof(pc));
}

static void put32(unsigned char *p, uint32_t v)
{
    p[0] = v;
    p[1] = v >> 8;
    p[2] = v >> 16;
    p[3] = v >> 24;
}

/* On-The-Go was handed to Finder as the stock firmware gives it, in
   OTGPlaylistInfo, with a note of ours beside it: Finder made "On-The-Go 1" of
   it on the iPod alone, never in Music, as it does of the stock firmware's,
   and dropped it later. On-The-Go stays on the iPod now, and what's left of
   that goes: our OTGPlaylistInfo, as the note has it, then the note. The
   stock firmware's own, of a dual boot, aren't touched. */
#define OTG_INFO_NAME  "OTGPlaylistInfo"
#define OTG_INFO       ITUNESDB_DIR "/" OTG_INFO_NAME
#define OTG_MARK       ROCKBOX_DIR "/itunesdb_otg.dat"
#define OTG_MARK_MAGIC 0x4f544731   /* "OTG1" */

struct otg_mark {
    uint32_t magic;
    uint32_t size, mtime;       /* of OTGPlaylistInfo */
    uint32_t db_size, db_mtime; /* of the iTunesDB its indices were in */
    uint32_t count;             /* the hashes of its songs after this */
};

static void otg_cleanup(void)
{
    struct otg_mark m;
    const int fd = open(OTG_MARK, O_RDONLY);
    if (fd < 0)
        return;
    const bool ok = read(fd, &m, sizeof(m)) == sizeof(m)
                    && m.magic == OTG_MARK_MAGIC;
    close(fd);
    uint32_t size, mtime;
    if (ok && dir_file_stamp(OTG_INFO_NAME, &size, &mtime)
        && size == m.size && mtime == m.mtime)
        remove(OTG_INFO);
    remove(OTG_MARK);
}

static uint32_t podcast_bookmark(uint64_t hash);

static uint32_t plays_to_send(int i)
{
    const struct played *now = &pc.now[i];
    const struct unsent_entry *u = find_unsent(pc.state[i].hash);
    const uint32_t had = pc.state[i].playcount + (u ? u->went : 0);
    return now->found && now->playcount > had ? now->playcount - had : 0;
}

static uint32_t sent_time(const struct played *now)
{
    return (long)now->lastplayed >= LASTPLAYED_TIME ?
           now->lastplayed + MAC_EPOCH : 0;
}

/* what a Play Counts written now offers, by hash; none when nothing differs
   from itunesdb.dat */
static bool write_unsent(uint32_t db_size, uint32_t db_mtime, bool written,
                         bool made)
{
    struct unsent_header h = {
        UNSENT_MAGIC, UNSENT_VERSION, db_size, db_mtime, 0, written,
        uns.hdr.went, made, 0
    };
    if (!out_open(UNSENT_FILE, FW_KEEP))
        return false;
    fw_put(&out, &h, sizeof(h));
    for (int k = 0; k < pc.count; k++)
    {
        const int i = pc.by_hash[k];
        const struct state_entry *st = &pc.state[i];
        const struct played *now = &pc.now[i];
        if (!now->found)
            continue;
        const struct unsent_entry *old = find_unsent(st->hash);
        struct unsent_entry u = {
            .hash = st->hash, .base = st->playcount, .played = now->playcount,
            .went = old ? old->went : 0, .out = plays_to_send(i),
            .last = old ? old->last : 0,
            .base_rating = st->rating, .rating = now->rating * 10
        };
        u.out_last = u.out ? sent_time(now) : 0;
        if (u.played > u.base || u.rating != u.base_rating || u.went)
        {
            fw_put(&out, &u, sizeof(u));
            h.count++;
        }
    }
    fw_seek(&out, 0);
    fw_put(&out, &h, sizeof(h));
    if (h.count)
        return fw_close(&out, true);
    /* none to keep: no file */
    const bool ok = fw_end(&out);
    fw_place(UNSENT_FILE, FW_KEEP, false);
    if (ok)
        remove(UNSENT_FILE);
    return ok;
}

/* None to go by, as at the first sync after an update: what the firmware
   before offered at the connection, from the database against the state the
   import replaces. Written before the import's pass, which a cut repeats;
   false when it can't be, and the pass waits a boot, as after it the
   database would seem to have had nothing to offer. */
static bool unsent_make(void)
{
    struct state_header hdr;
    const char *file = file_exists(STATE_FILE) || !tagcache_restoring() ?
                       STATE_FILE : STATE_OLD_FILE;
    if (!read_state_header(file, &hdr) || hdr.count == 0
        || (hdr.db_size == pend.hdr.db_size && hdr.db_mtime == pend.hdr.db_mtime))
    {
        /* nothing to count from: none to keep, nor one that won't load */
        remove(UNSENT_FILE);
        import_parts.offers = ITUNESDB_OFFERS_NONE;
        return true;
    }
    /* its pass over the database, before the import's own: a part of
       Updating Play Counts' bar of its own */
    tagcache_counts_unsent(true);
    const bool loaded = pc_load(file, hdr.count);
    tagcache_counts_unsent(false);
    import_parts.offers = pc.every ? ITUNESDB_OFFERS_EVERY
                                   : ITUNESDB_OFFERS_MADE;
    const bool ok = loaded
                    && write_unsent(hdr.db_size, hdr.db_mtime, true, true);
    pc_free();
    return ok;
}

/* what write_unsent() would write without a Play Counts is on the disk */
static bool unsent_same(void)
{
    int k = 0;
    for (uint32_t j = 0; j < uns.hdr.count; j++)
    {
        const struct unsent_entry *u = &uns.e[j];
        while (k < pc.count && pc.state[pc.by_hash[k]].hash < u->hash)
            k++;
        if (k == pc.count || pc.state[pc.by_hash[k]].hash != u->hash)
            return false;
        const struct played *now = &pc.now[pc.by_hash[k]];
        if (!now->found || now->playcount != u->played
            || now->rating * 10 != u->rating)
            return false;
    }
    return !uns.hdr.written;
}

void itunesdb_write_playcounts(void)
{
    struct state_header hdr;
    uint32_t size, mtime;
    bool changed = false;

    /* the entries go in the order of the iTunesDB the state was made from,
       so only when that is the one on the disk */
    if (!db_stamp(&size, &mtime) || !read_state_header(STATE_FILE, &hdr)
        || hdr.db_size != size || hdr.db_mtime != mtime || hdr.count == 0)
        return;

    otg_cleanup();

    if (!pc_load(STATE_FILE, hdr.count))
        goto done;
    if (!load_unsent() && file_exists(UNSENT_FILE))
    {
        /* what went to Finder is unknown, and would go again */
        goto done;
    }
    if (uns.hdr.db_size != size || uns.hdr.db_mtime != mtime)
        unload_unsent();

    for (int i = 0; i < pc.count && !changed; i++)
        changed = pc.now[i].found
            && (plays_to_send(i) > 0
                || pc.now[i].rating * 10 != pc.state[i].rating);
    if (!changed)
    {
        /* nothing to tell Finder: no file, as after it took the last one */
        if (uns.handle > 0 && !unsent_same())
            write_unsent(size, mtime, false, false);
        playcounts_remove_taken();
        goto done;
    }

    if (!out_open(PLAYCOUNTS_FILE, FW_CACHE))
        goto done;
    unsigned char buf[PLAYCOUNTS_HDR];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, "mhdp", 4);
    put32(buf + 4, PLAYCOUNTS_HDR);
    put32(buf + 8, PLAYCOUNTS_ENTRY);
    put32(buf + 12, pc.count);
    fw_put(&out, buf, PLAYCOUNTS_HDR);

    for (int i = 0; i < pc.count; i++)
    {
        const struct state_entry *st = &pc.state[i];
        const struct played *now = &pc.now[i];
        uint32_t plays = 0, last = 0, rating = st->rating;
        if (now->found)
        {
            plays = plays_to_send(i);
            if (plays)
                last = sent_time(now);
            rating = now->rating * 10;
        }
        unsigned char e[PLAYCOUNTS_ENTRY];
        memset(e, 0, sizeof(e));
        put32(e, plays);
        put32(e + 4, last);
        put32(e + 12, rating);
        /* an episode's or a book's place and played mark as the Mac has
           them, which leaves them there as they are */
        if (st->media & (MEDIA_PODCAST | MEDIA_AUDIOBOOK))
        {
            put32(e + 8, podcast_bookmark(st->hash));
            e[0x11] = st->played;
        }
        fw_put(&out, e, sizeof(e));
    }
    /* by another name until what it offers is noted: cut short in between,
       its plays are taken as offered, and offered again after the next
       sync */
    const bool written = fw_end(&out) && write_unsent(size, mtime, true, false);
    if (fw_place(PLAYCOUNTS_FILE, FW_CACHE, written))
        playcounts_mark_write();

done:
    unload_unsent();
    pc_free();
}

/* What playback looks up for each track it plays: files of a header that
   starts with their magic, version and count, then entries sorted by path
   hash, which each starts with. Every open and every small read costs the
   iPod 20-30 ms, so they are read into memory, at boot and after an
   import: nothing is allocated while music plays, as the audio buffer has
   the memory then and taking some would stop it. */

struct index_header {
    uint32_t magic;
    uint32_t version;
    uint32_t count;
};

struct index {
    int handle;         /* the entries, 0 for none */
    uint32_t count;
    size_t entry_size;
};

/* reads the header into hdr and the entries into memory */
static void load_index(struct index *index, const char *file, void *hdr,
                       size_t hdr_size, uint32_t magic, uint32_t version)
{
    const struct index_header *h = hdr;
    if (index->handle > 0)
        return;
    int fd = open(file, O_RDONLY);
    if (fd < 0)
        return;
    if (read(fd, hdr, hdr_size) == (ssize_t)hdr_size
        && h->magic == magic && h->version == version && h->count > 0
        && h->count <= COUNT_MAX)
    {
        ssize_t size = h->count * index->entry_size;
        int handle = db_alloc(size);
        if (handle > 0)
        {
            core_pin(handle);
            bool ok = read(fd, core_get_data(handle), size) == size;
            core_unpin(handle);
            if (ok)
            {
                index->handle = handle;
                index->count = h->count;
            }
            else
                core_free(handle);
        }
    }
    close(fd);
}

static void forget_index(struct index *index)
{
    if (index->handle > 0)
        core_free(index->handle);
    index->handle = 0;
    index->count = 0;
}

/* copies the entry with this hash into entry */
static bool find_in_index(struct index *index, uint64_t hash, void *entry)
{
    if (index->handle <= 0)
        return false;
    core_pin(index->handle);
    const char *entries = core_get_data(index->handle);
    bool found = false;
    int lo = 0, hi = (int)index->count - 1;
    while (lo <= hi && !found)
    {
        int mid = (lo + hi) / 2;
        const char *e = entries + mid * index->entry_size;
        uint64_t h = *(const uint64_t *)e;
        if (h == hash)
        {
            memcpy(entry, e, index->entry_size);
            found = true;
        }
        else if (h < hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    core_unpin(index->handle);
    return found;
}

/* The tracks with flags. Version 3 has the marks of podcasts and audiobooks
   in the flags (ITUNESDB_MAC_UNPLAYED and after) and a book's bookmark;
   version 4 the compilations too (ITUNESDB_COMPILATION), each a track with
   flags; version 5 their album artists given (ITUNESDB_ALBUMARTIST). Their
   headers and entries are laid out as version 2's, which a firmware of
   another takes for none of its own and reads iTunesDB again; the marks of
   versions 3 and 4 are this one's. Written whole by an import and, as a
   mark changes, by itunesdb_save_flags(), each to a file of its own beside
   it that then takes its name: a cut leaves the old file or the new, never
   a part of one. */
#define FLAGS_FILE      ROCKBOX_DIR "/itunesdb_flags.dat"
#define FLAGS_MAGIC     0x46494252 /* "RBIF" */
#define FLAGS_VERSION   5
#define FLAGS_VERSION_4 4
#define FLAGS_VERSION_3 3
#define FLAGS_VERSION_2 2
#define FLAGS_SPOKEN    (ITUNESDB_PODCAST | ITUNESDB_AUDIOBOOK)

struct flags_header {
    uint32_t magic;
    uint32_t version;
    uint32_t count;
    uint32_t db_size;   /* of the iTunesDB they are from */
    uint32_t db_mtime;
};

struct flags_entry {
    uint64_t hash;
    uint32_t flags;
    uint32_t bookmark;  /* a podcast's or a book's place on the Mac, ms */
};

static struct index flags_index = { 0, 0, sizeof(struct flags_entry) };
/* the header of the file the index is from, which a save writes again */
static struct flags_header flags_hdr;
/* The marks in memory are newer than the file's; each change counted; and
   the file is being written, by an import or a save, one at a time: these
   change without a yield between a test and a set, the threads on one core */
static bool flags_dirty, flags_busy;
static unsigned flags_changes;
/* the version of the file the import found, whose entries are in memory
   until its own are written: 0 for none */
static int flags_old_version;
/* and the import is of an iTunesDB not taken in yet, a sync's: its pass
   takes the Mac's places. The covers' pass may be the first over it */
static bool flags_new_itunesdb;

/* An import begins: the flags of the one before stay in memory, and their
   file where it is, for this one's to go by */
static void flags_import_begin(bool new_itunesdb)
{
    while (flags_busy)
        sleep(1);
    flags_busy = true;
    flags_new_itunesdb = new_itunesdb;
    flags_old_version = FLAGS_VERSION;
    if (flags_index.handle <= 0)
    {
        struct flags_header hdr = { 0 };
        load_index(&flags_index, FLAGS_FILE, &hdr, sizeof(hdr),
                   FLAGS_MAGIC, FLAGS_VERSION);
        if (flags_index.handle <= 0)
        {
            load_index(&flags_index, FLAGS_FILE, &hdr, sizeof(hdr),
                       FLAGS_MAGIC, FLAGS_VERSION_4);
            flags_old_version = FLAGS_VERSION_4;
        }
        if (flags_index.handle <= 0)
        {
            load_index(&flags_index, FLAGS_FILE, &hdr, sizeof(hdr),
                       FLAGS_MAGIC, FLAGS_VERSION_3);
            flags_old_version = FLAGS_VERSION_3;
        }
        if (flags_index.handle <= 0)
        {
            load_index(&flags_index, FLAGS_FILE, &hdr, sizeof(hdr),
                       FLAGS_MAGIC, FLAGS_VERSION_2);
            flags_old_version = flags_index.handle > 0 ? FLAGS_VERSION_2 : 0;
        }
    }
}

/* and ends, its file written or not: the old flags forgotten, for
   itunesdb_load_tracks() to read what is there */
static void flags_import_end(void)
{
    forget_index(&flags_index);
    flags_old_version = 0;
    flags_dirty = false;
    flags_busy = false;
}

/* A podcast's or a book's marks: the iPod's own if the Mac's is as before,
   else the Mac's; and whether the import's pass takes the Mac's place */
static uint32_t spoken_marks(const struct track *t)
{
    struct flags_entry old;
    const bool had = flags_old_version
                     && find_in_index(&flags_index, t->st.hash, &old);
    const bool marked = had && flags_old_version >= FLAGS_VERSION_3;
    const bool mac_unplayed = t->st.played == 2;
    const bool same = marked && !(old.flags & ITUNESDB_MAC_UNPLAYED) == !mac_unplayed;
    uint32_t marks = mac_unplayed ? ITUNESDB_MAC_UNPLAYED : 0;
    if (same)
        marks |= old.flags & ITUNESDB_UNPLAYED;
    else if (mac_unplayed)
        marks |= ITUNESDB_UNPLAYED;
    /* Only the pass over an iTunesDB not taken in yet. A track new to the
       flags, a bookmark moved, or the Mac's mark turned to played, which
       takes the iPod's place with it; an older version's bookmark counts as
       the same: it had none of a book's. One not taken yet stays so. */
    if (flags_new_itunesdb && (!had || (marked && (old.bookmark != t->bookmark
                                             || (!same && !mac_unplayed)))))
        marks |= ITUNESDB_PLACE_FROM_MAC;
    else if (marked)
        marks |= old.flags & ITUNESDB_PLACE_FROM_MAC;
    return marks;
}

static void write_flags(void)
{
    if (!out_open(FLAGS_FILE, FW_KEEP))
        return; /* the old file stays, with its marks */
    struct flags_header hdr = {
        FLAGS_MAGIC, FLAGS_VERSION, 0, db_size, db_mtime
    };
    fw_put(&out, &hdr, sizeof(hdr));
    /* by path hash, which db.by_hash already has them in */
    for (int i = 0; i < db.count; i++)
    {
        const struct track *t = &db.tracks[db.by_hash[i]];
        if (!t->path || !t->st.flags)
            continue;
        struct flags_entry entry = {
            t->st.hash, t->st.flags & ~TRACK_ALBUMARTIST, t->bookmark
        };
        if (t->st.flags & TRACK_ALBUMARTIST)
            entry.flags |= ITUNESDB_ALBUMARTIST;
        if (t->st.flags & FLAGS_SPOKEN)
            entry.flags |= spoken_marks(t);
        fw_put(&out, &entry, sizeof(entry));
        hdr.count++;
    }
    /* the count, now that it is known */
    fw_seek(&out, 0);
    fw_put(&out, &hdr, sizeof(hdr));
    /* in the old file's place, which was there until now; none rather than
       the old one if this couldn't be written, as before: read again next
       boot */
    if (!fw_close(&out, true))
        remove(FLAGS_FILE);
    logf("itunesdb: %lu tracks with flags", (unsigned long)hdr.count);
}

/* the entry of this hash in memory, to change in place: NULL for none. Not
   kept over a yield */
static struct flags_entry *flags_entry_of(uint64_t hash)
{
    if (flags_index.handle <= 0)
        return NULL;
    struct flags_entry *entries = core_get_data(flags_index.handle);
    int lo = 0, hi = (int)flags_index.count - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (entries[mid].hash == hash)
            return &entries[mid];
        if (entries[mid].hash < hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

void itunesdb_save_flags(void)
{
    if (!flags_dirty || flags_index.handle <= 0
        || flags_hdr.magic != FLAGS_MAGIC || flags_hdr.version != FLAGS_VERSION
        || flags_hdr.count != flags_index.count)
        return;
    /* The flags held, most often by the import for its whole read
       (flags_import_begin()), or by a save under way: this one's idle, or
       the direct one at USB or a switch off (itunesdb_flush_flags()) or the
       pass's (flags_places_taken()) finding the idle's running. The marks
       the holder may not have are saved at the next idle; the import's end
       leaves none (flags_import_end()), and that idle finds nothing to do.
       Asked for once each time, none in a loop here: events.c may run it
       again at once a few times (ONESHOT_RUNS), each finding the flags
       still held, then keep it for the next idle. Without
       USING_STORAGE_CALLBACK (bootloader and application builds, none of
       them RockWheel's) the function would be called at once, and this
       would recurse while another thread holds the flags. */
    if (flags_busy)
    {
        register_storage_idle_func(itunesdb_save_flags);
        return;
    }
    flags_busy = true;
    const unsigned changes = flags_changes;
    const size_t size = flags_index.count * sizeof(struct flags_entry);
    /* not through out, which the import may be writing; its own while
       flags_busy is set, off the storage thread's stack (4 KB on the
       iPod) */
    static struct fw w;
    bool ok = fw_open(&w, FLAGS_FILE, FW_KEEP, NULL, 0);
    if (ok)
    {
        core_pin(flags_index.handle);
        ok = fw_put(&w, &flags_hdr, sizeof(flags_hdr))
             && fw_put(&w, core_get_data(flags_index.handle), size);
        core_unpin(flags_index.handle);
    }
    if (fw_close(&w, ok))
        flags_dirty = changes != flags_changes;
    flags_busy = false;
    /* a mark made as it was written, whose idle may have come meanwhile and
       found it busy: saved at the next. A save that failed waits for the
       next mark, as before. */
    if (changes != flags_changes)
        register_storage_idle_func(itunesdb_save_flags);
}

void itunesdb_flush_flags(void)
{
    /* a save under way, as the idle disk's, has what was marked before it:
       this one after it, a few seconds at most */
    for (int wait = 0; flags_busy && wait < 5 * HZ; wait++)
        sleep(1);
    itunesdb_save_flags();
}

bool itunesdb_set_unplayed(const char *path, bool unplayed)
{
    struct flags_entry *e = flags_entry_of(itunesdb_path_hash(path));
    if (!e || !(e->flags & FLAGS_SPOKEN))
        return false;
    if (!(e->flags & ITUNESDB_UNPLAYED) != !unplayed)
    {
        e->flags ^= ITUNESDB_UNPLAYED;
        flags_changes++;
        flags_dirty = true;
        register_storage_idle_func(itunesdb_save_flags);
    }
    return true;
}

/* the Mac's places are taken: none is again by a pass repeated */
static void flags_places_taken(void)
{
    if (flags_index.handle <= 0)
        return;
    struct flags_entry *entries = core_get_data(flags_index.handle);
    bool changed = false;
    for (uint32_t i = 0; i < flags_index.count; i++)
    {
        changed = changed || (entries[i].flags & ITUNESDB_PLACE_FROM_MAC);
        entries[i].flags &= ~ITUNESDB_PLACE_FROM_MAC;
    }
    if (changed)
    {
        flags_changes++;
        flags_dirty = true;
        itunesdb_save_flags();
    }
}

/* a place of the Mac's waits for the import's pass */
static bool flags_places_wait(void)
{
    if (flags_index.handle <= 0)
        return false;
    const struct flags_entry *entries = core_get_data(flags_index.handle);
    for (uint32_t i = 0; i < flags_index.count; i++)
    {
        if ((entries[i].flags & ITUNESDB_PLACE_FROM_MAC)
            && (entries[i].bookmark
                || !(entries[i].flags & ITUNESDB_MAC_UNPLAYED)))
            return true;
    }
    return false;
}

bool itunesdb_flags_ready(void)
{
    uint32_t size, mtime;
    if (!db_stamp(&size, &mtime))
        return true;
    struct flags_header hdr;
    const int fd = open(FLAGS_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    const bool ready = read(fd, &hdr, sizeof(hdr)) == sizeof(hdr)
        && hdr.magic == FLAGS_MAGIC && hdr.version == FLAGS_VERSION
        && (hdr.count > 0 || (hdr.db_size == size && hdr.db_mtime == mtime));
    close(fd);
    return ready;
}

unsigned itunesdb_hash_flags(uint64_t hash)
{
    struct flags_entry entry;
    if (flags_index.handle <= 0 || !find_in_index(&flags_index, hash, &entry))
        return 0;
    return entry.flags;
}

static uint32_t podcast_bookmark(uint64_t hash)
{
    struct flags_entry entry;
    return find_in_index(&flags_index, hash, &entry) ? entry.bookmark : 0;
}

/* An episode's or a book's place as the Mac has it, into rt, if the import
   flagged it: a bookmark moved there, or none once the Mac calls it played.
   False for a track whose place stays the iPod's */
static bool place_from_mac(uint64_t hash, struct tagcache_runtime *rt)
{
    struct flags_entry entry;
    if (!find_in_index(&flags_index, hash, &entry)
        || !(entry.flags & ITUNESDB_PLACE_FROM_MAC)
        || (!entry.bookmark && (entry.flags & ITUNESDB_MAC_UNPLAYED)))
        return false;
    rt->lastelapsed = entry.bookmark;
    rt->lastoffset = 0;
    return true;
}

unsigned itunesdb_track_flags(const char *path)
{
    if (flags_index.handle <= 0)
        return 0;
    return itunesdb_hash_flags(itunesdb_path_hash(path));
}

bool itunesdb_music_flagged(unsigned flags)
{
    if (flags_index.handle <= 0)
        return false;
    /* no yield in the walk: the entries stay where they are */
    const struct flags_entry *entries = core_get_data(flags_index.handle);
    for (uint32_t i = 0; i < flags_index.count; i++)
    {
        if ((entries[i].flags & flags) && !(entries[i].flags & FLAGS_SPOKEN))
            return true;
    }
    return false;
}

/* Sound Check: Finder works it out for nearly every track, and iTunesDB holds
   it as 1000 times the power the track is to be brought to. There are too many
   to keep in memory for a look at each when it loads, so they stay in a file. */
#define GAINS_FILE      ROCKBOX_DIR "/itunesdb_gains.dat"
#define GAINS_MAGIC     0x47494252 /* "RBIG" */
#define GAINS_VERSION   1

struct gain_entry {
    uint64_t hash;
    uint32_t sound_check;
    uint32_t unused;
};

static void write_gains(void)
{
    if (!out_open(GAINS_FILE, FW_CACHE))
        return;
    struct flags_header hdr = {
        GAINS_MAGIC, GAINS_VERSION, 0, db_size, db_mtime
    };
    fw_put(&out, &hdr, sizeof(hdr));
    /* by path hash, to be searched */
    for (int i = 0; i < db.count; i++)
    {
        const struct track *t = &db.tracks[db.by_hash[i]];
        if (!t->path || !t->sound_check)
            continue;
        struct gain_entry entry = { t->st.hash, t->sound_check, 0 };
        fw_put(&out, &entry, sizeof(entry));
        hdr.count++;
    }
    fw_seek(&out, 0);
    fw_put(&out, &hdr, sizeof(hdr));
    fw_close(&out, true);
    logf("itunesdb: %lu tracks with Sound Check", (unsigned long)hdr.count);
}

static bool read_gains_header(int fd, struct flags_header *hdr)
{
    return read(fd, hdr, sizeof(*hdr)) == sizeof(*hdr)
           && hdr->magic == GAINS_MAGIC && hdr->version == GAINS_VERSION;
}

bool itunesdb_gains_ready(void)
{
    uint32_t size, mtime;
    if (!db_stamp(&size, &mtime))
        return true;
    struct flags_header hdr;
    int fd = open(GAINS_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    bool ready = read_gains_header(fd, &hdr)
                 && hdr.db_size == size && hdr.db_mtime == mtime;
    close(fd);
    return ready;
}

static void sort_fields_begin(void)
{
    memset(&sorts, 0, sizeof(sorts));
    sorts.hdr = (struct tagcache_sort_header){
        TAGCACHE_SORT_MAGIC, TAGCACHE_SORT_VERSION, 0, 0xffffffff, 0, 0
    };
    sorts.writing = out_open(TAGCACHE_SORT_FINDER, FW_CACHE);
    if (sorts.writing)
        fw_put(&out, &sorts.hdr, sizeof(sorts.hdr));
}

/* In place of the last ones once all of iTunesDB was read, of its stamp.
   Those that couldn't be written are none rather than missing, as with the
   disk full: the import isn't made again at every boot for them. */
static void sort_fields_end(bool loaded)
{
    if (!loaded)
    {
        if (sorts.writing)
            fw_close(&out, false);
        sorts.writing = false;
        return;
    }
    sorts.hdr.db_size = db_size;
    sorts.hdr.db_mtime = db_mtime;
    bool written = false;
    if (sorts.writing)
    {
        fw_seek(&out, 0);
        fw_put(&out, &sorts.hdr, sizeof(sorts.hdr));
        written = fw_close(&out, true);
    }
    sorts.writing = false;
    if (!written)
    {
        sorts.hdr.count = 0;
        sorts.hdr.crc = 0xffffffff;
        whole_file_write(TAGCACHE_SORT_FINDER, &sorts.hdr, sizeof(sorts.hdr));
    }
    logf("itunesdb: %lu Sort fields", (unsigned long)sorts.hdr.count);
}

static void sort_field_put(int tag, const char *name, const char *value)
{
    if (!*name || !*value)
        return;
    const char *a = sortkey_start(name, true), *b = sortkey_start(value, false);
    if (sortkey_group(a) == sortkey_group(b) && !sortkey_compare_from(a, b))
        return;
    const size_t name_size = strlen(name) + 1, value_size = strlen(value) + 1;
    unsigned char head[TAGCACHE_SORT_PAIR_HEAD];
    if (!tagcache_sort_pair_head(head, tag, name_size, value_size))
        return;
    uint32_t hash = crc_32(head, sizeof(head), 0xffffffff);
    hash = crc_32(name, name_size, hash);
    hash = crc_32(value, value_size, hash);
    for (int i = 0; i < SORT_RECENT; i++)
    {
        if (sorts.recent[i] == hash)
            return;
    }
    sorts.recent[sorts.next] = hash;
    sorts.next = (sorts.next + 1) % SORT_RECENT;
    fw_put(&out, head, sizeof(head));
    fw_put(&out, name, name_size);
    fw_put(&out, value, value_size);
    sorts.hdr.crc = crc_32(head, sizeof(head), sorts.hdr.crc);
    sorts.hdr.crc = crc_32(name, name_size, sorts.hdr.crc);
    sorts.hdr.crc = crc_32(value, value_size, sorts.hdr.crc);
    sorts.hdr.count++;
}

/* whether the string of the mhod at pos is empty, or there's none */
static bool mhod_empty(off_t pos)
{
    const unsigned char *p = pos ? db_record(pos, "mhod", 40) : NULL;
    return !p || mhod_string_size(p) == 0;
}

/* A track's Sort fields for each tag the database has its names in, as the
   scan takes them (add_tagcache()): an album without an album artist is its
   artist's, and the canonical artist is the album artist's for a track
   without one. Read only for a track that has one. */
static void track_sort_fields(const off_t *name_at, const off_t *sort_at)
{
    static char name[TAG_MAXLEN + 1], value[TAG_MAXLEN + 1];
    const bool has_artist = !mhod_empty(name_at[SORT_ARTIST]);
    const bool has_albumartist = !mhod_empty(name_at[SORT_ALBUMARTIST]);
    for (int k = 0; k < SORTS; k++)
    {
        if (!sort_at[k] || !name_at[k]
            || !mhod_string(sort_at[k], value, sizeof(value))
            || !mhod_string(name_at[k], name, sizeof(name)))
            continue;
        switch (k)
        {
            case SORT_ARTIST:
                sort_field_put(tag_artist, name, value);
                sort_field_put(tag_virt_canonicalartist, name, value);
                if (!has_albumartist)
                    sort_field_put(tag_albumartist, name, value);
                break;
            case SORT_ALBUMARTIST:
                sort_field_put(tag_albumartist, name, value);
                if (!has_artist)
                    sort_field_put(tag_virt_canonicalartist, name, value);
                break;
            case SORT_ALBUM:
                sort_field_put(tag_album, name, value);
                break;
            case SORT_TITLE:
                sort_field_put(tag_title, name, value);
                break;
            case SORT_COMPOSER:
                sort_field_put(tag_composer, name, value);
                break;
        }
    }
}

bool itunesdb_sort_ready(void)
{
    uint32_t size, mtime;
    if (!db_stamp(&size, &mtime))
        return true;
    struct tagcache_sort_header hdr;
    int fd = open(TAGCACHE_SORT_FINDER, O_RDONLY);
    if (fd < 0)
        return false;
    const bool ready = read(fd, &hdr, sizeof(hdr)) == sizeof(hdr)
        && hdr.magic == TAGCACHE_SORT_MAGIC
        && hdr.version == TAGCACHE_SORT_VERSION
        && hdr.db_size == size && hdr.db_mtime == mtime;
    close(fd);
    return ready;
}

/* A track's place is worked out from its hash, as the hashes are evenly spread, and a
   read around it nearly always has it. A search by halves took a read for each step, and
   the music starts only after this. */
#define GAIN_WINDOW 4096
static uint32_t find_sound_check(int fd, int count, uint64_t hash)
{
    static unsigned char window[GAIN_WINDOW] STORAGE_ALIGN_ATTR;
    const int head = sizeof(struct flags_header), size = sizeof(struct gain_entry);
    int lo = 0, hi = count - 1;
    int at = (int)(((hash >> 32) * (uint64_t)count) >> 32);

    for (int tries = 0; lo <= hi; tries++)
    {
        const off_t pos = head + (off_t)at * size;
        /* the middle of a window on whole sectors, so all of the entry is in it */
        const off_t start = pos > GAIN_WINDOW / 2
                            ? ALIGN_DOWN(pos - GAIN_WINDOW / 2, 1024) : 0;
        if (lseek(fd, start, SEEK_SET) != start)
            return 0;
        const ssize_t got = read(fd, window, GAIN_WINDOW);
        if (got <= 0)
            return 0;
        const int first = start > head ? (start - head + size - 1) / size : 0;
        const int last = MIN((int)((start + got - head) / size), count) - 1;
        int low = MAX(first, lo), high = MIN(last, hi);
        if (low > high)
            return 0;
        const int bottom = low, top = high;
        while (low <= high)
        {
            const int mid = (low + high) / 2;
            struct gain_entry entry;
            memcpy(&entry, window + (head + (off_t)mid * size - start), size);
            if (entry.hash == hash)
                return entry.sound_check;
            if (entry.hash < hash)
                low = mid + 1;
            else
                high = mid - 1;
        }
        /* below the window, above it, or in it and not there */
        if (low == bottom)
            hi = bottom - 1;
        else if (low > top)
            lo = top + 1;
        else
            return 0;
        /* next door the first time, as it's just outside when it's outside */
        at = tries == 0 ? (low == bottom ? hi : lo) : (lo + hi) / 2;
    }
    return 0;
}

void itunesdb_set_track_gain(struct mp3entry *id3)
{
    struct flags_header hdr;
    uint32_t sound_check = 0;
    int fd = open(GAINS_FILE, O_RDONLY);
    if (fd >= 0)
    {
        if (read_gains_header(fd, &hdr))
            sound_check = find_sound_check(fd, (int)hdr.count,
                                           itunesdb_path_hash(id3->path));
        close(fd);
    }
    /* the file's own ReplayGain tags, which only lower it as Finder's does.
       Its album gain is Sound Check's Albums' even where Finder has the
       song's, which On takes: Finder has none of an album */
    id3->album_gain = MIN(id3->album_gain, 1L << 24);
    if (!sound_check)
    {
        id3->track_gain = MIN(id3->track_gain, 1L << 24);
        return;
    }
    /* the factor on the samples, s7.24. A track Finder would raise stays as it
       is: iTunesDB doesn't say where its peaks are, and raised they could clip */
    id3->track_gain = sound_check <= 1000 ? (1L << 24) :
        fp_sqrt(((uint64_t)1000 << 24) / sound_check, 24);
}

bool itunesdb_resumes(const char *path)
{
    return global_settings.autoresume_enable
           || (itunesdb_track_flags(path) & ITUNESDB_REMEMBERS_PLACE)
           || tagcache_path_kind(path) != 0;
}

#ifdef ITUNESDB_HAVE_ART
/* Covers. Finder scales each one into the ithmb files beside ArtworkDB for
   the stock firmware, as RGB565 frames ready for the screen; the tracks
   point at them by image id. */

#define ARTWORK_DIR     "/iPod_Control/Artwork"
#define ARTWORKDB_FILE  ARTWORK_DIR "/ArtworkDB"
/* where each track's cover is, by path hash */
#define ART_FILE        ROCKBOX_DIR "/itunesdb_art.dat"
#define ART_MAGIC       0x41494252 /* "RBIA" */
/* 2: the format of each entry's frame, 3: and its album's slide, 4: and the
   covers of the slides, 5: slides of the larger size Cover Flow shows. The
   classic's is one more, so that a bump here bumps it too: its 1060 frames
   in formats[], and the pane's pictures of them. Its slides of the 128 px
   frames are made again by their keys (assign_slides()), not by this. */
#define ART_VERSION_ALL 5
#ifdef ITUNESDB_LARGE_REDUCED
#define ART_VERSION     (ART_VERSION_ALL + 1)
#else
#define ART_VERSION     ART_VERSION_ALL
#endif
#define ART_FORMATS     4
/* An entry's ithmb file is numbered from 1 to ART_FILE_MAX; ART_ASIDE marks
   one of the artwork Rebuild Synced Covers set aside (synced_covers.h), read
   from that folder only while it shows (art_aside_shown) */
#define ART_FILE_MAX    0x7f
#define ART_ASIDE       0x80
/* in the version of an index made due where it is (itunesdb_art_due()) */
#define ART_DUE         0x80000000u
/* Finder's larger frame of each of ART_FILE's entries, in their order, for
   the menus' cover: a format the iPod's own covers don't have, which Finder
   writes once the iPod's description lists it (the Video's 1024: 320x240,
   the picture 240x240 in the middle; the photo's 1013: LARGE_TURNED_FORMAT).
   In a file of its own, so that the index and all that reads it are as they
   were. Made with the index and never kept past it: removed before a new
   index is put in place. */
#define LARGE_FILE      ROCKBOX_DIR "/itunesdb_art240.dat"
#define LARGE_MAGIC     0x4c494252 /* "RBIL" */
#define LARGE_VERSION   2   /* 2: the sum of the index it goes with */
#define LARGE_PIXELS    (LCD_HEIGHT * LCD_HEIGHT) /* the most of a picture */
#ifdef ITUNESDB_LARGE_REDUCED
/* The classic's 1060 frames, 320x320, more than LARGE_PIXELS: a picture of
   up to a third more each way is taken, its sides multiples of 4, and loaded
   three quarters of its size (reduce_row()) */
#define LARGE_REDUCED_SIDE (ITUNESDB_LARGE_SIDE * 4 / 3)
static inline bool large_reduced(uint32_t width, uint32_t height)
{
    return width * height > LARGE_PIXELS && width <= LARGE_REDUCED_SIDE
           && height <= LARGE_REDUCED_SIDE && !(width % 4) && !(height % 4);
}
#define LARGE_TAKEN(width, height) \
    ((uint32_t)(width) * (height) <= LARGE_PIXELS \
     || large_reduced(width, height))
#else
#define LARGE_TAKEN(width, height) \
    ((uint32_t)(width) * (height) <= LARGE_PIXELS)
#endif
#define FRAME_SIDE      200
#ifdef IPOD_COLOR
/* The iPod photo's full-screen photo format, which its description also lists
   for album art (firmware/usbstack/ipod_sysinfo_photo.h): Finder then writes
   each cover 176x176 in a 176x220 frame, turned a quarter anticlockwise, with
   bars of 22 rows before and after it. Its 77440 bytes are fewer than the
   FRAME_MAX * 2 the larger frames are told by, so it is told by its format. */
#define LARGE_TURNED_FORMAT 1013
#define large_format_turned(format) ((format) == LARGE_TURNED_FORMAT)
#else
#define large_format_turned(format) false
#endif
#define FRAME_MAX       (FRAME_SIDE * FRAME_SIDE) /* the iPod Video's largest covers */
#define SMALL_FRAME_MAX (100 * 100)  /* what they are checked against */
#ifdef ITUNESDB_LARGE_REDUCED
/* and the classic's 128 px frames, its slides' (slide_large_format()) */
#define SMALL_RAW_PIXELS (128 * 128)
#else
#define SMALL_RAW_PIXELS SMALL_FRAME_MAX
#endif
/* Cover Flow's slides, one an album, made after the import from the cover
   of one of its first tracks: column after column as PictureFlow draws
   them, each in a slot of its own behind a header that says which it is */
#define SLIDES_FILE     ROCKBOX_DIR "/itunesdb_slides.dat"
#define SLIDES_TODO     ROCKBOX_DIR "/itunesdb_slides.todo"
/* holding, in a byte, the makings in a row that frame reads or writes that
   failed left short: at this many no boot makes them again, and the rest is
   left for the next import's making, which empties it, as each boot's took
   as long again under Preparing Covers (an empty file: none yet). A full
   disk isn't counted: Updating Library says so, and each boot tries again */
#define SLIDES_TRIES    3
/* the slots itunesdb_slides_todo() reads for slides of an older kind */
#define SLIDES_KIND_SLOTS 8
/* every slot's header checked at the next making: a slide recorded as made
   didn't load */
#define SLIDES_CHECK    ROCKBOX_DIR "/itunesdb_slides.check"
/* "RBI7": of frames checked, at the stock centre's size (ITUNESDB_SLIDE_SIZE);
   each slot of a file of an older kind is made again: "RBI4" at 136 (99 on
   the iPod photo), and "RBI2" smaller still */
#define SLIDE_MAGIC     0x37494252
/* of a small frame, the large ones being unlike it, or of a large one whose
   small one was empty or didn't read: made again by an import that finds
   its frames changed, as Finder may have written them since
   (unsure_same()); "RBI5" at 136, "RBI3" before */
#define SLIDE_UNSURE    0x38494252 /* "RBI8" */
/* the colours' record of a made slide: of this size only, as a slide of
   another size isn't made */
#define SLIDE_MADE      (SLIDE_MAGIC ^ ITUNESDB_SLIDE_SIZE)
/* and of an unsure one: this, with in its low half the hash of what it was
   made of (unsure_hash()), which older firmware took for one not made */
#define SLIDE_UNSURE_MADE (SLIDE_UNSURE & 0xffff0000u)
/* and of one none was made of, as every frame of its sources was noise
   (cover_noise.h): this, with the same hash as an unsure one's, so that it
   is tried again when Finder writes those frames again. Its album's songs
   have no cover of Finder's meanwhile (itunesdb_find_art()): Updating
   Library makes theirs of their own pictures. An older firmware takes it
   for a slide not made, and makes it. */
#define SLIDE_NOISE_MADE 0x36490000u /* "RBI6"'s high half */
/* what the record says in memory: not made (0), made, or unsure by that
   hash, which is 2 and up; of noise by that hash, with its flag set */
#define MADE_SURE       1
#define MADE_UNSURE_MIN 2
/* The check of every slide made before, once, for one made of a frame that
   was noise (cover_noise.h), as firmware before it made such slides and
   kept them: at the first making after it, at Updating Library. Those found
   so are made again, and noted in ITUNESDB_REMADE_FILE, whose albums'
   covers in the lists aren't kept from before (list_covers.c). NOISE_FILE
   says how far it went, so that one cut short by USB or a switch-off goes
   on from there; done only when every slide was looked at and every one
   found made again. One left short so, without the colours' records'
   memory or by a making that failed, goes on at the next Updating Library,
   NOISE_TRIES makings in a row at most, then is given up, and health.log
   says why; its version done, there is no check again. */
#define NOISE_FILE      ROCKBOX_DIR "/covers_noise.dat"
#define NOISE_MAGIC     0x4e434252 /* "RBCN" */
#define NOISE_VERSION   2   /* 2: tries */
#define NOISE_TRIES     3
struct noise_pass {
    uint32_t magic;
    uint32_t version;
    uint32_t slide;     /* the next of Finder's slides to look at */
    uint32_t done;      /* 1 when every one was looked at, or given up */
    uint32_t tries;     /* the makings in a row it was left short */
};
#define SLIDE_SOURCES   3
/* The colour of each slide's cover, which Now Playing can take on: worked out with the
   slide, as a slide isn't made again, and known of each album when a track plays */
#define COLOURS_FILE    ROCKBOX_DIR "/itunesdb_colours.dat"
#define COLOURS_MAGIC   0x43494252 /* "RBIC" */
#define COLOURS_VERSION 4 /* 2: all of the colour, and not its hue;
                             3: no unsure slide of an empty frame;
                             4: slides at the stock centre's size, the
                                slots smaller: version 3's records are of
                                none of them, and not taken */
/* Version 2's colours are taken until their slides are made again, but none
   of its records says a slide is made: their mark is of the older slides
   (record_made()), and its unsure ones could have been made of an empty
   small frame, as clusters that hold no frame read as zeros. The first
   making after it, at the boot (itunesdb_slides_todo()), makes them all
   again. Version 3's records are not taken at all. An older firmware takes
   no record of a later version: it makes its slides again. */
#define COLOURS_VERSION_2 2
#define SLIDE_PIXELS    (ITUNESDB_SLIDE_SIZE * ITUNESDB_SLIDE_SIZE)
#define SLIDE_SLOT      ((int)ALIGN_UP(sizeof(struct slide_header) \
                                 + SLIDE_PIXELS * sizeof(fb_data), 2048))
/* Finder's slides at most: the file's offsets stop at 2 GB (61,680 slots on
   the Video and the classic), and an index entry has 16 bits of a slide's
   number. An album past them has none, and is shown of Finder's frame, as
   one whose slide doesn't read. */
#define SLIDES_MAX      MIN(0xffff, 0x7fffffff / SLIDE_SLOT)

struct art_format {
    uint32_t format;    /* of the ithmb files */
    uint32_t width;     /* of their frames */
    uint32_t height;
};

struct art_header {
    uint32_t magic;
    uint32_t version;
    uint32_t count;
    uint32_t nformats;
    struct art_format formats[ART_FORMATS];
    uint32_t nslides;   /* their keys and sources, after the entries */
};

struct art_entry {
    uint64_t hash;
    uint32_t offset;    /* in F<format>_<file>.ithmb */
    uint8_t file;
    uint8_t format;     /* in formats[] */
    uint16_t slide;     /* its album's, from 1; 0 for none */
};

struct large_header {
    uint32_t magic;
    uint32_t version;
    uint32_t count;     /* ART_FILE's, whose entries these go with */
    uint32_t index;     /* and the sum of that file past its header: an
                           index a firmware without this file made since
                           is another's */
    uint32_t format;    /* of the ithmb files, 0 with no such frame */
    uint32_t pitch;     /* pixels a row of their frames */
    uint32_t frames;    /* entries that have one */
};

struct large_entry {
    uint32_t offset;    /* of the frame in F<format>_<file>.ithmb */
    uint16_t width;     /* of the picture in it */
    uint16_t height;
    uint8_t x, y;       /* where the picture starts in the frame */
    uint8_t file;       /* from 1; 0 for none */
    uint8_t unused;
};

/* a frame in an ithmb file */
struct art_frame {
    uint32_t offset;
    uint8_t file;       /* from 1; 0 for none */
    uint8_t format;     /* in formats[] */
    uint16_t unused;
};

/* What a slide can be made from: the covers of its album's first tracks.
   Finder lists a frame in ArtworkDB before it writes it, and where it reuses
   the place of an old one, another album's cover can be found there for
   long, so each large frame comes with a small one to check it against.
   Each slide also has a key, its album and its cover, 0 when unused. */
struct art_slide {
    struct { struct art_frame large, small; } source[SLIDE_SOURCES];
};

/* in front of each slide */
struct slide_header {
    uint32_t magic;
    uint16_t width, height;
    uint64_t key;
};
/* with what STORAGE_ALIGN_BUFFER() can take at the start */
_Static_assert(STORAGE_PAD(sizeof(struct slide_header)) <= ITUNESDB_SLIDE_ROOM, "no room");
_Static_assert(STORAGE_PAD(SLIDE_SLOT) <= ITUNESDB_SLIDE_ROOM + SLIDE_PIXELS * sizeof(fb_data),
               "no room for the whole slot");

/* of the slide in that place, with an index_header in front of them */
struct slide_colour {
    uint64_t key;
    uint32_t colour;
    uint32_t made;      /* SLIDE_MADE if the slot held this key's slide,
                           verified or made, when written; for an unsure
                           one SLIDE_UNSURE_MADE and its hash, 0 in older
                           firmware's files */
};

/* an ArtworkDB image */
struct art_image {
    uint32_t id;
    uint32_t offset;
    uint16_t file;
    uint16_t format;
    uint32_t source;    /* the size of the image Finder made it from */
    /* a smaller frame of it, to check that one against */
    uint32_t small_offset;
    uint16_t small_file; /* 0 for none */
    uint16_t small_format;
    /* its frame over FRAME_MAX, of large_hdr's format */
    struct large_entry large;
};

#define COVERS_FILE      ROCKBOX_DIR "/covers.dat"
#define COVERS_FRAMES    ROCKBOX_DIR "/covers_frames.dat"
#define COVERS_SLIDES    ROCKBOX_DIR "/covers_slides.dat"
#define COVERS_MAGIC     0x56434252 /* "RBCV" */
/* 4: slides at the stock centre's size in smaller slots, and colours of the
   frames: version 3's covers are all made again, once, as at a first start */
#if (LCD_WIDTH == 375) && (LCD_HEIGHT == 320)
#define COVERS_VERSION   0x104
#else
#define COVERS_VERSION   4
#endif
/* a frame's place: whole sectors, so that it's one read */
#define COVER_SLOT       ((off_t)ALIGN_UP(FRAME_MAX * sizeof(fb_data), \
                                          READ_ALIGN))
/* the numbers of their slides, past Finder's, which have 16 bits */
#define COVER_SLIDE_BASE (1 << 20)
/* places at most: a file's offsets stop at 2 GB, and a table read damaged
   can't point past them; and 16 bits in a song's picture's entry */
#define COVERS_SLOTS_MAX 26000
#if COVERS_SLOTS_MAX >= 0x8000
#error "a song's picture's slot has 15 bits (PICTURE_MARK)"
#endif
/* the free space a new place leaves at least, in KB: the files grew till the
   disk was full, and then Play Counts and the database had none */
#define COVERS_FREE_MIN  tagcache_caches_floor_kb()

struct covers_header {
    uint32_t magic;     /* as an index_header */
    uint32_t version;
    uint32_t count;
    int32_t commitid;   /* COVERS_CUT_SHORT while a making isn't over */
    uint64_t making;    /* the album being made then, 0 for none */
    uint32_t making_stamp;
    uint32_t making_tries; /* the makings cut short at it, one after another */
};

struct cover_entry {
    uint64_t key;       /* the album's */
    uint32_t stamp;     /* of what it was made from */
    uint32_t slot;      /* of its frame and slide, from 1; 0 for none found */
    uint16_t width;     /* of the frame; COVER_GIVEN_UP with no slot */
    uint16_t height;
    uint32_t colour;
    uint32_t image;     /* the stamp of the folder's image it was made of, or
                           0: one saved again since is made again */
};
/* an album whose making was cut short twice, by a cover that crashed the
   decoder or hung it: not tried again until its songs change */
#define COVER_GIVEN_UP   0xffff
/* one whose cover is in a format that isn't shown, PNG or progressive JPEG:
   counted for Updating Library's message only as it becomes so */
#define COVER_UNSHOWN    0xfffe
/* one with no slot, every one taken, as SONG_NO_PLACE */
#define COVER_NO_PLACE   0xfffd
/* the sum of the images outside Finder's folder the covers were last made
   with: changed, as by a cover saved again, they're looked at again */
#define COVERS_IMAGES    ROCKBOX_DIR "/covers_images.dat"

/* The songs the covers are made for, each by its own picture: every song
   Finder has no cover of. A song with no picture has an entry too, so that
   the next making doesn't read its tags again. The file, written whole:
   - its header;
   - the songs' entries (struct song_record), by their paths' hashes;
   - those of them with a cover or a reason it has none, as kept in memory
     for the songs that play (struct covers_song_ram), in the same order;
   - the pictures they have (struct song_picture), by their slots.
   Its slots are those of COVERS_FRAMES and COVERS_SLIDES, which the albums'
   covers take too, an album's being the same slot as its song's. */
#define COVERS_SONGS     ROCKBOX_DIR "/covers_songs.dat"
#define SONGS_MAGIC      0x53434252 /* "RBCS" */
#define SONGS_VERSION    2
/* The pane's picture (COVER_LARGE_SIDE) of each of the songs' pictures, as
   Finder's large frame for the menus' pane: a header, written last, then the
   pixels, each in whole sectors. Numbered apart from the slots, which the
   albums' covers take too: by slot, each album's left a blank place,
   hundreds of MB for a library whose albums an older firmware made. */
#define COVERS_LARGE     ROCKBOX_DIR "/covers_large.dat"
#define COVER_LARGE_MAGIC 0x4c434252 /* "RBCL" */
#define COVER_LARGE_SIDE ITUNESDB_LARGE_SIDE
#define COVER_LARGE_SLOT ((off_t)ALIGN_UP(sizeof(struct large_slot) \
                          + COVER_LARGE_SIDE * COVER_LARGE_SIDE * sizeof(fb_data), \
                          2048))
/* the large pictures at most, as a file's offsets stop at 2 GB */
#define COVERS_LARGE_MAX ((uint32_t)(0x7fffffff / COVER_LARGE_SLOT))
/* the covers a computer prepared (covers_table.h), and its file while it's
   written */
#define COVERS_INBOX     ROCKBOX_DIR "/covers_inbox.dat"
#define COVERS_INBOX_TMP ROCKBOX_DIR "/covers_inbox.tmp"
/* in a song's entry: seen by the making going on, which no file has */
#define SONG_SEEN        0x80
/* its file changed since its cover was made, which a making cut short
   hasn't made again: none shown, as the song's tags may not be read yet
   to tell (song_cover()) */
#define SONG_STALE       0x40
/* none, its picture new with every slot taken: made again by a making that
   begins with one free, rather than decoded again at every one */
#define SONG_NO_PLACE    0x20

struct songs_header {
    uint32_t magic;
    uint32_t version;
    uint32_t count;     /* songs */
    uint32_t shown;     /* of them with a cover or a reason */
    uint32_t pictures;
    /* covers.dat's entries' sum when this was written with them: another's,
       as an older firmware's making, may have given their slots to other
       covers, and then neither this nor COVERS_LARGE is taken */
    uint32_t covers;
    uint32_t sum;       /* of the songs' entries */
    uint32_t shown_sum; /* of the rest */
    uint32_t whole;     /* 0 for a making cut short */
    /* the song whose picture was being decoded, and how many makings were
       cut short at it one after another: given up at two */
    uint32_t making_mtime;
    uint64_t making;
    uint32_t making_tries;
    /* SONGS_REVISION for a whole making's, or for one with none to make
       (itunesdb_covers_skip()); 0 for an older firmware's, whose making left
       the songs and albums past its room out until the library changed */
    uint32_t revision;
};
/* of a making that takes every song and album: an older one's is made again
   once, at the next Updating Library */
#define SONGS_REVISION   1

struct song_record {
    uint64_t path;      /* itunesdb_path_hash() */
    uint32_t size;      /* of the file */
    uint32_t mtime;     /* of the file, as the database has it; 0 for none
                           known, read again by the next making */
    uint32_t pic_pos;   /* where the picture is in the file, 0 for the
                           folder's image */
    uint32_t pic_size;  /* its bytes */
    uint32_t source;    /* the stamp of the folder's image, 0 for the song's
                           own picture or none */
    uint32_t crc, adler; /* of its bytes, as covers_crc32() and _adler32() */
    uint32_t word;      /* COVERS_WORD() */
    uint32_t check;     /* covers_file_check() */
    uint32_t unused;
};

struct song_picture {
    uint16_t slot;
    uint16_t large;     /* its place in COVERS_LARGE, from 1; 0 for none */
    uint16_t width, height; /* of its frame */
    uint32_t colour;
    uint32_t crc;       /* which its large picture's header has */
};

struct large_slot {
    uint32_t magic;
    uint16_t width, height;
    uint32_t crc, adler;
};


static struct art_header art_hdr;
/* of the import going on, then of the file loaded */
static struct large_header large_hdr;

/* the name of an ithmb file in an ArtworkDB mhod, which unlike iTunesDB
   says how it is encoded */
static void read_artwork_name(off_t pos, off_t end, char *buf, size_t size)
{
    const unsigned char *p = db_record(pos, "mhod", 36);
    buf[0] = '\0';
    /* the record within its mhni, which ends at end, and the name within it,
       as an iTunesDB string (mhod_string_size()) */
    if (!p || record_end(pos, p, end) < 0)
        return;
    const uint32_t total = le32(p + 8);
    size_t len = total > 36 ? MIN(le32(p + 24), total - 36) : 0;
    if (p[28] == 2)
    {
        size_t units = MIN(len / 2, (size - 1) / 3);
        p = db_get(pos + 36, units * 2);
        if (p)
            *utf16LEdecode(p, (unsigned char *)buf, units) = '\0';
    }
    else
    {
        len = MIN(len, size - 1);
        p = db_get(pos + 36, len);
        if (p)
        {
            memcpy(buf, p, len);
            buf[len] = '\0';
        }
    }
}

/* the index's slot of a format of frames, taken if it is new and there is
   room; -1 without */
static int art_format_of(uint32_t format, uint32_t width, uint32_t height)
{
    for (uint32_t i = 0; i < art_hdr.nformats; i++)
    {
        if (art_hdr.formats[i].format == format)
            return art_hdr.formats[i].width == width
                   && art_hdr.formats[i].height == height ? (int)i : -1;
    }
    if (art_hdr.nformats == ART_FORMATS)
        return -1;
    struct art_format *f = &art_hdr.formats[art_hdr.nformats];
    f->format = format;
    f->width = width;
    f->height = height;
    return art_hdr.nformats++;
}

/* The sizes of the ithmb files, each looked up once: in a sync Finder lists
   the frames of the covers before it writes them, and a frame past the end
   of its file left playback to decode the track's own JPEG, for seconds.
   Room for the files of both sets, the new one and the one set aside. */
static struct { uint32_t format, file; off_t size; } ithmb_sizes[32];
static int ithmb_count;

#ifdef HAVE_SYNCED_MENU_COVERS
/* the index's frames set aside are shown: the folder is there */
static bool art_aside_shown;
/* the index loaded was placed by an import that looked for every song left
   out in all of the folder: the songs it shows from there are all there
   are. Known as the index loads, in any boot (aside_load()). */
static bool art_aside_whole;
/* the sum (art_sum()) of such an index, as this boot's import placed it; 0
   for none. The old covers' record keeps it for the boots after. */
static uint32_t aside_whole_sum;
#endif

/* the path of the ithmb file of a format and number, in the folder that
   the number's mark says; false if it doesn't fit */
static bool ithmb_path(char *path, size_t size, uint32_t format,
                       uint32_t file)
{
#ifdef HAVE_SYNCED_MENU_COVERS
    const char *dir = file & ART_ASIDE ? SYNCED_COVERS_ASIDE_DIR : ARTWORK_DIR;
#else
    const char *dir = ARTWORK_DIR;
#endif
    return (size_t)snprintf(path, size, "%s/F%lu_%lu.ithmb", dir,
                            (unsigned long)format,
                            (unsigned long)(file & ART_FILE_MAX)) < size;
}

static off_t ithmb_size(uint32_t format, uint32_t file)
{
    for (int i = 0; i < ithmb_count; i++)
    {
        if (ithmb_sizes[i].format == format && ithmb_sizes[i].file == file)
            return ithmb_sizes[i].size;
    }
    char path[64];
    int fd = ithmb_path(path, sizeof(path), format, file)
             ? open(path, O_RDONLY) : -1;
    off_t size = fd >= 0 ? ffilesize(fd) : 0;
    if (fd >= 0)
        close(fd);
    if (ithmb_count < (int)ARRAYLEN(ithmb_sizes))
    {
        ithmb_sizes[ithmb_count].format = format;
        ithmb_sizes[ithmb_count].file = file;
        ithmb_sizes[ithmb_count].size = size;
        ithmb_count++;
    }
    return size;
}

/* a frame's bytes, all in its file, from an even offset, as its pixels are
   read as halfwords. In 64 bits: the iPod's off_t has 32, and an offset of
   2 GB or more turned negative passed */
static bool frame_in_file(uint32_t format, uint32_t file, uint32_t offset,
                          uint32_t size)
{
    if (offset & 1)
        return false;
    const off_t have = ithmb_size(format, file);
    return have >= 0 && (uint64_t)offset + size <= (uint64_t)have;
}

/* the largest frame in the mhii at pos, which ends at end, that its file
   has; its files' numbers with mark (ART_ASIDE or 0) */
static bool read_image(off_t pos, off_t end, struct art_image *image,
                       uint32_t mark)
{
    struct { uint32_t format, offset, size, width, height, file;
             uint32_t vpad, hpad; } frames[8];
    int nframes = 0;
    char name[48];
    const unsigned char *p = db_record(pos, "mhii", 52);
    if (!p)
        return false;
    uint32_t header_len = le32(p + 4);
    int children = le32(p + 12);
    image->id = le32(p + 16);
    image->source = le32(p + 48);

    off_t child = next_record(pos, header_len, end);
    for (int i = 0; i < children && nframes < (int)ARRAYLEN(frames); i++)
    {
        p = db_record(child, "mhod", 14);
        const off_t next = p ? record_end(child, p, end) : -1;
        if (next < 0)
            break;
        /* a frame: its mhni after the mhod's header, within it */
        const off_t mhni = (p[12] | p[13] << 8) == 2
                           ? next_record(child, le32(p + 4), next) : -1;
        if (mhni >= 0 && (p = db_record(mhni, "mhni", 36)))
        {
            const off_t mhni_end = record_end(mhni, p, next);
            const off_t name_at = next_record(mhni, le32(p + 4), mhni_end);
            frames[nframes].format = le32(p + 16);
            frames[nframes].offset = le32(p + 20);
            frames[nframes].size = le32(p + 24);
            frames[nframes].vpad = p[28] | p[29] << 8;
            frames[nframes].hpad = p[30] | p[31] << 8;
            frames[nframes].height = p[32] | p[33] << 8;
            frames[nframes].width = p[34] | p[35] << 8;
            /* ":F1029_1.ithmb" or "F1029_1.ithmb" */
            read_artwork_name(name_at, mhni_end, name, sizeof(name));
            const char *n = strrchr(name, '_');
            const int file = n ? atoi(n + 1) : 0;
            frames[nframes].file = file | mark;
            if (file > 0 && file <= ART_FILE_MAX)
                nframes++;
        }
        child = next;
    }

    /* the largest RGB565 frame of the image, which is 200x200 where Finder
       made one and else 100x100: it makes the large ones of some covers
       later in a sync, so the first image doesn't tell for all */
    int best = -1, small = -1;
    memset(&image->large, 0, sizeof(image->large));
    for (int i = 0; i < nframes; i++)
    {
        /* A frame larger than the covers': never one of those below. Its
           picture is where the record says, as Finder's 320x240 frames of
           a square cover have it (paddings 0 and 40, height 240, width
           field 280): the paddings before the picture, each field to its
           far edge, and the frame the same padding again after it. Only
           the padding across is seen in those; a frame padded down is read
           the same way by guess, and one that isn't of that size by this
           reading isn't taken: its track's cover is decoded. */
        const uint32_t pitch = frames[i].width + frames[i].hpad;
        const uint32_t rows = frames[i].height + frames[i].vpad;
        /* the photo's 1013 frame, as its fields have it: width 176, height
           198, vpad 22, the picture 176x176 at row 22; taken square only, as
           it is turned upright in place */
        const bool turned = large_format_turned(frames[i].format);
        if (frames[i].size > FRAME_MAX * 2 || turned)
        {
            const uint32_t width = frames[i].width - frames[i].hpad;
            const uint32_t height = frames[i].height - frames[i].vpad;
            if (!image->large.file && frames[i].file <= 255
                && frames[i].hpad < frames[i].width && frames[i].hpad <= 255
                && frames[i].vpad < frames[i].height && frames[i].vpad <= 255
                && width >= 2 && height >= 2
                && (!turned || width == height)
                && LARGE_TAKEN(width, height)
                && pitch <= 2 * LCD_WIDTH
                && frames[i].size == pitch * rows * 2
                && (!large_hdr.format
                    || (large_hdr.format == frames[i].format
                        && large_hdr.pitch == pitch))
                && frame_in_file(frames[i].format, frames[i].file,
                                 frames[i].offset, frames[i].size))
            {
                large_hdr.format = frames[i].format;
                large_hdr.pitch = pitch;
                image->large.offset = frames[i].offset;
                image->large.width = width;
                image->large.height = height;
                image->large.x = frames[i].hpad;
                image->large.y = frames[i].vpad;
                image->large.file = frames[i].file;
#ifdef ITUNESDB_LARGE_REDUCED
                /* a whole frame that halves into the frame's room: a format
                   of the index, for the slides (slide_large_format()) */
                if (!frames[i].hpad && !frames[i].vpad
                    && !(width % 2) && !(height % 2)
                    && (width / 2) * (height / 2) <= FRAME_MAX)
                    art_format_of(frames[i].format, width, height);
#endif
            }
            continue;
        }
        /* a cover that isn't square, 200x189 say, Finder pads with white
           to the square frame: that whole frame is the cover, as on the
           stock firmware, where it was left out for its size */
        if (frames[i].size != frames[i].width * frames[i].height * 2)
        {
            /* the least side to 1024 whose square holds the frame */
            uint32_t side = MAX(frames[i].width, frames[i].height), top = 1024;
            while (side < top)
            {
                const uint32_t mid = side + (top - side) / 2;
                if (mid * mid * 2 < frames[i].size)
                    side = mid + 1;
                else
                    top = mid;
            }
            if (side * side * 2 == frames[i].size)
                frames[i].width = frames[i].height = side;
        }
        uint32_t pixels = frames[i].width * frames[i].height;
        /* nor of a shape no cover has, which scaling couldn't take */
        if (frames[i].width < 2 || frames[i].height < 2
            || frames[i].width > 2 * frames[i].height
            || frames[i].height > 2 * frames[i].width)
            continue;
        if (frames[i].size != pixels * 2 || pixels > FRAME_MAX
            || !frame_in_file(frames[i].format, frames[i].file,
                              frames[i].offset, frames[i].size)
            || art_format_of(frames[i].format, frames[i].width,
                             frames[i].height) < 0)
            continue;
        if (best < 0 || pixels > frames[best].width * frames[best].height)
            best = i;
        if (small < 0 || pixels < frames[small].width * frames[small].height)
            small = i;
    }
    if (best < 0)
        return false;
    image->offset = frames[best].offset;
    image->file = frames[best].file;
    image->format = frames[best].format;
    /* all of it set: the index is compared whole with the last one */
    image->small_offset = 0;
    image->small_file = 0;
    image->small_format = 0;
    if (small != best
        && frames[small].width * frames[small].height <= SMALL_FRAME_MAX)
    {
        image->small_offset = frames[small].offset;
        image->small_file = frames[small].file;
        image->small_format = frames[small].format;
    }
    return true;
}

static int cmp_image(const void *a, const void *b)
{
    uint32_t x = ((const struct art_image *)a)->id;
    uint32_t y = ((const struct art_image *)b)->id;
    return (x > y) - (x < y);
}

static struct art_image *find_image(struct art_image *images, int count,
                                    uint32_t id)
{
    if (id == ART_MISSING)
        return NULL;
    int lo = 0, hi = count - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        if (images[mid].id == id)
            return &images[mid];
        if (images[mid].id < id)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

/* the tracks by dbid */
static int cmp_track_dbid(const void *a, const void *b)
{
    const uint64_t x = db.tracks[*(const uint32_t *)a].dbid;
    const uint64_t y = db.tracks[*(const uint32_t *)b].dbid;
    return (x > y) - (x < y);
}

/* of the n tracks in order, sorted by dbid, the first with that one or a
   greater */
static int first_of_song(const uint32_t *order, int n, uint64_t song)
{
    int lo = 0, hi = n;
    while (lo < hi)
    {
        const int mid = (lo + hi) / 2;
        if (db.tracks[order[mid]].dbid < song)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

/* A track whose cover is the image that names its dbid: one with only that
   (ART_BY_SONG); and, where Rebuild Synced Covers can put the old artwork
   back, any that has an image naming it, before the one its link gives. A
   sync over the empty ArtworkDB may have cleared the links or given them
   to images that never came, while the old images still name their songs.
   The Video's and the Photo's ArtworkDB, as Finder and iOpenPod write it,
   has an image of each song, naming it; the classic's are shared by an
   album's songs, each naming one of them, and go by the link. */
static bool art_by_song(const struct track *t)
{
#ifdef HAVE_SYNCED_MENU_COVERS
    return t->dbid || t->art == ART_BY_SONG;
#else
    return t->art == ART_BY_SONG;
#endif
}

/* those tracks as read_images() reads ArtworkDB: by dbid, each with the
   image found that names it, 0 for none */
struct art_songs {
    int handle;     /* 0 with none of them, or no memory for them */
    uint32_t *order;
    uint32_t *image;
    int count;
};

static void art_songs_begin(struct art_songs *s)
{
    memset(s, 0, sizeof(*s));
    int n = 0;
    for (int i = 0; i < db.count; i++)
        n += art_by_song(&db.tracks[i]);
    if (!n || (s->handle = db_alloc(n * 2 * sizeof(uint32_t))) <= 0)
    {
        s->handle = 0;
        return;
    }
    core_pin(s->handle);
    s->order = core_get_data(s->handle);
    s->image = s->order + n;
    for (int i = 0; i < db.count; i++)
    {
        if (art_by_song(&db.tracks[i]))
            s->order[s->count++] = i;
    }
    memset(s->image, 0, n * sizeof(uint32_t));
    qsort_yielding(s->order, n, sizeof(uint32_t), cmp_track_dbid);
}

/* an image naming the song: each track of it takes the last such, unless
   it has the one its link gives */
static void art_song_found(struct art_songs *s, uint64_t song, uint32_t id)
{
    for (int k = first_of_song(s->order, s->count, song);
         k < s->count && db.tracks[s->order[k]].dbid == song; k++)
    {
        const uint32_t link = db.tracks[s->order[k]].art;
        if (!s->image[k] || s->image[k] != link)
            s->image[k] = id;
    }
}

static void art_songs_free(struct art_songs *s)
{
    if (s->handle <= 0)
        return;
    core_unpin(s->handle);
    core_free(s->handle);
    s->handle = 0;
}

#ifdef HAVE_SYNCED_MENU_COVERS
/* Rebuild Synced Covers' record of the old covers: the image of the old
   ArtworkDB each song showed when it was set aside, by dbid, as the import
   found it with the links iTunesDB had then. A sync may clear or rewrite
   the links, and the old images are numbered anew behind a new set's, so
   while the old set is set aside or back in place since, a song's old
   cover is its recorded image, else an image naming it; never one that its
   link alone gives. Rebuild leaves the header alone, which the first
   import under the same iTunesDB fills in; one under another iTunesDB, or
   an older firmware's set-aside, lists no song. Of the old ArtworkDB that
   has its size and time. It also says, for the boots that don't import,
   which index an import placed after looking for every song left out in
   all of that folder. */
#define COVERS_OLD      ROCKBOX_DIR "/covers_old.dat"
#define OLD_MAGIC       0x4f434252 /* "RBCO" */
#define OLD_VERSION     2   /* 2: whole */
struct old_header {
    uint32_t magic;
    uint32_t version;
    uint32_t made;      /* 1 once an import listed the songs */
    uint32_t count;     /* the songs after it, by dbid */
    uint32_t art_size;  /* the old ArtworkDB, as file_stamp_in() has it */
    uint32_t art_mtime;
    uint32_t db_size;   /* iTunesDB as it was set aside, as db_stamp() */
    uint32_t db_mtime;
    uint32_t whole;     /* aside_whole_sum, as the index was placed */
};
struct old_cover {
    uint64_t song;      /* its dbid */
    uint32_t image;     /* the old ArtworkDB's id */
    uint32_t unused;
};
#define OLD_BLOCK       16 /* read or written at a time */

static bool old_header_read(int fd, struct old_header *h)
{
    return read(fd, h, sizeof(*h)) == sizeof(*h) && h->magic == OLD_MAGIC
           && h->version == OLD_VERSION && h->count <= COUNT_MAX
           && (!h->made || ffilesize(fd) == (off_t)(sizeof(*h)
                                + h->count * sizeof(struct old_cover)));
}

/* the record read through in the songs' dbid order */
struct old_reader {
    int fd;
    uint32_t left;
    int at, got;
    struct old_cover block[OLD_BLOCK];
};

static void old_reader_open(struct old_reader *r)
{
    struct old_header h;
    r->left = 0;
    r->at = r->got = 0;
    r->fd = open(COVERS_OLD, O_RDONLY);
    if (r->fd >= 0 && old_header_read(r->fd, &h) && h.made)
        r->left = h.count;
}

/* the image recorded of the song, 0 for none; asked of the songs in their
   dbid order */
static uint32_t old_reader_find(struct old_reader *r, uint64_t song)
{
    for (;;)
    {
        if (r->at == r->got)
        {
            const int n = MIN(r->left, (uint32_t)OLD_BLOCK);
            const ssize_t size = n * sizeof(*r->block);
            if (!n || read(r->fd, r->block, size) != size)
            {
                r->left = 0;
                return 0;
            }
            r->left -= n;
            r->got = n;
            r->at = 0;
        }
        const struct old_cover *c = &r->block[r->at];
        if (c->song >= song)
            return c->song == song ? c->image : 0;
        r->at++;
    }
}

static void old_reader_close(struct old_reader *r)
{
    if (r->fd >= 0)
        close(r->fd);
}
#endif /* HAVE_SYNCED_MENU_COVERS */

/* each its image; one with only its dbid and none found has one still to
   come, and none at all with no memory to look for it. by_record, as the
   old set is back in place (COVERS_OLD): a track's recorded image, else
   the one naming it, never one its link alone gives. */
static void art_songs_end(struct art_songs *s, bool by_record)
{
    for (int i = 0; (by_record || s->handle <= 0) && i < db.count; i++)
    {
        struct track *t = &db.tracks[i];
        if (by_record ? s->handle <= 0 || !art_by_song(t)
                      : t->art == ART_BY_SONG)
            t->art = 0;
    }
    if (s->handle <= 0)
    {
        if (by_record)
            health_note("covers: no memory to find the old covers by their"
                        " record: none shown until an import has it");
        return;
    }
#ifdef HAVE_SYNCED_MENU_COVERS
    struct old_reader r = { .fd = -1 };
    if (by_record)
        old_reader_open(&r);
#endif
    for (int k = 0; k < s->count; k++)
    {
        struct track *t = &db.tracks[s->order[k]];
        uint32_t recorded = 0;
#ifdef HAVE_SYNCED_MENU_COVERS
        if (by_record)
            recorded = old_reader_find(&r, t->dbid);
#endif
        if (recorded)
            t->art = recorded;
        else if (s->image[k])
            t->art = s->image[k];
        else if (by_record)
            t->art = 0;
        else if (t->art == ART_BY_SONG)
            t->art = ART_MISSING;
    }
#ifdef HAVE_SYNCED_MENU_COVERS
    old_reader_close(&r);
#endif
    art_songs_free(s);
}

/* The image list of the ArtworkDB at path, read through the database's
   cache: its first mhii, with where its mhsd ends and how many it lists; -1
   without one */
static off_t image_list_open(const char *path, off_t *end, int *listed)
{
    const unsigned char *p;
    close(db.fd);
    db.fd = open(path, O_RDONLY);
    db.cache_pos = db.cache_len = 0;
    if (db.fd < 0 || !(p = db_record(0, "mhfd", 24)))
        return -1;
    const off_t file_end = record_end(0, p, MH_FILE_END);
    off_t pos = next_record(0, le32(p + 4), file_end);
    const int sections = le32(p + 20);
    for (int i = 0; i < sections; i++)
    {
        p = db_record(pos, "mhsd", 14);
        const off_t next = p ? record_end(pos, p, file_end) : -1;
        if (next < 0)
            break;
        const off_t list = next_record(pos, le32(p + 4), next);
        if ((p[12] | p[13] << 8) == 1 && (p = db_record(list, "mhli", 12)))
        {
            if (le32(p + 8) > COUNT_MAX)
                return -1;
            *end = next;
            *listed = le32(p + 8);
            return next_record(list, le32(p + 4), next);
        }
        pos = next;
    }
    return -1;
}

/* ArtworkDB's images, sorted by id, with room for *extra more behind them,
   or none, *extra 0, without the memory for them; the tracks' art by
   art_songs_end(). Returns the handle of their memory. */
static int read_images(struct art_image **images, int *count, int *extra,
                       bool by_record)
{
    off_t end;
    int n;
    off_t item = image_list_open(ARTWORKDB_FILE, &end, &n);
    if (item < 0)
        return -1;
    int handle = *extra ? db_alloc_spare((n + *extra) * sizeof(struct art_image)
                                         + 1)
                        : db_alloc(n * sizeof(struct art_image) + 1);
    if (handle <= 0 && *extra)
    {
        *extra = 0;
        handle = db_alloc(n * sizeof(struct art_image) + 1);
    }
    if (handle <= 0)
        return -1;
    core_pin(handle);
    *images = core_get_data(handle);
    struct art_songs songs;
    art_songs_begin(&songs);
    for (int k = 0; k < n; k++)
    {
        const unsigned char *p = db_record(item, "mhii", 28);
        const off_t item_end = p ? record_end(item, p, end) : -1;
        if (item_end < 0)
            break;
        uint64_t song = le32(p + 20) | (uint64_t)le32(p + 24) << 32;
        if (read_image(item, item_end, &(*images)[*count], 0))
        {
            if (songs.count && song)
                art_song_found(&songs, song, (*images)[*count].id);
            (*count)++;
        }
        item = item_end;
        if ((k & 255) == 0)
        {
            reading(1, k, n);
            yield();
        }
    }
    art_songs_end(&songs, by_record);
    qsort(*images, *count, sizeof(struct art_image), cmp_image);
    return handle;
}

/* how an import finds the songs' old covers (COVERS_OLD) */
enum old_record {
    OLD_NO_RECORD,      /* by the images naming them, of a set aside */
    OLD_RECORD_ASIDE,   /* by the record, of the folder set aside */
    OLD_RECORD_IN_PLACE /* by the record, of ArtworkDB, put back */
};

/* What an import's index takes of the artwork Rebuild Synced Covers set
   aside (synced_covers.h): none where there is none */
struct aside_plan {
    bool aside;     /* it is there */
    bool back;      /* this import put it back (art_nothing_came()) */
    bool none_new;  /* ArtworkDB lists no image */
    enum old_record record;
    int extra;      /* the most of its images the index has room for */
    int refused;    /* the room read_images() had no memory for, 0 */
    int images;     /* of them, those behind the new ones */
    bool whole;     /* every track left out looked for in all of it */
};

#ifdef HAVE_SYNCED_MENU_COVERS
#define ASIDE_ARTWORKDB SYNCED_COVERS_ASIDE_DIR "/ArtworkDB"

/* The images ArtworkDB at path lists, by its headers alone, through a file
   of its own: -1 without the file, -2 for one not of Apple's shape or cut
   short, as one a sync is writing */
static int artworkdb_listed(const char *path)
{
    unsigned char h[24];
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    const off_t size = ffilesize(fd);
    int listed = -2;
    uint32_t total = 0, sections = 0;
    off_t pos = 0;
    if (read(fd, h, sizeof(h)) == sizeof(h) && !memcmp(h, "mhfd", 4)
        && le32(h + 4) >= sizeof(h) && le32(h + 8) <= (uint64_t)size)
    {
        total = le32(h + 8);
        pos = le32(h + 4);
        sections = MIN(le32(h + 20), 8u);
    }
    for (uint32_t i = 0; i < sections && listed == -2; i++)
    {
        /* each mhsd within the file's records, its list's header in it */
        if ((uint32_t)pos > total || lseek(fd, pos, SEEK_SET) != pos
            || read(fd, h, 16) != 16 || memcmp(h, "mhsd", 4) || le32(h + 4) < 14
            || le32(h + 8) < le32(h + 4) + 12
            || le32(h + 8) > total - (uint32_t)pos)
            break;
        const uint32_t next = pos + le32(h + 8);
        if ((h[12] | h[13] << 8) == 1)
        {
            const off_t list = pos + le32(h + 4);
            if (lseek(fd, list, SEEK_SET) != list || read(fd, h, 12) != 12
                || memcmp(h, "mhli", 4))
                break;
            listed = MIN(le32(h + 8), (uint32_t)COUNT_MAX);
        }
        pos = next;
    }
    close(fd);
    return listed;
}

bool itunesdb_art_none(void)
{
    const int listed = artworkdb_listed(ARTWORKDB_FILE);
    return listed == -1 || listed == 0;
}

/* a word as ArtworkDB has them, little-endian */
static void art_put32(unsigned char *p, uint32_t v)
{
    v = htole32(v);
    memcpy(p, &v, sizeof(v));
}

/* An ArtworkDB that lists nothing, of the sizes Finder's records have:
   mhfd of 132 bytes, then an mhsd of 96 for each of the images (1), the
   photo albums (2) and the frames' files (3), each with its list's header
   of 92 and nothing in it, where Finder lists its files. iOpenPod writes
   this shape with no image. +0x0c is 0, which the iPod's own import
   requires; +0x10 and +0x30 as the computer wrote them, and its next
   image's number at +0x1c, so that none of the old ones is given again.
   The words Finder has at +0x20 to +0x2f and +0x3c to +0x43, its
   library's by their look, are 0, as in a new one. */
#define EMPTY_ROOT      132
#define EMPTY_SET       96
#define EMPTY_LIST      92
#define EMPTY_SIZE      (EMPTY_ROOT + 3 * (EMPTY_SET + EMPTY_LIST))

bool itunesdb_art_empty_write(void)
{
    uint32_t root = 6, flag = 1, next_id = 100;
    unsigned char db_bytes[EMPTY_SIZE];
    const int fd = open(ASIDE_ARTWORKDB, O_RDONLY);
    if (fd >= 0)
    {
        if (read(fd, db_bytes, 0x34) == 0x34 && !memcmp(db_bytes, "mhfd", 4)
            && le32(db_bytes + 4) >= 0x34 && !le32(db_bytes + 0x0c))
        {
            root = le32(db_bytes + 0x10);
            flag = le32(db_bytes + 0x30);
            next_id = MAX(le32(db_bytes + 0x1c), next_id);
        }
        close(fd);
    }
    memset(db_bytes, 0, sizeof(db_bytes));
    memcpy(db_bytes, "mhfd", 4);
    art_put32(db_bytes + 4, EMPTY_ROOT);
    art_put32(db_bytes + 8, EMPTY_SIZE);
    art_put32(db_bytes + 0x10, root);
    art_put32(db_bytes + 0x14, 3);
    art_put32(db_bytes + 0x1c, next_id);
    art_put32(db_bytes + 0x30, flag);
    static const char lists[3][5] = { "mhli", "mhla", "mhlf" };
    for (int i = 0; i < 3; i++)
    {
        unsigned char *set = db_bytes + EMPTY_ROOT
                             + i * (EMPTY_SET + EMPTY_LIST);
        memcpy(set, "mhsd", 4);
        art_put32(set + 4, EMPTY_SET);
        art_put32(set + 8, EMPTY_SET + EMPTY_LIST);
        set[12] = i + 1;
        memcpy(set + EMPTY_SET, lists[i], 4);
        art_put32(set + EMPTY_SET + 4, EMPTY_LIST);
    }
    struct fw w;
    const bool ok = fw_open(&w, ARTWORKDB_FILE, FW_CACHE, NULL, 0)
                    && fw_put(&w, db_bytes, sizeof(db_bytes));
    return fw_close(&w, ok);
}

bool itunesdb_art_none_remove(void)
{
    /* what a cut left of its writing (fw_open()) */
    remove(ARTWORKDB_FILE ".tmp");
    if (!itunesdb_art_none())
        return false;
    return !file_exists(ARTWORKDB_FILE) || remove(ARTWORKDB_FILE) == 0;
}

static int cmp_image_id(const void *a, const void *b)
{
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

/* the id is one of the m sorted */
static bool id_among(const uint32_t *ids, int m, uint32_t id)
{
    int lo = 0, hi = m - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (ids[mid] == id)
            return true;
        if (ids[mid] < id)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return false;
}

static bool old_record_put(int fd, const struct old_cover *block, int n)
{
    const ssize_t size = n * sizeof(*block);
    return !n || write(fd, block, size) == size;
}

/* The record of the old ArtworkDB set aside, of h's, made with iTunesDB's
   links as they were then: each song's image as the import found it, one
   naming it (art_song_found()), else the one its link gives, of those
   read_image() takes. Through the import's memory, the index's formats
   left as they were. False if it isn't written. */
static bool old_record_make(const struct old_header *made_of)
{
    struct art_songs s;
    art_songs_begin(&s);
    off_t end;
    int listed = 0;
    off_t item = s.handle > 0 ? image_list_open(ASIDE_ARTWORKDB, &end, &listed)
                              : -1;
    const int ids_handle = item >= 0 ? db_alloc(listed * sizeof(uint32_t) + 1)
                                     : 0;
    if (ids_handle <= 0)
    {
        art_songs_free(&s);
        return false;
    }
    core_pin(ids_handle);
    uint32_t *ids = core_get_data(ids_handle);
    const struct art_header hdr = art_hdr;
    const struct large_header large = large_hdr;
    const int sizes = ithmb_count;
    int m = 0;
    for (int k = 0; k < listed; k++)
    {
        const unsigned char *p = db_record(item, "mhii", 28);
        const off_t item_end = p ? record_end(item, p, end) : -1;
        if (item_end < 0)
            break;
        const uint64_t song = le32(p + 20) | (uint64_t)le32(p + 24) << 32;
        struct art_image image;
        if (read_image(item, item_end, &image, ART_ASIDE))
        {
            ids[m++] = image.id;
            if (song)
                art_song_found(&s, song, image.id);
        }
        item = item_end;
        if ((k & 255) == 0)
        {
            reading(1, k, listed);
            yield();
        }
    }
    art_hdr = hdr;
    large_hdr = large;
    ithmb_count = sizes;
    qsort_yielding(ids, m, sizeof(*ids), cmp_image_id);
    /* counted, then written: a song once, its first track's */
    struct old_header h = *made_of;
    h.made = 1;
    h.count = 0;
    struct old_cover block[OLD_BLOCK];
    int fd = -1, n = 0;
    bool ok = true;
    for (int pass = 0; pass < 2 && ok; pass++)
    {
        uint64_t last = 0;
        for (int k = 0; ok && k < s.count; k++)
        {
            const struct track *t = &db.tracks[s.order[k]];
            uint32_t id = s.image[k];
            if (!id && t->art && t->art < ART_MISSING
                && id_among(ids, m, t->art))
                id = t->art;
            if (!id || !t->path || !t->dbid || t->dbid == last)
                continue;
            last = t->dbid;
            if (!pass)
            {
                h.count++;
                continue;
            }
            block[n++] = (struct old_cover){ t->dbid, id, 0 };
            if (n == OLD_BLOCK)
            {
                ok = old_record_put(fd, block, n);
                n = 0;
            }
        }
        if (!pass)
        {
            fd = whole_file_open(COVERS_OLD);
            ok = fd >= 0 && write(fd, &h, sizeof(h)) == sizeof(h);
        }
    }
    ok = ok && old_record_put(fd, block, n);
    core_unpin(ids_handle);
    core_free(ids_handle);
    art_songs_free(&s);
    if (fd < 0 || !whole_file_close(fd, COVERS_OLD, ok))
        return false;
    health_note("covers: the old covers of %lu songs recorded",
                (unsigned long)h.count);
    return true;
}

static bool old_stamp_is(const struct old_header *h, const char *folder)
{
    uint32_t size, mtime;
    return file_stamp_in(folder, "ArtworkDB", &size, &mtime)
           && size == h->art_size && mtime == h->art_mtime;
}

/* The old covers' record as an import begins its index, aside true with
   the old artwork set aside: made, the songs found, while iTunesDB is the
   one it was set aside with; of no song for a set without it. Gone with
   neither that set aside nor back in place. */
static enum old_record old_record_check(bool aside)
{
    struct old_header h;
    const int fd = open(COVERS_OLD, O_RDONLY);
    const bool ok = fd >= 0 && old_header_read(fd, &h);
    if (fd >= 0)
        close(fd);
    if (!aside)
    {
        if (ok && h.made && old_stamp_is(&h, ARTWORK_DIR))
            return OLD_RECORD_IN_PLACE;
        if (fd >= 0)
            remove(COVERS_OLD);
        return OLD_NO_RECORD;
    }
    if (ok && old_stamp_is(&h, SYNCED_COVERS_ASIDE_DIR))
    {
        if (h.made)
            return OLD_RECORD_ASIDE;
        /* the links as they were: the next import tries again */
        if (h.db_size == db_size && h.db_mtime == db_mtime)
        {
            if (old_record_make(&h))
                return OLD_RECORD_ASIDE;
            health_note("covers: the old covers' record not made, for want"
                        " of memory or room; the next import tries again");
            return OLD_NO_RECORD;
        }
    }
    struct old_header none = { OLD_MAGIC, OLD_VERSION, 1, 0, 0, 0, 0, 0, 0 };
    if (file_stamp_in(SYNCED_COVERS_ASIDE_DIR, "ArtworkDB", &none.art_size,
                      &none.art_mtime)
        && whole_file_write(COVERS_OLD, &none, sizeof(none)))
        return OLD_RECORD_ASIDE;
    remove(COVERS_OLD);
    return OLD_NO_RECORD;
}

void itunesdb_old_covers_begin(void)
{
    struct old_header h;
    const int fd = open(COVERS_OLD, O_RDONLY);
    const bool ok = fd >= 0 && old_header_read(fd, &h);
    if (fd >= 0)
        close(fd);
    /* this artwork's, as a put back left it: what the songs showed since */
    if (ok && h.made && old_stamp_is(&h, ARTWORK_DIR))
        return;
    h = (struct old_header){ OLD_MAGIC, OLD_VERSION, 0, 0, 0, 0, 0, 0, 0 };
    if (!file_stamp_in(ARTWORK_DIR, "ArtworkDB", &h.art_size, &h.art_mtime)
        || !db_stamp(&h.db_size, &h.db_mtime)
        || !whole_file_write(COVERS_OLD, &h, sizeof(h)))
        remove(COVERS_OLD);
}

/* The record's header, made or still to make, of the folder set aside */
static bool old_header_aside(int fd, struct old_header *h)
{
    return old_header_read(fd, h)
           && old_stamp_is(h, SYNCED_COVERS_ASIDE_DIR);
}

/* aside_whole_sum into the record of the folder set aside, in its place, as
   itunesdb_art_due() marks the index: one word of the first sector */
static void old_record_whole_put(uint32_t sum)
{
    struct old_header h;
    const off_t at = offsetof(struct old_header, whole);
    const int fd = open(COVERS_OLD, O_RDWR);
    if (fd < 0)
        return;
    if (old_header_aside(fd, &h) && h.whole != sum
        && (lseek(fd, at, SEEK_SET) != at
            || write(fd, &sum, sizeof(sum)) != sizeof(sum)))
        library_write_failed();
    close(fd);
}

/* the record's aside_whole_sum of the folder set aside, 0 without */
static uint32_t old_record_whole(void)
{
    struct old_header h;
    const int fd = open(COVERS_OLD, O_RDONLY);
    const bool ok = fd >= 0 && old_header_aside(fd, &h);
    if (fd >= 0)
        close(fd);
    return ok ? h.whole : 0;
}

/* A song whose cover the new artwork hasn't, by its link or its dbid
   (art_by_song()), whose old one is looked for by its dbid: also one with
   no link, as a sync app that took the links ArtworkDB lacked for none
   leaves a song it has no picture of */
static bool art_left_out(const struct track *t, struct art_image *images,
                         int count)
{
    return t->path && t->dbid
           && (!t->art || !find_image(images, count, t->art));
}

/* of the n images by id in by_id (id << 32 | its track's place), the first
   with that id or a greater */
static int first_of_image(const uint64_t *by_id, int n, uint32_t id)
{
    int lo = 0, hi = n;
    while (lo < hi)
    {
        const int mid = (lo + hi) / 2;
        if ((by_id[mid] >> 32) < id)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

/* in link[]: the track has its image, recorded or the one its link gives
   that names it, and takes no other naming it */
#define LINK_DONE ART_MISSING

/* The images set aside of the tracks the new artwork has no cover of: of
   each, the one the old covers' record has of it, else one naming its
   dbid, the one its link gives if that names it (as art_song_found()),
   else none. Behind the new ones in images, at most room in all, numbered
   on from the last, their files marked ART_ASIDE, the tracks' art their
   numbers. Those numbers are no image's of the old set, so no link may
   give one: a link to an image the new artwork hasn't is none. Whole if
   each one a track needs had room, also with room for none. Through
   memory of the import's. */
static void aside_images_add(struct art_image *images, int *count, int room,
                             struct aside_plan *use)
{
    use->images = 0;
    use->whole = false;
    const int new_count = *count;
    int want = 0;
    for (int i = 0; i < db.count; i++)
        want += art_left_out(&db.tracks[i], images, new_count);
    const int handle = want ? db_alloc(want * (2 * sizeof(uint32_t)
                                               + sizeof(uint64_t))) : 0;
    uint64_t *by_id = NULL;
    uint32_t *order = NULL, *link = NULL;
    int n = 0, recorded = 0;
    if (handle > 0)
    {
        core_pin(handle);
        by_id = core_get_data(handle);
        order = (uint32_t *)(by_id + want);
        link = order + want;
        for (int i = 0; i < db.count; i++)
        {
            if (art_left_out(&db.tracks[i], images, new_count))
                order[n++] = i;
        }
        qsort_yielding(order, n, sizeof(*order), cmp_track_dbid);
        for (int k = 0; k < n; k++)
        {
            const uint32_t art = db.tracks[order[k]].art;
            link[k] = art == ART_MISSING ? 0 : art;
        }
    }
    for (int i = 0; i < db.count; i++)
    {
        struct track *t = &db.tracks[i];
        if (t->art && !find_image(images, new_count, t->art))
            t->art = ART_MISSING;
    }
    if (handle <= 0)
    {
        use->whole = !want;
        return;
    }
    if (use->record == OLD_RECORD_ASIDE)
    {
        struct old_reader r;
        old_reader_open(&r);
        for (int k = 0; k < n; k++)
        {
            const uint32_t id = old_reader_find(&r, db.tracks[order[k]].dbid);
            if (id)
            {
                by_id[recorded++] = (uint64_t)id << 32 | k;
                link[k] = LINK_DONE;
            }
        }
        old_reader_close(&r);
        qsort_yielding(by_id, recorded, sizeof(*by_id), cmp_u64);
    }
    off_t end;
    int listed = 0, k = 0;
    off_t item = image_list_open(ASIDE_ARTWORKDB, &end, &listed);
    uint32_t id = new_count ? images[new_count - 1].id + 1 : 1;
    for (; item >= 0 && k < listed; k++)
    {
        const unsigned char *p = db_record(item, "mhii", 28);
        const off_t item_end = p ? record_end(item, p, end) : -1;
        if (item_end < 0)
            break;
        const uint32_t old_id = le32(p + 16);
        const uint64_t song = le32(p + 20) | (uint64_t)le32(p + 24) << 32;
        const int lo = first_of_song(order, n, song);
        int hi = lo;
        bool named = false;
        for (; hi < n && db.tracks[order[hi]].dbid == song; hi++)
            named |= link[hi] != LINK_DONE;
        const int at = first_of_image(by_id, recorded, old_id);
        const bool kept = at < recorded && (by_id[at] >> 32) == old_id;
        /* one a track needs past the room: the index hasn't them all */
        if ((named || kept) && *count >= room)
            break;
        if ((named || kept) && id < ART_MISSING
            && read_image(item, item_end, &images[*count], ART_ASIDE))
        {
            images[*count].id = id;
            for (int j = lo; j < hi; j++)
            {
                if (link[j] == LINK_DONE)
                    continue;
                db.tracks[order[j]].art = id;
                if (link[j] == old_id)
                    link[j] = LINK_DONE;
            }
            for (int j = at; j < recorded && (by_id[j] >> 32) == old_id; j++)
                db.tracks[order[(uint32_t)by_id[j]]].art = id;
            (*count)++;
            id++;
            use->images++;
        }
        item = item_end;
        if ((k & 255) == 0)
        {
            reading(1, k, listed);
            yield();
        }
    }
    use->whole = item >= 0 && k == listed;
    core_unpin(handle);
    core_free(handle);
}
#endif /* HAVE_SYNCED_MENU_COVERS */

/* the index in formats[] of a format of the ithmb files */
static uint8_t art_format_index(uint32_t format)
{
    for (uint32_t i = 0; i < art_hdr.nformats; i++)
    {
        if (art_hdr.formats[i].format == format)
            return i;
    }
    return 0;
}

/* the tracks with covers, by album and then in iTunesDB's order */
static int cmp_album_track(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    uint32_t ax = db.tracks[x].album, ay = db.tracks[y].album;
    if (ax != ay)
        return (ax > ay) - (ax < ay);
    return (x > y) - (x < y);
}

/* the old slides, sorted by key, as places in the slides file */
static const uint64_t *old_keys;
static int cmp_old_key(const void *a, const void *b)
{
    uint64_t x = old_keys[*(const uint32_t *)a];
    uint64_t y = old_keys[*(const uint32_t *)b];
    return (x > y) - (x < y);
}

/* the albums of the tracks in order, sorted by album */
static int count_albums(const uint32_t *order, int n)
{
    int albums = 0;
    for (int i = 0; i < n; i++)
    {
        if (i == 0 || db.tracks[order[i]].album != db.tracks[order[i - 1]].album)
            albums++;
    }
    return albums;
}

#ifdef ITUNESDB_LARGE_REDUCED
/* the classic's slide sources: of an image's 1060 frame, read halved
   (get_slide_frame()), checked against its 128 px frame, as the Video's 200
   px frames against their 100 px ones. The index of the large frame's format
   in formats[], if its picture is that whole frame and its frame of the
   lists fits small_raw; -1 for the image's frames as on the Video. */
static int slide_large_format(const struct art_image *image)
{
    if (!image->large.file || image->large.x || image->large.y
        || image->large.width != large_hdr.pitch)
        return -1;
    int large = -1, small = -1;
    for (uint32_t i = 0; i < art_hdr.nformats; i++)
    {
        const struct art_format *f = &art_hdr.formats[i];
        if (f->format == large_hdr.format && f->width == image->large.width
            && f->height == image->large.height)
            large = i;
        if (f->format == image->format
            && f->width * f->height <= SMALL_RAW_PIXELS)
            small = i;
    }
    return small >= 0 ? large : -1;
}
#endif

/* an album's slide: what it can be made of, from the first of its tracks */
static void set_slide_sources(struct art_slide *slide,
                              struct art_image *images, int art_count,
                              const uint32_t *order, int tracks)
{
    memset(slide, 0, sizeof(*slide));
    for (int i = 0; i < tracks && i < SLIDE_SOURCES; i++)
    {
        const struct art_image *image = find_image(images, art_count,
                                                   db.tracks[order[i]].art);
#ifdef ITUNESDB_LARGE_REDUCED
        const int large = slide_large_format(image);
        if (large >= 0)
        {
            slide->source[i].large.offset = image->large.offset;
            slide->source[i].large.file = image->large.file;
            slide->source[i].large.format = large;
            slide->source[i].small.offset = image->offset;
            slide->source[i].small.file = image->file;
            slide->source[i].small.format = art_format_index(image->format);
            continue;
        }
#endif
        slide->source[i].large.offset = image->offset;
        slide->source[i].large.file = image->file;
        slide->source[i].large.format = art_format_index(image->format);
        slide->source[i].small.offset = image->small_offset;
        slide->source[i].small.file = image->small_file;
        slide->source[i].small.format = art_format_index(image->small_format);
    }
}

/* the albums put after the old slides, by where the frame of their first
   track's cover lies: its format, its ithmb file and its place there. Each
   is its first track's place in order, with its image's index in images
   above it, which assign_slides() found it by */
static const struct art_image *place_images;

static int cmp_frame_place(const void *a, const void *b)
{
    const uint64_t ea = *(const uint64_t *)a, eb = *(const uint64_t *)b;
    const uint32_t ga = (uint32_t)ea, gb = (uint32_t)eb;
    const struct art_image *x = &place_images[ea >> 32];
    const struct art_image *y = &place_images[eb >> 32];
    if (x->format != y->format)
        return (x->format > y->format) - (x->format < y->format);
    if (x->file != y->file)
        return (x->file > y->file) - (x->file < y->file);
    if (x->offset != y->offset)
        return (x->offset > y->offset) - (x->offset < y->offset);
    return (ga > gb) - (ga < gb);
}

/* An album's slide has two keys, its own and this bit's other: one made of
   the artwork Rebuild Synced Covers set aside is kept for the old frames
   it was made of, never for the computer's new ones, which take its place
   with the key it hasn't, and are made again */
#define SLIDE_REBUILT   ((uint64_t)1 << 31)

/* the place in by_key of the first old slide of that key, or of the first
   after it */
static uint32_t old_slide_at(const uint64_t *old, const uint32_t *by_key,
                             uint32_t old_count, uint64_t key)
{
    uint32_t lo = 0, hi = old_count;
    while (lo < hi)
    {
        const uint32_t mid = (lo + hi) / 2;
        if (old[by_key[mid]] < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

/* An album's old slide, of either key, not taken: its place, -1 for none.
   *key the key it is to have there: the old one's; or, for the computer's
   new frames where that one was made of the artwork set aside (old_aside,
   NULL for none known), the other, which has it made again in its place. */
static int old_slide_of(const uint64_t *old, const uint8_t *old_aside,
                        const uint32_t *by_key, const uint8_t *taken,
                        uint32_t old_count, bool new_frames, uint64_t *key)
{
    const uint64_t keys[2] = { *key, *key ^ SLIDE_REBUILT };
    for (int v = 0; v < 2; v++)
    {
        for (uint32_t at = old_slide_at(old, by_key, old_count, keys[v]);
             at < old_count && old[by_key[at]] == keys[v]; at++)
        {
            const uint32_t slot = by_key[at];
            if (taken[slot])
                continue;
            *key = keys[v];
            if (new_frames && old_aside && old_aside[slot])
                *key ^= SLIDE_REBUILT;
            return slot;
        }
    }
    return -1;
}

/* The slides of Cover Flow, one for each album with a cover: in slide_of
   each track's from 1 (0 for none), in keys and sources what they are, by
   place in the slides file, of which there are *count. A slide the last
   index had, of the same album and the same cover in the same size, keeps
   its place and is not made again; itunesdb_make_slides() makes the others,
   in the places the albums gone left, then after the rest. Those after the
   rest are numbered in the order their frames lie in the ithmb files, as
   all of a first build's are: made in their places' order, each file is
   read from its start to its end and its FAT walked once, where in the
   albums' order every frame was in another file and far from the last one,
   and the seeks walked the FAT again (fat.c's seek marks). order holds the
   n tracks with covers sorted by album, with room behind them for
   old_count places and as many bytes. old_aside, NULL for none, says of
   each old one whether it was made of the artwork set aside. */
static void assign_slides(struct art_image *images, int art_count,
                          const uint64_t *old, const uint8_t *old_aside,
                          uint32_t old_count, uint16_t *slide_of,
                          uint32_t *order, int n, uint64_t *keys,
                          struct art_slide *sources, uint32_t *count)
{
    /* the old ones by key, as yet not taken; none past SLIDES_MAX, which an
       older firmware's numbers wrapped at */
    old_count = MIN(old_count, (uint32_t)SLIDES_MAX);
    uint32_t *by_key = order + n;
    uint8_t *taken = (uint8_t *)(by_key + old_count);
    for (uint32_t i = 0; i < old_count; i++)
    {
        keys[i] = 0;
        by_key[i] = i;
        taken[i] = 0;
    }
    old_keys = old;
    qsort(by_key, old_count, sizeof(*by_key), cmp_old_key);

    /* the ones kept first, so that a new one doesn't take their place */
    uint32_t used = 0, free_at = 0, after = 0;
    for (int pass = 0; pass < 3; pass++)
    {
        /* the third: those after the rest, from the room of their slots */
        if (pass == 2)
        {
            place_images = images;
            qsort_yielding(keys + old_count, after, sizeof(*keys),
                           cmp_frame_place);
        }
        for (int g = 0, a = 0; pass < 2 ? g < n : a < (int)after; )
        {
            if (pass == 2)
                g = (int)(uint32_t)keys[old_count + a];
            const struct track *t = &db.tracks[order[g]];
            int end = g + 1;
            while (end < n && db.tracks[order[end]].album == t->album)
                end++;
            const struct art_image *image =
                find_image(images, art_count, t->art);
            const struct art_format *f =
                &art_hdr.formats[art_format_index(image->format)];
#ifdef ITUNESDB_LARGE_REDUCED
            /* the classic's, of the frame it is made of: one of the 128 px
               frame, as before the 1060 was there or was taken, is made
               again of the 1060 */
            const int large = slide_large_format(image);
            if (large >= 0)
                f = &art_hdr.formats[large];
#endif
            /* with the frame's size: Finder makes the large ones later, and
               a slide from a small one is made again when it has */
            uint64_t key = (uint64_t)t->album << 32
                           | (uint32_t)(image->source * 31
                                        + f->width * f->height);
            int slot = -1;
            /* the album's place before, its slide kept or made again of
               the computer's frames, not those set aside */
            if (pass == 0)
                slot = old_slide_of(old, old_aside, by_key, taken, old_count,
                                    !(image->file & ART_ASIDE), &key);
            else if (pass == 1 && !slide_of[order[g]])
            {
                /* where an album gone was, or after the rest: by its first
                   track there for now, in the keys of those places, which
                   are none's yet */
                while (free_at < old_count && taken[free_at])
                    free_at++;
                if (free_at < old_count)
                    slot = free_at++;
                else
                    keys[old_count + after++] =
                        (uint64_t)(image - images) << 32 | (uint32_t)g;
            }
            else if (pass == 2)
            {
                if (old_count + a < (uint32_t)SLIDES_MAX)
                    slot = old_count + a;
                a++;
            }
            if (slot >= 0)
            {
                if ((uint32_t)slot < old_count)
                    taken[slot] = 1;
                keys[slot] = key;
                set_slide_sources(&sources[slot], images, art_count,
                                  &order[g], end - g);
                used = MAX(used, (uint32_t)slot + 1);
                for (int k = g; k < end; k++)
                    slide_of[order[k]] = slot + 1;
            }
            g = end;
        }
    }
    /* the places of albums gone stay empty, but for those at the end */
    for (uint32_t i = 0; i < used && i < old_count; i++)
    {
        if (!taken[i])
            memset(&sources[i], 0, sizeof(sources[i]));
    }
    *count = used;
}

#ifdef HAVE_SYNCED_MENU_COVERS
/* of each of the count slides whose sources follow at fd, whether it was
   made of the artwork set aside, by its first frame's file: none if they
   can't be read */
static void read_old_aside(int fd, uint32_t count, uint8_t *aside)
{
    struct art_slide block[8];
    for (uint32_t i = 0; i < count; )
    {
        const uint32_t n = MIN(count - i, ARRAYLEN(block));
        if (read(fd, block, n * sizeof(*block))
            != (ssize_t)(n * sizeof(*block)))
        {
            memset(aside, 0, count);
            return;
        }
        for (uint32_t k = 0; k < n; k++, i++)
            aside[i] = (block[k].source[0].large.file & ART_ASIDE) != 0;
    }
}

void itunesdb_art_back(void)
{
    struct art_header h;
    const int fd = open(ART_FILE, O_RDWR);
    if (fd < 0)
        return;
    if (read(fd, &h, sizeof(h)) == sizeof(h) && h.magic == ART_MAGIC
        && (h.version & ~ART_DUE) == ART_VERSION
        && h.nslides <= COUNT_MAX && h.count <= COUNT_MAX)
    {
        off_t pos = sizeof(h) + (off_t)h.count * sizeof(struct art_entry)
                    + (off_t)h.nslides * sizeof(uint64_t);
        struct art_slide block[8];
        for (uint32_t i = 0; i < h.nslides; )
        {
            const uint32_t n = MIN(h.nslides - i, ARRAYLEN(block));
            const ssize_t size = n * sizeof(*block);
            if (lseek(fd, pos, SEEK_SET) != pos
                || read(fd, block, size) != size)
                break;
            bool marked = false;
            for (uint32_t k = 0; k < n; k++)
            {
                for (int s = 0; s < SLIDE_SOURCES; s++)
                {
                    struct art_frame *f[2] = { &block[k].source[s].large,
                                               &block[k].source[s].small };
                    for (int j = 0; j < 2; j++)
                    {
                        marked |= (f[j]->file & ART_ASIDE) != 0;
                        f[j]->file &= ~ART_ASIDE;
                    }
                }
            }
            if (marked && (lseek(fd, pos, SEEK_SET) != pos
                           || write(fd, block, size) != size))
                break;
            pos += size;
            i += n;
        }
    }
    close(fd);
}
#endif

/* the keys of the slides of the index in ART_FILE, which an import is to
   keep, in memory; on the Video and the photo, behind them a byte of each
   that says it was made of the artwork set aside (read_old_aside()); 0
   without */
static int read_old_slides(uint32_t *count)
{
    struct art_header h;
    int handle = 0;
    *count = 0;
    int fd = open(ART_FILE, O_RDONLY);
    if (fd >= 0 && read(fd, &h, sizeof(h)) == sizeof(h)
        && h.magic == ART_MAGIC
        && (h.version == ART_VERSION || h.version == (ART_VERSION | ART_DUE))
        && h.nslides > 0 && h.nslides <= COUNT_MAX && h.count <= COUNT_MAX)
    {
        off_t pos = sizeof(h) + (off_t)h.count * sizeof(struct art_entry);
        ssize_t size = h.nslides * sizeof(uint64_t);
#ifdef HAVE_SYNCED_MENU_COVERS
        handle = db_alloc(size + h.nslides);
#else
        handle = db_alloc(size);
#endif
        if (handle > 0)
        {
            core_pin(handle);
            uint64_t *keys = core_get_data(handle);
            bool ok = lseek(fd, pos, SEEK_SET) == pos
                      && read(fd, keys, size) == size;
#ifdef HAVE_SYNCED_MENU_COVERS
            if (ok)
                read_old_aside(fd, h.nslides, (uint8_t *)(keys + h.nslides));
#endif
            core_unpin(handle);
            if (ok)
                *count = h.nslides;
            else
                handle = core_free(handle);
        }
    }
    if (fd >= 0)
        close(fd);
    return handle;
}

/* Rebuild Synced Covers' wait for Finder's covers (synced_covers.h):
   from the artwork set aside until a sync after which no song waits, the
   synced songs whose iTunesDB links an image ArtworkDB hasn't, by their
   paths' hashes in order, as the last import found them; its header alone,
   of no import yet, as the set-aside leaves it. While it holds, the covers'
   making decodes none of those songs' own pictures: Finder may take
   more than one sync to write them, and between two the iPod decoded each,
   half a second a song, only to have it written over. */
#define COVERS_WAITING  ROCKBOX_DIR "/covers_waiting.dat"
#define WAITING_MAGIC   0x57434252 /* "RBCW" */
#define WAITING_VERSION 1
struct waiting_header {
    uint32_t magic;
    uint32_t version;
    uint32_t count;     /* the songs listed after it */
    uint32_t db_size;   /* the iTunesDB they were found in, as db_stamp() */
    uint32_t db_mtime;  /* has it; both 0 before an import listed them */
    uint32_t images;    /* ArtworkDB's images then: 0 before a sync began the
                           new artwork */
};
#define WAITING_BLOCK   32 /* hashes read or written at a time */

/* the header of the wait's file open at fd, false if it isn't one; *listed
   true for one with a whole list of songs from an import */
static bool waiting_header_read(int fd, struct waiting_header *h,
                                bool *listed)
{
    const bool ok = read(fd, h, sizeof(*h)) == sizeof(*h)
                    && h->magic == WAITING_MAGIC
                    && h->version == WAITING_VERSION;
    *listed = ok && (h->db_size || h->db_mtime)
              && h->count > 0 && h->count <= COUNT_MAX
              && ffilesize(fd) == (off_t)sizeof(*h)
                                  + (off_t)h->count * (off_t)sizeof(uint64_t);
    return ok;
}

static void covers_said_cut(void);

/* The track's cover Finder is yet to write: one it links, by id or by
   dbid, whose image ArtworkDB hasn't, or whose frames read_image() didn't
   take. By the image, not by the index: the photo's songs whose image lacks
   the pane's frame have theirs. */
static bool art_waiting(const struct track *t, struct art_image *images,
                        int count)
{
    return t->path && t->art && !find_image(images, count, t->art);
}

/* The import's list of the songs waiting, while the wait holds: with none
   left, it's over. A sync after which none of those listed before has its
   image ends it too, as it would hold for good with a computer that doesn't
   write them: the rest are made on the iPod then, the covers' making said
   cut short for it. Not one after a list made with no image in ArtworkDB
   (h.images 0), as Rebuild's own import leaves it: a sync that brings none
   after it has the old artwork put back (art_nothing_came()). images and
   count as read_images() gave them, none if it failed; aside, the old
   artwork is set aside, with none_new no image in ArtworkDB, when the wait
   holds without its file, as a cut before it was written leaves it. A list
   with no image and no artwork set aside, as a cut left it after the old
   artwork was put back, goes. Through no memory of its own: the tracks by
   their hashes, the list in the same order. */
static void waiting_note(struct art_image *images, int count, bool aside,
                         bool none_new)
{
    struct waiting_header h = { WAITING_MAGIC, WAITING_VERSION, 0, 0, 0, 0 };
    bool listed = false;
    int fd = open(COVERS_WAITING, O_RDONLY);
    if (fd < 0 && !(aside && none_new))
        return;
    if (fd >= 0 && (!waiting_header_read(fd, &h, &listed)
                    || (listed && !h.images && !aside)))
    {
        close(fd);
        remove(COVERS_WAITING);
        return;
    }
    /* an iTunesDB other than the list's, a sync's, after one began the new
       artwork */
    const bool synced = listed && h.images
                        && (h.db_size != db_size || h.db_mtime != db_mtime);
    uint64_t block[WAITING_BLOCK];
    uint32_t left = synced ? h.count : 0, waiting = 0;
    int at = 0, got = 0;
    bool brought = false;
    for (int i = 0; i < db.count; i++)
    {
        const struct track *t = &db.tracks[db.by_hash[i]];
        if (!t->path || !t->art)
            continue;
        if (art_waiting(t, images, count))
        {
            waiting++;
            continue;
        }
        /* whether it was listed: the list read on to its hash */
        while (!brought)
        {
            if (at == got)
            {
                const int n = MIN(left, (uint32_t)WAITING_BLOCK);
                if (!n || read(fd, block, n * sizeof(uint64_t))
                          != (ssize_t)(n * sizeof(uint64_t)))
                {
                    left = 0;
                    break;
                }
                left -= n;
                got = n;
                at = 0;
            }
            if (block[at] >= t->st.hash)
            {
                brought = block[at] == t->st.hash;
                break;
            }
            at++;
        }
    }
    if (fd >= 0)
        close(fd);
    if (synced && !brought)
    {
        health_note("covers: none of the %lu waiting for the computer's came"
                    " with the sync; they are made on the iPod",
                    (unsigned long)h.count);
        remove(COVERS_WAITING);
        covers_said_cut();
        return;
    }
    if (!waiting)
    {
        if (listed)
            health_note("covers: the computer's have all come");
        remove(COVERS_WAITING);
        return;
    }
    const struct waiting_header now = {
        WAITING_MAGIC, WAITING_VERSION, waiting, db_size, db_mtime, count
    };
    fd = whole_file_open(COVERS_WAITING);
    bool ok = fd >= 0 && write(fd, &now, sizeof(now)) == sizeof(now);
    int n = 0;
    for (int i = 0; ok && i <= db.count; i++)
    {
        if (i < db.count)
        {
            const struct track *t = &db.tracks[db.by_hash[i]];
            if (!art_waiting(t, images, count))
                continue;
            block[n++] = t->st.hash;
        }
        if (n == WAITING_BLOCK || (i == db.count && n))
        {
            ok = write(fd, block, n * sizeof(uint64_t))
                 == (ssize_t)(n * sizeof(uint64_t));
            n = 0;
        }
    }
    /* not written: no wait, rather than one by the list before */
    if (fd < 0 || !whole_file_close(fd, COVERS_WAITING, ok))
        remove(COVERS_WAITING);
    else
        health_note("covers: %lu songs waiting for the computer's",
                    (unsigned long)waiting);
}

#ifdef HAVE_SYNCED_MENU_COVERS
/* A sync after Rebuild Synced Covers that brought no cover: one since the
   import that listed the songs waiting with no image in ArtworkDB
   (h.images 0), after which ArtworkDB still lists none. The old artwork is
   put back in its place then, the computer's own as it left it. By what
   the folder holds, not by the file's size or time: a sync that wrote a
   cover lists it in ArtworkDB's images and writes its frames beside it,
   and the put back takes only a folder with nothing in it but an ArtworkDB
   that lists none and a Mac's leavings. True if it was put back. */
static bool art_nothing_came(void)
{
    struct waiting_header h;
    bool listed = false;
    const int fd = open(COVERS_WAITING, O_RDONLY);
    if (fd < 0)
        return false;
    const bool read_ok = waiting_header_read(fd, &h, &listed);
    close(fd);
    if (!read_ok || !listed || h.images
        || (h.db_size == db_size && h.db_mtime == db_mtime)
        || !synced_covers_waiting())
        return false;
    const bool back = synced_covers_put_back();
    if (back)
        health_note("covers: none came with the sync after Rebuild Synced"
                    " Covers; the old ones are back in place");
    else
        health_note("covers: none came with the sync after Rebuild Synced"
                    " Covers, but the folder has other files; the old ones"
                    " stay set aside");
    return back;
}
#endif

#ifdef HAVE_SYNCED_MENU_COVERS
/* The artwork set aside, as an import begins its index: put back after a
   sync that brought nothing, else room for its images of the songs, which
   the new artwork may not have */
static void aside_plan_begin(struct aside_plan *p)
{
    p->back = art_nothing_came();
    p->aside = file_exists(ASIDE_ARTWORKDB);
    p->record = old_record_check(p->aside);
    p->none_new = itunesdb_art_none();
    const int listed = p->aside ? artworkdb_listed(ASIDE_ARTWORKDB) : -1;
    int named = 0;
    for (int i = 0; listed > 0 && i < db.count; i++)
        named += db.tracks[i].path && db.tracks[i].dbid;
    p->extra = listed > 0 ? MIN(listed, named) : 0;
    p->images = 0;
    /* nothing in it to show, or no song to show it for */
    p->whole = listed == 0 || (listed > 0 && !named);
}

/* Its images behind the new ones, in the memory read_images() took, or in
   memory of their own without any new: the handle of them */
static int aside_plan_images(struct aside_plan *p, int handle,
                             struct art_image **images, int *count)
{
    /* none of them shown: the index whole if no song left out needs one */
    if (p->refused && handle > 0)
    {
        health_note("covers: no memory for %d of the old ones set aside"
                    " beside the computer's %d: none of them shown",
                    p->refused, *count);
        aside_images_add(*images, count, *count, p);
        return handle;
    }
    if (p->extra <= 0)
        return handle;
    if (handle <= 0)
    {
        *count = 0;
        handle = db_alloc(p->extra * sizeof(struct art_image) + 1);
        if (handle <= 0)
            return handle;
        core_pin(handle);
        *images = core_get_data(handle);
    }
    aside_images_add(*images, count, *count + p->extra, p);
    if (p->images)
        health_note("covers: %d of the old ones set aside shown, for songs"
                    " the computer has written none of", p->images);
    return handle;
}
#endif

/* The import left the covers' index as it was and made no slide: nothing
   made from them is made again. The old index by its header and a hash of the
   rest, before it's removed; and the commit then, which mustn't have changed. */
static bool art_kept;
static int kept_commitid;
struct art_sum {
    bool had;
    struct art_header hdr;
    uint32_t sum;
};
static uint32_t index_sum;

typedef uint32_t __attribute__((__may_alias__)) index_word;

/* FNV-1a a word at a time: crc_32() took a table lookup a nibble. Equal
   bytes hash equal when every piece starts 4-aligned and is whole words, as
   both sides' do; any other split only looks like a change. */
static uint32_t index_hash(const void *data, size_t size, uint32_t h)
{
    const unsigned char *p = data;
    size_t i = 0;
    if (!((uintptr_t)p & 3))
    {
        for (; i + 4 <= size; i += 4)
            h = (h ^ *(const index_word *)(p + i)) * 16777619u;
    }
    for (; i < size; i++)
        h = (h ^ p[i]) * 16777619u;
    return h;
}

static void art_file_sum(struct art_sum *a)
{
    a->had = false;
    const int fd = open(ART_FILE, O_RDONLY);
    const int handle = fd >= 0 ? db_alloc(READ_BLOCK) : 0;
    if (handle > 0 && read(fd, &a->hdr, sizeof(a->hdr)) == sizeof(a->hdr))
    {
        core_pin(handle);
        a->sum = 2166136261u;
        ssize_t got;
        while ((got = read(fd, core_get_data(handle), READ_BLOCK)) > 0)
            a->sum = index_hash(core_get_data(handle), got, a->sum);
        a->had = got == 0;
        core_unpin(handle);
    }
    if (handle > 0)
        core_free(handle);
    if (fd >= 0)
        close(fd);
}

/* the rest of the index, hashed as it's written */
static void index_put(const void *data, size_t size)
{
    fw_put(&out, data, size);
    index_sum = index_hash(data, size, index_sum);
}

bool itunesdb_import_kept_art(void)
{
    return art_kept && tagcache_get_commitid() == kept_commitid;
}

/* true once the new index is in place; else *short_of_memory says whether
   that was for want of memory */
static bool write_art_index(int old_handle, uint32_t old_count,
                            const struct art_sum *old, bool *short_of_memory)
{
    const unsigned int failures = memory_failures;
    bool placed = false;
    struct art_image *images = NULL;
    int art_count = 0;
    int work = 0, slides = 0;
    memset(&art_hdr, 0, sizeof(art_hdr));
    memset(&large_hdr, 0, sizeof(large_hdr));
    ithmb_count = 0;
    /* for health.log, why there is no index: then no song has the
       computer's cover, and Updating Library decodes the pictures in the
       songs' files */
    const char *why = "not written";
    struct aside_plan plan = { 0 };
#ifdef HAVE_SYNCED_MENU_COVERS
    aside_plan_begin(&plan);
#endif
#ifdef HAVE_SYNCED_MENU_COVERS
    const bool by_record = plan.record == OLD_RECORD_IN_PLACE;
#else
    const bool by_record = false;
#endif
    const int room = plan.extra;
    int handle = read_images(&images, &art_count, &plan.extra, by_record);
    plan.refused = plan.extra ? 0 : room;
    /* the songs whose covers the computer is yet to write, whatever comes
       of the index */
    waiting_note(handle > 0 ? images : NULL, handle > 0 ? art_count : 0,
                 plan.aside, plan.none_new);
#ifdef HAVE_SYNCED_MENU_COVERS
    handle = aside_plan_images(&plan, handle, &images, &art_count);
#endif
    if (handle <= 0 || art_hdr.nformats == 0)
    {
        why = !file_exists(ARTWORKDB_FILE) ? "no ArtworkDB"
              : handle <= 0 ? "ArtworkDB or its images not read"
              : "no image in a format taken";
        goto done;
    }

    /* for each track its slide, and the tracks with covers by album */
    size_t slide_of_size = ALIGN_UP(db.count * sizeof(uint16_t), 4);
    const size_t order_size = (db.count + old_count) * sizeof(uint32_t)
                              + ALIGN_UP(old_count, 4);
    work = db_alloc(slide_of_size + order_size
                    + db.count * sizeof(struct large_entry));
    if (work <= 0)
    {
        why = "no memory";
        goto done;
    }
    core_pin(work);
    uint16_t *slide_of = core_get_data(work);
    uint32_t *order = (uint32_t *)((char *)slide_of + slide_of_size);
    /* the larger frames of the index's entries, in its order */
    struct large_entry *large = (struct large_entry *)((char *)order
                                                       + order_size);
    int n = 0;
    for (int i = 0; i < db.count; i++)
    {
        const struct track *t = &db.tracks[i];
        slide_of[i] = 0;
        if (t->path && t->art && t->album
            && find_image(images, art_count, t->art))
            order[n++] = i;
    }
    qsort_yielding(order, n, sizeof(*order), cmp_album_track);

    /* the slides: as many as there were and albums at most */
    uint32_t max_slides = count_albums(order, n) + old_count;
    slides = db_alloc(MAX(max_slides, 1)
                      * (sizeof(uint64_t) + sizeof(struct art_slide)));
    if (slides <= 0)
    {
        why = "no memory";
        goto done;
    }
    core_pin(slides);
    uint64_t *keys = core_get_data(slides);
    struct art_slide *sources = (struct art_slide *)(keys + max_slides);
    if (old_handle > 0)
        core_pin(old_handle);
    const uint64_t *old_slides = old_handle > 0 ? core_get_data(old_handle)
                                                : NULL;
#ifdef HAVE_SYNCED_MENU_COVERS
    /* which were made of the artwork set aside, also once it is gone, as
       after the making made its covers; put back now, it is the frames
       they were made of (or before, itunesdb_art_back()) */
    const uint8_t *old_aside = old_slides && !plan.back
                               ? (const uint8_t *)(old_slides + old_count)
                               : NULL;
#else
    const uint8_t *old_aside = NULL;
#endif
    assign_slides(images, art_count, old_slides, old_aside, old_count,
                  slide_of, order, n, keys, sources, &art_hdr.nslides);
    if (old_handle > 0)
        core_unpin(old_handle);

    if (!out_open(ART_FILE, FW_CACHE))
        goto done;
    art_hdr.magic = ART_MAGIC;
    art_hdr.version = ART_VERSION;
    fw_put(&out, &art_hdr, sizeof(art_hdr));
    index_sum = 2166136261u;
    /* by path hash, which db.by_hash already has them in */
    uint32_t count = 0;
    for (int i = 0; i < db.count; i++)
    {
        struct track *t = &db.tracks[db.by_hash[i]];
        struct art_image *image = t->path && t->art ?
            find_image(images, art_count, t->art) : NULL;
        if (!image)
            continue;
        struct art_entry entry = {
            t->st.hash, image->offset, image->file,
            art_format_index(image->format), slide_of[db.by_hash[i]]
        };
        index_put(&entry, sizeof(entry));
        large[count] = image->large;
        large_hdr.frames += image->large.file != 0;
        count++;
    }
    index_put(keys, art_hdr.nslides * sizeof(*keys));
    index_put(sources, art_hdr.nslides * sizeof(*sources));
    /* the count, now that it is known */
    art_hdr.count = count;
    fw_seek(&out, 0);
    fw_put(&out, &art_hdr, sizeof(art_hdr));
    if (!fw_end(&out))
        fw_place(ART_FILE, FW_CACHE, false);
    else
    {
        const bool same = old->had && old->sum == index_sum
                          && !memcmp(&old->hdr, &art_hdr, sizeof(art_hdr));
#ifdef HAVE_TAGCACHE
        /* the lists' covers made again, marked before the index is in place */
        if (!same)
            list_covers_forget();
#endif
        /* the slides to make before the index is complete */
        close(open(SLIDES_TODO, O_WRONLY | O_CREAT | O_TRUNC, 0666));
        /* the larger frames' file is never an older index's */
        remove(LARGE_FILE);
        placed = fw_place(ART_FILE, FW_CACHE, true);
        art_kept = same && placed;
        large_hdr.magic = LARGE_MAGIC;
        large_hdr.version = LARGE_VERSION;
        large_hdr.count = count;
        large_hdr.index = index_sum;
        bool written = false;
        if (placed && out_open(LARGE_FILE, FW_CACHE))
        {
            fw_put(&out, &large_hdr, sizeof(large_hdr));
            fw_put(&out, large, count * sizeof(*large));
            written = fw_close(&out, true);
        }
        /* the frames the pane takes, as the computer made them: which of
           its ithmb files, and their rows' length */
        if (placed && large_hdr.frames)
            health_note("covers: the pane's frames of %lu of %lu covers, from"
                        " the F%lu files, %lu pixels a row%s",
                        (unsigned long)large_hdr.frames, (unsigned long)count,
                        (unsigned long)large_hdr.format,
                        (unsigned long)large_hdr.pitch,
                        written ? "" : "; their index not written");
        else if (placed)
#ifdef ITUNESDB_FINDER_LARGE
            /* Updating Library makes the pane's picture of each */
            health_note("covers: no frame of the pane's size among %lu covers,"
                        " which Updating Library decodes",
                        (unsigned long)count);
#else
            /* nothing is decoded: the pane shows the 200 px frame scaled up
               (menu_cover.c) */
            health_note("covers: no frame of the pane's size among %lu covers,"
                        " which the pane shows scaled up from their smaller"
                        " frames", (unsigned long)count);
#endif
        /* not written: its header alone, of no index, says it was tried,
           and the next boot doesn't import for it again */
        if (placed && !written)
        {
            large_hdr.frames = 0;
            whole_file_write(LARGE_FILE, &large_hdr, sizeof(large_hdr));
        }
    }
    logf("itunesdb: %lu covers, %lu slides", (unsigned long)count,
         (unsigned long)art_hdr.nslides);

done:
    *short_of_memory = !placed && memory_failures != failures;
#ifdef HAVE_SYNCED_MENU_COVERS
    /* for the load that follows, and in the record for the boots after */
    aside_whole_sum = placed && plan.whole ? index_sum : 0;
    if (placed && plan.aside)
        old_record_whole_put(aside_whole_sum);
#endif
    if (!placed)
        health_note("covers: no index of the computer's covers: %s", why);
    if (slides > 0)
    {
        core_unpin(slides);
        core_free(slides);
    }
    if (work > 0)
    {
        core_unpin(work);
        core_free(work);
    }
    if (handle > 0)
    {
        core_unpin(handle);
        core_free(handle);
    }
    return placed;
}

/* The artwork is back in place, or about to move, without its index: an
   index not of this version, which the next boot's import makes anew,
   should the one now be cut. One of this version is only marked ART_DUE in
   place, its slides kept for that import (read_old_slides()); else one of
   no version, or none if it can't be written: the index isn't to stay. */
void itunesdb_art_due(void)
{
    struct art_header h;
    const uint32_t due = ART_VERSION | ART_DUE;
    const off_t at = offsetof(struct art_header, version);
    const int fd = open(ART_FILE, O_RDWR);
    const bool marked = fd >= 0 && read(fd, &h, sizeof(h)) == sizeof(h)
                        && h.magic == ART_MAGIC
                        && (h.version == due
                            || (h.version == ART_VERSION
                                && lseek(fd, at, SEEK_SET) == at
                                && write(fd, &due, sizeof(due))
                                   == sizeof(due)));
    if (fd >= 0)
        close(fd);
    if (marked)
        return;
    const uint32_t stub[2] = { ART_MAGIC, 0 };
    if (!whole_file_write(ART_FILE, stub, sizeof(stub)))
        remove(ART_FILE);
}

/* The index lives in memory, and each frame is read once for all the sizes
   a theme shows it at, into a buffer of its own */

static struct index art_index = { 0, 0, sizeof(struct art_entry) };
static struct index slides_index = { 0, 0, sizeof(uint64_t) }; /* the keys */
/* of the slides, their colours as uint32_t, then what each one's record says
   as uint16_t: 0 not made, MADE_SURE, or an unsure one's hash; then a byte
   each, 1 for one of noise, whose record has its hash; 0 for none */
static int colours_handle;
/* those records were of version 2, some taken for not made: a making cut
   short goes on after USB or at the next boot, as after an import
   (SLIDES_TODO) */
static bool colours_older;
/* a slide recorded as made didn't load: all are checked at the next making */
static bool slides_suspect;
static struct art_header index_hdr;
static unsigned char frame_raw[FRAME_MAX * sizeof(fb_data) + 2 * READ_ALIGN]
    STORAGE_ALIGN_ATTR;
static const fb_data *frame_buf;
static char frame_path[64];     /* where the frame is from, "" for none */
static uint32_t frame_offset;
/* whether frame_buf is noise (cover_noise.h): -1 not told yet */
static int8_t frame_noise = -1;
#ifdef ITUNESDB_LARGE_REDUCED
/* frame_buf is a large frame halved (get_slide_frame()), which get_frame()
   doesn't take for the frame at its place */
static bool frame_halved;

/* Bytes of frame_raw the halved frame takes, 0 if it can't be halved there:
   read_halved() reads a band of two or more stored rows behind it, each
   band from the sector it starts in */
static size_t halved_made(uint32_t width, uint32_t height)
{
    if (width < 2 || height < 2 || (width | height) & 1
        || width > 2 * LCD_WIDTH || (width / 2) * (height / 2) > FRAME_MAX)
        return 0;
    const size_t made = ALIGN_UP((width / 2) * (height / 2) * sizeof(fb_data),
                                 512);
    return made + 2 * READ_ALIGN + 2 * width * sizeof(fb_data)
           <= sizeof(frame_raw) ? made : 0;
}
#endif
/* The albums found with covers of noise, for health.log: how many, and the
   first NOISE_NAMED of them by their slides, from 1, each once */
#define NOISE_NAMED 4
struct noise_albums
{
    uint32_t count;
    uint32_t slide[NOISE_NAMED];
};
/* the frames the slides' making found noise, and the albums they were of */
static uint32_t noise_frames;
static struct noise_albums noise_made;
static void noise_album_add(struct noise_albums *n, uint32_t i);
static bool stride_noise(const fb_data *pixels, int width, int height);
/* one at a time: PictureFlow takes covers while playback does, the slides
   are made meanwhile, and the frame read last is shared */
static struct mutex art_lock;
static bool art_lock_ready;
/* LARGE_FILE is of the index loaded, large_hdr its header */
static bool large_ok;
/* the sum of ART_FILE past its header, read once a boot or an import, with
   its header's count; no index: 0 */
static uint32_t art_sum_known, art_sum_count;
static bool art_sum_read;

#ifdef ITUNESDB_FINDER_LARGE
static struct index finder_index;
static void finder_load(void);
static size_t finder_bytes(void);
static bool finder_whole(void);
static void finder_said_whole(void);
static size_t finder_layout(size_t at, int songs_n);
static uint32_t finder_bucket(int b);
static bool finder_pics_smaller(void);
static void finder_pics_whole(void);
static int finder_work_prepare(void);
static void finder_work_begin(void);
static bool finder_window_load(void);
static void finder_window_save(void);
static void finder_window_end(bool drop);
static void finder_work_end(int how);
/* COVERS_LARGE removed as this making began: the places Finder's songs had
   in it are gone */
static bool finder_large_gone;
#endif

static void forget_art(void)
{
    forget_index(&art_index);
    forget_index(&slides_index);
#ifdef ITUNESDB_FINDER_LARGE
    /* of Finder's artwork as it was: loaded again with the covers */
    forget_index(&finder_index);
#endif
    large_ok = false;
    art_sum_read = false;
    if (colours_handle > 0)
        core_free(colours_handle);
    colours_handle = 0;
    frame_path[0] = '\0';
#ifdef HAVE_TAGCACHE
    album_header_forget_cover();
#endif
}

/* the slides' keys after the entries of the index loaded */
static void load_slides_index(void)
{
    if (art_index.handle <= 0 || slides_index.handle > 0
        || index_hdr.nslides == 0 || index_hdr.nslides > COUNT_MAX)
        return;
    int fd = open(ART_FILE, O_RDONLY);
    if (fd < 0)
        return;
    off_t pos = sizeof(index_hdr)
                + (off_t)index_hdr.count * sizeof(struct art_entry);
    /* none past SLIDES_MAX of an older firmware's index */
    const uint32_t count = MIN(index_hdr.nslides, (uint32_t)SLIDES_MAX);
    ssize_t size = count * sizeof(uint64_t);
    int handle = db_alloc(size);
    if (handle > 0)
    {
        core_pin(handle);
        bool ok = lseek(fd, pos, SEEK_SET) == pos
                  && read(fd, core_get_data(handle), size) == size;
        core_unpin(handle);
        if (ok)
        {
            slides_index.handle = handle;
            slides_index.count = count;
        }
        else
            core_free(handle);
    }
    close(fd);
}

/* the key of slide i (from 0) of the index, 0 without one */
static uint64_t slide_key(uint32_t i)
{
    if (slides_index.handle <= 0 || i >= slides_index.count)
        return 0;
    return ((const uint64_t *)core_get_data(slides_index.handle))[i];
}

/* the colours file a stretch at a time: a read for each took 0.28 s at boot */
static struct slide_colour colours_block[256];

/* a record's made field in memory, and whether it is of noise */
static uint16_t record_made(uint32_t made, bool *noise)
{
    *noise = false;
    if (made == SLIDE_MADE)
        return MADE_SURE;
    if (((made & 0xffff0000u) == SLIDE_UNSURE_MADE
         || (made & 0xffff0000u) == SLIDE_NOISE_MADE)
        && (made & 0xffff) >= MADE_UNSURE_MIN)
    {
        *noise = (made & 0xffff0000u) == SLIDE_NOISE_MADE;
        return made & 0xffff;
    }
    return 0;
}

/* the colours known of the slides of the index loaded, and whether each is
   made: those of a slide no longer in its place aren't */
static void load_colours(void)
{
    if (slides_index.handle <= 0 || colours_handle > 0)
        return;
    int handle = db_alloc(slides_index.count
                          * (sizeof(uint32_t) + sizeof(uint16_t) + 1));
    if (handle <= 0)
        return;
    core_pin(handle);
    uint32_t *colours = core_get_data(handle);
    uint16_t *made = (uint16_t *)(colours + slides_index.count);
    uint8_t *noise = (uint8_t *)(made + slides_index.count);
    for (uint32_t i = 0; i < slides_index.count; i++)
    {
        colours[i] = COVER_COLOUR_UNKNOWN;
        made[i] = 0;
        noise[i] = 0;
    }
    struct index_header h;
    colours_older = false;
    int fd = open(COLOURS_FILE, O_RDONLY);
    if (fd >= 0)
    {
        if (read(fd, &h, sizeof(h)) == sizeof(h) && h.magic == COLOURS_MAGIC
            && (h.version == COLOURS_VERSION
                || h.version == COLOURS_VERSION_2))
        {
            const bool unsure_taken = h.version == COLOURS_VERSION;
            colours_older = !unsure_taken;
            struct slide_colour *c = colours_block;
            const uint32_t count = MIN(h.count, slides_index.count);
            for (uint32_t i = 0; i < count; )
            {
                const ssize_t got = read(fd, c, MIN(count - i, ARRAYLEN(colours_block))
                                                * sizeof(*c));
                if (got < (ssize_t)sizeof(*c))
                    break;
                for (size_t k = 0; k < got / sizeof(*c); k++, i++)
                {
                    if (c[k].key && c[k].key == slide_key(i))
                    {
                        bool of_noise;
                        colours[i] = c[k].colour;
                        made[i] = record_made(c[k].made, &of_noise);
                        noise[i] = of_noise;
                        if (made[i] >= MADE_UNSURE_MIN && !unsure_taken)
                            made[i] = noise[i] = 0;
                    }
                }
            }
        }
        close(fd);
    }
    core_unpin(handle);
    colours_handle = handle;
}

static uint16_t *slides_made(void)
{
    return (uint16_t *)((uint32_t *)core_get_data(colours_handle)
                        + slides_index.count);
}

static uint8_t *slides_noise(void)
{
    return (uint8_t *)(slides_made() + slides_index.count);
}

/* whether slide i (from 0) was found of noise, its album's songs without
   Finder's cover then */
static bool slide_of_noise(uint32_t i)
{
    return colours_handle > 0 && i < slides_index.count && slides_noise()[i];
}

static void colour_entry(uint32_t i, struct slide_colour *c)
{
    c->key = slide_key(i);
    c->colour = ((const uint32_t *)core_get_data(colours_handle))[i];
    const uint16_t made = slides_made()[i];
    c->made = made >= MADE_UNSURE_MIN
              ? (slides_noise()[i] ? SLIDE_NOISE_MADE : SLIDE_UNSURE_MADE) | made
              : made ? SLIDE_MADE : 0;
}

/* whether the file already holds these records: not rewritten then */
static bool colours_written(void)
{
    struct index_header h;
    const int fd = open(COLOURS_FILE, O_RDONLY);
    bool same = fd >= 0 && read(fd, &h, sizeof(h)) == sizeof(h)
                && h.magic == COLOURS_MAGIC && h.version == COLOURS_VERSION
                && h.count == slides_index.count
                && ffilesize(fd) == (off_t)(sizeof(h) + h.count * sizeof(struct slide_colour));
    struct slide_colour *c = colours_block;
    for (uint32_t i = 0; same && i < slides_index.count; )
    {
        const ssize_t want = MIN(slides_index.count - i, ARRAYLEN(colours_block))
                             * sizeof(*c);
        same = read(fd, c, want) == want;
        for (size_t k = 0; same && k < want / sizeof(*c); k++, i++)
        {
            struct slide_colour now;
            colour_entry(i, &now);
            same = !memcmp(&now, &c[k], sizeof(now));
        }
    }
    if (fd >= 0)
        close(fd);
    return same;
}

/* false if they couldn't be written, errno saying why */
static bool write_colours(void)
{
    if (colours_handle <= 0 || colours_written())
        return true;
    if (!out_open(COLOURS_FILE, FW_CACHE))
        return false;
    struct index_header h = { COLOURS_MAGIC, COLOURS_VERSION, slides_index.count };
    fw_put(&out, &h, sizeof(h));
    for (uint32_t i = 0; i < slides_index.count; i++)
    {
        struct slide_colour c;
        colour_entry(i, &c);
        fw_put(&out, &c, sizeof(c));
    }
    return fw_close(&out, true);
}

/* the colour of slide i (from 0) of the index */
static uint32_t slide_colour(uint32_t i)
{
    if (colours_handle <= 0 || i >= slides_index.count)
        return COVER_COLOUR_UNKNOWN;
    return ((const uint32_t *)core_get_data(colours_handle))[i];
}

/* where the frame in the ithmb file of a format and number is */
static bool art_place(uint8_t format, uint8_t file, uint32_t offset,
                      struct itunesdb_art *art)
{
    if (format >= index_hdr.nformats || format >= ART_FORMATS)
        return false;
    const struct art_format *f = &index_hdr.formats[format];
    /* as read_image() takes them, for an index that was damaged: a cover's
       frame, or the classic's large one that halves for the slides */
    if (f->width < 2 || f->height < 2 || f->width > LCD_WIDTH * 2
        || f->height > LCD_WIDTH * 2)
        return false;
    const uint32_t w = f->width, h = f->height;
    if (!(w * h <= FRAME_MAX && w <= 2 * h && h <= 2 * w)
#ifdef ITUNESDB_LARGE_REDUCED
        && !(w * h > FRAME_MAX && LARGE_TAKEN(w, h) && halved_made(w, h))
#endif
        )
        return false;
#ifdef HAVE_SYNCED_MENU_COVERS
    if ((file & ART_ASIDE) && !art_aside_shown)
        return false;
#endif
    if (!ithmb_path(art->path, sizeof(art->path), f->format, file))
        return false;
    art->offset = offset;
    art->width = f->width;
    art->height = f->height;
    art->slide = 0;
    art->colour = COVER_COLOUR_UNKNOWN;
    art->reason = ITUNESDB_COVER_SHOWN;
    return true;
}

/* Finder's cover of the song: none of an album whose frames were all noise
   (SLIDE_NOISE_MADE), which then has the one Updating Library makes of its
   own picture, as a song Finder made no cover of has; Finder's again as
   Finder writes those frames anew */
bool itunesdb_find_art(const char *path, struct itunesdb_art *art)
{
    struct art_entry entry;
    if (art_index.handle <= 0
        || !find_in_index(&art_index, itunesdb_path_hash(path), &entry)
        || (entry.slide > 0 && slide_of_noise(entry.slide - 1))
        || !art_place(entry.format, entry.file, entry.offset, art))
        return false;
    art->slide = entry.slide;
    if (entry.slide > 0)
        art->colour = slide_colour(entry.slide - 1);
    return true;
}

#ifdef HAVE_SYNCED_MENU_COVERS
/* the song's cover in the index is of the folder set aside, which shows */
static bool art_aside_of(uint64_t path)
{
    struct art_entry entry;
    return art_aside_shown && art_index.handle > 0
           && find_in_index(&art_index, path, &entry)
           && (entry.file & ART_ASIDE);
}

#endif

static void lock_art(void);

static uint32_t art_sum(void)
{
    if (!art_sum_read)
    {
        struct art_sum a;
        art_file_sum(&a);
        art_sum_read = true;
        art_sum_known = a.had && a.hdr.magic == ART_MAGIC
                        && a.hdr.version == ART_VERSION ? a.sum : 0;
        art_sum_count = a.had ? a.hdr.count : 0;
    }
    return art_sum_known;
}

/* The header of LARGE_FILE if an import made it for the index on the disk:
   false without, as after a firmware that doesn't know the file imported */
static bool large_made(struct large_header *h)
{
    const int fd = open(LARGE_FILE, O_RDONLY);
    const bool made = fd >= 0 && read(fd, h, sizeof(*h)) == sizeof(*h)
                      && h->magic == LARGE_MAGIC
                      && h->version == LARGE_VERSION
                      && h->index == art_sum() && h->count == art_sum_count
                      /* whole, or the header alone of one not written */
                      && (ffilesize(fd) == (off_t)(sizeof(*h) + h->count
                                           * sizeof(struct large_entry))
                          || (!h->frames
                              && ffilesize(fd) == (off_t)sizeof(*h)));
    if (fd >= 0)
        close(fd);
    return made;
}

/* An index of this version whose ArtworkDB is gone, as set aside and the
   import after it cut: itunesdb_load_tracks() has the boot import for it.
   Not with the old artwork set aside, which the index is made of then. */
bool itunesdb_art_orphaned(void)
{
    return art_sum() && !file_exists(ARTWORKDB_FILE)
#ifdef HAVE_SYNCED_MENU_COVERS
           && !synced_covers_aside()
#endif
           ;
}

bool itunesdb_art_indexed(void)
{
    struct art_header h;
    const int fd = open(ART_FILE, O_RDONLY);
    const bool indexed = fd >= 0 && read(fd, &h, 2 * sizeof(uint32_t))
                                    == 2 * sizeof(uint32_t)
                         && h.magic == ART_MAGIC && h.version == ART_VERSION;
    if (fd >= 0)
        close(fd);
    return indexed;
}

bool itunesdb_large_art_ready(void)
{
    struct large_header h;
    /* no index of this version: nothing to go with, or its own import */
    return !art_sum() || large_made(&h);
}

/* its header; used if it has frames. False if it isn't made. */
static bool load_large(void)
{
    struct large_header h;
    const bool made = large_made(&h);
    large_ok = made && h.frames && h.count == art_index.count
               && h.pitch >= 2 && h.pitch <= 2 * LCD_WIDTH;
    if (large_ok)
        large_hdr = h;
    return made;
}

uint32_t itunesdb_art_count(void)
{
    return art_index.handle > 0 ? index_hdr.count : 0;
}

bool itunesdb_has_large_art(void)
{
    return large_ok && large_hdr.frames > 0;
}

/* itunesdb_find_large_art()'s, of the song with the path's hash */
static bool large_art_of(uint64_t hash, struct itunesdb_large_art *art)
{
    if (!large_ok || !large_hdr.frames || art_index.handle <= 0)
        return false;
    /* the entry's place in the index, as find_in_index() looks */
    core_pin(art_index.handle);
    const struct art_entry *entries = core_get_data(art_index.handle);
    int lo = 0, hi = (int)art_index.count - 1, at = -1;
    while (lo <= hi && at < 0)
    {
        const int mid = (lo + hi) / 2;
        if (entries[mid].hash == hash)
            at = mid;
        else if (entries[mid].hash < hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    core_unpin(art_index.handle);
    if (at < 0)
        return false;

    struct large_entry e;
    const off_t pos = sizeof(struct large_header) + (off_t)at * sizeof(e);
    const int fd = open(LARGE_FILE, O_RDONLY);
    const bool read_it = fd >= 0 && lseek(fd, pos, SEEK_SET) == pos
                         && read(fd, &e, sizeof(e)) == sizeof(e);
    if (fd >= 0)
        close(fd);
    /* as read_image() takes them, for a file that was damaged; the same
       checks as finder_entry_shown()'s */
    if (!read_it || !e.file || e.width < 2 || e.height < 2
        || !LARGE_TAKEN(e.width, e.height)
        || e.x + e.width > large_hdr.pitch
#ifdef HAVE_SYNCED_MENU_COVERS
        || ((e.file & ART_ASIDE) && !art_aside_shown)
#endif
        || !ithmb_path(art->path, sizeof(art->path), large_hdr.format,
                       e.file))
        return false;
    art->offset = e.offset;
    art->pitch = large_hdr.pitch;
    art->x = e.x;
    art->y = e.y;
    art->width = e.width;
    art->height = e.height;
    art->turned = large_format_turned(large_hdr.format);
#ifdef ITUNESDB_LARGE_REDUCED
    /* the size load() gives */
    art->reduced = large_reduced(e.width, e.height);
    if (art->reduced)
    {
        art->width = e.width / 4 * 3;
        art->height = e.height / 4 * 3;
    }
#endif
    return art->width == art->height || !art->turned;
}

bool itunesdb_find_large_art(const char *path, struct itunesdb_large_art *art)
{
    return large_art_of(itunesdb_path_hash(path), art);
}

/* a square picture a quarter turn clockwise, in place: Finder's 1013 frames
   upright */
static void turn_square(fb_data *p, int n)
{
    for (int i = 0; i < n / 2; i++)
        for (int j = i; j < n - 1 - i; j++)
        {
            const fb_data t = p[i * n + j];
            p[i * n + j] = p[(n - 1 - j) * n + i];
            p[(n - 1 - j) * n + i] = p[(n - 1 - i) * n + n - 1 - j];
            p[(n - 1 - i) * n + n - 1 - j] = p[j * n + n - 1 - i];
            p[j * n + n - 1 - i] = t;
        }
}

#ifdef ITUNESDB_LARGE_REDUCED
static int load_reduced(const struct itunesdb_large_art *art, int y,
                        int rows, fb_data *pixels, bool whole);
#endif

int itunesdb_load_large_art(const struct itunesdb_large_art *art,
                            void *pixels)
{
#ifdef ITUNESDB_LARGE_REDUCED
    if (art->reduced)
        return load_reduced(art, 0, art->height, pixels, true);
#endif
    const size_t row = art->pitch * sizeof(fb_data);
    const int rows_most = (sizeof(frame_raw) - 2 * READ_ALIGN) / row;
    if (rows_most < 1)
        return -1;
    lock_art();
    /* through the covers' own room, a part of the frame at a time */
    frame_path[0] = '\0';
    const int fd = open(art->path, O_RDONLY);
    bool ok = fd >= 0, of_noise = false;
    if (!ok)
        health_tally("pane frames not opened");
    for (int y = 0; ok && y < art->height; y += rows_most)
    {
        const int rows = MIN(rows_most, art->height - y);
        const off_t from = (off_t)art->offset + (off_t)(art->y + y) * row;
        const off_t start = from & ~(off_t)(READ_ALIGN - 1);
        const size_t skip = from - start, size = rows * row;
        const size_t want = (skip + size + READ_ALIGN - 1)
                            & ~(size_t)(READ_ALIGN - 1);
        /* the last frame of a file may end before the sector does */
        ok = lseek(fd, start, SEEK_SET) == start
             && read(fd, frame_raw, want) >= (ssize_t)(skip + size);
        /* another file's pixels (cover_noise.h): by the rows as stored, the
           pitch's, the bars beside the picture with them */
        if (ok && stride_noise((const fb_data *)(frame_raw + skip),
                               art->pitch, rows))
            of_noise = true;
        for (int k = 0; ok && k < rows; k++)
            memcpy((fb_data *)pixels + (y + k) * art->width,
                   frame_raw + skip + k * row + art->x * sizeof(fb_data),
                   art->width * sizeof(fb_data));
    }
    if (fd >= 0)
    {
        if (!ok)
            health_tally("pane frames read short");
        close(fd);
    }
    mutex_unlock(&art_lock);
    /* a picture of noise is none (cover_noise.h): the pane takes the 200 px
       frame then, the car the same. Told as stored, before it's turned */
    if (ok && (of_noise
               || cover_noise_frame(pixels, art->width, art->height,
                                    art->width)))
    {
        health_tally("pane frames that looked like noise");
        ok = false;
    }
    if (ok && art->turned)
    {
        if (art->width == art->height)
            turn_square(pixels, art->width);
        else
            ok = false;
    }
    return ok ? (int)(art->width * art->height * sizeof(fb_data)) : -1;
}

/* Rows y to y + rows - 1 of the larger frame, upright, into pixels, its
   width a row, through the covers' own room: a band of it at a time, for a
   car's cover (usbstack/iap2/artwork.c). A frame stored turned is read
   whole for each band, its rows being the band's columns. The bytes, or
   -1. */
int itunesdb_load_large_art_rows(const struct itunesdb_large_art *art,
                                 int y, int rows, void *pixels)
{
#ifdef ITUNESDB_LARGE_REDUCED
    if (art->reduced)
        return y < 0 || rows < 1 || y + rows > art->height ? -1
               : load_reduced(art, y, rows, pixels, false);
#endif
    const size_t row = art->pitch * sizeof(fb_data);
    const int rows_most = (sizeof(frame_raw) - 2 * READ_ALIGN) / row;
    const int n = art->width;
    if (rows_most < 1 || y < 0 || rows < 1 || y + rows > art->height
        || (art->turned && art->width != art->height))
        return -1;
    lock_art();
    frame_path[0] = '\0';
    const int fd = open(art->path, O_RDONLY);
    bool ok = fd >= 0, of_noise = false;
    /* the stored rows wanted: the band's, or all of a turned frame's */
    const int first = art->turned ? 0 : y;
    const int last = art->turned ? art->height : y + rows;
    for (int r = first; ok && r < last; r += rows_most)
    {
        const int count = MIN(rows_most, last - r);
        const off_t from = (off_t)art->offset + (off_t)(art->y + r) * row;
        const off_t start = from & ~(off_t)(READ_ALIGN - 1);
        const size_t skip = from - start, size = count * row;
        const size_t want = (skip + size + READ_ALIGN - 1)
                            & ~(size_t)(READ_ALIGN - 1);
        /* the last frame of a file may end before the sector does */
        ok = lseek(fd, start, SEEK_SET) == start
             && read(fd, frame_raw, want) >= (ssize_t)(skip + size);
        /* the band's stored rows noise or records (cover_noise.h): none,
           and the car takes the 200 px frame; of a turned frame, read whole
           for each band, told at the first band, and by stride too, as the
           pane tells it. A band of 16 rows is too few for the stride test,
           whose ratio reached 1.20 on real 320 px rows so cut. */
        const fb_data *band = (const fb_data *)(frame_raw + skip) + art->x;
        if (ok && (!art->turned || y == 0)
            && (cover_noise_score(band, art->width, count, 1, art->pitch,
                                  COVER_NOISE_FRAME) >= COVER_NOISE_FRAME
                || cover_noise_records(band, art->width, count, art->pitch,
                                       COVER_NOISE_RECORDS)
                   >= COVER_NOISE_RECORDS
                || (art->turned
                    && stride_noise((const fb_data *)(frame_raw + skip),
                                    art->pitch, count))))
        {
            health_tally("pane frames that looked like noise");
            of_noise = true;
            ok = false;
        }
        for (int k = 0; ok && k < count; k++)
        {
            const fb_data *src =
                (const fb_data *)(frame_raw + skip + k * row) + art->x;
            if (!art->turned)
                memcpy((fb_data *)pixels + (r + k - y) * n, src,
                       n * sizeof(fb_data));
            else
            {
                /* upright (i, j) is stored (n - 1 - j, i), as turn_square()
                   has it: this stored row is the band's column n - 1 - r */
                const int j = n - 1 - (r + k);
                for (int i = y; i < y + rows; i++)
                    ((fb_data *)pixels)[(i - y) * n + j] = src[i];
            }
        }
    }
    if (fd >= 0)
    {
        if (!ok && !of_noise)
            health_tally("pane frames read short");
        close(fd);
    }
    mutex_unlock(&art_lock);
    return ok ? (int)(rows * n * sizeof(fb_data)) : -1;
}

/* the frame read into raw, from the sector it starts in */
static const fb_data *read_frame(const struct itunesdb_art *art,
                                 unsigned char *raw, size_t room)
{
    size_t size = art->width * art->height * sizeof(fb_data);
    off_t start = art->offset & ~(off_t)(READ_ALIGN - 1);
    size_t skip = art->offset - start;
    size_t want = (skip + size + READ_ALIGN - 1) & ~(size_t)(READ_ALIGN - 1);
    if (want > room)
        return NULL;
    int fd = open(art->path, O_RDONLY);
    /* the last frame of a file may end before the sector does */
    bool ok = fd >= 0 && lseek(fd, start, SEEK_SET) == start
              && read(fd, raw, want) >= (ssize_t)(skip + size);
    if (fd >= 0)
    {
        if (!ok)
            health_tally("cover frames read short");
        close(fd);
    }
    return ok ? (const fb_data *)(raw + skip) : NULL;
}

/* RGB565 spread over 32 bits, green up in the top half, so that there is
   room above each channel to scale all three with one multiply */
#define SPREAD_MASK 0x07e0f81f
#define SPREAD(p)   (((uint32_t)(p) << 16 | (p)) & SPREAD_MASK)
#define UNSPREAD(x) ((fb_data)((x) >> 16 | (x)))

/* the frame, read only when it isn't the one read last */
static const fb_data *get_frame(const struct itunesdb_art *art)
{
    if (art->width * art->height > FRAME_MAX)
        return NULL;
    if (frame_buf && frame_offset == art->offset
#ifdef ITUNESDB_LARGE_REDUCED
        && !frame_halved
#endif
        && !strcmp(frame_path, art->path))
        return frame_buf;

    frame_path[0] = '\0';
    frame_noise = -1;
#ifdef ITUNESDB_LARGE_REDUCED
    frame_halved = false;
#endif
    frame_buf = read_frame(art, frame_raw, sizeof(frame_raw));
    if (!frame_buf)
        return NULL;
    strmemccpy(frame_path, art->path, sizeof(frame_path));
    frame_offset = art->offset;
    return frame_buf;
}

#ifdef ITUNESDB_LARGE_REDUCED
/* the mean of four pixels a pixel, of two rows of a frame into one */
#define HALVE_ROUND 0x00401002 /* 2 in each channel, to round */
static void halve_row(const fb_data *a, const fb_data *b, fb_data *out,
                      int width)
{
    for (int x = 0; x < width; x++, a += 2, b += 2)
        *out++ = UNSPREAD(((SPREAD(a[0]) + SPREAD(a[1]) + SPREAD(b[0])
                            + SPREAD(b[1]) + HALVE_ROUND) >> 2)
                          & SPREAD_MASK);
}

/* The frame at art, too large for the room, halved each way into frame_raw:
   its rows read a band at a time behind the half made. A band that is noise
   as _rows() tells one (cover_noise.h), the stored pixels' tests that
   halving would blur, makes it noise (frame_noise); the halved frame is told
   by noise_of() else. NULL if a read failed. */
static const fb_data *read_halved(const struct itunesdb_art *art)
{
    const int w = art->width / 2;
    const size_t made = halved_made(art->width, art->height);
    if (!made)
        return NULL;
    const size_t row = art->width * sizeof(fb_data);
    const int band = (int)((sizeof(frame_raw) - made - 2 * READ_ALIGN) / row)
                     & ~1;
    unsigned char *raw = frame_raw + made;
    fb_data *out = (fb_data *)frame_raw;
    const int fd = open(art->path, O_RDONLY);
    bool ok = fd >= 0, noise = false;
    for (int r = 0; ok && r < art->height; r += band)
    {
        const int count = MIN(band, art->height - r);
        const off_t from = (off_t)art->offset + (off_t)r * row;
        const off_t start = from & ~(off_t)(READ_ALIGN - 1);
        const size_t skip = from - start, size = count * row;
        const size_t want = (skip + size + READ_ALIGN - 1)
                            & ~(size_t)(READ_ALIGN - 1);
        /* the last frame of a file may end before the sector does */
        ok = lseek(fd, start, SEEK_SET) == start
             && read(fd, raw, want) >= (ssize_t)(skip + size);
        const fb_data *stored = (const fb_data *)(raw + skip);
        if (ok && !noise
            && (cover_noise_score(stored, art->width, count, 1, art->width,
                                  COVER_NOISE_FRAME) >= COVER_NOISE_FRAME
                || cover_noise_records(stored, art->width, count, art->width,
                                       COVER_NOISE_RECORDS)
                   >= COVER_NOISE_RECORDS))
            noise = true;
        for (int k = 0; ok && k < count; k += 2)
            halve_row(stored + k * art->width, stored + (k + 1) * art->width,
                      out + ((r + k) >> 1) * w, w);
    }
    if (fd >= 0)
    {
        if (!ok)
            health_tally("cover frames read short");
        close(fd);
    }
    if (!ok)
        return NULL;
    if (noise)
    {
        health_tally("cover frames that looked like noise");
        frame_noise = 1;
    }
    return out;
}

/* A slide's frame (slide_frame()): as get_frame()'s, but a large one, the
   classic's 1060 that slide_large_format() gave, read halved, art then of
   the halved size. art as art_place() gave it. */
static const fb_data *get_slide_frame(struct itunesdb_art *art)
{
    if (art->width * art->height <= FRAME_MAX)
        return get_frame(art);
    if (!halved_made(art->width, art->height))
        return NULL;
    if (!frame_buf || frame_offset != art->offset || !frame_halved
        || strcmp(frame_path, art->path))
    {
        frame_path[0] = '\0';
        frame_noise = -1;
        frame_halved = false;
        frame_buf = read_halved(art);
        if (!frame_buf)
            return NULL;
        frame_halved = true;
        strmemccpy(frame_path, art->path, sizeof(frame_path));
        frame_offset = art->offset;
    }
    art->width /= 2;
    art->height /= 2;
    return frame_buf;
}
#else
#define get_slide_frame get_frame
#endif

/* The lags of the stride test (cover_noise.h) for a frame width pixels a
   row: the widths of the index's other formats and the large frame's
   pitch, the rows another artwork file's pixels have. How many. */
static int stride_lags(int width, int lags[COVER_NOISE_LAGS_MAX])
{
    int n = 0;
    for (uint32_t k = 0; k < index_hdr.nformats && k < ART_FORMATS; k++)
    {
        const int w = index_hdr.formats[k].width;
        if (w >= 2 && w != width && n < COVER_NOISE_LAGS_MAX)
            lags[n++] = w;
    }
    if (large_hdr.format && large_hdr.pitch >= 2
        && (int)large_hdr.pitch != width && n < COVER_NOISE_LAGS_MAX)
        lags[n++] = large_hdr.pitch;
    return n;
}

/* the stride test of a picture stored whole, its rows one after another */
static bool stride_noise(const fb_data *pixels, int width, int height)
{
    int lags[COVER_NOISE_LAGS_MAX];
    return cover_noise_stride_frame(pixels, width, height, lags,
                                    stride_lags(width, lags));
}

/* whether a frame read whole is noise, not a picture, by any test of
   cover_noise.h: each one found tallied in health.log */
static bool noise_of(const fb_data *frame, const struct itunesdb_art *art)
{
    if (!cover_noise_frame(frame, art->width, art->height, art->width)
        && !stride_noise(frame, art->width, art->height))
        return false;
    health_tally("cover frames that looked like noise");
    return true;
}

/* that of the frame get_frame() gave, told once a read: a frame that is
   noise is none, for every reader, as one that didn't read */
static bool frame_is_noise(const struct itunesdb_art *art,
                           const fb_data *frame)
{
    if (frame_noise < 0)
        frame_noise = noise_of(frame, art);
    return frame_noise;
}

/* from a towards b by f in 32nds, every channel at once */
static inline uint32_t lerp32(uint32_t a, uint32_t b, unsigned f)
{
    return ((a * (32 - f) + b * f) >> 5) & SPREAD_MASK;
}

/* the pixel between four */
static inline fb_data bilerp(fb_data a, fb_data b, fb_data c, fb_data d,
                             unsigned fx, unsigned fy)
{
    uint32_t top = lerp32(SPREAD(a), SPREAD(b), fx);
    uint32_t bottom = lerp32(SPREAD(c), SPREAD(d), fx);
    return UNSPREAD(lerp32(top, bottom, fy));
}

#define ROW_MAX 320 /* the widest cover drawn */

/* scale_frame_part()'s two rows spread, or slide_of_frame()'s sums: room for
   either, as neither yields */
static uint32_t scale_work[MAX(2 * ROW_MAX, 6 * ITUNESDB_SLIDE_SIZE)];

/* one row of the frame scaled across, spread */
static void scale_row(const fb_data *src, uint32_t *dst, int w,
                      const uint16_t *xs, const uint8_t *fxs)
{
    for (int x = 0; x < w; x++)
        dst[x] = lerp32(SPREAD(src[xs[x]]), SPREAD(src[xs[x] + 1]), fxs[x]);
}

/* Bilinear, a row of the frame across once and then the rows down: when
   scaling up, several rows on the screen come from the same two rows of
   the frame. Of fw by fh pixels at frame, its rows stride pixels apart, as a
   part of a wider one is */
static void scale_frame_part(const fb_data *frame, int stride, int fw, int fh,
                             fb_data *out, int w, int h, bool columns)
{
    static uint16_t xs[ROW_MAX];
    static uint8_t fxs[ROW_MAX];

    /* at its own size, its pixels as they are: the last column came a 32nd
       of the one before it */
    if (fw == w && fh == h)
    {
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                out[columns ? x * h + y : y * w + x] = frame[y * stride + x];
        return;
    }

    /* sample at pixel centres in 16.16 steps; this CPU has no divide, so
       nothing in the loops may divide */
    long xstep = ((long)fw << 16) / w, ystep = ((long)fh << 16) / h;
    long sx = xstep / 2 - 0x8000;
    for (int x = 0; x < w; x++, sx += xstep)
    {
        long cx = sx < 0 ? 0 : sx;
        int x0 = cx >> 16;
        if (x0 >= fw - 1)
        {
            /* the last column: from it to itself */
            xs[x] = fw - 2 < 0 ? 0 : fw - 2;
            fxs[x] = fw > 1 ? 31 : 0;
        }
        else
        {
            xs[x] = x0;
            fxs[x] = (cx >> 11) & 31;
        }
    }

    uint32_t *upper = scale_work, *lower = scale_work + ROW_MAX;
    int have_upper = -1, have_lower = -1;  /* which frame rows they hold */
    long sy = ystep / 2 - 0x8000;
    for (int y = 0; y < h; y++, sy += ystep)
    {
        long cy = sy < 0 ? 0 : sy;
        int y0 = cy >> 16, y1 = MIN(y0 + 1, fh - 1);
        unsigned fy = (cy >> 11) & 31;

        if (y0 == have_lower)
        {
            /* down by one row: the lower one becomes the upper */
            uint32_t *t = upper;
            upper = lower;
            lower = t;
            have_upper = have_lower;
            have_lower = -1;
        }
        if (have_upper != y0)
        {
            scale_row(frame + y0 * stride, upper, w, xs, fxs);
            have_upper = y0;
        }
        if (have_lower != y1)
        {
            scale_row(frame + y1 * stride, lower, w, xs, fxs);
            have_lower = y1;
        }
        /* by rows, or column after column for Cover Flow */
        fb_data *o = columns ? out + y : out + y * w;
        const int step = columns ? h : 1;
        for (int x = 0; x < w; x++, o += step)
            *o = UNSPREAD(lerp32(upper[x], lower[x], fy));
    }
}

static void scale_frame(const fb_data *frame, int fw, int fh,
                        fb_data *out, int w, int h, bool columns)
{
    scale_frame_part(frame, fw, fw, fh, out, w, h, columns);
}

/* A Cover Flow slide w by h of a frame, a column after another: smaller, each
   pixel the mean of the part of the frame it covers, as bilinear's four of
   the 1.6 or so of the Video's 200 px frame a pixel covers each way left
   most of them out and looked grainy; at its size, as it is; else bilinear */
static void slide_of_frame(const fb_data *frame, int fw, int fh,
                           fb_data *out, int w, int h)
{
    if (fw >= w && fh >= h && (fw > w || fh > h))
        covers_area_scale_turned(frame, fw, fh, out, w, h, scale_work);
    else
        scale_frame(frame, fw, fh, out, w, h, true);
}

/* Shrunk to half or less each way, for an album's header, 60 from 200: each
   pixel the mean of those of the frame it covers. Bilinear's four left out
   most of those ten or so, which looked grainy. Only where it's asked for:
   the other screens' covers as they were */
#define BOX_MAX 8 /* the most pixels of the frame a pixel covers each way */

static bool shrinks(int fw, int fh, int w, int h)
{
    return fw >= 2 * w && fh >= 2 * h && fw <= BOX_MAX * w && fh <= BOX_MAX * h;
}

static void shrink_frame(const fb_data *frame, int stride, int fw, int fh,
                         fb_data *out, int w, int h)
{
    static uint16_t xs[ROW_MAX + 1];
    /* 65536 / n, rounded: this CPU has no divide, so nothing in the loops
       may divide */
    static uint32_t recip[BOX_MAX * BOX_MAX + 1];
    if (!recip[1])
    {
        for (int n = 1; n <= BOX_MAX * BOX_MAX; n++)
            recip[n] = (65536 + n / 2) / n;
    }
    for (int x = 0; x <= w; x++)
        xs[x] = x * fw / w;
    for (int y = 0; y < h; y++)
    {
        const int y0 = y * fh / h, y1 = (y + 1) * fh / h;
        for (int x = 0; x < w; x++)
        {
            uint32_t r = 0, g = 0, b = 0;
            for (int sy = y0; sy < y1; sy++)
            {
                const fb_data *p = frame + sy * stride;
                for (int sx = xs[x]; sx < xs[x + 1]; sx++)
                {
                    r += p[sx] >> 11;
                    g += (p[sx] >> 5) & 0x3f;
                    b += p[sx] & 0x1f;
                }
            }
            const uint32_t k = recip[(xs[x + 1] - xs[x]) * (y1 - y0)];
            *out++ = (fb_data)(((r * k + 0x8000) >> 16) << 11
                               | ((g * k + 0x8000) >> 16) << 5
                               | ((b * k + 0x8000) >> 16));
        }
    }
}

#ifdef ITUNESDB_LARGE_REDUCED
/* Row py of a group of three of a reduced picture, from rows a and b of the
   four stored for it (load_reduced()): each pixel the mean of the stored
   ones it covers, as a box of four thirds a side does, by 3:1, 2:2 and 1:3
   each way. Spread, a pixel's sixteen weights fit each channel's room. */
#define REDUCE_ROUND 0x01004008 /* 8 in each channel, to round */
static void reduce_row(const fb_data *a, const fb_data *b, int py,
                       fb_data *out, int width)
{
    const uint32_t wa = 3 - py, wb = 1 + py;
    for (int x = 0; x < width; x += 3, a += 4, b += 4)
    {
        for (int p = 0; p < 3; p++)
        {
            const uint32_t top = SPREAD(a[p]) * (3 - p)
                                 + SPREAD(a[p + 1]) * (1 + p);
            const uint32_t bottom = SPREAD(b[p]) * (3 - p)
                                    + SPREAD(b[p + 1]) * (1 + p);
            *out++ = UNSPREAD(((top * wa + bottom * wb + REDUCE_ROUND) >> 4)
                              & SPREAD_MASK);
        }
    }
}

/* Rows y to y + rows - 1 of a reduced picture (art->reduced), its width a
   row, into pixels: its stored rows read through the covers' own room a band
   at a time, four for every three. Whole, for the pane: each band's stored
   rows told noise by stride, of bands about as tall, and the picture as
   load() tells it; a band, for a car's cover: its stored rows as _rows()
   tells a band. The bytes, or -1. */
static int load_reduced(const struct itunesdb_large_art *art, int y,
                        int rows, fb_data *pixels, bool whole)
{
    const int stored_width = art->width / 3 * 4;
    const size_t row = art->pitch * sizeof(fb_data);
    /* the groups of four stored rows the rows wanted are of */
    const int first = y / 3 * 4;
    const int last = ((y + rows - 1) / 3 + 1) * 4;
    int band = (int)((sizeof(frame_raw) - 2 * READ_ALIGN) / row) & ~3;
    if (band < 4)
        return -1;
    const int bands = (last - first + band - 1) / band;
    band = ((last - first + bands - 1) / bands + 3) & ~3;
    lock_art();
    frame_path[0] = '\0';
    const int fd = open(art->path, O_RDONLY);
    bool ok = fd >= 0, of_noise = false;
    if (!ok)
        health_tally("pane frames not opened");
    int out = y / 3 * 3; /* the row the band's first group gives */
    for (int r = first; ok && r < last; r += band)
    {
        const int count = MIN(band, last - r);
        const off_t from = (off_t)art->offset + (off_t)(art->y + r) * row;
        const off_t start = from & ~(off_t)(READ_ALIGN - 1);
        const size_t skip = from - start, size = count * row;
        const size_t want = (skip + size + READ_ALIGN - 1)
                            & ~(size_t)(READ_ALIGN - 1);
        /* the last frame of a file may end before the sector does */
        ok = lseek(fd, start, SEEK_SET) == start
             && read(fd, frame_raw, want) >= (ssize_t)(skip + size);
        const fb_data *stored = (const fb_data *)(frame_raw + skip);
        if (ok && (whole ? stride_noise(stored, art->pitch, count)
                   : (cover_noise_score(stored + art->x, stored_width, count,
                                        1, art->pitch, COVER_NOISE_FRAME)
                          >= COVER_NOISE_FRAME
                      || cover_noise_records(stored + art->x, stored_width,
                                             count, art->pitch,
                                             COVER_NOISE_RECORDS)
                         >= COVER_NOISE_RECORDS)))
        {
            of_noise = true;
            ok = false;
        }
        for (int k = 0; ok && k < count; k += 4, out += 3)
        {
            const fb_data *s = stored + k * art->pitch + art->x;
            for (int p = 0; p < 3; p++)
            {
                if (out + p >= y && out + p < y + rows)
                    reduce_row(s + p * art->pitch, s + (p + 1) * art->pitch,
                               p, pixels + (out + p - y) * art->width,
                               art->width);
            }
        }
    }
    if (fd >= 0)
    {
        if (!ok && !of_noise)
            health_tally("pane frames read short");
        close(fd);
    }
    mutex_unlock(&art_lock);
    /* a picture of noise is none (cover_noise.h): the pane takes the 128 px
       frame then, the car the same */
    if (ok && whole
        && cover_noise_frame(pixels, art->width, art->height, art->width))
    {
        ok = false;
        of_noise = true;
    }
    if (of_noise)
        health_tally("pane frames that looked like noise");
    return ok ? (int)(rows * art->width * sizeof(fb_data)) : -1;
}
#endif /* ITUNESDB_LARGE_REDUCED */

static void lock_art(void)
{
    if (!art_lock_ready)
    {
        mutex_init(&art_lock);
        art_lock_ready = true;
    }
    mutex_lock(&art_lock);
}

/* The frame's buffer lent to the import's notes while it reads the tracks, when no
   cover is read: forget_art() has dropped their index, and the lock keeps one of a
   song outside Finder's folder waiting. In whole sectors. */
static unsigned char *notes_room(size_t *size)
{
    lock_art();
    frame_path[0] = '\0';
    *size = sizeof(frame_raw) - sizeof(frame_raw) % 512;
    return frame_raw;
}

static void notes_room_done(void)
{
    mutex_unlock(&art_lock);
}

/* the size of a frame in bm: the largest that fits, up or down, keeping the
   shape; false when it's more than max_size holds */
static bool art_fit(int fw, int fh, int *w, int *h, int max_size)
{
    if (fw <= 0 || fh <= 0 || *w <= 0 || *h <= 0)
        return false;
    if (*w * fh > *h * fw)
        *w = (*h * fw + fh / 2) / fh;
    else
        *h = (*w * fh + fw / 2) / fw;
    return *w <= ROW_MAX
           && *w * *h * (int)sizeof(fb_data) + (int)sizeof(struct bitmap) <= max_size;
}

/* the frame into bm at w by h, shrunk by averaging if asked; or, filled,
   its middle as wide or as high as bm's shape takes, the rest cut off */
static int art_put(const fb_data *frame, int fw, int fh, struct bitmap *bm,
                   int w, int h, bool average, bool filled)
{
    const int out_size = w * h * sizeof(fb_data);
    const int stride = fw;
    if (filled)
    {
        /* the frame's part of bm's shape, about its middle */
        if ((long)fw * h > (long)fh * w)
        {
            const int cw = MAX((fh * w + h / 2) / h, 1);
            frame += (fw - cw) / 2;
            fw = cw;
        }
        else if ((long)fw * h < (long)fh * w)
        {
            const int ch = MAX((fw * h + w / 2) / w, 1);
            frame += (fh - ch) / 2 * stride;
            fh = ch;
        }
    }
    if (w == fw && h == fh && stride == fw)
        memcpy(bm->data, frame, out_size);
    else
    {
        cpu_boost(true);
        if (average && shrinks(fw, fh, w, h))
            shrink_frame(frame, stride, fw, fh, (fb_data *)bm->data, w, h);
        else
            scale_frame_part(frame, stride, fw, fh, (fb_data *)bm->data, w, h,
                             false);
        cpu_boost(false);
    }
    bm->width = w;
    bm->height = h;
#if LCD_DEPTH > 1
    bm->format = FORMAT_NATIVE;
    bm->maskdata = NULL;
#endif
#ifdef HAVE_LCD_COLOR
    bm->alpha_offset = 0;
#endif
    return out_size;
}

static int load_art(const struct itunesdb_art *art, struct bitmap *bm,
                    int max_size, bool average, bool filled)
{
    int w = bm->width, h = bm->height;
    /* filled: bm's own shape, the frame cut to it */
    if (filled ? !art_fit(w, h, &w, &h, max_size)
               : !art_fit(art->width, art->height, &w, &h, max_size))
        return -1;

    lock_art();
    const fb_data *frame = get_frame(art);
    if (frame && frame_is_noise(art, frame))
        frame = NULL;
    const int size = frame ? art_put(frame, art->width, art->height, bm, w, h,
                                     average, filled) : -1;
    mutex_unlock(&art_lock);
    return size;
}

static int scale_art(const struct bitmap *src, struct bitmap *bm, int max_size,
                     bool average)
{
    int w = bm->width, h = bm->height;
    if (!art_fit(src->width, src->height, &w, &h, max_size))
        return -1;

    /* not waiting for art_lock, which a read from the disk can hold for long, and
       src could move in the buffer meanwhile: scaling doesn't yield, so it's never
       in scale_frame's or shrink_frame's rows along with another thread */
    return art_put((const fb_data *)src->data, src->width, src->height, bm, w, h,
                   average, false);
}

int itunesdb_load_art_rows(const struct itunesdb_art *art, int y, int rows,
                           void *pixels)
{
    if (y < 0 || rows < 1 || y + rows > art->height)
        return -1;
    lock_art();
    /* the frame kept for the next band, unless another's is read between */
    const fb_data *frame = get_frame(art);
    if (frame && frame_is_noise(art, frame))
        frame = NULL;
    if (frame)
        memcpy(pixels, frame + y * art->width,
               rows * art->width * sizeof(fb_data));
    mutex_unlock(&art_lock);
    return frame ? (int)(rows * art->width * sizeof(fb_data)) : -1;
}

int itunesdb_load_art(const struct itunesdb_art *art, struct bitmap *bm,
                      int max_size)
{
    return load_art(art, bm, max_size, false, false);
}

int itunesdb_scale_art(const struct bitmap *src, struct bitmap *bm, int max_size)
{
    return scale_art(src, bm, max_size, false);
}

int itunesdb_load_small_art(const struct itunesdb_art *art, struct bitmap *bm,
                            int max_size)
{
    return load_art(art, bm, max_size, true, false);
}

int itunesdb_load_small_art_filled(const struct itunesdb_art *art,
                                   struct bitmap *bm, int max_size)
{
    return load_art(art, bm, max_size, true, true);
}

int itunesdb_scale_small_art(const struct bitmap *src, struct bitmap *bm,
                             int max_size)
{
    return scale_art(src, bm, max_size, true);
}

/* the slides file, open while Cover Flow reads it: one open a cover cost a
   look through the folder and the file's setting up, which hold the frames */
static int slides_fd = -1;
/* and of the covers of songs outside Finder's folder */
static struct index covers_index = { 0, 0, sizeof(struct cover_entry) };
static struct covers_header covers_hdr;
static bool covers_have_frames; /* without, a table of albums with none */
static int covers_slides_fd = -1;
static int load_cover_slide(const struct itunesdb_art *art, void *buf,
                            int *width, int *height);

void itunesdb_slides_done(void)
{
    if (slides_fd >= 0)
        close(slides_fd);
    slides_fd = -1;
    if (covers_slides_fd >= 0)
        close(covers_slides_fd);
    covers_slides_fd = -1;
}

int itunesdb_load_slide(const struct itunesdb_art *art, void *buf,
                        int *width, int *height)
{
    if (art->slide > COVER_SLIDE_BASE)
        return load_cover_slide(art, buf, width, height);
    struct slide_header head;
    uint64_t key = art->slide > 0 ? slide_key(art->slide - 1) : 0;
    if (!key)
        return -1;
    if (slides_fd < 0)
        slides_fd = open(SLIDES_FILE, O_RDONLY);
    const int fd = slides_fd;
    if (fd < 0)
        return -1;
    off_t pos = (off_t)(art->slide - 1) * SLIDE_SLOT;
    /* All of it in one read, with its header, to where DMA can reach, as the slots lie
       on whole sectors: the whole slot, so that it's a single command to the disk.
       To the end of the slide's last sector was one more on the 5.5G, whose sectors
       are 1 KB to the disk, for the last 512 bytes through a sector's cache, and the
       reader waits a frame of the UI's for each. Then down to where it was asked
       for, which is in its way only as far as ITUNESDB_SLIDE_ROOM. */
    char *at = buf;
    size_t room = ITUNESDB_SLIDE_ROOM + SLIDE_PIXELS * sizeof(fb_data);
    STORAGE_ALIGN_BUFFER(at, room);
    const ssize_t whole = sizeof(head) + SLIDE_PIXELS * sizeof(fb_data);
    const ssize_t sectors = MIN((ssize_t)SLIDE_SLOT, (ssize_t)room);
    bool ok = lseek(fd, pos, SEEK_SET) == pos && read(fd, at, sectors) >= whole;
    if (ok)
        memcpy(&head, at, sizeof(head));
    if (!ok || (head.magic != SLIDE_MAGIC && head.magic != SLIDE_UNSURE)
        || head.key != key
        || head.width > ITUNESDB_SLIDE_SIZE
        || head.height > ITUNESDB_SLIDE_SIZE)
    {
        if (!ok)
            itunesdb_slides_done(); /* opened again the next time */
        /* not as the colours' record has it: every header is checked at the
           next making */
        if (colours_handle > 0 && (uint32_t)art->slide <= slides_index.count
            && slides_made()[art->slide - 1]
            /* one of noise has none to load */
            && !slides_noise()[art->slide - 1])
        {
            slides_made()[art->slide - 1] = 0;
            if (!slides_suspect)
                close(open(SLIDES_CHECK, O_WRONLY | O_CREAT | O_TRUNC, 0666));
            slides_suspect = true;
        }
        return -1;
    }
    const ssize_t size = head.width * head.height * sizeof(fb_data);
    memmove(buf, at + sizeof(head), size);
    *width = head.width;
    *height = head.height;
    return size;
}

/* a slot: its header, and the slide behind it with the rest blank */
static unsigned char slide_slot[SLIDE_SLOT] STORAGE_ALIGN_ATTR;
static unsigned char small_raw[SMALL_RAW_PIXELS * sizeof(fb_data)
                               + 2 * READ_ALIGN] STORAGE_ALIGN_ATTR;

/* the mean difference in brightness, about 0 to 187, from which frames are
   of different covers: of Finder's, those of one were 0 to 10 and of two
   12 to 77 */
#define FRAMES_DIFFER 11

static inline int frame_luma(fb_data p)
{
    return (p >> 11) * 2 + ((p >> 5) & 63) + (p & 31) * 2;
}

/* whether a large frame and a small one are of one cover, at a grid of the
   small one's pixels */
static bool frames_agree(const fb_data *large, int lw, int lh,
                         const fb_data *small, int sw, int sh)
{
    const long xstep = ((long)lw << 16) / sw, ystep = ((long)lh << 16) / sh;
    long sum = 0;
    int points = 0;
    for (int y = 0; y < sh; y += 4)
    {
        const fb_data *s = small + y * sw;
        const fb_data *l0 = large + MIN(y * ystep >> 16, lh - 2) * lw;
        const fb_data *l1 = l0 + lw;
        for (int x = 0; x < sw; x += 4)
        {
            int lx = MIN(x * xstep >> 16, lw - 2);
            int luma = (frame_luma(l0[lx]) + frame_luma(l0[lx + 1])
                        + frame_luma(l1[lx]) + frame_luma(l1[lx + 1])) / 4;
            int diff = frame_luma(s[x]) - luma;
            sum += diff < 0 ? -diff : diff;
            points++;
        }
    }
    return sum < (long)points * FRAMES_DIFFER;
}

/* a frame's pixels, hashed: whether Finder has written it since */
static uint32_t frame_sum(const fb_data *frame, const struct itunesdb_art *art)
{
    uint32_t h = 2166136261u;
    for (int k = 0; k < art->width * art->height; k++)
        h = (h ^ frame[k]) * 16777619u;
    return h;
}

/* whether a frame read whole is all 0: no cover, but clusters that hold no
   frame, as such clusters read; no slide is made of it, and *seen is set.
   Finder's black is 0 too, so a cover all of that black is taken for none,
   and Cover Flow shows its frame. */
static bool frame_empty(const fb_data *frame, const struct itunesdb_art *art,
                        bool *seen)
{
    const int n = art->width * art->height;
    for (int k = 0; k < n; k++)
    {
        if (frame[k])
            return false;
    }
    *seen = true;
    return true;
}

/* an unsure slide's hash, in its record: the places of all its sources'
   frames, and the pixels of its first large and small ones, which Finder
   may write after listing them (sums[], as unsure_same() reads them). One
   unsure again of the same frames isn't made again at the next import,
   which made each with up to seven frame reads, and then Cover Flow's album
   list, Songs and the covers' step after it again, as the import hadn't
   kept the covers. 16 bits of it, from 2. */
static uint16_t unsure_hash(const struct art_slide *slide,
                            const uint32_t sums[2])
{
    /* and of this size of slides, as SLIDE_MADE is: one of another isn't
       taken, its header unread */
    uint32_t h = index_hash(slide, sizeof(*slide),
                            sums[0] ^ ITUNESDB_SLIDE_SIZE);
    h = index_hash(&sums[1], sizeof(sums[1]), h);
    const uint16_t folded = (h ^ (h >> 16)) & 0xffff;
    return folded < MADE_UNSURE_MIN ? folded + MADE_UNSURE_MIN : folded;
}

/* the sum of the first source's small frame, as unsure_same() reads it,
   through small_raw; 0 for none or one that doesn't read */
static uint32_t small0_sum(const struct art_slide *slide)
{
    struct itunesdb_art art;
    const struct art_frame *g = &slide->source[0].small;
    if (!g->file || !art_place(g->format, g->file, g->offset, &art))
        return 0;
    const fb_data *s = read_frame(&art, small_raw, sizeof(small_raw));
    return s ? frame_sum(s, &art) : 0;
}

/* the large frame a slide's colour is worked out of, where slide_frame()
   gives the small one: NULL then */
struct colour_frame {
    const fb_data *pixels;
    int width, height;
};

/* The cover to make a slide of, into art, with art_lock held: the first
   large frame like its small one or with none to tell, else the first small
   one, as one Finder hasn't written is more often the large, and then
   *unsure. A frame that didn't read, is empty or is noise (cover_noise.h) is
   none: a large one whose small one is empty or didn't read is taken after
   the first small one, unsure too, and then the small one of another source
   that differs; one whose small one is noise is taken at once, unsure, as
   it may be another cover Finder hasn't written over yet. For an unsure
   one, and for none as all were noise, sums[] has
   the sums of the first source's large and small frames as they read, 0
   for one that didn't. *empty: a frame read empty; *noisy: how many were
   noise.
   NULL without, and *failed if a read failed: the making is then left
   short, and the slide tried again at the next one (SLIDES_TRIES). */
static const fb_data *slide_frame(const struct art_slide *slide,
                                  struct itunesdb_art *art, bool *unsure,
                                  uint32_t sums[2], bool *failed, bool *empty,
                                  int *noisy, struct colour_frame *cf)
{
    cf->pixels = NULL;
    *unsure = false;
    *failed = false;
    *empty = false;
    *noisy = 0;
    sums[0] = sums[1] = 0;
    int unchecked = -1;  /* the first source whose small frame couldn't tell */
    int differs = -1;    /* and the first whose small one differed */
    /* the first source's small frame, while small_raw still has it */
    struct itunesdb_art small0;
    const fb_data *s0 = NULL;
    bool small0_read = false; /* it was read, and summed */
    for (int i = 0; i < SLIDE_SOURCES; i++)
    {
        const struct art_frame *f = &slide->source[i].large;
        const struct art_frame *g = &slide->source[i].small;
        struct itunesdb_art small;
        if (!f->file || !art_place(f->format, f->file, f->offset, art))
            break;
        const fb_data *frame = get_slide_frame(art);
        bool large = frame && !frame_empty(frame, art, empty);
        if (large && frame_is_noise(art, frame))
        {
            large = false;
            (*noisy)++;
        }
        if (large
            && (!g->file || !art_place(g->format, g->file, g->offset, &small)))
            return frame;
        const fb_data *s = large ? read_frame(&small, small_raw,
                                              sizeof(small_raw)) : NULL;
        if (i == 0)
            small0_read = large;
        /* a small one that is noise tells nothing: the large one, unsure,
           made again if its frames change, rather than a slide of the noise;
           the first source's sums as unsure_same() reads them */
        if (s && noise_of(s, &small))
        {
            (*noisy)++;
            *unsure = true;
            if (i == 0)
            {
                sums[0] = frame_sum(frame, art);
                sums[1] = frame_sum(s, &small);
            }
            else if (!small0_read)
                sums[1] = small0_sum(slide);
            return frame;
        }
        const bool told = s && !frame_empty(s, &small, empty);
        if (told && frames_agree(frame, art->width, art->height,
                                 s, small.width, small.height))
        {
            /* the small one as it is where it is the slide's size, the
               classic's 128 that stock shows a pixel each */
            if (small.width == ITUNESDB_SLIDE_SIZE
                && small.height == ITUNESDB_SLIDE_SIZE)
            {
                cf->pixels = frame;
                cf->width = art->width;
                cf->height = art->height;
                *art = small;
                return s;
            }
            return frame;
        }
        if (!frame || (large && !s))
            *failed = true;
        /* before the next source's are read over them */
        if (i == 0)
        {
            sums[0] = frame ? frame_sum(frame, art) : 0;
            sums[1] = s ? frame_sum(s, &small) : 0;
            if (s)
            {
                small0 = small;
                s0 = s;
            }
        }
        else if (large)
            s0 = NULL;
        if (large && !told && unchecked < 0)
            unchecked = i;
        if (told && differs < 0)
            differs = i;
    }
    /* none agreed: the first source's small frame, read again unless it is
       still in small_raw, as it may not have been read above */
    const struct art_frame *g = &slide->source[0].small;
    if (s0 || (g->file && art_place(g->format, g->file, g->offset, art)))
    {
        const fb_data *s = s0;
        if (s0)
            *art = small0;
        else
        {
            s = read_frame(art, small_raw, sizeof(small_raw));
            if (!s)
                *failed = true;
            sums[1] = s ? frame_sum(s, art) : 0;
            if (s && noise_of(s, art))
            {
                (*noisy)++;
                s = NULL;
            }
        }
        if (s && !frame_empty(s, art, empty))
        {
            *unsure = true;
            return s;
        }
    }
    if (unchecked >= 0)
    {
        const struct art_frame *f = &slide->source[unchecked].large;
        if (art_place(f->format, f->file, f->offset, art))
        {
            const fb_data *frame = get_slide_frame(art);
            if (!frame)
                *failed = true;
            else if (!frame_empty(frame, art, empty)
                     && !frame_is_noise(art, frame))
            {
                *unsure = true;
                return frame;
            }
        }
    }
    if (differs > 0)
    {
        g = &slide->source[differs].small;
        if (art_place(g->format, g->file, g->offset, art))
        {
            const fb_data *s = read_frame(art, small_raw, sizeof(small_raw));
            if (!s)
                *failed = true;
            else if (!frame_empty(s, art, empty) && !noise_of(s, art))
            {
                *unsure = true;
                return s;
            }
        }
    }
    return NULL;
}

/* the sources of slide i, from the index */
static bool read_slide_sources(int index_fd, uint32_t i,
                               struct art_slide *slide)
{
    const off_t source = sizeof(index_hdr)
                         + (off_t)index_hdr.count * sizeof(struct art_entry)
                         + (off_t)index_hdr.nslides * sizeof(uint64_t)
                         + (off_t)i * sizeof(*slide);
    return lseek(index_fd, source, SEEK_SET) == source
           && read(index_fd, slide, sizeof(*slide)) == sizeof(*slide);
}

/* whether unsure slide i, of the record's hash made, is of the frames it was
   made of: its sources in the index and its first large and small frames as
   they are */
static bool unsure_same(int index_fd, uint32_t i, uint16_t made)
{
    struct art_slide slide;
    struct itunesdb_art art;
    if (!read_slide_sources(index_fd, i, &slide))
        return false;
    const struct art_frame *f = &slide.source[0].large;
    const struct art_frame *g = &slide.source[0].small;
    uint32_t sums[2] = { 0, 0 };
    lock_art();
    if (f->file && art_place(f->format, f->file, f->offset, &art))
    {
        const fb_data *frame = get_slide_frame(&art);
        if (frame)
            sums[0] = frame_sum(frame, &art);
    }
    if (g->file && art_place(g->format, g->file, g->offset, &art))
    {
        const fb_data *s = read_frame(&art, small_raw, sizeof(small_raw));
        if (s)
            sums[1] = frame_sum(s, &art);
    }
    mutex_unlock(&art_lock);
    return unsure_hash(&slide, sums) == made;
}

/* what make_slide() did */
enum { MAKE_FAILED, MAKE_DONE, MAKE_EMPTY, MAKE_NOISE };

/* makes slide i of the index in the slides file, which is *size long so
   far, of the sources read from the index: the slide first, then its header,
   so that a slide being made is never taken for the one it will be. *made:
   what its record is to say. MAKE_EMPTY: every frame read and none had a
   pixel, and the slot is blank, written so unless it was (blank);
   MAKE_NOISE: the same, but some were noise and none a picture, and *made
   is the hash of the frames, as an unsure one's */
static int make_slide(int fd, int index_fd, uint32_t i, uint64_t key,
                      off_t *size, uint16_t *made, bool blank, uint32_t *colour)
{
    *colour = COVER_COLOUR_UNKNOWN;
    struct art_slide slide;
    struct itunesdb_art art;
    if (!read_slide_sources(index_fd, i, &slide))
        return MAKE_FAILED;

    struct slide_header *head = (struct slide_header *)slide_slot;
    fb_data *pixels = (fb_data *)(slide_slot + sizeof(*head));
    memset(slide_slot, 0, sizeof(slide_slot));

    /* the places before it blank where the file is shorter: slides that
       couldn't be made */
    off_t pos = (off_t)i * SLIDE_SLOT;
    if (lseek(fd, MIN(*size, pos), SEEK_SET) < 0)
        return MAKE_FAILED;
    for (; *size < pos; *size += SLIDE_SLOT)
    {
        if (write(fd, slide_slot, SLIDE_SLOT) != SLIDE_SLOT)
            return MAKE_FAILED;
    }

    lock_art();
    int w = 0, h = 0;
    bool unsure, failed, empty;
    int noisy;
    uint32_t sums[2];
    struct colour_frame cf;
    const fb_data *frame = slide_frame(&slide, &art, &unsure, sums, &failed,
                                       &empty, &noisy, &cf);
    if (frame)
    {
        /* the largest that fits the slide, keeping the shape */
        w = h = ITUNESDB_SLIDE_SIZE;
        if (art.width > art.height)
            h = (w * art.height + art.width / 2) / art.width;
        else
            w = (h * art.width + art.height / 2) / art.height;
        slide_of_frame(frame, art.width, art.height, pixels, w, h);
        /* and its colour, of the large frame */
        *colour = cf.pixels ? cover_palette_colour(cf.pixels, cf.width, cf.height)
                            : cover_palette_colour(frame, art.width, art.height);
    }
    mutex_unlock(&art_lock);
    /* each slide that met one: health.log tells how much of the art reads
       so */
    if (empty)
        health_tally("cover slides with an empty frame");
    noise_frames += noisy;
    if (noisy)
        noise_album_add(&noise_made, i);
    if (!frame && failed)
        return MAKE_FAILED;
    const int none = noisy ? MAKE_NOISE : MAKE_EMPTY;
    if (noisy)
        *made = unsure_hash(&slide, sums);
    if (!frame && blank)
        return none;
    /* with no frame, the slot blank: an old slide in it, of the same key,
       would show */
    if (write(fd, slide_slot, SLIDE_SLOT) != SLIDE_SLOT)
        return MAKE_FAILED;
    *size = MAX(*size, pos + (off_t)SLIDE_SLOT);
    if (!frame)
        return none;
    *made = unsure ? unsure_hash(&slide, sums) : MADE_SURE;
    head->magic = unsure ? SLIDE_UNSURE : SLIDE_MAGIC;
    head->width = w;
    head->height = h;
    head->key = key;
    return (lseek(fd, pos, SEEK_SET) == pos
            && write(fd, head, sizeof(*head)) == sizeof(*head))
           ? MAKE_DONE : MAKE_FAILED;
}

/* whether slot i holds a slide of an older kind, by its mark */
static bool slot_older(int fd, uint32_t i)
{
    struct slide_header head;
    const off_t pos = (off_t)i * SLIDE_SLOT;
    return lseek(fd, pos, SEEK_SET) == pos
           && read(fd, &head, sizeof(head)) == sizeof(head)
           && head.magic != 0 && head.magic != SLIDE_MAGIC
           && head.magic != SLIDE_UNSURE;
}

/* the makings in a row left short, from SLIDES_TODO */
static int slides_tries(void)
{
    unsigned char tries = 0;
    const int fd = open(SLIDES_TODO, O_RDONLY);
    if (fd >= 0)
    {
        if (read(fd, &tries, 1) != 1)
            tries = 0;
        close(fd);
    }
    return tries;
}

static bool noise_pass_due(struct noise_pass *p);

/* Whether SLIDES_TODO says a making is left to finish, as an import or a
   making cut short left it, or as made here for colours of an older
   version; h and colours: the index's header and the colours', as read */
static bool slides_left(struct art_header *h, struct index_header *colours)
{
    int fd = open(ART_FILE, O_RDONLY);
    if (fd >= 0)
    {
        read(fd, h, sizeof(*h));
        close(fd);
    }
    fd = open(COLOURS_FILE, O_RDONLY);
    if (fd >= 0)
    {
        read(fd, colours, sizeof(*colours));
        close(fd);
    }
    /* given up at SLIDES_TRIES makings in a row: none at a boot until an
       import's, whatever else would bring one, as a colours file that can't
       be written or a slot of an older kind that can't be made again. That
       holds back a later COLOURS_VERSION or slide format too, which comes
       here to be made at the boot as version 3 did: such a change has to
       empty SLIDES_TODO where it finds the older files, or keep a version
       beside the count. Emptied, not removed: a making cut short by USB, the
       power or a reboot writes colours of the new version, which no longer
       bring it, and the file brings the rest after that USB session
       (itunesdb_slides_owed()) or at the next boot, as for version 2's
       (itunesdb_make_slides()). Only with Finder's slides to make: an older
       colours file left beside an index of none, or none at all, which
       nothing takes away, would bring an Updating Library at each boot that
       makes nothing. ART_VERSION's brings an import, which empties it. */
    if (h->magic == ART_MAGIC && h->nslides > 0
        && colours->magic == COLOURS_MAGIC
        && colours->version < COLOURS_VERSION)
        /* version 4's: the slides of a smaller size */
        close(open(SLIDES_TODO, O_WRONLY | O_CREAT | O_TRUNC, 0666));
    return file_exists(SLIDES_TODO);
}

bool itunesdb_slides_owed(void)
{
    struct art_header h = { 0 };
    struct index_header colours = { 0 };
    return slides_left(&h, &colours) && slides_tries() < SLIDES_TRIES;
}

bool itunesdb_slides_todo(void)
{
    struct art_header h = { 0 };
    struct index_header colours = { 0 };
    if (slides_left(&h, &colours))
        return slides_tries() < SLIDES_TRIES;
    if (file_exists(SLIDES_CHECK))
        return true;
    if (h.magic != ART_MAGIC)
        return false;
    /* the slides made before not checked for noise yet, once (NOISE_FILE) */
    struct noise_pass pass;
    if (h.nslides > 0 && noise_pass_due(&pass))
        return true;
    /* slides of an older kind, by the mark of the first made of them, as one
       of another size isn't taken and Cover Flow then makes each of a cover;
       the making makes those slots again, or blanks them (none there) */
    const int fd = h.nslides > 0 ? open(SLIDES_FILE, O_RDONLY) : -1;
    if (fd >= 0)
    {
        bool older = false;
        for (uint32_t i = 0; i < SLIDES_KIND_SLOTS && !older; i++)
            older = slot_older(fd, i);
        close(fd);
        if (older)
            return true;
    }
    /* of an older version, or slides made before they had colours */
    return h.version != ART_VERSION
           || (h.nslides > 0 && (colours.magic != COLOURS_MAGIC
                                 || colours.version != COLOURS_VERSION
                                 || colours.count
                                    != MIN(h.nslides, (uint32_t)SLIDES_MAX)));
}

/* slide i's colour, as make_slide() worked it out */
static void note_slide_colour(uint32_t i, uint32_t colour)
{
    if (colours_handle > 0)
        ((uint32_t *)core_get_data(colours_handle))[i] = colour;
}

/* the lists' covers are made of the slides and their colours, and the import
   kept no covers then: before the first slide that changes */
static void slides_changing(bool *remaking)
{
    if (*remaking)
        return;
    *remaking = true;
    art_kept = false;
#ifdef HAVE_TAGCACHE
    list_covers_forget();
#endif
}

/* A making left short by reads or writes that failed, not by a stop or a
   full disk: made again at the next boot, but SLIDES_TRIES makings in a row
   at most, which SLIDES_TODO counts; the rest then waits for the next
   import's making, and health.log says so. A frame that never reads made
   each boot's Preparing Covers as long again. The count is written in place,
   with no moment of no file; if that fails, the file is left as it was, but
   for the last, which takes it away. */
static void slides_left_short(uint32_t failures)
{
    const unsigned char tries = MIN(slides_tries(), SLIDES_TRIES - 1) + 1;
    errno = 0;
    const int fd = open(SLIDES_TODO, O_WRONLY | O_CREAT, 0666);
    bool written = fd >= 0 && write(fd, &tries, 1) == 1;
    if (fd >= 0 && close(fd) < 0)
        written = false;
    /* an empty one has no cluster for the byte: a full disk is said so
       here too, at the makings that write no colours */
    if (!written)
        library_write_failed();
    if (tries < SLIDES_TRIES)
        return;
    if (!written)
        remove(SLIDES_TODO);
    remove(SLIDES_CHECK);
    slides_suspect = false;
    health_note("cover flow: %d makings in a row left short by reads or "
                "writes that failed, %lu slides or writes failing in the "
                "last: the rest left for the next import", (int)tries,
                (unsigned long)failures);
}

/* NOISE_FILE's place, or one at the start; whether the check is still due */
static bool noise_pass_due(struct noise_pass *p)
{
    const int fd = open(NOISE_FILE, O_RDONLY);
    const bool had = fd >= 0 && read(fd, p, sizeof(*p)) == sizeof(*p)
                     && p->magic == NOISE_MAGIC && p->version == NOISE_VERSION;
    if (fd >= 0)
        close(fd);
    if (!had)
    {
        memset(p, 0, sizeof(*p));
        p->magic = NOISE_MAGIC;
        p->version = NOISE_VERSION;
    }
    return !p->done;
}

/* Whether slide i, recorded as made of key, was made of noise: its pixels
   (cover_noise.h), read whole into slide_slot, which a scaled picture of
   another file's pixels doesn't show; or the first source's frames, by
   every test (noise_of()): its large one, of which a sure slide is made,
   and an unsure one too unless its small one is a picture, of which it is
   made first; or that small one. A slot that doesn't read or holds another
   slide isn't: the making's own checks are for those. */
static bool slide_made_of_noise(int fd, int index_fd, uint32_t i, uint64_t key)
{
    const struct slide_header *head = (const struct slide_header *)slide_slot;
    const off_t pos = (off_t)i * SLIDE_SLOT;
    if (lseek(fd, pos, SEEK_SET) != pos
        || read(fd, slide_slot, SLIDE_SLOT) != SLIDE_SLOT
        || (head->magic != SLIDE_MAGIC && head->magic != SLIDE_UNSURE)
        || head->key != key || !head->width || !head->height
        || head->width > ITUNESDB_SLIDE_SIZE
        || head->height > ITUNESDB_SLIDE_SIZE)
        return false;
    /* column after column: (x, y) at x * height + y */
    if (cover_noise_score((const fb_data *)(slide_slot + sizeof(*head)),
                          head->width, head->height, head->height, 1,
                          COVER_NOISE_SLIDE) >= COVER_NOISE_SLIDE)
        return true;
    const bool unsure = head->magic == SLIDE_UNSURE;
    struct art_slide slide;
    struct itunesdb_art art;
    const struct art_frame *f = &slide.source[0].large;
    const struct art_frame *g = &slide.source[0].small;
    if (!read_slide_sources(index_fd, i, &slide))
        return false;
    lock_art();
    bool large_noise = false;
    if (f->file && art_place(f->format, f->file, f->offset, &art))
    {
        const fb_data *frame = get_slide_frame(&art);
        large_noise = frame && frame_is_noise(&art, frame);
    }
    /* the small one: noise, or a picture the unsure slide was made of */
    bool small_noise = false, small_picture = false;
    if (unsure && g->file && art_place(g->format, g->file, g->offset, &art))
    {
        bool seen;
        const fb_data *s = read_frame(&art, small_raw, sizeof(small_raw));
        small_noise = s && noise_of(s, &art);
        small_picture = s && !small_noise && !frame_empty(s, &art, &seen);
    }
    mutex_unlock(&art_lock);
    return small_noise || (large_noise && !(unsure && small_picture));
}

/* slide i made again as it was noise, for the lists' covers of its album */
static void remade_note(uint32_t i)
{
    const uint32_t slide = i + 1;
    const int fd = open(ITUNESDB_REMADE_FILE, O_WRONLY | O_CREAT | O_APPEND,
                        0666);
    if (fd < 0)
        return;
    write(fd, &slide, sizeof(slide));
    close(fd);
}

/* slide i, from 0, among the albums of noise, once */
static void noise_album_add(struct noise_albums *n, uint32_t i)
{
    for (uint32_t k = 0; k < MIN(n->count, (uint32_t)NOISE_NAMED); k++)
    {
        if (n->slide[k] == i + 1)
            return;
    }
    if (n->count < NOISE_NAMED)
        n->slide[n->count] = i + 1;
    n->count++;
}

/* the room for an album's name as health.log has it, its terminator
   included: the name 39 bytes at most, a longer one cut at a character's
   first byte, with "..." */
#define NOISE_ALBUM_SHOWN 40

/* The albums of n's slides, for health.log, "A; B", "the first 4: A; B; C;
   D" past those named: of a song of each, by the database in memory; "?"
   for one without. Through every song's path once: after a making, and
   only when one was noise. */
static void noise_albums_text(const struct noise_albums *n, char *buf,
                              size_t size)
{
    static struct tagcache_search tcs;
    static char path[MAX_PATH], album[MAX_PATH];
    static char names[NOISE_NAMED][NOISE_ALBUM_SHOWN];
    uint64_t hash[NOISE_NAMED] = { 0 };
    const int named = MIN(n->count, (uint32_t)NOISE_NAMED);
    for (int k = 0; k < named; k++)
        strcpy(names[k], "?");

    /* a song of each, by the index's entries that have its slide */
    if (art_index.handle > 0)
    {
        const struct art_entry *e = core_get_data_pinned(art_index.handle);
        for (uint32_t j = 0; j < art_index.count; j++)
        {
            for (int k = 0; k < named; k++)
            {
                if (!hash[k] && e[j].slide == n->slide[k])
                    hash[k] = e[j].hash;
            }
        }
        core_put_data_pinned((void *)e);
    }
    int left = 0;
    for (int k = 0; k < named; k++)
        left += hash[k] != 0;
    if (left && tagcache_search(&tcs, tag_filename))
    {
        while (left && tagcache_get_next(&tcs, path, sizeof(path)))
        {
            const uint64_t h = itunesdb_path_hash(path);
            for (int k = 0; k < named; k++)
            {
                if (!hash[k] || hash[k] != h)
                    continue;
                if (tagcache_retrieve(&tcs, tcs.idx_id, tag_album, album,
                                      sizeof(album)))
                {
                    /* cut where a character begins */
                    size_t len = strlen(album);
                    if (len >= NOISE_ALBUM_SHOWN)
                    {
                        len = NOISE_ALBUM_SHOWN - 4;
                        while (len && (album[len] & 0xc0) == 0x80)
                            len--;
                        strcpy(album + len, "...");
                    }
                    strmemccpy(names[k], album, sizeof(names[k]));
                }
                hash[k] = 0; /* its song found */
                left--;
            }
        }
        tagcache_search_finish(&tcs);
    }

    int len = 0;
    buf[0] = '\0';
    if (n->count > NOISE_NAMED)
        len = snprintf(buf, size, "the first %d: ", NOISE_NAMED);
    for (int k = 0; k < named && len < (int)size; k++)
        len += snprintf(buf + len, size - len, "%s%s", k ? "; " : "",
                        names[k]);
}

void itunesdb_make_slides(volatile int *done, volatile int *total,
                          bool (*stop)(void))
{
    if (slides_index.handle <= 0)
    {
        remove(SLIDES_TODO);
        remove(SLIDES_CHECK);
        slides_suspect = false;
        return;
    }
    /* not read meanwhile from what was open before */
    itunesdb_slides_done();
    int index_fd = open(ART_FILE, O_RDONLY);
    errno = 0;
    int fd = open(SLIDES_FILE, O_RDWR | O_CREAT, 0666);
    if (fd < 0 || index_fd < 0)
    {
        if (fd < 0)
            library_write_failed();
        if (fd >= 0)
            close(fd);
        if (index_fd >= 0)
            close(index_fd);
        return;
    }
    /* whole slots: a cut short one is made again */
    off_t size = ALIGN_DOWN(ffilesize(fd), SLIDE_SLOT);
    uint32_t count = slides_index.count;
    bool complete = true;
    const bool check_all = slides_suspect || file_exists(SLIDES_CHECK);
    bool remaking = false;
    /* of records of version 2, of which some are made again: the colours of
       this version that a making cut short writes don't say so, and the rest
       is made after USB or at the next boot, as after an import (for an
       older colours file, slides_left() has left an empty one already) */
    if (colours_older && !file_exists(SLIDES_TODO))
        close(open(SLIDES_TODO, O_WRONLY | O_CREAT | O_TRUNC, 0666));
    bool stopped = false, nospace = false;
    uint32_t failures = 0;
    /* the check of the slides made before for noise, while it's due */
    struct noise_pass pass;
    const bool passing = noise_pass_due(&pass);
    long pass_ticks = 0;
    uint32_t pass_looked = 0, pass_found = 0, at = 0;
    /* the albums of the slides it found, for health.log */
    struct noise_albums pass_albums = { 0 };
    /* the first slide found noise whose making failed: looked at again */
    uint32_t redo = UINT32_MAX;
    /* the songs of an album found noise, or no longer so, have their covers
       made of their own pictures, or no longer: by the covers' making, which
       is then due */
    bool noise_changed = false;
    noise_frames = 0;
    memset(&noise_made, 0, sizeof(noise_made));
    if (total)
        *total = count;
    cpu_boost(true);
    for (uint32_t i = 0; i < count; i++)
    {
        struct slide_header head;
        at = i;
        if (done)
            *done = i;
        if (stop && stop())
        {
            complete = false;
            stopped = true;
            break;
        }
        /* how far the check went, as it goes: a cut goes on from there */
        if (passing && colours_handle > 0 && i > pass.slide
            && MIN(i, redo) > pass.slide && (i & 127) == 0)
        {
            pass.slide = MIN(i, redo);
            whole_file_write(NOISE_FILE, &pass, sizeof(pass));
        }
        uint64_t key = slide_key(i);
        off_t pos = (off_t)i * SLIDE_SLOT;
        const bool in_file = pos + (off_t)SLIDE_SLOT <= size;
        /* one of the first slots with a slide of an older kind, which
           itunesdb_slides_todo() reads, would bring this making back at each
           boot: made again, or blank where no album is */
        const bool older = i < SLIDES_KIND_SLOTS && in_file
                           && slot_older(fd, i);
        if (!key)
        {
            static const struct slide_header none;
            errno = 0;
            if (older && !(lseek(fd, pos, SEEK_SET) == pos
                           && write(fd, &none, sizeof(none)) == sizeof(none)))
            {
                complete = false;
                if (errno == ENOSPC)
                    nospace = true;
                else
                    failures++;
            }
            continue;
        }
        /* made already, by the colours' record: no header read. An unsure
           one is, while the frames it was made of are as they were; and one
           of noise, which has no slide nor colour. */
        uint16_t record = colours_handle > 0 ? slides_made()[i] : 0;
        const bool was_noise = record && slides_noise()[i];
        if (record >= MADE_UNSURE_MIN
            && !((was_noise || (in_file
                                && slide_colour(i) != COVER_COLOUR_UNKNOWN))
                 && unsure_same(index_fd, i, record)))
            record = 0;
        if (was_noise && record)
            continue;
        /* one made before of noise, which the check finds once: made again;
           looked at here, kept by its record, or below, by its header */
        bool of_noise = false, looked = false;
        const bool to_look = passing && i >= pass.slide && in_file && !older;
        if (to_look && record)
        {
            const long t = current_tick;
            looked = true;
            pass_looked++;
            of_noise = slide_made_of_noise(fd, index_fd, i, key);
            pass_ticks += current_tick - t;
            if (of_noise)
            {
                pass_found++;
                record = 0;
                noise_album_add(&pass_albums, i);
            }
        }
        if (!check_all && in_file && record && !older
            && slide_colour(i) != COVER_COLOUR_UNKNOWN)
            continue;
        if (colours_handle > 0)
            slides_made()[i] = slides_noise()[i] = 0;
        const bool head_read = in_file
                               && lseek(fd, pos, SEEK_SET) == pos
                               && read(fd, &head, sizeof(head)) == sizeof(head);
        /* none in it, as of an album no frame of which had a pixel: no
           change if there is none again */
        const bool blank = head_read && head.magic == 0;
        bool made = head_read && !of_noise
                    && (head.magic == SLIDE_MAGIC
                        || (head.magic == SLIDE_UNSURE
                            && record >= MADE_UNSURE_MIN))
                    && head.key == key
                    /* at this size of slides, which a cover fills one way:
                       of another, kept by its slot's being as big, it showed
                       smaller */
                    && MAX(head.width, head.height) == ITUNESDB_SLIDE_SIZE;
        /* one to be kept by its header, as without its record: looked at */
        if (to_look && made && !looked)
        {
            const long t = current_tick;
            pass_looked++;
            of_noise = slide_made_of_noise(fd, index_fd, i, key);
            pass_ticks += current_tick - t;
            if (of_noise)
            {
                made = false;
                pass_found++;
                noise_album_add(&pass_albums, i);
            }
        }
        /* its colour taken as it is only with a record: one that says not
           made can be of the slide that was in the slot before, as a version
           2 file cut short at its first making left them, or 2.0.1's of its
           unsure ones */
        if (made && (colours_handle <= 0
                     || (record && slide_colour(i) != COVER_COLOUR_UNKNOWN)))
        {
            if (colours_handle > 0)
                slides_made()[i] = head.magic == SLIDE_MAGIC ? MADE_SURE
                                                             : record;
            continue;
        }
        /* the lists' covers are made of the slides and their colours: made
           again before a slide changes, or after one is made in a slot that
           had none */
        if (!blank)
            slides_changing(&remaking);
        errno = 0;
        uint16_t now = MADE_SURE;
        /* one made already, without its colour, made again too: the colour
           is of the large frame, not of the slide */
        uint32_t colour;
        const int result = make_slide(fd, index_fd, i, key, &size, &now, blank,
                                      &colour);
        if ((result == MAKE_DONE || result == MAKE_NOISE) && blank)
            slides_changing(&remaking);
        if (of_noise && result != MAKE_FAILED)
            remade_note(i);
        /* found and not made again: kept as it is, looked at again */
        if (of_noise && result == MAKE_FAILED)
            redo = MIN(redo, i);
        if (was_noise && result != MAKE_FAILED)
            noise_changed = true;
        if (result == MAKE_DONE)
        {
            note_slide_colour(i, colour);
            /* one of a small frame alone is made again at the next import
               that finds its frames changed */
            if (colours_handle > 0)
                slides_made()[i] = now;
        }
        else if (result == MAKE_NOISE)
        {
            /* none, tried again as Finder writes those frames anew; its
               album's songs have their covers made of their own pictures */
            if (colours_handle > 0)
            {
                ((uint32_t *)core_get_data(colours_handle))[i] =
                    COVER_COLOUR_UNKNOWN;
                slides_made()[i] = now;
                slides_noise()[i] = 1;
            }
            noise_changed = true;
        }
        else if (result == MAKE_EMPTY)
        {
            /* none, tried again at the next import, not at each boot:
               Cover Flow shows the cover's frame meanwhile, and Now Playing
               takes no colour of the slide that was in the slot */
            if (colours_handle > 0)
                ((uint32_t *)core_get_data(colours_handle))[i] =
                    COVER_COLOUR_UNKNOWN;
        }
        else
        {
            complete = false;
            /* the disk full: stopped and not counted, as Updating Library
               says so; made after USB or at the next boot, with
               SLIDES_TODO kept */
            if (errno == ENOSPC)
            {
                library_write_failed();
                nospace = true;
                break;
            }
            failures++;
        }
        yield();
    }
    cpu_boost(false);
    /* records that aren't written left it short as well, for the next boot
       to make again, or the disk full */
    errno = 0;
    if (!write_colours())
    {
        complete = false;
        if (errno == ENOSPC)
            nospace = true;
        else
            failures++;
    }
    /* the slides of albums gone at the end */
    off_t end = (off_t)count * (off_t)SLIDE_SLOT;
    if (complete && size > end)
        ftruncate(fd, end);
    close(index_fd);
    close(fd);
    if (complete)
    {
        remove(SLIDES_TODO);
        remove(SLIDES_CHECK);
        slides_suspect = false;
        colours_older = false;
    }
    else if (!stopped && !nospace)
        slides_left_short(failures);
    /* the albums named, NOISE_NAMED of NOISE_ALBUM_SHOWN bytes at most:
       each line within health_note()'s */
    char albums[NOISE_NAMED * (NOISE_ALBUM_SHOWN + 2) + 16];
    if (noise_frames)
    {
        noise_albums_text(&noise_made, albums, sizeof(albums));
        health_note("covers: %lu frames looked like noise, of %lu albums: %s",
                    (unsigned long)noise_frames,
                    (unsigned long)noise_made.count, albums);
    }
    if (passing)
    {
        /* Done when every slide was looked at and each found made again; a
           stop goes on from as far as it went. Without the colours' records
           a slide found isn't known for made again, nor its record kept:
           all of it again; one whose making failed, from it. NOISE_TRIES
           makings in a row left short so, and it's given up. */
        const char *why = NULL;
        if (stopped || nospace)
            pass.slide = MIN(MAX(pass.slide, at), redo);
        else if (colours_handle <= 0)
            why = "no memory for the colours' records";
        else if (redo != UINT32_MAX)
        {
            why = "a slide found not made again";
            pass.slide = redo;
        }
        else
        {
            pass.slide = count;
            pass.done = 1;
            pass.tries = 0;
        }
        if (why && ++pass.tries >= NOISE_TRIES)
            pass.done = 1;
        whole_file_write(NOISE_FILE, &pass, sizeof(pass));
        health_note("covers: the check for noise of the slides made before %s%s"
                    "%s, %lu looked at, %lu made again, the check %ld ms",
                    !why && pass.done ? "done"
                    : why && pass.done ? "given up"
                    : why ? "left short, to go on at the next Updating Library"
                    : "cut short, to go on at the next Updating Library",
                    why ? ": " : "", why ? why : "",
                    (unsigned long)pass_looked, (unsigned long)pass_found,
                    (long)(pass_ticks * 1000 / HZ));
        /* on a line of their own: the check's is long already */
        if (pass_albums.count)
        {
            noise_albums_text(&pass_albums, albums, sizeof(albums));
            health_note("covers: the slides the check found made of noise"
                        " were of %lu albums: %s",
                        (unsigned long)pass_albums.count, albums);
        }
    }
    /* The covers' making at this Updating Library, for those songs; and for
       the albums of songs both Finder's and copied, whose cover of ours is
       made of Finder's frame (itunesdb_cover_put()) and stamped with its
       slide's colour, which a slide made again changes */
    if (noise_changed || pass_found)
        covers_said_cut();
}

/** The covers of the albums of songs copied outside Finder's folder **/

/* Made on Updating Library by Cover Flow's plugin, in the forms Finder's are
   in, so that they show as fast: a frame of up to 200 by 200 for Now Playing
   and the panel, a slide for Cover Flow and its colour. Decoded as a track
   played, a cover of 1000 by 1000 took seconds for each size the theme has.
   One an album, found by its key: a track finds its album's by its tags,
   with no table of every song's path. */
static uint64_t fnv_step(uint64_t hash, unsigned char c)
{
    return (hash ^ c) * 0x100000001b3ull;
}

/* a tag's text, but for none */
static bool tag_given(const char *s)
{
    return s && *s && strcmp(s, UNTAGGED);
}

uint64_t itunesdb_album_key(const char *album, const char *artist,
                            const char *path)
{
    uint64_t hash = 0xcbf29ce484222325ull;
    if (tag_given(album))
    {
        /* Latin letters in either case as one, as the database's lists
           take them */
        for (const unsigned char *p = (const unsigned char *)album; *p; p++)
            hash = fnv_step(hash, tolower(*p));
        hash = fnv_step(hash, 0);
        if (tag_given(artist))
        {
            for (const unsigned char *p = (const unsigned char *)artist; *p; p++)
                hash = fnv_step(hash, tolower(*p));
        }
    }
    else if (path)
    {
        /* an album without a name is its folder */
        path = strip_volume(path);
        const char *end = strrchr(path, '/');
        hash = fnv_step(hash, '/');
        for (const unsigned char *p = (const unsigned char *)path;
             end && p < (const unsigned char *)end; p++)
            hash = fnv_step(hash, tolower(*p));
    }
    return hash ? hash : 1;
}

/* the sum of covers.dat's entries, which the songs' file goes with; 0 for
   none */
static uint32_t covers_sum;

/* The songs' covers in memory, for the songs that play: those with a cover
   or a reason, and their pictures; taken as covers.dat is, at boot and after
   a making */
static struct index songs_index = { 0, 0, sizeof(struct covers_song_ram) };
static struct index pictures_index = { 0, 0, sizeof(struct song_picture) };
/* COVERS_SONGS goes with covers.dat: its slots and COVERS_LARGE's are its */
static bool songs_trusted;

static uint32_t covers_entries_sum(const struct cover_entry *e, uint32_t n)
{
    return n ? index_hash(e, n * sizeof(*e), 2166136261u) : 0;
}

/* the header of the songs' file, if it's of this version; false without */
static bool songs_header_read(int fd, struct songs_header *h)
{
    return read(fd, h, sizeof(*h)) == sizeof(*h) && h->magic == SONGS_MAGIC
           && h->version == SONGS_VERSION && h->count <= COUNT_MAX
           && h->shown <= h->count && h->pictures <= h->shown
           && ffilesize(fd) == (off_t)(sizeof(*h)
                                       + h->count * sizeof(struct song_record)
                                       + h->shown * sizeof(struct covers_song_ram)
                                       + h->pictures * sizeof(struct song_picture));
}

/* A part of the file into memory, if its sum is as said: 0 without */
static int songs_part_load(int fd, off_t pos, size_t size, uint32_t *sum)
{
    int handle = size ? db_alloc(size) : 0;
    if (handle <= 0)
        return 0;
    core_pin(handle);
    void *data = core_get_data(handle);
    const bool ok = lseek(fd, pos, SEEK_SET) == pos
                    && read(fd, data, size) == (ssize_t)size;
    if (ok)
        *sum = index_hash(data, size, *sum);
    core_unpin(handle);
    if (!ok)
        core_free(handle);
    return ok ? handle : 0;
}

bool itunesdb_covers_counts(uint32_t *songs, uint32_t *shown,
                            uint32_t *pictures)
{
    struct songs_header h;
    const int fd = open(COVERS_SONGS, O_RDONLY);
    if (fd < 0)
        return false;
    const bool ok = songs_header_read(fd, &h) && h.whole && h.count > 0
                    && h.shown <= h.count;
    close(fd);
    if (ok)
    {
        *songs = h.count;
        *shown = h.shown;
        *pictures = h.pictures;
    }
    return ok;
}

static size_t index_bytes(const struct index *index)
{
    return index->handle > 0 ? index->count * index->entry_size : 0;
}

size_t itunesdb_covers_bytes(void)
{
    size_t bytes = index_bytes(&covers_index) + index_bytes(&songs_index)
                   + index_bytes(&pictures_index);
#ifdef ITUNESDB_FINDER_LARGE
    bytes += finder_bytes();
#endif
    return bytes;
}

static void songs_load(void)
{
    forget_index(&songs_index);
    forget_index(&pictures_index);
    songs_trusted = false;
    struct songs_header h;
    const int fd = open(COVERS_SONGS, O_RDONLY);
    if (fd < 0)
        return;
    if (songs_header_read(fd, &h) && h.covers == covers_sum)
    {
        songs_trusted = true;
        const off_t at = sizeof(h) + (off_t)h.count * sizeof(struct song_record);
        const size_t shown = h.shown * sizeof(struct covers_song_ram);
        uint32_t sum = 2166136261u;
        const int songs = songs_part_load(fd, at, shown, &sum);
        const int pictures = songs_part_load(fd, at + shown,
                                             h.pictures * sizeof(struct song_picture),
                                             &sum);
        /* the pictures' part may have none, as of songs whose pictures
           are none of them shown */
        if (songs > 0 && (pictures > 0 || !h.pictures) && sum == h.shown_sum)
        {
            songs_index.handle = songs;
            songs_index.count = h.shown;
            pictures_index.handle = pictures;
            pictures_index.count = h.pictures;
        }
        else
        {
            if (songs > 0)
                core_free(songs);
            if (pictures > 0)
                core_free(pictures);
        }
    }
    close(fd);
}

static void covers_load(void)
{
    /* also with no frames, when no album had a cover: the next making knows
       them then, and doesn't look in every album's songs again */
    covers_have_frames = file_exists(COVERS_FRAMES);
    load_index(&covers_index, COVERS_FILE, &covers_hdr, sizeof(covers_hdr),
               COVERS_MAGIC, COVERS_VERSION);
    covers_sum = 0;
    if (covers_index.handle > 0)
    {
        const struct cover_entry *e = core_get_data_pinned(covers_index.handle);
        covers_sum = covers_entries_sum(e, covers_index.count);
        core_put_data_pinned((void *)e);
    }
    songs_load();
#ifdef ITUNESDB_FINDER_LARGE
    finder_load();
#endif
}

static bool cover_art(const struct cover_entry *e, struct itunesdb_art *art)
{
    art->reason = ITUNESDB_COVER_SHOWN;
    if (!e->slot && e->width == COVER_UNSHOWN)
        art->reason = e->height;
    /* none with its frames gone, the track's own then */
    if (!covers_have_frames || !e->slot || e->slot > COVERS_SLOTS_MAX
        || !e->width || !e->height || e->width * e->height > FRAME_MAX)
        return false;
    strmemccpy(art->path, COVERS_FRAMES, sizeof(art->path));
    art->offset = (e->slot - 1) * COVER_SLOT;
    art->width = e->width;
    art->height = e->height;
    art->slide = COVER_SLIDE_BASE + e->slot;
    art->colour = e->colour;
    return true;
}

/* whether Finder has a cover of the song, but of noise (itunesdb_find_art()) */
static bool finder_noise(const char *path)
{
    struct art_entry entry;
    return art_index.handle > 0
           && find_in_index(&art_index, itunesdb_path_hash(path), &entry)
           && entry.slide > 0 && slide_of_noise(entry.slide - 1);
}

static int song_cover(const struct mp3entry *id3, const char *path,
                      struct itunesdb_art *art);

bool itunesdb_find_album_art(const char *album, const char *artist,
                             const char *path, struct itunesdb_art *art)
{
    struct cover_entry e;
    art->reason = ITUNESDB_COVER_SHOWN;
    if (covers_index.handle > 0
        && find_in_index(&covers_index,
                         itunesdb_album_key(album, artist, path), &e)
        && cover_art(&e, art))
        return true;
    /* An album all of Finder's songs, whose frames were noise: the cover
       made of the song's own picture, which the album has none of. Cover
       Flow asks this for the album's first song after Finder's. */
    return path && finder_noise(path) && song_cover(NULL, path, art) > 0;
}

/* the picture in a slot, of the songs' */
static bool song_picture_of(uint32_t slot, struct song_picture *p)
{
    if (pictures_index.handle <= 0)
        return false;
    core_pin(pictures_index.handle);
    const struct song_picture *e = core_get_data(pictures_index.handle);
    int lo = 0, hi = (int)pictures_index.count - 1;
    bool found = false;
    while (lo <= hi && !found)
    {
        const int mid = (lo + hi) / 2;
        if (e[mid].slot == slot)
        {
            *p = e[mid];
            found = true;
        }
        else if (e[mid].slot < slot)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    core_unpin(pictures_index.handle);
    return found;
}

/* The cover made of the song's own picture: 1 into art; 0 none known of the
   song; -1 none, as its file changed since, or with art->reason why its
   picture isn't shown; -2 none, as the song has no picture */
static int song_cover(const struct mp3entry *id3, const char *path,
                      struct itunesdb_art *art)
{
    if (songs_index.handle <= 0)
        return 0;
    core_pin(songs_index.handle);
    const struct covers_song_ram *e =
        covers_song_find(core_get_data(songs_index.handle), songs_index.count,
                         itunesdb_path_hash(path));
    const struct covers_song_ram song = e ? *e : (struct covers_song_ram){ 0 };
    core_unpin(songs_index.handle);
    if (!e)
        return 0;
    if (COVERS_FLAGS_OF(song.word) & SONG_STALE)
        return -1;
    /* the file it was made of, by the tags read of it now: not of a track
       known only by its path yet, as the one a skip goes to */
    if (id3 && id3->filesize && !strcmp(id3->path, path)
        && covers_file_check(id3->filesize,
                             id3->has_embedded_albumart ? id3->albumart.pos : 0,
                             id3->has_embedded_albumart ? id3->albumart.size : 0)
           != song.check)
        return -1;
    art->reason = COVERS_REASON_OF(song.word);
    const uint32_t slot = COVERS_SLOT_OF(song.word);
    struct song_picture p;
    if (!slot && !art->reason)
        return -2;
    if (!slot || slot > COVERS_SLOTS_MAX || !covers_have_frames
        || !song_picture_of(slot, &p) || !p.width || !p.height
        || p.width * p.height > FRAME_MAX)
        return -1;
    strmemccpy(art->path, COVERS_FRAMES, sizeof(art->path));
    art->offset = (slot - 1) * COVER_SLOT;
    art->width = p.width;
    art->height = p.height;
    art->slide = COVER_SLIDE_BASE + slot;
    art->colour = p.colour;
    art->reason = ITUNESDB_COVER_SHOWN;
    return 1;
}

bool itunesdb_find_track_art(const struct mp3entry *id3, const char *path,
                             struct itunesdb_art *art)
{
    art->reason = ITUNESDB_COVER_SHOWN;
    /* Finder's first, the track's own */
    if (itunesdb_find_art(path, art))
        return true;
    /* then the one made of its own picture, which a track whose picture
       isn't shown or whose file has changed goes without */
    const int own = song_cover(id3, path, art);
    if (own > 0 || own == -1)
        return own > 0;
    /* then its album's, for a track with no picture of its own; not for a
       song without an album, whose folder's cover is for Cover Flow */
    if (!id3 || !tag_given(id3->album))
        return false;
    /* the album artist as the database takes it: the track's artist's
       without one */
    const char *artist = tag_given(id3->albumartist) ? id3->albumartist
                                                     : id3->artist;
    if (itunesdb_find_album_art(id3->album, artist, path, art))
        return true;
    /* else the album's cover as its header and row have it, of the first
       of its songs that has one, which Now Playing shows for the song as
       well (the owner's decision, 2026-12-02) */
    return album_header_album_art(id3, path, art);
}

/* the slide of one of ours, as itunesdb_load_slide() reads Finder's */
static int load_cover_slide(const struct itunesdb_art *art, void *buf,
                            int *width, int *height)
{
    if (covers_slides_fd < 0)
        covers_slides_fd = open(COVERS_SLIDES, O_RDONLY);
    const int fd = covers_slides_fd;
    if (fd < 0)
        return -1;
    off_t pos = (off_t)(art->slide - COVER_SLIDE_BASE - 1) * SLIDE_SLOT;
    char *at = buf;
    size_t room = ITUNESDB_SLIDE_ROOM + SLIDE_PIXELS * sizeof(fb_data);
    STORAGE_ALIGN_BUFFER(at, room);
    struct slide_header head;
    const ssize_t whole = sizeof(head) + SLIDE_PIXELS * sizeof(fb_data);
    const ssize_t sectors = MIN((ssize_t)SLIDE_SLOT, (ssize_t)room);
    if (lseek(fd, pos, SEEK_SET) != pos || read(fd, at, sectors) < whole)
    {
        itunesdb_slides_done(); /* opened again the next time */
        return -1;
    }
    memcpy(&head, at, sizeof(head));
    if (head.magic != SLIDE_MAGIC || head.width > ITUNESDB_SLIDE_SIZE
        || head.height > ITUNESDB_SLIDE_SIZE)
        return -1;
    const ssize_t size = head.width * head.height * sizeof(fb_data);
    memmove(buf, at + sizeof(head), size);
    *width = head.width;
    *height = head.height;
    return size;
}

/* the header's commitid when a making was cut short, by Menu or USB: the rest
   is made at the next Updating Library */
#define COVERS_CUT_SHORT (-1)

/* the songs' file is whole and goes with covers.dat as loaded */
static bool songs_whole(void)
{
    struct songs_header h;
    const int fd = open(COVERS_SONGS, O_RDONLY);
    const bool whole = fd >= 0 && songs_header_read(fd, &h) && h.whole
                       && h.covers == covers_sum;
    if (fd >= 0)
        close(fd);
    return whole;
}

/* the songs' file is of SONGS_REVISION */
static bool songs_revised(void)
{
    struct songs_header h;
    const int fd = open(COVERS_SONGS, O_RDONLY);
    const bool revised = fd >= 0 && songs_header_read(fd, &h)
                         && h.revision >= SONGS_REVISION;
    if (fd >= 0)
        close(fd);
    return revised;
}

/* the songs' file, kept as it is, said to be of SONGS_REVISION */
static void songs_said_revised(void)
{
    struct songs_header h;
    const int fd = open(COVERS_SONGS, O_RDWR);
    if (fd >= 0 && songs_header_read(fd, &h) && h.revision < SONGS_REVISION
        && lseek(fd, 0, SEEK_SET) == 0)
    {
        h.revision = SONGS_REVISION;
        write(fd, &h, sizeof(h));
    }
    if (fd >= 0)
        close(fd);
}

/* not made yet for the database as it is now, or a making cut short */
static bool covers_unfinished(void)
{
    /* after a database's change they're made anyway; this is for a first
       start, and for the rest of a making cut short */
    struct covers_header h;
    int fd = open(COVERS_FILE, O_RDONLY);
    if (fd < 0)
        return true;
    bool made = read(fd, &h, sizeof(h)) == sizeof(h) && h.magic == COVERS_MAGIC
                && h.version == COVERS_VERSION
                && h.commitid != COVERS_CUT_SHORT;
    close(fd);
    /* and the songs' own, which the albums' of an older firmware haven't */
#ifdef ITUNESDB_FINDER_LARGE
    /* and the pane's pictures of Finder's songs, made for its artwork now */
    if (made && songs_whole() && !finder_whole())
        return true;
#endif
    return !made || !songs_whole();
}

bool itunesdb_covers_stale(void)
{
    return covers_unfinished() || !songs_revised();
}

/* the table written whole, through a file of its own: the writer shared with
   Play Counts, which the tagcache thread writes as USB comes, mixed the two */
static bool write_covers(const struct cover_entry *entries, int n, bool whole)
{
    struct covers_header h = { .magic = COVERS_MAGIC,
                               .version = COVERS_VERSION, .count = n,
                               .commitid = whole ? 0 : COVERS_CUT_SHORT };
    int fd = whole_file_open(COVERS_FILE);
    if (fd < 0)
        return false;
    const ssize_t size = n * sizeof(*entries);
    return whole_file_close(fd, COVERS_FILE,
                            write(fd, &h, sizeof(h)) == sizeof(h)
                            && (!n || write(fd, entries, size) == size));
}

static void covers_images_made(void);

/* The songs' file as it is said to be whole, for this table: what a making
   cut short made is kept, those it found changed and didn't make again
   being said to be (SONG_STALE). None, of another table's. */
static void songs_said_whole(uint32_t covers)
{
    struct songs_header h;
    int fd = open(COVERS_SONGS, O_RDWR);
    const bool kept = fd >= 0 && songs_header_read(fd, &h)
                      && h.covers == covers;
    if (kept)
    {
        h.whole = 1;
        h.revision = SONGS_REVISION;
        if (lseek(fd, 0, SEEK_SET) == 0)
            write(fd, &h, sizeof(h));
    }
    if (fd >= 0)
        close(fd);
    if (!kept)
    {
        /* a file of no song */
        const struct songs_header none = {
            .magic = SONGS_MAGIC, .version = SONGS_VERSION, .covers = covers,
            .sum = 2166136261u, .shown_sum = 2166136261u, .whole = 1,
            .revision = SONGS_REVISION };
        whole_file_write(COVERS_SONGS, &none, sizeof(none));
    }
}

void itunesdb_covers_skip(void)
{
    /* none made for this database, as when there was no room for making them:
       not taken for one cut short, which would be tried at every boot; nor
       of the computer's */
    itunesdb_covers_inbox_drop();
    if (!itunesdb_covers_stale())
        return;
    covers_load();
    const struct cover_entry *old = covers_index.handle > 0
        ? core_get_data_pinned(covers_index.handle) : NULL;
    const int n = old ? (int)covers_index.count : 0;
    const bool written = write_covers(old, n, true);
    const uint32_t sum = covers_entries_sum(old, n);
    if (old)
        core_put_data_pinned((void *)old);
    /* the songs' as they are, for the same database */
    if (written && !songs_whole())
        songs_said_whole(sum);
    else if (written)
        songs_said_revised();
#ifdef ITUNESDB_FINDER_LARGE
    if (!finder_whole())
        finder_said_whole();
#endif
    covers_images_made();
    covers_load();
}

/* Making them: the albums of the round going on, as the file has them, then
   those put meanwhile; each with whether its album was seen */
struct cover_work {
    struct cover_entry e;
    bool seen;
};
/* COVERS_FREE_MIN, found once a making: it opens the database's files */
static unsigned long covers_floor_kb;
/* of the round: the file's entries, then those put; and its room */
static int work_count, work_old, work_room;
/* the places the bitmaps after the entries have: of the albums' and of the
   songs', a place being free when neither has it; then one of the large
   pictures' places, COVERS_LARGE_MAX */
static const uint32_t work_slots = COVERS_SLOTS_MAX + 1;
/* below them, none free: where the next free one is looked for from */
static uint32_t slot_hint, large_hint;
static bool work_changed;   /* of the round, since it was written */
static bool covers_no_room; /* none found on the disk for a picture */
static bool work_marked;    /* the file said to be in the making */
/* the entries the table on disk has, -1 when it isn't the one the making
   started from */
static int work_disk_count;
/* and their covers_entries_sum(): what the songs' file goes with */
static uint32_t work_disk_sum;
/* the album a making before was cut short at, and how many times */
static uint64_t work_prev;
static uint32_t work_prev_stamp, work_prev_tries;
/* What the making has made so far, saved as one cut short is every
   COVERS_SAVE_PICTURES pictures decoded or COVERS_SAVE_TICKS: a reset or a
   switch off in a making of hours lost all of it, and the next Updating
   Library began it again; it goes on from the last saved then */
#define COVERS_SAVE_PICTURES 256
#define COVERS_SAVE_TICKS    (120 * HZ)
static long covers_saved_at;
static int covers_decoded;  /* since then */
static bool covers_dirty;   /* a song or an album put since then */
static void covers_progress(bool decoded);

/* The songs of the window: those of the file, by their paths, then those
   put since; and the pictures every song has, by their sums */
static int songs_old, songs_count, songs_room;
static size_t pictures_room;
static bool songs_sorted;   /* all of them by their paths, none put since */
static bool songs_changed;  /* of the window, since it was written */
static bool songs_images_changed;
/* the song whose decode a making before was cut short at, how many times,
   and whether it's given up */
static uint64_t songs_prev;
static uint32_t songs_prev_mtime, songs_prev_tries;
static bool songs_prev_given_up;

/* a slot has 15 bits at most (COVERS_SLOTS_MAX): the 16th marks the
   pictures the songs written have, in the table, until they're written,
   and as begin() reads them, those without their slot's info yet */
#define PICTURE_MARK 0x8000

/* The making's memory, one block of the core's or else the room Cover Flow
   lends (itunesdb_covers_begin()): the pictures' table; the place in it of
   each slot's picture, + 1, 0 for none; the bitmaps; the songs' counts by
   their hashes' buckets, the database's then the file's; a buffer the files
   are read through; the songs of the window; the albums of the round; on
   the photo the part of Finder's songs (finder_layout()). The songs' file
   and covers.dat are the making's as it goes, every part of them but the
   window's and the round's as last written. */
#define MAKING_IO        4096
#define SONGS_WINDOW_MIN 1024
#define ROUND_MIN        256
/* the core's memory left to the rest while a making goes on: the lists of
   the songs waiting and the computer's covers, playback */
#define MAKING_KEEP      (256 * 1024)
#define BUCKET_OF(hash)  ((uint32_t)((hash) >> (64 - ITUNESDB_COVERS_BUCKET_BITS)))
static struct {
    int handle;
    void *lent;
    size_t slots_at, used_at, counts_at, io_at, songs_at, work_at;
    size_t pictures;        /* in the table, at most pictures_limit */
    size_t pictures_limit;
    /* the window: the songs of the buckets first to next - 1, their hashes
       from lo, below hi (0 for none above) */
    int first, next;
    uint64_t lo, hi;
    bool window;
    bool decided;           /* every song of it looked at */
    bool songs_file;        /* COVERS_SONGS is the making's, to read */
    bool songs_ok;          /* none of its writes failed */
    /* the round: the albums' keys from from, below to (0 for none above) */
    uint64_t from, to;
    bool round;
    int round_gone;         /* the file's albums of a round of none, not
                               loaded: gone once it's done */
    bool written;           /* a table written: the display's taken again */
    bool slots_left;        /* a slot free as the making began */
    bool slots_out;         /* none free as it began or found since, none
                               let go of */
    bool freed;             /* a slot let go of, which those with none may
                               have at the next making */
    int no_place;           /* songs and albums with none for want of one */
#ifdef ITUNESDB_FINDER_LARGE
    size_t finder_counts_at, finder_own_at, finder_pics_at, finder_at;
#endif
} mk;

static void *making_data(void)
{
    return mk.handle > 0 ? core_get_data(mk.handle) : mk.lent;
}

static bool making_on(void)
{
    return mk.handle > 0 || mk.lent;
}

static void making_pin(void)
{
    if (mk.handle > 0)
        core_pin(mk.handle);
}

static void making_unpin(void)
{
    if (mk.handle > 0)
        core_unpin(mk.handle);
}

static struct covers_picture *pictures(void)
{
    return making_data();
}

static uint16_t *slot_pictures(void)
{
    return (uint16_t *)((char *)making_data() + mk.slots_at);
}

/* a bit for each place, whether an album has it */
static uint8_t *work_used(void)
{
    return (uint8_t *)making_data() + mk.used_at;
}

/* and whether a song has it */
static uint8_t *songs_used(void)
{
    return work_used() + (work_slots + 7) / 8;
}

/* whether a large picture has a place in COVERS_LARGE */
static uint8_t *large_used(void)
{
    return songs_used() + (work_slots + 7) / 8;
}
#define LARGE_USED_SIZE ((COVERS_LARGE_MAX + 1 + 7) / 8)

static uint32_t *song_counts(void)
{
    return (uint32_t *)((char *)making_data() + mk.counts_at);
}

static unsigned char *making_io(void)
{
    return (unsigned char *)making_data() + mk.io_at;
}

static struct song_record *song_records(void)
{
    return (struct song_record *)((char *)making_data() + mk.songs_at);
}

static struct cover_work *work_entries(void)
{
    return (struct cover_work *)((char *)making_data() + mk.work_at);
}

/* the block's size for these rooms, its parts' places set */
static size_t making_layout(size_t pictures_n, int songs_n, int work_n)
{
    size_t at = ALIGN_UP(pictures_n * sizeof(struct covers_picture), 8);
    mk.slots_at = at;
    at += ALIGN_UP((COVERS_SLOTS_MAX + 1) * sizeof(uint16_t), 8);
    mk.used_at = at;
    at += ALIGN_UP(2 * ((work_slots + 7) / 8) + LARGE_USED_SIZE, 8);
    mk.counts_at = at;
    at += 2 * ITUNESDB_COVERS_BUCKETS * sizeof(uint32_t);
    mk.io_at = at;
    at += MAKING_IO;
    mk.songs_at = at;
    at += (size_t)songs_n * sizeof(struct song_record);
    mk.work_at = at;
    at += (size_t)work_n * sizeof(struct cover_work);
#ifdef ITUNESDB_FINDER_LARGE
    at = finder_layout(at, songs_n);
#endif
    return at;
}

/* the rooms of the songs' window and the albums' round that fit in avail
   bytes, with the pictures' table whole: those needed for one window and one
   round if they fit, else a third to the albums; false without the least */
static bool making_fit(size_t avail, int songs_need, int work_need,
                       int *songs_n, int *work_n)
{
    const size_t fixed = making_layout(pictures_room, 0, 0);
    /* a song's: its record, and on the photo a record of Finder's songs */
    const size_t song = making_layout(pictures_room, 1, 0) - fixed;
    const size_t need = (size_t)songs_need * song
                        + (size_t)work_need * sizeof(struct cover_work);
    if (fixed + need <= avail)
    {
        *songs_n = songs_need;
        *work_n = work_need;
        return true;
    }
    const size_t rest = avail > fixed ? avail - fixed : 0;
    *work_n = MIN(work_need, (int)(rest / 3 / sizeof(struct cover_work)));
    *work_n = MAX(*work_n, MIN(work_need, ROUND_MIN));
    const size_t left = rest - MIN(rest, (size_t)*work_n
                                         * sizeof(struct cover_work));
    *songs_n = MIN(songs_need, (int)(left / song));
    return *songs_n >= MIN(songs_need, SONGS_WINDOW_MIN)
           && fixed + (size_t)*songs_n * song
              + (size_t)*work_n * sizeof(struct cover_work) <= avail;
}

/* The block: of the core, its rooms halved while it isn't had; else lend,
   if they fit in it */
static bool making_alloc(int songs_need, int work_need, void *lend,
                         size_t lend_size)
{
    const size_t free = core_available();
    int s = 0, w = 0;
    mk.handle = 0;
    mk.lent = NULL;
    do
    {
        size_t avail = free > MAKING_KEEP ? free - MAKING_KEEP : 0;
        while (making_fit(avail, songs_need, work_need, &s, &w))
        {
            const size_t size = making_layout(pictures_room, s, w);
            mk.handle = db_alloc(size);
            if (mk.handle > 0)
                break;
            mk.handle = 0;
            avail = size / 2;
        }
    }
#ifdef ITUNESDB_FINDER_LARGE
    /* else the pictures' table of Finder's songs smaller */
    while (mk.handle <= 0 && finder_pics_smaller());
#else
    while (0);
#endif
    if (mk.handle <= 0 && lend)
    {
        void *at = (void *)ALIGN_UP((uintptr_t)lend, 8);
        const size_t skip = (char *)at - (char *)lend;
#ifdef ITUNESDB_FINDER_LARGE
        /* there the pictures' table of Finder's songs as large as fits */
        finder_pics_whole();
        while (lend_size > skip
               && !making_fit(lend_size - skip, songs_need, work_need, &s, &w)
               && finder_pics_smaller())
            ;
#endif
        if (lend_size > skip
            && making_fit(lend_size - skip, songs_need, work_need, &s, &w))
            mk.lent = at;
    }
    if (!making_on())
    {
        health_note("covers: no memory for the making, %lu KB free; %d "
                    "songs, %d albums, the pictures' table %lu KB",
                    (unsigned long)free / 1024, songs_need, work_need,
                    (unsigned long)(pictures_room
                                    * sizeof(struct covers_picture)) / 1024);
        return false;
    }
    const size_t size = making_layout(pictures_room, s, w);
    songs_room = s;
    work_room = w;
    if (s < songs_need || w < work_need || mk.lent)
        health_note("covers: the making in %lu KB of %s, %lu KB free: "
                    "windows of %d songs for %d, rounds of %d albums for %d",
                    (unsigned long)size / 1024,
                    mk.lent ? "Cover Flow's room" : "the core's",
                    (unsigned long)free / 1024, s, songs_need, w, work_need);
    memset(making_data(), 0, mk.work_at);
    return true;
}

static void making_free(void)
{
    if (mk.handle > 0)
        core_free(mk.handle);
    mk.handle = 0;
    mk.lent = NULL;
    mk.window = mk.round = false;
}

/* A file read an entry at a time through the making's buffer, which stays
   where it is meanwhile (making_pin()) */
struct file_in {
    int fd;
    size_t size;        /* of an entry */
    uint32_t left;      /* entries */
    size_t have, at;
    bool ok;
};

static void file_in_start(struct file_in *in, int fd, off_t pos,
                          uint32_t count, size_t size)
{
    in->fd = fd;
    in->size = size;
    in->left = count;
    in->have = in->at = 0;
    in->ok = !count || (fd >= 0 && lseek(fd, pos, SEEK_SET) == pos);
}

/* the next entry, NULL after the last or a failed read */
static const void *file_in_next(struct file_in *in)
{
    if (!in->ok || !in->left)
        return NULL;
    if (in->at >= in->have)
    {
        const size_t want = MIN(MAKING_IO / in->size, in->left) * in->size;
        in->ok = read(in->fd, making_io(), want) == (ssize_t)want;
        if (!in->ok)
            return NULL;
        in->have = want;
        in->at = 0;
    }
    const void *e = making_io() + in->at;
    in->at += in->size;
    in->left--;
    return e;
}

/* a picture of the file's songs, into the table at its sums, if not there:
   its slot's info comes after */
static void picture_of_record(const struct song_record *r, uint32_t slot)
{
    struct covers_picture *t =
        covers_picture_place(pictures(), pictures_room, r->crc, r->adler,
                             r->pic_size);
    if (!t || t->size || mk.pictures >= mk.pictures_limit)
        return;
    t->crc = r->crc;
    t->adler = r->adler;
    t->size = r->pic_size;
    /* marked until its slot's info is read */
    t->slot = slot | PICTURE_MARK;
    t->colour = COVER_COLOUR_UNKNOWN;
    slot_pictures()[slot] = t - pictures() + 1;
    mk.pictures++;
}

/* The file's songs looked at once, as begin() takes it: their counts by
   bucket, their slots, and their pictures, of those with their slots' info
   in the pictures' part; false for one damaged */
static bool songs_scan(int fd, const struct songs_header *h)
{
    uint32_t *counts = song_counts() + ITUNESDB_COVERS_BUCKETS;
    uint8_t *used = songs_used();
    struct file_in in;
    uint32_t sum = 2166136261u;
    uint64_t last = 0;
    bool sorted = true;
    making_pin();
    file_in_start(&in, fd, sizeof(*h), h->count, sizeof(struct song_record));
    const struct song_record *r;
    while ((r = file_in_next(&in)) != NULL)
    {
        sum = index_hash(r, sizeof(*r), sum);
        sorted = sorted && r->path >= last;
        last = r->path;
        counts[BUCKET_OF(r->path)]++;
        const uint32_t slot = COVERS_SLOT_OF(r->word);
        if (!slot || slot > COVERS_SLOTS_MAX)
            continue;
        used[slot / 8] |= 1 << (slot % 8);
        picture_of_record(r, slot);
    }
    bool ok = in.ok && !in.left && sum == h->sum && sorted;
    const off_t at = sizeof(*h) + (off_t)h->count * sizeof(struct song_record)
                     + (off_t)h->shown * sizeof(struct covers_song_ram);
    file_in_start(&in, fd, at, ok ? h->pictures : 0,
                  sizeof(struct song_picture));
    const struct song_picture *sp;
    while ((sp = file_in_next(&in)) != NULL)
    {
        const uint32_t slot = sp->slot;
        const uint16_t place = slot && slot <= COVERS_SLOTS_MAX
                               ? slot_pictures()[slot] : 0;
        struct covers_picture *t = place ? &pictures()[place - 1] : NULL;
        if (!t || t->slot != (slot | PICTURE_MARK))
            continue;
        t->slot = slot;
        t->large = sp->large <= COVERS_LARGE_MAX ? sp->large : 0;
        t->width = sp->width;
        t->height = sp->height;
        t->colour = sp->colour;
    }
    ok = ok && in.ok;
    /* a slot without its info: the picture made again, its slot kept from
       others in this making, as the songs' file may be taken again */
    struct covers_picture *t = pictures();
    for (size_t i = 0; i < pictures_room; i++)
    {
        if (t[i].size && (t[i].slot & PICTURE_MARK))
        {
            slot_pictures()[t[i].slot & ~PICTURE_MARK] = 0;
            t[i].slot = 0;
        }
    }
    making_unpin();
    return ok;
}

/* The songs of the file into the making, if it goes with covers.dat as
   loaded, looked at as songs_scan() does; their pictures' large places taken.
   Without, the large pictures go too, as their slots may be others' now. */
static void songs_work_load(int fd, const struct songs_header *h, bool trusted)
{
    bool ok = trusted && songs_scan(fd, h);
    if (!ok)
    {
        /* damaged, or of another table: all made again */
        memset(pictures(), 0, mk.used_at);
        memset(songs_used(), 0, (work_slots + 7) / 8);
        memset(song_counts() + ITUNESDB_COVERS_BUCKETS, 0,
               ITUNESDB_COVERS_BUCKETS * sizeof(uint32_t));
        mk.pictures = 0;
        remove(COVERS_LARGE);
#ifdef ITUNESDB_FINDER_LARGE
        finder_large_gone = true;
#endif
        /* and the menus' pane's covers test builds before this kept,
           which nothing reads now: once, as the songs' are first made */
        remove(ROCKBOX_DIR "/menu_covers.dat");
    }
    mk.songs_file = ok;
    mk.songs_ok = true;
    /* the large pictures' places the file's pictures have: none given to
       another in this making, as the songs' file it started from may be
       taken again after a reset */
    uint8_t *large = large_used();
    const struct covers_picture *t = pictures();
    for (size_t i = 0; i < pictures_room; i++)
    {
        if (t[i].size && t[i].large)
            large[t[i].large / 8] |= 1 << (t[i].large % 8);
    }
}

/* the first of the file's n entries of size bytes from pos whose 64-bit key,
   at their start, is lo or above: by halves, a read of each */
static uint32_t file_first_from(int fd, off_t pos, uint32_t n, size_t size,
                                uint64_t lo)
{
    uint32_t a = 0, b = n;
    while (a < b)
    {
        const uint32_t mid = a + (b - a) / 2;
        const off_t at = pos + (off_t)mid * size;
        uint64_t key;
        if (lseek(fd, at, SEEK_SET) != at
            || read(fd, &key, sizeof(key)) != sizeof(key))
            return n;
        if (key < lo)
            a = mid + 1;
        else
            b = mid;
    }
    return a;
}

/* the songs of the file of the window's stretch into it: false for a
   failed read, or more than the room, which the counts kept from */
static bool songs_window_load(void)
{
    songs_old = songs_count = 0;
    songs_sorted = true;
    songs_changed = false;
    mk.decided = false;
    mk.window = true;
    if (!mk.songs_file)
        return true;
    struct songs_header h;
    const int fd = open(COVERS_SONGS, O_RDONLY);
    bool ok = fd >= 0 && songs_header_read(fd, &h);
    if (ok)
    {
        const uint32_t first = file_first_from(fd, sizeof(h), h.count,
                                               sizeof(struct song_record),
                                               mk.lo);
        struct file_in in;
        making_pin();
        file_in_start(&in, fd, sizeof(h)
                               + (off_t)first * sizeof(struct song_record),
                      h.count - MIN(first, h.count),
                      sizeof(struct song_record));
        struct song_record *w = song_records();
        const struct song_record *r;
        while (ok && (r = file_in_next(&in)) != NULL
               && (!mk.hi || r->path < mk.hi))
        {
            ok = songs_count < songs_room;
            if (ok)
                w[songs_count++] = *r;
        }
        ok = ok && in.ok;
        making_unpin();
    }
    if (fd >= 0)
        close(fd);
    songs_old = songs_count;
    /* a slot past the files' bounds, as of a file read damaged: the song's
       made again */
    struct song_record *w = song_records();
    for (int i = 0; i < songs_count; i++)
    {
        if (COVERS_SLOT_OF(w[i].word) > COVERS_SLOTS_MAX)
            w[i].mtime = 0;
    }
    return ok;
}

static void inbox_load(void);
static void inbox_making_over(bool spent);

bool itunesdb_covers_aside(void)
{
#ifdef HAVE_SYNCED_MENU_COVERS
    return synced_covers_waiting();
#else
    return false;
#endif
}

/* The covers' making said cut short, as Menu leaves it, with no album being
   made: the next Updating Library makes the songs that waited for Finder's
   covers. None to say it of is made anyway. */
static void covers_said_cut(void)
{
    struct covers_header h;
    const int fd = open(COVERS_FILE, O_RDWR);
    if (fd < 0)
        return;
    if (read(fd, &h, sizeof(h)) == sizeof(h) && h.magic == COVERS_MAGIC
        && h.version == COVERS_VERSION && h.commitid != COVERS_CUT_SHORT)
    {
        h.commitid = COVERS_CUT_SHORT;
        h.making = 0;
        h.making_stamp = 0;
        h.making_tries = 0;
        if (lseek(fd, 0, SEEK_SET) == 0)
            write(fd, &h, sizeof(h));
    }
    close(fd);
}

#ifdef HAVE_SYNCED_MENU_COVERS
/* The old covers shown from the folder set aside, made on the iPod once the
   wait for the computer's is over (waiting_note()): in a making with the
   folder there, no list waiting, the computer's artwork in place and the
   database with its last sync's files, each song shown from it is made of
   its own picture or else of that old frame (itunesdb_old_cover()). After a
   whole making that made them all, the folder goes, once their records are
   written. */
static struct {
    bool making;    /* this making makes them */
    bool held;      /* or would, but for a database without the last sync's
                       files (itunesdb_covers_old_wait()): each one's record
                       of ours kept as it is, for the making after */
    int songs;      /* songs shown from it, as the making looked at them */
    int made;       /* of those, the ones with a cover of ours */
} old_covers;
#endif

/* the wait's list in a making, for itunesdb_song_waiting() */
static int waiting_handle;
static uint32_t waiting_count;

static void waiting_free(void)
{
    if (waiting_handle > 0)
        core_free(waiting_handle);
    waiting_handle = 0;
    waiting_count = 0;
}

/* the list into the making's memory, if the wait holds with an import's
   list: none while the artwork is set aside, as all of Finder's songs are
   passed over then. Without the memory for it, they're made as before. */
static void waiting_load(void)
{
    struct waiting_header h;
    bool listed = false;
    waiting_free();
    const int fd = open(COVERS_WAITING, O_RDONLY);
    if (fd < 0)
        return;
    if (waiting_header_read(fd, &h, &listed) && listed
        && !itunesdb_covers_aside())
    {
        const ssize_t size = h.count * sizeof(uint64_t);
        waiting_handle = db_alloc(size);
        if (waiting_handle > 0)
        {
            core_pin(waiting_handle);
            const bool ok = read(fd, core_get_data(waiting_handle), size)
                            == size;
            core_unpin(waiting_handle);
            if (ok)
                waiting_count = h.count;
            else
                waiting_free();
        }
        else
            waiting_handle = 0;
    }
    close(fd);
}

bool itunesdb_song_waiting(uint64_t path)
{
    if (waiting_handle <= 0)
        return false;
    const uint64_t *list = core_get_data(waiting_handle);
    int lo = 0, hi = (int)waiting_count - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (list[mid] == path)
            return true;
        if (list[mid] < path)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return false;
}

int itunesdb_covers_waiting(void)
{
    struct waiting_header h;
    bool listed = false;
    const int fd = open(COVERS_WAITING, O_RDONLY);
    if (fd < 0)
        return 0;
    waiting_header_read(fd, &h, &listed);
    close(fd);
    /* not of a list with no new image, as before any sync */
    return listed && h.images ? (int)h.count : 0;
}

void itunesdb_covers_wait_begin(void)
{
    const struct waiting_header h = {
        WAITING_MAGIC, WAITING_VERSION, 0, 0, 0, 0
    };
    whole_file_write(COVERS_WAITING, &h, sizeof(h));
}

void itunesdb_covers_wait_end(void)
{
    /* and the old covers still shown from the folder set aside are made */
    if (remove(COVERS_WAITING) == 0
#ifdef HAVE_SYNCED_MENU_COVERS
        || art_aside_shown
#endif
        )
        covers_said_cut();
}

/* an entry of covers.dat as a making takes it: of a table read damaged, or
   with its frames gone, made again; true for one changed */
static bool cover_fix(struct cover_entry *e)
{
    if (e->slot <= COVERS_SLOTS_MAX && (!e->slot || covers_have_frames))
        return false;
    e->slot = 0;
    e->stamp = 0;
    e->width = 0;
    return true;
}

static bool covers_write_fixed(int n, bool give_up);
static bool slot_taken(const uint8_t *used, uint32_t slot);
static void slot_take(uint8_t *used, uint32_t slot);
static void release_slot(uint32_t slot);

/* a slot neither an album nor a song has */
static bool slot_left(void)
{
    for (uint32_t slot = 1; slot < work_slots && slot <= COVERS_SLOTS_MAX;
         slot++)
    {
        if (!slot_taken(work_used(), slot) && !slot_taken(songs_used(), slot))
            return true;
    }
    return false;
}

/* The albums' places, of the table loaded; and the table on disk as the
   making takes it, at once if that changes it: places it dropped are taken
   again, and an album given up stays so through another reset. One on disk
   that isn't the table loaded is none. */
static void albums_begin(int n)
{
    bool fixed = work_disk_count < 0 && file_exists(COVERS_FILE);
    if (n)
    {
        core_pin(covers_index.handle);
        const struct cover_entry *old = core_get_data(covers_index.handle);
        for (int i = 0; i < n; i++)
        {
            struct cover_entry e = old[i];
            fixed |= cover_fix(&e);
            slot_take(work_used(), e.slot);
        }
        core_unpin(covers_index.handle);
    }
    /* cut short twice at this album: without a cover, rather than every
       boot stopping there */
    const bool give_up = work_prev && work_prev_tries >= 2;
    if (fixed || give_up)
        covers_write_fixed(n, give_up);
}

int itunesdb_covers_begin(int albums, int songs, bool images_changed,
                          const uint32_t *by_hash, void *lend,
                          size_t lend_size)
{
    itunesdb_covers_end(COVERS_CUT);
    /* No memory taken under music, playing or paused: Updating Library
       stops it first. The music's buffer, held stopped, given back, as the
       core's free memory sizes the making. */
    if (audio_status())
    {
        health_note("covers: not made with music playing or paused");
        return -1;
    }
    audio_hard_stop();
    covers_floor_kb = COVERS_FREE_MIN;
    covers_no_room = false;
    albums = MAX(albums, 0);
    songs = MAX(songs, 0);
    /* as the file has it, which USB may have changed */
    forget_index(&covers_index);
    covers_load();
    const int old_albums = covers_index.handle > 0 ? (int)covers_index.count
                                                   : 0;
    /* and where a making before was cut short */
    struct covers_header h;
    int fd = open(COVERS_FILE, O_RDONLY);
    const bool read_ok = fd >= 0 && read(fd, &h, sizeof(h)) == sizeof(h)
                         && h.magic == COVERS_MAGIC
                         && h.version == COVERS_VERSION;
    if (fd >= 0)
        close(fd);
    work_disk_count = read_ok && h.count == (uint32_t)old_albums ? old_albums
                                                                 : -1;
    work_disk_sum = covers_sum;
    work_prev = 0;
    work_prev_tries = 0;
    if (read_ok && h.commitid == COVERS_CUT_SHORT && h.making)
    {
        work_prev = h.making;
        work_prev_stamp = h.making_stamp;
        work_prev_tries = h.making_tries;
    }
    struct songs_header sh;
    const int sfd = open(COVERS_SONGS, O_RDONLY);
    const bool valid = sfd >= 0 && songs_header_read(sfd, &sh);
    const bool trusted = valid && sh.covers == covers_sum;
    songs_prev = 0;
    songs_prev_tries = 0;
    songs_prev_given_up = false;
    if (valid && sh.making)
    {
        songs_prev = sh.making;
        songs_prev_mtime = sh.making_mtime;
        songs_prev_tries = sh.making_tries;
        songs_prev_given_up = sh.making_tries >= 2;
    }
#ifdef ITUNESDB_FINDER_LARGE
    finder_large_gone = false;
    const int finder_file = finder_work_prepare();
#else
    const int finder_file = 0;
#endif
    /* the file's pictures, and one more for each song, as many as there are
       slots */
    pictures_room = covers_pictures_room(
        MIN((size_t)(trusted ? sh.pictures : 0) + songs + 1,
            (size_t)COVERS_SLOTS_MAX + 1));
    /* one window and one round for every song and album, if they fit */
    if (!making_alloc(MAX(trusted ? (int)sh.count : 0, finder_file) + songs + 1,
                      old_albums + albums + 1, lend, lend_size))
    {
        if (sfd >= 0)
            close(sfd);
        return -1;
    }
    mk.pictures = 0;
    mk.pictures_limit = pictures_room - pictures_room / 5;
    uint32_t *counts = song_counts();
    for (int b = 0; b < ITUNESDB_COVERS_BUCKETS; b++)
        counts[b] = by_hash ? by_hash[b]
                            : (uint32_t)songs / ITUNESDB_COVERS_BUCKETS + 1;
    songs_work_load(sfd, &sh, trusted);
    if (sfd >= 0)
        close(sfd);
    songs_images_changed = images_changed;
#ifdef HAVE_SYNCED_MENU_COVERS
    /* The old set may go only when the database the making judges by holds
       the files of the last sync, as a song's file is judged by the
       database's time; an import's stamp alone doesn't prove that
       (itunesdb_covers_old_wait()). A sync comes only after a making, as USB
       waits for Updating Library's end. */
    const bool old_due = art_aside_shown && !file_exists(COVERS_WAITING)
                         && !synced_covers_waiting();
    old_covers.held = old_due && itunesdb_covers_old_wait();
    old_covers.making = old_due && !old_covers.held;
    old_covers.songs = old_covers.made = 0;
#endif
    slot_hint = large_hint = 1;
    work_old = work_count = 0;
    work_changed = false;
    work_marked = false;
    mk.first = mk.next = 0;
    mk.window = mk.round = mk.written = false;
    albums_begin(old_albums);
    mk.slots_left = slot_left();
    mk.slots_out = !mk.slots_left;
    mk.freed = false;
    mk.no_place = 0;
    covers_saved_at = current_tick;
    covers_decoded = 0;
    covers_dirty = false;
#ifdef ITUNESDB_FINDER_LARGE
    /* after the songs' file's places are taken */
    finder_work_begin();
#endif
    /* the songs waiting for Finder's covers, and the computer's, for a
       making of the songs: after the making's own memory, which they may go
       without */
    if (songs > 0)
    {
        waiting_load();
        inbox_load();
    }
    return mk.lent ? 1 : 0;
}

static bool songs_write(bool whole);
static bool covers_round_write(bool done, bool whole);

/* any song of the window not seen, gone once it's decided */
static bool songs_unseen(void)
{
    const struct song_record *r = song_records();
    for (int i = 0; i < songs_count; i++)
    {
        if (!(COVERS_FLAGS_OF(r[i].word) & SONG_SEEN))
            return true;
    }
    return false;
}

/* the window written, if it changed, and let go of */
static bool songs_window_end(void)
{
    bool ok = true;
    if (songs_changed || !mk.songs_file || (mk.decided && songs_unseen()))
        ok = songs_write(false);
#ifdef ITUNESDB_FINDER_LARGE
    finder_window_end(mk.decided);
#endif
    mk.window = false;
    songs_old = songs_count = 0;
    mk.songs_ok &= ok;
    return ok;
}

int itunesdb_covers_songs_next(uint64_t *lo, uint64_t *hi)
{
    if (!making_on() || (mk.window && !songs_window_end()))
        return -1;
    if (mk.next >= ITUNESDB_COVERS_BUCKETS)
        return 0;
    /* the buckets whose songs, the file's and the database's, fit */
    const uint32_t *counts = song_counts();
    const int first = mk.next;
    int last = first;
    uint32_t n = 0;
    /* and on the photo the database's and Finder's file's, a record of
       Finder's songs beside each song's */
#ifdef ITUNESDB_FINDER_LARGE
#define BUCKET_SONGS(b) (counts[b] + MAX(counts[ITUNESDB_COVERS_BUCKETS + (b)], \
                                         finder_bucket(b)))
#else
#define BUCKET_SONGS(b) (counts[b] + counts[ITUNESDB_COVERS_BUCKETS + (b)])
#endif
    do
    {
        n += BUCKET_SONGS(last);
        last++;
    } while (last < ITUNESDB_COVERS_BUCKETS
             && n + BUCKET_SONGS(last) < (uint32_t)songs_room);
#undef BUCKET_SONGS
    mk.first = first;
    mk.next = last;
    mk.lo = (uint64_t)first << (64 - ITUNESDB_COVERS_BUCKET_BITS);
    mk.hi = last < ITUNESDB_COVERS_BUCKETS
            ? (uint64_t)last << (64 - ITUNESDB_COVERS_BUCKET_BITS) : 0;
    *lo = mk.lo;
    *hi = mk.hi;
    bool loaded = songs_window_load();
#ifdef ITUNESDB_FINDER_LARGE
    loaded = finder_window_load() && loaded;
#endif
    if (!loaded)
    {
        mk.window = false;
        mk.songs_ok = false;
        return -1;
    }
    return 1;
}

void itunesdb_covers_songs_decided(void)
{
    mk.decided = mk.window;
}

/* a song's path hash within the window's stretch */
static bool in_window(uint64_t path)
{
    return path >= mk.lo && (!mk.hi || path < mk.hi);
}

/* the round's albums of the file, those from mk.from below mk.to, with room
   for albums more: false for a failed read or no room */
static bool round_load(int albums)
{
    work_old = work_count = 0;
    work_changed = false;
    mk.round_gone = 0;
    mk.round = true;
    if (work_disk_count <= 0)
        return albums < work_room;
    struct covers_header h;
    const int fd = open(COVERS_FILE, O_RDONLY);
    bool ok = fd >= 0 && read(fd, &h, sizeof(h)) == sizeof(h)
              && h.magic == COVERS_MAGIC && h.version == COVERS_VERSION
              && h.count == (uint32_t)work_disk_count;
    if (ok)
    {
        const uint32_t first = file_first_from(fd, sizeof(h), h.count,
                                               sizeof(struct cover_entry),
                                               mk.from);
        struct file_in in;
        making_pin();
        file_in_start(&in, fd, sizeof(h)
                               + (off_t)first * sizeof(struct cover_entry),
                      h.count - MIN(first, h.count),
                      sizeof(struct cover_entry));
        struct cover_work *w = work_entries();
        const struct cover_entry *e;
        while (ok && (e = file_in_next(&in)) != NULL
               && (!mk.to || e->key < mk.to))
        {
            if (!albums)
            {
                mk.round_gone++;
                continue;
            }
            ok = work_count + albums < work_room;
            if (ok)
            {
                w[work_count].e = *e;
                w[work_count].seen = false;
                work_count++;
            }
        }
        ok = ok && in.ok;
        making_unpin();
    }
    if (fd >= 0)
        close(fd);
    work_old = work_count;
    mk.round = ok;
    return ok;
}

int itunesdb_covers_round_room(void)
{
    return making_on() ? work_room - 1 : 0;
}

bool itunesdb_covers_round(uint64_t from, uint64_t to, int albums)
{
    if (!making_on() || (mk.window && !songs_window_end()))
        return false;
    /* the round before, every album of it seen */
    if (mk.round)
    {
        bool unseen = false;
        for (int i = 0; i < work_old && !unseen; i++)
            unseen = !work_entries()[i].seen;
        if ((work_changed || unseen || mk.round_gone)
            && !covers_round_write(true, false))
            return false;
        mk.round = false;
    }
    mk.from = from;
    mk.to = to;
    return round_load(MAX(albums, 0));
}

/* the album's key within the round */
static bool in_round(uint64_t key)
{
    return mk.round && key >= mk.from && (!mk.to || key < mk.to);
}

/* Of n entries of size bytes kept by their keys, each one's alone, the first
   old sorted: the rest sorted and merged into those once they are
   TAIL_MERGED, through the room past the n; without that room, all of them
   sorted, once a window or round, as fewer than TAIL_MERGED more fit then.
   The count now sorted. Between, the entries put since are looked up one by
   one: TAIL_MERGED at most. */
#define TAIL_MERGED 128
static int tail_merge(void *entries, int old, int n, int room, size_t size,
                      int (*cmp)(const void *, const void *))
{
    const int m = n - old;
    if (m < TAIL_MERGED)
        return old;
    char *a = entries;
    if (room - n < m)
    {
        qsort(a, n, size, cmp);
        return n;
    }
    char *t = a + (size_t)n * size;
    qsort(a + (size_t)old * size, m, size, cmp);
    memcpy(t, a + (size_t)old * size, (size_t)m * size);
    int i = old - 1, j = m - 1;
    for (int w = n - 1; j >= 0; w--)
    {
        const bool from_old = i >= 0
            && cmp(a + (size_t)i * size, t + (size_t)j * size) > 0;
        memcpy(a + (size_t)w * size,
               from_old ? a + (size_t)i-- * size : t + (size_t)j-- * size,
               size);
    }
    return n;
}

static int cmp_cover(const void *a, const void *b);

/* before an album's entry is put: none of them held meanwhile */
static void work_merge(void)
{
    making_pin();
    work_old = tail_merge(work_entries(), work_old, work_count, work_room,
                          sizeof(struct cover_work), cmp_cover);
    making_unpin();
}

/* the entry of the album being made, -1 for none: the old ones in order */
static int work_find(uint64_t key)
{
    const struct cover_work *w = work_entries();
    int lo = 0, hi = work_old - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        if (w[mid].e.key == key)
            return mid;
        if (w[mid].e.key < key)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    for (int i = work_old; i < work_count; i++)
    {
        if (w[i].e.key == key)
            return i;
    }
    return -1;
}

int itunesdb_cover_known(uint64_t key, uint32_t stamp)
{
    if (!in_round(key))
        return 0;
    int i = work_find(key);
    if (i < 0 || work_entries()[i].e.stamp != stamp)
        return 0;
    work_entries()[i].seen = true;
    const struct cover_entry *e = &work_entries()[i].e;
    if (e->slot || e->width == COVER_GIVEN_UP)
        return 1;
    if (e->width == COVER_NO_PLACE)
    {
        if (mk.slots_left && !mk.slots_out)
            return 0;
        mk.no_place++;
    }
    return e->width == COVER_UNSHOWN ? -2 : -1;
}

static uint32_t covers_images;
static bool covers_images_read, covers_images_had;

bool itunesdb_covers_images_changed(void)
{
    uint32_t sum;
    if (!tagcache_outside_images(&sum))
        return false;
    if (!covers_images_read)
    {
        covers_images_read = true;
        int fd = open(COVERS_IMAGES, O_RDONLY);
        if (fd >= 0)
        {
            covers_images_had = read(fd, &covers_images, sizeof(covers_images))
                                == sizeof(covers_images);
            close(fd);
        }
    }
    return !covers_images_had || sum != covers_images;
}

/* the images the covers were made with now, once every album was seen */
static void covers_images_made(void)
{
    uint32_t sum;
    if (!tagcache_outside_images(&sum)
        || (covers_images_read && covers_images_had && sum == covers_images))
        return;
    if (whole_file_write(COVERS_IMAGES, &sum, sizeof(sum)))
    {
        covers_images = sum;
        covers_images_read = covers_images_had = true;
    }
}

static bool slot_taken(const uint8_t *used, uint32_t slot)
{
    return slot < work_slots && (used[slot / 8] & (1 << (slot % 8)));
}

static void slot_take(uint8_t *used, uint32_t slot)
{
    if (slot && slot < work_slots)
        used[slot / 8] |= 1 << (slot % 8);
}

/* the first place neither an album nor a song has, taken for one or the
   other; 0 for none left */
static uint32_t free_slot(bool song)
{
    for (uint32_t slot = slot_hint; slot < work_slots && slot <= COVERS_SLOTS_MAX;
         slot++)
    {
        if (!slot_taken(work_used(), slot) && !slot_taken(songs_used(), slot))
        {
            slot_take(song ? songs_used() : work_used(), slot);
            slot_hint = slot + 1;
            return slot;
        }
    }
    mk.slots_out = true;
    return 0;
}

/* a place let go of, of used: another's then, if the other bitmap hasn't it */
static void slot_drop(uint8_t *used, uint32_t slot)
{
    if (slot && slot < work_slots)
    {
        used[slot / 8] &= ~(1 << (slot % 8));
        slot_hint = MIN(slot_hint, slot);
        mk.slots_out = false;
        mk.freed = true;
    }
}

/* an album's place let go of */
static void release_slot(uint32_t slot)
{
    slot_drop(work_used(), slot);
}

/* the first large picture's place no picture has, taken; 0 for none left */
static uint32_t free_large(void)
{
    uint8_t *used = large_used();
    for (uint32_t large = large_hint; large <= COVERS_LARGE_MAX; large++)
    {
        if (!(used[large / 8] & (1 << (large % 8))))
        {
            used[large / 8] |= 1 << (large % 8);
            large_hint = large + 1;
            return large;
        }
    }
    return 0;
}

/* one taken here and not written: another's then */
static void drop_large(uint32_t large)
{
    if (large && large <= COVERS_LARGE_MAX)
    {
        large_used()[large / 8] &= ~(1 << (large % 8));
        large_hint = MIN(large_hint, large);
    }
}

/* data at pos of the file, blank places put before it where it's shorter */
static bool write_slot(int fd, off_t pos, const void *data, size_t size)
{
    off_t end = ffilesize(fd);
    if (end < 0 || lseek(fd, MIN(end, pos), SEEK_SET) < 0)
        return false;
    /* the gap from where the file ends, only: a frame is shorter than its
       place, and padding whole places wrote 80 KB more for each album */
    static const unsigned char blank[2048];
    for (end = MIN(end, pos); end < pos; )
    {
        size_t n = MIN((off_t)sizeof(blank), pos - end);
        if (write(fd, blank, n) != (ssize_t)n)
            return false;
        end += n;
    }
    return lseek(fd, pos, SEEK_SET) == pos
           && write(fd, data, size) == (ssize_t)size;
}

/* the file said to be cut short, as it is until the end writes it again, and
   the album being made: a reset or a crash meanwhile left one said to be
   whole, and the rest wasn't made; a cover that crashed the decoder or hung
   it was made again at every boot */
static void mark_making(uint64_t key, uint32_t stamp)
{
    struct covers_header h;
    int fd = open(COVERS_FILE, O_RDWR);
    if (fd < 0 || read(fd, &h, sizeof(h)) != sizeof(h)
        || h.magic != COVERS_MAGIC || h.version != COVERS_VERSION
        || work_disk_count < 0 || h.count != (uint32_t)work_disk_count)
    {
        /* none, or not the table the making started from, whose places it
           takes again: an empty one */
        if (fd >= 0)
            close(fd);
        /* either way the songs' file goes with none */
        work_disk_sum = 0;
        if (!write_covers(NULL, 0, false))
        {
            /* rather than the old one patched: none, all made again */
            remove(COVERS_FILE);
            work_disk_count = -1;
            return;
        }
        work_disk_count = 0;
        fd = open(COVERS_FILE, O_RDWR);
        if (fd >= 0 && read(fd, &h, sizeof(h)) != sizeof(h))
        {
            close(fd);
            fd = -1;
        }
    }
    if (fd < 0)
        return;
    h.commitid = COVERS_CUT_SHORT;
    h.making_tries = key == work_prev && stamp == work_prev_stamp
                     ? work_prev_tries + 1 : 1;
    h.making = key;
    h.making_stamp = stamp;
    if (lseek(fd, 0, SEEK_SET) == 0)
        write(fd, &h, sizeof(h));
    close(fd);
    work_marked = true;
}

/* room on the disk for the files to grow by this many bytes, the floor
   kept; Updating Library says so if there's none */
static bool covers_room_kb(off_t grow)
{
    const unsigned long floor = making_on() ? covers_floor_kb
                                            : COVERS_FREE_MIN;
    sector_t free = 0;
    volume_size(IF_MV(0,) NULL, &free);
    if (free >= floor + grow / 1024 + 1)
        return true;
    library_no_room();
    covers_no_room = true;
    return false;
}

/* room for one more place of each file, as a making starts */
bool itunesdb_covers_room(void)
{
    return covers_room_kb(COVER_SLOT + SLIDE_SLOT + COVER_LARGE_SLOT);
}

/* what the file grows by to hold end bytes */
static off_t file_growth(const char *path, off_t end)
{
    const int fd = open(path, O_RDONLY);
    const off_t size = fd >= 0 ? ffilesize(fd) : 0;
    if (fd >= 0)
        close(fd);
    return MAX(end - MAX(size, 0), 0);
}

/* Room for a picture's frame and slide at slot and its large picture at
   large (0 for none): what each file grows by, blank places before it from
   where it ends, as write_slot() puts them. Asked only when one grows: one
   written over in its place takes nothing more. */
static bool covers_room_at(uint32_t slot, uint32_t large)
{
    const off_t grow = file_growth(COVERS_FRAMES, (off_t)slot * COVER_SLOT)
                       + file_growth(COVERS_SLIDES, (off_t)slot * SLIDE_SLOT)
                       + (large ? file_growth(COVERS_LARGE,
                                              (off_t)large * COVER_LARGE_SLOT)
                                : 0);
    return !grow || covers_room_kb(grow);
}

/* A slot's frame of bm's picture, w by h, and its slide, into the files, and
   the colour of the frame into *colour; with art_lock held. The slide as a
   computer made it, if slide isn't NULL, for this size of the frame, *colour
   then left as the caller has it; else both made of the frame here. A slide
   cut short by switching off isn't taken for one: its header goes last, as
   make_slide() writes it. */
static bool write_frame(uint32_t slot, uint64_t key, const fb_data *frame,
                        int fw, int fh, const fb_data *slide,
                        uint32_t *colour)
{
    struct slide_header *head = (struct slide_header *)slide_slot;
    fb_data *pixels = (fb_data *)(slide_slot + sizeof(*head));
    memset(slide_slot, 0, sizeof(slide_slot));
    /* the slide, the largest that fits, keeping the shape */
    int w, h;
    covers_slide_fit(fw, fh, ITUNESDB_SLIDE_SIZE, &w, &h);
    if (slide)
        memcpy(pixels, slide, w * h * sizeof(fb_data));
    else
    {
        cpu_boost(true);
        slide_of_frame(frame, fw, fh, pixels, w, h);
        /* of the frame, as make_slide()'s */
        *colour = cover_palette_colour(frame, fw, fh);
        cpu_boost(false);
    }
    head->magic = 0;
    head->width = w;
    head->height = h;
    head->key = key;
    /* a frame read last of this place is another album's now */
    frame_path[0] = '\0';
    itunesdb_slides_done();
    int frames = open(COVERS_FRAMES, O_RDWR | O_CREAT, 0666);
    int slides = open(COVERS_SLIDES, O_RDWR | O_CREAT, 0666);
    const off_t slide_pos = (off_t)(slot - 1) * SLIDE_SLOT;
    bool ok = frames >= 0 && slides >= 0
              && write_slot(frames, (off_t)(slot - 1) * COVER_SLOT, frame,
                            fw * fh * sizeof(fb_data))
              && write_slot(slides, slide_pos, slide_slot, SLIDE_SLOT);
    if (ok)
    {
        head->magic = SLIDE_MAGIC;
        ok = lseek(slides, slide_pos, SEEK_SET) == slide_pos
             && write(slides, head, sizeof(*head)) == sizeof(*head);
    }
    if (frames >= 0)
        ok = close(frames) == 0 && ok;
    if (slides >= 0)
        ok = close(slides) == 0 && ok;
    return ok;
}

static int cover_put(uint64_t key, uint32_t stamp, const struct bitmap *bm)
{
    if (!in_round(key))
        return 0;
    if (!work_marked)
        mark_making(0, 0); /* cut short, with no album being decoded */
    int i = work_find(key);
    if (i < 0)
    {
        if (work_count >= work_room)
            return 0;
        work_merge();
        i = work_count++;
        memset(&work_entries()[i], 0, sizeof(struct cover_work));
        work_entries()[i].e.key = key;
    }
    struct cover_entry e = work_entries()[i].e;
    e.stamp = stamp;
    e.width = e.height = 0;
    e.colour = COVER_COLOUR_UNKNOWN;
    e.image = 0;
    bool ok = true, placed = true;
    const uint32_t had_slot = e.slot;
    /* a place of its own, not a song's, which keeps its picture */
    if (e.slot && slot_taken(songs_used(), e.slot))
        e.slot = 0;
    if (bm && bm->width > 0 && bm->height > 0
        && bm->width * bm->height <= FRAME_MAX)
    {
        const bool new_slot = !e.slot;
        if (new_slot)
            e.slot = free_slot(false);
        /* no place left, COVERS_SLOTS_MAX taken: none, the making going on
           as song_put()'s */
        placed = e.slot != 0;
        /* the files growing, only with room left on the disk; none ends
           the making, the rest at a boot with room */
        ok = !placed || covers_room_at(e.slot, 0);
        if (placed && ok)
        {
            lock_art();
            ok = write_frame(e.slot, key, (const fb_data *)bm->data,
                             bm->width, bm->height, NULL, &e.colour);
            mutex_unlock(&art_lock);
        }
        if (placed && ok)
        {
            e.width = bm->width;
            e.height = bm->height;
        }
        else if (!placed)
        {
            e.width = COVER_NO_PLACE;
            mk.no_place++;
        }
        else
        {
            /* not known, but as one to make again; its place, written in
               part, for another */
            if (new_slot)
                release_slot(e.slot);
            e.stamp = 0;
            e.slot = 0;
        }
    }
    if (!e.width)
        e.slot = 0;
    /* none, or another: its old place for another */
    if (had_slot != e.slot)
        release_slot(had_slot);
    work_entries()[i].e = e;
    work_entries()[i].seen = true;
    work_changed = true;
    covers_dirty = true;
    return !ok ? -1 : placed ? 1 : 0;
}

int itunesdb_cover_put(uint64_t key, uint32_t stamp, const struct bitmap *bm)
{
    const int put = cover_put(key, stamp, bm);
    covers_progress(put > 0 && bm);
    return put;
}

/** The songs' own **/

static int cmp_song_record(const void *a, const void *b)
{
    const uint64_t x = ((const struct song_record *)a)->path;
    const uint64_t y = ((const struct song_record *)b)->path;
    return (x > y) - (x < y);
}

/* the song's entry, -1 for none: the old ones by their paths, then those put
   since */
static int song_find(uint64_t path)
{
    const struct song_record *r = song_records();
    int lo = 0, hi = songs_old - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (r[mid].path == path)
            return mid;
        if (r[mid].path < path)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    for (int i = songs_old; i < songs_count; i++)
    {
        if (r[i].path == path)
            return i;
    }
    return -1;
}

/* all of them by their paths, as the albums look up their songs */
static void songs_sort(void)
{
    if (songs_sorted || !mk.window)
        return;
    making_pin();
    qsort(song_records(), songs_count, sizeof(struct song_record),
          cmp_song_record);
    making_unpin();
    songs_old = songs_count;
    songs_sorted = true;
}

static bool inbox_has(uint32_t size, uint32_t crc, uint32_t adler);

/* its cover not shown until it's made again: the window written for it,
   which a making cut short may end with */
static void song_stale(struct song_record *r)
{
    if (!(COVERS_FLAGS_OF(r->word) & SONG_STALE))
        songs_changed = true;
    r->word |= (uint32_t)SONG_STALE << COVERS_FLAGS_SHIFT;
}

int itunesdb_song_known(uint64_t path, uint32_t mtime, uint32_t source)
{
    if (!mk.window)
        return 0;
    const int i = song_find(path);
    if (i < 0)
        return 0;
    struct song_record *r = &song_records()[i];
    /* one whose file the database had no time of: read again */
    if (!r->mtime)
        return 0;
    /* changed: its cover isn't shown until it's made again, which a making
       cut short may leave for the next */
    if (r->mtime != mtime)
    {
        song_stale(r);
        return 0;
    }
    /* a cover of the folder's image, or none, which one may give now */
    if (songs_images_changed && !(COVERS_FLAGS_OF(r->word) & SONG_SEEN)
        && (r->source || !COVERS_SLOT_OF(r->word)))
    {
        if (source == ~0u)
            return 2;
        if (source != r->source)
        {
            song_stale(r);
            return 0;
        }
    }
    /* its file as its entry was made of again, as put back with its time:
       its cover is shown again */
    if (COVERS_FLAGS_OF(r->word) & SONG_STALE)
    {
        r->word &= ~((uint32_t)SONG_STALE << COVERS_FLAGS_SHIFT);
        songs_changed = true;
    }
    if (COVERS_FLAGS_OF(r->word) & SONG_NO_PLACE)
    {
        if (mk.slots_left && !mk.slots_out)
            return 0;
        mk.no_place++;
    }
    r->word |= (uint32_t)SONG_SEEN << COVERS_FLAGS_SHIFT;
    /* a picture that wasn't shown, which the computer's covers may have:
       looked at again, and kept as it is if they haven't. One never summed,
       a PNG, is looked for by its quick key. */
    if (!COVERS_SLOT_OF(r->word) && COVERS_REASON_OF(r->word)
        && itunesdb_inbox_offered()
        && (!r->pic_size || inbox_has(r->pic_size, r->crc, r->adler)))
        return 3;
    return 1;
}

void itunesdb_song_keep(uint64_t path)
{
    if (!mk.window)
        return;
    const int i = song_find(path);
    /* as it is, changed or not shown: not dropped at the making's end */
    if (i >= 0)
        song_records()[i].word |= (uint32_t)SONG_SEEN << COVERS_FLAGS_SHIFT;
}

/* the song's entry as given, with this word: in place of its old one, or new */
static bool song_record_put(const struct itunesdb_song_cover *song,
                            uint32_t word)
{
    /* none of another window's stretch, which the file has in its place */
    if (!mk.window || !in_window(song->path))
        return false;
    int i = song_find(song->path);
    if (i < 0)
    {
        if (songs_count >= songs_room)
            return false;
        making_pin();
        songs_old = tail_merge(song_records(), songs_old, songs_count,
                               songs_room, sizeof(struct song_record),
                               cmp_song_record);
        making_unpin();
        i = songs_count++;
        songs_sorted = false;
    }
    else
    {
        const uint32_t had = COVERS_SLOT_OF(song_records()[i].word);
        mk.freed |= had && had != COVERS_SLOT_OF(word);
    }
    struct song_record *r = &song_records()[i];
    memset(r, 0, sizeof(*r));
    r->path = song->path;
    r->size = song->size;
    r->mtime = song->mtime;
    r->pic_pos = song->pic_pos;
    r->pic_size = song->pic_size;
    r->source = song->source;
    r->crc = song->crc;
    r->adler = song->adler;
    r->check = song->check;
    r->word = word | (uint32_t)SONG_SEEN << COVERS_FLAGS_SHIFT;
    songs_changed = true;
    covers_dirty = true;
#ifdef HAVE_SYNCED_MENU_COVERS
    if (old_covers.making && COVERS_SLOT_OF(word) && art_aside_of(song->path))
        old_covers.made++;
#endif
    return true;
}

/* the song with no picture, its own new and every slot taken */
static void song_no_place(const struct itunesdb_song_cover *song)
{
    if (song_record_put(song, COVERS_WORD(0, 0, SONG_NO_PLACE)))
        mk.no_place++;
}

/* an album's cover made of this song's picture before, in *e: its slot
   the song's now, the albums being as begin() took them until the songs
   are made */
static bool song_adopts(const struct itunesdb_song_cover *song,
                        struct cover_entry *e)
{
    return song->album && find_in_index(&covers_index, song->album, e)
           && e->stamp == song->album_stamp && e->slot
           && slot_taken(work_used(), e->slot) && covers_have_frames
           && !slot_taken(songs_used(), e->slot)
           && e->width && e->height && e->width * e->height <= FRAME_MAX;
}

int itunesdb_song_picture(const struct itunesdb_song_cover *song)
{
    if (!mk.window)
        return 0;
    if (songs_prev_given_up && song->path == songs_prev
        && song->mtime == songs_prev_mtime)
    {
        song_record_put(song, COVERS_WORD(0, ITUNESDB_COVER_UNREADABLE, 0));
        covers_progress(false);
        return -1;
    }
    if (!song->pic_size)
        return 0;
    const struct covers_picture *p =
        covers_picture_place(pictures(), pictures_room, song->crc,
                             song->adler, song->pic_size);
    /* a new one with every slot taken: none, rather than a decode for
       nothing */
    struct cover_entry e;
    if ((!p || !p->size || !p->slot)
        && (!mk.slots_out || song_adopts(song, &e)))
        return 0;
    if (p && p->size && p->slot)
        song_record_put(song, COVERS_WORD(p->slot, 0, 0));
    else
        song_no_place(song);
    covers_progress(false);
    return 1;
}

void itunesdb_song_making(const struct itunesdb_song_cover *song)
{
    if (!mk.window)
        return;
    if (!work_marked)
        mark_making(0, 0);
    /* in the file's header, kept as it is otherwise: a new one if there is
       none of this version */
    struct songs_header h;
    int fd = open(COVERS_SONGS, O_RDWR);
    if (fd < 0 || !songs_header_read(fd, &h))
    {
        if (fd >= 0)
            close(fd);
        memset(&h, 0, sizeof(h));
        h.magic = SONGS_MAGIC;
        h.version = SONGS_VERSION;
        fd = creat(COVERS_SONGS, 0666);
    }
    if (fd < 0)
        return;
    h.whole = 0;
    h.making_tries = song->path == songs_prev && song->mtime == songs_prev_mtime
                     ? songs_prev_tries + 1 : 1;
    h.making = song->path;
    h.making_mtime = song->mtime;
    if (lseek(fd, 0, SEEK_SET) == 0)
        write(fd, &h, sizeof(h));
    close(fd);
}

/* The parts of a picture a computer made (the inbox's), each NULL for none
   or for one of another size than made here: the frame, the slide, and the
   slide's colour with it */
struct prepared {
    const fb_data *frame, *slide;
    uint32_t colour;
};

/* A song's picture, bm, into p's slot: its frame, slide and colour made of
   it, or taken from pre, or with adopt only its large picture, the rest an
   album's cover of it made before; the frame's size and the colour into p.
   Its large picture into p's large place, if it has one and the picture is
   as large: else none, p->large 0, the pane showing the frame larger. False
   for the frame or slide not written. bm's pixels are changed. */
static bool write_picture(struct bitmap *bm, bool adopt,
                          struct covers_picture *p, const struct prepared *pre)
{
    const uint32_t slot = p->slot;
    const int w = bm->width, h = bm->height;
    int fw = p->width, fh = p->height;
    bool ok = true;
    lock_art();
    if (!adopt)
    {
        /* the frame, 200 by 200 at most, from the picture, each pixel the
           mean of those it covers; its slide and colour from it */
        fw = fh = FRAME_SIDE;
        covers_fit(w, h, &fw, &fh);
        const fb_data *frame = pre ? pre->frame : NULL;
        frame_path[0] = '\0';
        frame_buf = NULL;
        if (!frame)
        {
            fb_data *made = (fb_data *)frame_raw;
            cpu_boost(true);
            /* a picture smaller than the frame, which the decoder didn't
               make larger, is scaled up */
            if (fw <= w && fh <= h)
                covers_area_scale((const fb_data *)bm->data, w, h, made, fw,
                                  fh, (uint32_t *)slide_slot);
            else
                scale_frame((const fb_data *)bm->data, w, h, made, fw, fh,
                            false);
            cpu_boost(false);
            frame = made;
        }
        const fb_data *slide = pre ? pre->slide : NULL;
        if (slide)
            p->colour = pre->colour;
        ok = write_frame(slot, ((uint64_t)p->crc << 32) | p->adler, frame, fw,
                         fh, slide, &p->colour);
        p->width = fw;
        p->height = fh;
    }
    /* the large one at the size the menus' pane fits the frame to */
    int lw = COVER_LARGE_SIDE, lh = COVER_LARGE_SIDE;
    covers_fit(fw, fh, &lw, &lh);
    bool large = false;
    if (ok && p->large && lw <= w && lh <= h)
    {
        if (lw != w || lh != h)
        {
            cpu_boost(true);
            /* shrinking a row at a time, its own pixels can take it */
            covers_area_scale((const fb_data *)bm->data, w, h,
                              (fb_data *)bm->data, lw, lh,
                              (uint32_t *)slide_slot);
            cpu_boost(false);
        }
        const struct large_slot head = { COVER_LARGE_MAGIC, lw, lh,
                                         p->crc, p->adler };
        const off_t pos = (off_t)(p->large - 1) * COVER_LARGE_SLOT;
        const int fd = open(COVERS_LARGE, O_RDWR | O_CREAT, 0666);
        static const struct large_slot none;
        /* its header last, none until then: one cut short isn't taken */
        large = fd >= 0 && write_slot(fd, pos, &none, sizeof(none))
                && write_slot(fd, pos + sizeof(head), bm->data,
                              lw * lh * sizeof(fb_data))
                && lseek(fd, pos, SEEK_SET) == pos
                && write(fd, &head, sizeof(head)) == sizeof(head);
        if (fd >= 0)
            large = close(fd) == 0 && large;
    }
    mutex_unlock(&art_lock);
    /* without it, the pane shows the frame larger */
    if (!large)
    {
        drop_large(p->large);
        p->large = 0;
    }
    return ok;
}

/* itunesdb_song_put()'s, with the parts a computer made of bm, or NULL */
static int song_put(const struct itunesdb_song_cover *song,
                    const struct bitmap *bm, int reason,
                    const struct prepared *pre)
{
    if (!mk.window || !in_window(song->path))
        return 0;
    if (!work_marked)
        mark_making(0, 0);
    uint32_t slot = 0;
    if (bm && bm->width > 0 && bm->height > 0 && song->pic_size
        && bm->width <= COVER_LARGE_SIDE && bm->height <= COVER_LARGE_SIDE)
    {
        struct covers_picture *p =
            covers_picture_place(pictures(), pictures_room, song->crc,
                                 song->adler, song->pic_size);
        /* the table full, as it can't be before the slots are */
        if (!p || (!p->size && mk.pictures >= mk.pictures_limit))
        {
            song_no_place(song);
            return 0;
        }
        if (p->size && p->slot)
            slot = p->slot; /* made since it was asked */
        else
        {
            struct covers_picture made = { song->crc, song->adler,
                                           song->pic_size, 0, 0, 0, 0,
                                           COVER_COLOUR_UNKNOWN };
            /* an album's cover made of this song before: its frame, slide
               and colour as they are, a song's now too */
            struct cover_entry e;
            const bool adopt = song_adopts(song, &e);
            if (adopt)
            {
                made.slot = e.slot;
                made.width = e.width;
                made.height = e.height;
                made.colour = e.colour;
                slot_take(songs_used(), made.slot);
            }
            else
                made.slot = free_slot(true);
            /* no place left, COVERS_SLOTS_MAX taken: none, the making going
               on, so that it ends whole */
            if (!made.slot)
            {
                song_no_place(song);
                return 0;
            }
            made.large = free_large();
            /* No room on the disk for what the files grow by, or the frame
               not written: the making ends with nothing put, the rest made
               at a boot with room. A song put as having none was so for
               good. */
            if (!covers_room_at(made.slot, made.large)
                || !write_picture((struct bitmap *)bm, adopt, &made, pre))
            {
                slot_drop(songs_used(), made.slot);
                drop_large(made.large);
                return -1;
            }
            /* again: the table may have moved meanwhile */
            p = covers_picture_place(pictures(), pictures_room, song->crc,
                                     song->adler, song->pic_size);
            if (p)
            {
                mk.pictures += !p->size;
                *p = made;
                slot_pictures()[made.slot] = p - pictures() + 1;
            }
            slot = made.slot;
        }
        reason = ITUNESDB_COVER_SHOWN;
    }
    return song_record_put(song, COVERS_WORD(slot, slot ? 0 : reason, 0))
           ? 1 : 0;
}

int itunesdb_song_put(const struct itunesdb_song_cover *song,
                      const struct bitmap *bm, int reason)
{
    const int put = song_put(song, bm, reason, NULL);
    covers_progress(put > 0 && bm);
    return put;
}

#ifdef HAVE_SYNCED_MENU_COVERS
bool itunesdb_old_cover(uint64_t path, uint32_t mtime)
{
    if (!(old_covers.making || old_covers.held) || !mk.window
        || !art_aside_of(path))
        return false;
    if (old_covers.held)
    {
        itunesdb_song_keep(path);
        return false;
    }
    old_covers.songs++;
    /* one of ours already, as a making cut short made it: kept */
    const int i = song_find(path);
    struct song_record *r = i >= 0 ? &song_records()[i] : NULL;
    if (r && r->mtime && r->mtime == mtime && COVERS_SLOT_OF(r->word)
        && !(COVERS_FLAGS_OF(r->word) & SONG_STALE))
    {
        r->word |= (uint32_t)SONG_SEEN << COVERS_FLAGS_SHIFT;
        old_covers.made++;
        return false;
    }
    return true;
}

int itunesdb_old_cover_take(struct itunesdb_song_cover *song, void *buf,
                            size_t size)
{
    struct art_entry entry;
    if (!old_covers.making || !mk.window || art_index.handle <= 0
        || !find_in_index(&art_index, song->path, &entry)
        || !(entry.file & ART_ASIDE))
        return 0;
    /* one of ours made of its own picture just now */
    const int i = song_find(song->path);
    if (i >= 0 && COVERS_SLOT_OF(song_records()[i].word)
        && song_records()[i].mtime == song->mtime)
        return 1;
    struct bitmap bm = { .data = buf };
    /* the larger frame, the pane's, if it has one; else the index's */
    struct itunesdb_large_art large;
    struct itunesdb_art art;
    int got = -1;
    if (large_art_of(song->path, &large)
        && (size_t)large.width * large.height * sizeof(fb_data) <= size
#ifdef ITUNESDB_LARGE_REDUCED
        && !large.reduced
#endif
        )
    {
        got = itunesdb_load_large_art(&large, buf);
        bm.width = large.width;
        bm.height = large.height;
    }
    if (got <= 0 && art_place(entry.format, entry.file, entry.offset, &art)
        && (size_t)art.width * art.height * sizeof(fb_data) <= size)
    {
        got = itunesdb_load_art_rows(&art, 0, art.height, buf);
        bm.width = art.width;
        bm.height = art.height;
    }
    if (got <= 0)
        return 0;
    /* known as a picture by its pixels' sums, as songs' by their bytes' */
    song->pic_pos = 0;
    song->pic_size = got;
    song->source = 0;
    song->crc = covers_crc32(COVERS_CRC32_INIT, buf, got);
    song->adler = covers_adler32(COVERS_ADLER32_INIT, buf, got);
    const int put = song_put(song, &bm, ITUNESDB_COVER_SHOWN, NULL);
    covers_progress(put > 0);
    return put;
}

/* The index's entries of the folder set aside; unmade: of those, the ones
   whose song has no cover of ours, as songs_index has it */
static int aside_entries(bool unmade)
{
    if (art_index.handle <= 0)
        return 0;
    const bool songs = unmade && songs_index.handle > 0;
    core_pin(art_index.handle);
    if (songs)
        core_pin(songs_index.handle);
    const struct art_entry *e = core_get_data(art_index.handle);
    int n = 0;
    for (uint32_t i = 0; i < art_index.count; i++)
    {
        if (!(e[i].file & ART_ASIDE))
            continue;
        const struct covers_song_ram *made = songs
            ? covers_song_find(core_get_data(songs_index.handle),
                               songs_index.count, e[i].hash)
            : NULL;
        n += !unmade || !made || !COVERS_SLOT_OF(made->word)
             || (COVERS_FLAGS_OF(made->word) & SONG_STALE);
    }
    if (songs)
        core_unpin(songs_index.handle);
    core_unpin(art_index.handle);
    return n;
}

int itunesdb_covers_old(void)
{
    /* a folder whose frames this boot's index doesn't show yet */
    if (!art_aside_shown)
        return synced_covers_aside() ? -1 : 0;
    if (art_index.handle <= 0)
        return -1;
    const int n = aside_entries(true);
    return n || art_aside_whole ? n : -1;
}

/* Nothing needs the folder set aside: the index, one that looked for every
   song in all of it, has no entry of it, and the computer's covers are in
   place. A song made here by its slot may still need it: its file may have
   changed since, which only a making looks at (itunesdb_old_cover()). */
static bool aside_unneeded(void)
{
    return art_aside_whole && art_index.handle > 0 && !aside_entries(false)
           && !itunesdb_art_none();
}

/* As the index loads, in any boot: whether it is one an import placed
   after looking for every song left out in all of the folder set aside,
   this boot's or, by its sum, one before (old_record_whole()). The folder
   goes if nothing needs it. */
static void aside_load(void)
{
    art_aside_shown = synced_covers_aside();
    const uint32_t sum = art_aside_shown && art_index.handle > 0 ? art_sum()
                                                                 : 0;
    art_aside_whole = sum && (sum == aside_whole_sum
                              || sum == old_record_whole());
    if (aside_unneeded())
    {
        synced_covers_aside_unused();
        art_aside_shown = synced_covers_aside();
    }
}

/* The folder set aside goes, and the covers kept of its frames with it: the
   songs' covers made here show in their place */
static void aside_gone(void)
{
    synced_covers_aside_unused();
    art_aside_shown = synced_covers_aside();
    skin_forget_db_art();
#ifdef HAVE_TAGCACHE
    album_header_forget_cover();
    list_covers_forget();
#endif
}

/* Present after an import that left songs of Finder's as the database had
   them, their entries, and so their times, of the files before that sync,
   or gone: one whose commit was dropped, or whose scan failed in Finder's
   folder; it holds the old covers until an import whose scan and commit
   take them. Or after one whose scan met the same failures as the import
   before, by their sum, and no other, its commit whole: the songs behind
   them are taken as left out, as no import gets through them, and it holds
   nothing, also at the imports after that meet the same, a re-import after
   a cut too. One that can't be read holds, its sum none's. */
#define COVERS_OLD_LAG  ROCKBOX_DIR "/covers_old_lag.dat"

struct lag_mark {
    uint64_t failed;    /* the sum of the paths' hashes, 0 for none */
    uint32_t holds;     /* 0 for the failures taken as left out */
    uint32_t unused;
};

/* 1 with it in *m, 0 for one that can't be read, -1 for none */
static int lag_mark_read(struct lag_mark *m)
{
    const int fd = open(COVERS_OLD_LAG, O_RDONLY);
    if (fd < 0)
        return errno == ENOENT ? -1 : 0;
    const bool got = read(fd, m, sizeof(*m)) == sizeof(*m);
    close(fd);
    return got;
}

static bool lag_mark_holds(int had, const struct lag_mark *m)
{
    return had == 0 || (had > 0 && m->holds);
}

bool itunesdb_covers_old_lag(bool dropped, uint64_t failed,
                             const char *failed_at)
{
    struct lag_mark m = { 0, 0, 0 };
    const int had = lag_mark_read(&m);
    const bool held = lag_mark_holds(had, &m);
    const bool again = had > 0 && failed && m.failed == failed;
    const struct lag_mark now = { failed, dropped || (failed && !again), 0 };
    if (now.holds)
    {
        if (failed)
            health_note("import: songs of Finder's left as the library had"
                        " them%s, a read failed at %s", dropped ?
                        ", the commit dropped for memory" : "", failed_at);
        else
            health_note("import: songs of Finder's left as the library had"
                        " them, the commit dropped for memory");
    }
    /* The old covers' making held till now comes after this import, also
       without the database's change that brings one; said before the mark
       changes, so that a cut between leaves both. Again at each import
       after, while the old set is aside: the one that ended the wait may
       have been cut before its stamp, and a making held for that made the
       covers' file current. */
    else if (held || (had > 0 && synced_covers_aside()))
    {
        covers_said_cut();
        if (held && failed)
            health_note("import: songs of Finder's taken as left out, behind"
                        " reads that failed as at the import before, the"
                        " first at %s", failed_at);
    }
    if (!now.holds && !failed)
    {
        if (had >= 0)
            remove(COVERS_OLD_LAG);
        return true;
    }
    if ((had > 0 && m.failed == now.failed && m.holds == now.holds)
        || whole_file_write(COVERS_OLD_LAG, &now, sizeof(now)))
        return true;
    health_note("import not completed: the mark of songs left out not"
                " written");
    return false;
}

bool itunesdb_covers_old_wait(void)
{
    struct lag_mark m = { 0, 0, 0 };
    if (itunesdb_changed())
        return true;
    const int had = lag_mark_read(&m);
    return lag_mark_holds(had, &m);
}

bool itunesdb_covers_old_unused(void)
{
    if (!art_aside_shown || !aside_unneeded())
        return false;
    aside_gone();
    return true;
}

/* After a whole making that made every old cover still shown, each song's
   file looked at, their records written: the folder set aside goes. */
static void old_covers_end(int how, bool songs_saved)
{
    const bool done = old_covers.making && how == COVERS_WHOLE && songs_saved
                      && old_covers.made >= old_covers.songs
                      && art_aside_whole && art_index.handle > 0;
    if (old_covers.making)
        health_note("covers: %d of %d old ones set aside made on the iPod%s",
                    old_covers.made, old_covers.songs,
                    done ? "; the old set removed" : "");
    else if (old_covers.held)
        health_note("covers: the old ones set aside kept as they are until"
                    " the library has the last sync's songs");
    old_covers.making = old_covers.held = false;
    if (done)
        aside_gone();
}
#else /* !HAVE_SYNCED_MENU_COVERS */
bool itunesdb_old_cover(uint64_t path, uint32_t mtime)
{
    (void)path;
    (void)mtime;
    return false;
}

int itunesdb_old_cover_take(struct itunesdb_song_cover *song, void *buf,
                            size_t size)
{
    (void)song;
    (void)buf;
    (void)size;
    return 0;
}
#endif /* HAVE_SYNCED_MENU_COVERS */

/** The covers a computer prepared (covers_table.h): taken by the making
    rather than decoded, each part only at the size it's made here, and the
    file removed once a making is over, or as it can't be taken. **/

/* the colours worked out as cover_palette_colour() does now, of the frame:
   another way of making them is another kind, and the computer's are made
   here again. 1 was of the slide of 136, with the dark pixels counted */
#define COVERS_COLOUR_KIND 2

static int inbox_handle;    /* its entries, during a making; then the rows */
static uint32_t inbox_count;
static uint32_t inbox_colour_kind;
/* the file's time, as the disk has it: a picture in a file of a later time
   came or changed after the computer's run, and is taken only by its sums,
   read here */
static uint32_t inbox_mtime;
/* the file is done with, to be removed after the lists' covers */
static bool inbox_spent;
static int inbox_taken, inbox_refused, inbox_rows_taken, inbox_newer;
/* after a making, the rows' covers of the pictures it took: by slot */
struct inbox_row {
    uint32_t slot, offset;
};
static uint32_t inbox_rows;

static void inbox_free(void)
{
    if (inbox_handle > 0)
        core_free(inbox_handle);
    inbox_handle = 0;
    inbox_count = inbox_rows = 0;
}

void itunesdb_covers_inbox_drop(void)
{
    inbox_free();
    inbox_spent = false;
    remove(COVERS_INBOX);
    remove(COVERS_INBOX_TMP);
}

void itunesdb_covers_inbox_done(void)
{
    if (inbox_rows_taken)
        health_note("covers: %d rows' covers taken from the computer's",
                    inbox_rows_taken);
    inbox_rows_taken = 0;
    if (inbox_spent)
        itunesdb_covers_inbox_drop();
    else
        inbox_free();
}

bool itunesdb_covers_inbox(void)
{
    return file_exists(COVERS_INBOX);
}

/* refused as a whole: removed, and said why */
static void inbox_refuse(const char *why)
{
    health_note("covers: the computer's refused, %s", why);
    itunesdb_covers_inbox_drop();
}

/* the file's entries into memory, for the making beginning */
static void inbox_load(void)
{
    itunesdb_covers_inbox_done();
    inbox_taken = inbox_refused = inbox_newer = 0;
    /* one a computer's write was cut short in */
    remove(COVERS_INBOX_TMP);
    const int fd = open(COVERS_INBOX, O_RDONLY);
    if (fd < 0)
        return;
    uint32_t time_size;
    if (!file_stamp_in(ROCKBOX_DIR, strrchr(COVERS_INBOX, '/') + 1, &time_size,
                       &inbox_mtime))
    {
        close(fd);
        inbox_refuse("its time");
        return;
    }
    struct covers_inbox_header h;
    const off_t size = ffilesize(fd);
    const bool ok = size > 0 && read(fd, &h, sizeof(h)) == sizeof(h)
                    && covers_inbox_header_ok(&h, size, COVER_LARGE_SIDE);
    const size_t bytes = ok ? h.count * sizeof(struct covers_inbox_entry) : 0;
    const int handle = ok ? db_alloc(bytes) : 0;
    bool read_ok = false;
    if (handle > 0)
    {
        core_pin(handle);
        struct covers_inbox_entry *e = core_get_data(handle);
        read_ok = read(fd, e, bytes) == (ssize_t)bytes
                  && covers_crc32(COVERS_CRC32_INIT, e, bytes) == h.index_crc
                  && covers_inbox_entries_ok(e, h.count, size);
        for (uint32_t i = 0; read_ok && i < h.count; i++)
            e[i].unused = 0;
        core_unpin(handle);
    }
    close(fd);
    if (!ok || !read_ok)
    {
        if (handle > 0)
            core_free(handle);
        /* none for want of memory, the making going on as without one */
        if (ok && handle <= 0)
        {
            health_note("covers: no memory for the computer's");
            inbox_spent = true;
            return;
        }
        inbox_refuse(ok ? "its entries" : "its header");
        return;
    }
    inbox_handle = handle;
    inbox_count = h.count;
    inbox_colour_kind = h.colour_kind;
    /* printable, whatever the file says */
    char maker[sizeof(h.maker) + 1];
    for (size_t i = 0; i < sizeof(h.maker); i++)
        maker[i] = h.maker[i] >= ' ' && h.maker[i] < 0x7f ? h.maker[i]
                   : h.maker[i] ? '?' : '\0';
    maker[sizeof(h.maker)] = '\0';
    health_note("covers: the computer's %lu pictures, by %s",
                (unsigned long)h.count, maker);
}

/* a picture of these sums the inbox has, with its blocks or without */
static bool inbox_has(uint32_t size, uint32_t crc, uint32_t adler)
{
    if (!itunesdb_inbox_offered())
        return false;
    core_pin(inbox_handle);
    const bool has = covers_inbox_find_sums(core_get_data(inbox_handle),
                                            inbox_count, size, crc, adler);
    core_unpin(inbox_handle);
    return has;
}

bool itunesdb_inbox_offered(void)
{
    return inbox_handle > 0 && inbox_count && !inbox_rows;
}

/* A picture in a file of that time known by its quick key: not one later
   than the inbox's file, which came or changed after the computer's run,
   nor one of a time not known (0) */
static bool inbox_time_trusted(uint32_t mtime)
{
    return mtime && mtime <= inbox_mtime;
}

bool itunesdb_inbox_trusted(uint32_t mtime)
{
    if (!itunesdb_inbox_offered())
        return false;
    const bool trusted = inbox_time_trusted(mtime);
    inbox_newer += !trusted;
    return trusted;
}

int itunesdb_inbox_find(struct itunesdb_song_cover *song, uint32_t quick)
{
    if (!itunesdb_inbox_offered())
        return 0;
    /* a file of a later time than the computer's, or of one not known: not
       known by its quick key, as it may have come or changed since */
    if (!inbox_time_trusted(song->mtime))
        return 0;
    core_pin(inbox_handle);
    const struct covers_inbox_entry *e =
        covers_inbox_find(core_get_data(inbox_handle), inbox_count,
                          song->pic_size, quick);
    int found = 0;
    if (e)
    {
        song->crc = e->crc;
        song->adler = e->adler;
        found = e->offset ? 1 : 2;
    }
    core_unpin(inbox_handle);
    return found;
}

static int inbox_take(const struct itunesdb_song_cover *song, void *buf,
                      size_t size)
{
    if (!itunesdb_inbox_offered() || !mk.window)
        return 0;
    core_pin(inbox_handle);
    struct covers_inbox_entry *base = core_get_data(inbox_handle);
    const struct covers_inbox_entry *e =
        covers_inbox_find_sums(base, inbox_count, song->pic_size, song->crc,
                               song->adler);
    const struct covers_inbox_entry entry = e ? *e : (struct covers_inbox_entry){ 0 };
    const uint32_t at = e ? (uint32_t)(e - base) : 0;
    core_unpin(inbox_handle);
    if (!entry.offset)
        return 0;
    char *run = buf;
    size_t room = size;
    STORAGE_ALIGN_BUFFER(run, room);
    struct covers_inbox_parts parts;
    bool ok = entry.length <= room;
    const int fd = ok ? open(COVERS_INBOX, O_RDONLY) : -1;
    ok = fd >= 0 && lseek(fd, entry.offset, SEEK_SET) == (off_t)entry.offset
         && read(fd, run, entry.length) == (ssize_t)entry.length
         && covers_inbox_blocks(run, entry.length, entry.crc,
                                COVER_LARGE_SIDE, &parts);
    if (fd >= 0)
        close(fd);
    if (!ok)
    {
        /* read and decoded instead, as without one */
        inbox_refused++;
        return 0;
    }
    /* each of the others only at the size it's made of the large picture
       here */
    const int w = parts.width[COVERS_BLOCK_LARGE];
    const int h = parts.height[COVERS_BLOCK_LARGE];
    int fw = FRAME_SIDE, fh = FRAME_SIDE;
    covers_fit(w, h, &fw, &fh);
    int sw, sh;
    covers_slide_fit(fw, fh, ITUNESDB_SLIDE_SIZE, &sw, &sh);
    struct prepared pre = { NULL, NULL, COVER_COLOUR_UNKNOWN };
    if (parts.pixels[COVERS_BLOCK_FRAME]
        && parts.width[COVERS_BLOCK_FRAME] == fw
        && parts.height[COVERS_BLOCK_FRAME] == fh)
        pre.frame = parts.pixels[COVERS_BLOCK_FRAME];
    if (parts.pixels[COVERS_BLOCK_SLIDE]
        && parts.width[COVERS_BLOCK_SLIDE] == sw
        && parts.height[COVERS_BLOCK_SLIDE] == sh
        && inbox_colour_kind == COVERS_COLOUR_KIND)
    {
        pre.slide = parts.pixels[COVERS_BLOCK_SLIDE];
        pre.colour = entry.colour;
    }
    struct bitmap bm = { .width = w, .height = h,
                         .data = (unsigned char *)parts.pixels[COVERS_BLOCK_LARGE] };
    /* said first, as before a decode: one that crashes the making twice is
       given up */
    itunesdb_song_making(song);
    const int put = song_put(song, &bm, ITUNESDB_COVER_SHOWN, &pre);
    if (put <= 0)
        return put;
    inbox_taken++;
    /* where its row's cover is, by the slot it's in, for the lists' covers
       made after the making */
    const int k = song_find(song->path);
    const uint32_t slot = k >= 0 ? COVERS_SLOT_OF(song_records()[k].word) : 0;
    if (slot && parts.pixels[COVERS_BLOCK_ROW])
    {
        core_pin(inbox_handle);
        struct covers_inbox_entry *t =
            (struct covers_inbox_entry *)core_get_data(inbox_handle) + at;
        t->unused = slot;
        t->length = entry.offset + parts.at[COVERS_BLOCK_ROW];
        core_unpin(inbox_handle);
    }
    return 1;
}

int itunesdb_inbox_take(const struct itunesdb_song_cover *song, void *buf,
                        size_t size)
{
    const int took = inbox_take(song, buf, size);
    covers_progress(false);
    return took;
}

static int cmp_inbox_row(const void *a, const void *b)
{
    const uint32_t x = ((const struct inbox_row *)a)->slot;
    const uint32_t y = ((const struct inbox_row *)b)->slot;
    return (x > y) - (x < y);
}

/* The making over: the rows' covers of the pictures it took, by their
   slots, in place of the entries, kept for the lists' covers made next */
static void inbox_making_over(bool spent)
{
    inbox_spent |= spent;
    /* none taken in by this making, or the rows of one before */
    if (inbox_handle <= 0 || inbox_rows)
        return;
    core_pin(inbox_handle);
    const struct covers_inbox_entry *e = core_get_data(inbox_handle);
    struct inbox_row *rows = core_get_data(inbox_handle);
    uint32_t n = 0;
    for (uint32_t i = 0; i < inbox_count; i++)
    {
        /* the row's place first: they overlap */
        const struct inbox_row row = { e[i].unused, e[i].length };
        if (row.slot)
            rows[n++] = row;
    }
    qsort(rows, n, sizeof(*rows), cmp_inbox_row);
    core_unpin(inbox_handle);
    inbox_rows = n;
    /* the rest let go of, for the steps of Updating Library after it */
    if (n)
        core_shrink(inbox_handle, core_get_data(inbox_handle),
                    n * sizeof(*rows));
    if (inbox_taken || inbox_refused || inbox_newer)
        health_note("covers: %d taken from the computer's, %d refused; %d "
                    "lookups of pictures in files later than it or of no "
                    "known time, by their sums only", inbox_taken,
                    inbox_refused, inbox_newer);
    if (!n)
        inbox_free();
}

bool itunesdb_inbox_row(const struct itunesdb_art *art, void *pixels,
                        int side)
{
    if (inbox_handle <= 0 || !inbox_rows || art->slide <= COVER_SLIDE_BASE
        || strcmp(art->path, COVERS_FRAMES))
        return false;
    const uint32_t slot = art->slide - COVER_SLIDE_BASE;
    core_pin(inbox_handle);
    const struct inbox_row *rows = core_get_data(inbox_handle);
    uint32_t lo = 0, hi = inbox_rows, offset = 0;
    while (lo < hi && !offset)
    {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (rows[mid].slot == slot)
            offset = rows[mid].offset;
        else if (rows[mid].slot < slot)
            lo = mid + 1;
        else
            hi = mid;
    }
    core_unpin(inbox_handle);
    if (!offset)
        return false;
    struct covers_inbox_block b;
    const ssize_t bytes = side * side * sizeof(fb_data);
    const int fd = open(COVERS_INBOX, O_RDONLY);
    const bool ok = fd >= 0 && lseek(fd, offset, SEEK_SET) == (off_t)offset
                    && read(fd, &b, sizeof(b)) == sizeof(b)
                    && b.magic == COVERS_BLOCK_MAGIC
                    && b.kind == COVERS_BLOCK_ROW && b.width == side
                    && b.height == side
                    && read(fd, pixels, bytes) == bytes
                    && b.crc == covers_crc32(COVERS_CRC32_INIT, pixels, bytes);
    if (fd >= 0)
        close(fd);
    inbox_rows_taken += ok;
    return ok;
}

/** The scan's tags of the songs it read, for the making after it **/

struct scan_song {
    uint64_t path;      /* itunesdb_path_hash() */
    uint32_t mtime;
    struct itunesdb_scan_tags tags;
    uint32_t unused;
};
/* the most kept: the making reads the tags of any others */
#define SCAN_SONGS_MAX 32768
static int scan_handle, scan_count, scan_room;
static bool scan_sorted;
static bool scan_full;      /* no memory to keep more: none asked for again */

void itunesdb_scan_forget(void)
{
    if (scan_handle > 0)
        core_free(scan_handle);
    scan_handle = scan_count = scan_room = 0;
    scan_full = false;
}

void itunesdb_scan_song(const char *path, uint32_t mtime,
                        const struct mp3entry *id3)
{
    /* nothing taken while music plays */
    if ((audio_status() & AUDIO_STATUS_PLAY) || scan_full
        || scan_count >= SCAN_SONGS_MAX)
        return;
    /* An ID3v2 tag whose Sort fields or copyright the scan read, which
       playback doesn't: they take room in id3v2buf, where the picture's
       frame is read too, and may change where it's found, or whether, which
       the song's check is then compared with at playback. Without them the
       tag is read as playback reads it. */
    if (id3->id3v2len
        && (id3->artist_sort || id3->albumartist_sort || id3->album_sort
            || id3->title_sort || id3->composer_sort || id3->copyright))
        return;
    if (scan_count >= scan_room)
    {
        const int room = MIN(scan_room ? 2 * scan_room : 1024, SCAN_SONGS_MAX);
        const int handle = db_alloc(room * sizeof(struct scan_song));
        if (handle <= 0)
        {
            /* those after it read by the making */
            scan_full = true;
            return;
        }
        if (scan_handle > 0)
        {
            memcpy(core_get_data(handle), core_get_data(scan_handle),
                   scan_count * sizeof(struct scan_song));
            core_free(scan_handle);
        }
        scan_handle = handle;
        scan_room = room;
    }
    struct scan_song *e = (struct scan_song *)core_get_data(scan_handle)
                          + scan_count++;
    e->path = itunesdb_path_hash(path);
    e->mtime = mtime;
    e->tags.filesize = id3->filesize;
    const bool own = id3->has_embedded_albumart;
    e->tags.pic_pos = own ? id3->albumart.pos : 0;
    e->tags.pic_size = own ? id3->albumart.size : 0;
    e->tags.pic_type = own ? (int32_t)id3->albumart.type : -1;
    e->unused = 0;
    scan_sorted = false;
}

static int cmp_scan_song(const void *a, const void *b)
{
    const uint64_t x = ((const struct scan_song *)a)->path;
    const uint64_t y = ((const struct scan_song *)b)->path;
    return (x > y) - (x < y);
}

bool itunesdb_scan_tags(uint64_t path, uint32_t mtime,
                        struct itunesdb_scan_tags *tags)
{
    if (scan_handle <= 0)
        return false;
    core_pin(scan_handle);
    struct scan_song *e = core_get_data(scan_handle);
    if (!scan_sorted)
    {
        qsort(e, scan_count, sizeof(*e), cmp_scan_song);
        scan_sorted = true;
    }
    int lo = 0, hi = scan_count;
    bool found = false;
    while (lo < hi && !found)
    {
        const int mid = lo + (hi - lo) / 2;
        if (e[mid].path == path)
        {
            /* of the file as the database has it */
            found = e[mid].mtime == mtime;
            if (found)
                *tags = e[mid].tags;
            break;
        }
        if (e[mid].path < path)
            lo = mid + 1;
        else
            hi = mid;
    }
    core_unpin(scan_handle);
    return found;
}

uint16_t itunesdb_song_cover_code(uint64_t song)
{
    if (!mk.window)
        return 0;
    const int k = song_find(song);
    if (k < 0)
        return 0;
    const struct song_record *r = &song_records()[k];
    /* none of a song changed since, which a making with songs left out for
       room didn't make again */
    if (COVERS_FLAGS_OF(r->word) & SONG_STALE)
        return 0;
    const uint32_t slot = COVERS_SLOT_OF(r->word);
    if (slot)
    {
        const struct covers_picture *t = slot <= COVERS_SLOTS_MAX
            ? covers_picture_place(pictures(), pictures_room, r->crc,
                                   r->adler, r->pic_size) : NULL;
        return t && t->size && t->slot == slot ? slot : 0;
    }
    const uint32_t reason = COVERS_REASON_OF(r->word);
    return reason ? ITUNESDB_COVER_CODE_REASON | reason : 0;
}

static int cover_of_code(uint64_t key, uint32_t stamp, uint16_t code)
{
    if (!in_round(key))
        return 0;
    const bool has_reason = code & ITUNESDB_COVER_CODE_REASON;
    uint32_t slot = has_reason ? 0 : code;
    const int reason = has_reason ? code & ~ITUNESDB_COVER_CODE_REASON
                                  : ITUNESDB_COVER_SHOWN;
    struct covers_picture p = { 0 };
    if (slot)
    {
        const uint16_t place = slot <= COVERS_SLOTS_MAX
                               ? slot_pictures()[slot] : 0;
        const struct covers_picture *t = place ? &pictures()[place - 1]
                                               : NULL;
        if (t && t->size && t->slot == slot)
            p = *t;
        else
            slot = 0;
    }
    int i = work_find(key);
    if (i < 0)
    {
        if (work_count >= work_room)
            return 0;
        work_merge();
        i = work_count++;
        memset(&work_entries()[i], 0, sizeof(struct cover_work));
        work_entries()[i].e.key = key;
    }
    struct cover_entry *e = &work_entries()[i].e;
    work_entries()[i].seen = true;
    const bool was_unshown = !e->slot && e->width == COVER_UNSHOWN;
    struct cover_entry now = *e;
    now.stamp = stamp;
    now.image = 0;
    now.slot = slot;
    if (slot)
    {
        now.width = p.width;
        now.height = p.height;
        now.colour = p.colour;
    }
    else
    {
        now.width = reason ? COVER_UNSHOWN : 0;
        now.height = reason;
        now.colour = COVER_COLOUR_UNKNOWN;
    }
    if (now.stamp != e->stamp || now.slot != e->slot || now.width != e->width
        || now.height != e->height || now.colour != e->colour
        || now.image != e->image)
    {
        if (e->slot != slot)
        {
            release_slot(e->slot);
            slot_take(work_used(), slot);
        }
        *e = now;
        work_changed = true;
        covers_dirty = true;
    }
    if (slot)
        return 1;
    return reason && !was_unshown ? 2 : reason ? 1 : 0;
}

int itunesdb_cover_of_code(uint64_t key, uint32_t stamp, uint16_t code)
{
    const int of = cover_of_code(key, stamp, code);
    covers_progress(false);
    return of;
}

/* The entries made of the songs written through slide_slot, art_lock held:
   a write() each was 13 000 and more */
struct songs_out {
    int fd;
    size_t used;
    bool ok;
};

static void songs_out_flush(struct songs_out *o)
{
    if (o->ok && o->used)
        o->ok = write(o->fd, slide_slot, o->used) == (ssize_t)o->used;
    o->used = 0;
}

static void songs_out_put(struct songs_out *o, const void *data, size_t size,
                          uint32_t *sum)
{
    *sum = index_hash(data, size, *sum);
    if (o->used + size > sizeof(slide_slot))
        songs_out_flush(o);
    memcpy(slide_slot + o->used, data, size);
    o->used += size;
}

/* the pictures written a stretch of slots at a time, each at its slot's
   place in slide_slot: in the slots' order, a slot once, the table left as
   it is for a making that goes on */
#define PICTURES_STRETCH \
    ((uint32_t)(sizeof(slide_slot) / sizeof(struct song_picture)))

/* the picture a song written has, marked in the table; the highest slot */
static void picture_mark(const struct song_record *r, uint32_t *top)
{
    const uint32_t slot = COVERS_SLOT_OF(r->word);
    if (!slot || slot > COVERS_SLOTS_MAX)
        return;
    struct covers_picture *p =
        covers_picture_place(pictures(), pictures_room, r->crc, r->adler,
                             r->pic_size);
    if (p && p->size && p->slot == slot)
    {
        p->slot |= PICTURE_MARK;
        *top = MAX(*top, slot);
    }
}

static void pictures_unmark(void)
{
    struct covers_picture *t = pictures();
    for (size_t i = 0; i < pictures_room; i++)
        t[i].slot &= ~PICTURE_MARK;
}

/* those marked, written by their slots, through slide_slot (its staging
   flushed), art_lock held: how many */
static int pictures_put(struct songs_out *o, uint32_t top, uint32_t *sum)
{
    struct covers_picture *t = pictures();
    struct song_picture *run = (struct song_picture *)slide_slot;
    int count = 0;
    songs_out_flush(o);
    /* the first 32 stretches with a picture, noted by the first one's pass:
       no pass for another without one */
    uint32_t stretches = 1;
    for (uint32_t first = 1, part = 0; first <= top;
         first += PICTURES_STRETCH, part++)
    {
        if (part < 32 && !(stretches & (1u << part)))
            continue;
        memset(run, 0, PICTURES_STRETCH * sizeof(*run));
        for (size_t i = 0; i < pictures_room; i++)
        {
            const uint32_t slot = t[i].slot & ~PICTURE_MARK;
            if (!t[i].size || !(t[i].slot & PICTURE_MARK) || slot < first)
                continue;
            if (slot - first >= PICTURES_STRETCH)
            {
                const uint32_t at = (slot - 1) / PICTURES_STRETCH;
                if (part == 0 && at < 32)
                    stretches |= 1u << at;
                continue;
            }
            if (!run[slot - first].slot)
                run[slot - first] = (struct song_picture){
                    slot, t[i].large, t[i].width, t[i].height, t[i].colour,
                    t[i].crc };
        }
        uint32_t n = 0;
        for (uint32_t k = 0; k < PICTURES_STRETCH; k++)
        {
            if (run[k].slot)
                run[n++] = run[k];
        }
        *sum = index_hash(run, n * sizeof(*run), *sum);
        if (o->ok && n)
            o->ok = write(o->fd, run, n * sizeof(*run))
                    == (ssize_t)(n * sizeof(*run));
        count += n;
    }
    return count;
}

/* The songs' records into out: the file's below the window, the window's,
   the file's above it, each one's picture marked; how many, and their sum */
static uint32_t songs_records_put(struct songs_out *out, int in,
                                  const struct songs_header *ih,
                                  uint32_t *sum, uint32_t *top)
{
    const uint32_t seen = (uint32_t)SONG_SEEN << COVERS_FLAGS_SHIFT;
    struct file_in fi;
    file_in_start(&fi, in, sizeof(*ih), in >= 0 ? ih->count : 0,
                  sizeof(struct song_record));
    const struct song_record *f = file_in_next(&fi);
    uint32_t n = 0;
    for (; f && f->path < mk.lo; f = file_in_next(&fi), n++)
    {
        songs_out_put(out, f, sizeof(*f), sum);
        picture_mark(f, top);
    }
    const struct song_record *r = song_records();
    for (int i = 0; i < songs_count; i++)
    {
        if (mk.decided && !(COVERS_FLAGS_OF(r[i].word) & SONG_SEEN))
        {
            mk.freed |= COVERS_SLOT_OF(r[i].word) != 0;
            continue;
        }
        struct song_record w = r[i];
        w.word &= ~seen;
        songs_out_put(out, &w, sizeof(w), sum);
        picture_mark(&w, top);
        n++;
    }
    for (; f; f = file_in_next(&fi))
    {
        if (in_window(f->path))
            continue;
        songs_out_put(out, f, sizeof(*f), sum);
        picture_mark(f, top);
        n++;
    }
    out->ok &= fi.ok;
    return n;
}

/* and their entries for the songs that play, in the same order */
static uint32_t songs_shown_put(struct songs_out *out, int in,
                                const struct songs_header *ih, uint32_t *sum)
{
    const uint32_t seen = (uint32_t)SONG_SEEN << COVERS_FLAGS_SHIFT;
    struct file_in fi;
    file_in_start(&fi, in, sizeof(*ih)
                           + (off_t)(in >= 0 ? ih->count : 0)
                             * sizeof(struct song_record),
                  in >= 0 ? ih->shown : 0, sizeof(struct covers_song_ram));
    const struct covers_song_ram *f = file_in_next(&fi);
    uint32_t n = 0;
    for (; f && f->path < mk.lo; f = file_in_next(&fi), n++)
        songs_out_put(out, f, sizeof(*f), sum);
    const struct song_record *r = song_records();
    for (int i = 0; i < songs_count; i++)
    {
        if ((mk.decided && !(COVERS_FLAGS_OF(r[i].word) & SONG_SEEN))
            || (!COVERS_SLOT_OF(r[i].word) && !COVERS_REASON_OF(r[i].word)))
            continue;
        const struct covers_song_ram e = { r[i].path, r[i].word & ~seen,
                                           r[i].check };
        songs_out_put(out, &e, sizeof(e), sum);
        n++;
    }
    for (; f; f = file_in_next(&fi))
    {
        if (in_window(f->path))
            continue;
        songs_out_put(out, f, sizeof(*f), sum);
        n++;
    }
    out->ok &= fi.ok;
    return n;
}

/* The songs' file, whole, of the file as the making last wrote it with the
   window's songs in place of its own of that stretch, those not seen gone
   once it's decided; and the pictures they all have in the pictures'
   table, which is left as it is. It goes with covers.dat as on disk. A
   reset before it takes its name leaves the file before. */
static bool songs_write(bool whole)
{
    struct songs_header ih;
    int in = -1;
    if (mk.songs_file)
    {
        in = open(COVERS_SONGS, O_RDONLY);
        if (in < 0 || !songs_header_read(in, &ih))
        {
            if (in >= 0)
                close(in);
            return false;
        }
    }
    struct songs_header h = { .magic = SONGS_MAGIC, .version = SONGS_VERSION,
                              .covers = work_disk_sum, .whole = whole,
                              .revision = whole ? SONGS_REVISION : 0 };
    const int fd = whole_file_open(COVERS_SONGS);
    if (fd < 0)
    {
        if (in >= 0)
            close(in);
        return false;
    }
    songs_sort();
    making_pin();
    lock_art();
    struct songs_out out = { fd, 0, write(fd, &h, sizeof(h)) == sizeof(h) };
    uint32_t top = 0;
    h.sum = h.shown_sum = 2166136261u;
    h.count = songs_records_put(&out, in, &ih, &h.sum, &top);
    h.shown = songs_shown_put(&out, in, &ih, &h.shown_sum);
    h.pictures = pictures_put(&out, top, &h.shown_sum);
    pictures_unmark();
    songs_out_flush(&out);
    mutex_unlock(&art_lock);
    making_unpin();
    if (in >= 0)
        close(in);
    const bool ok = whole_file_close(fd, COVERS_SONGS,
                                     out.ok && lseek(fd, 0, SEEK_SET) == 0
                                     && write(fd, &h, sizeof(h))
                                        == sizeof(h));
    if (ok)
    {
        mk.songs_file = true;
        mk.written = true;
        songs_changed = false;
    }
    return ok;
}

/* the songs' file said to go with covers.dat of this sum, whole or not,
   kept as it is otherwise; one written of none if there's none */
static bool songs_said(uint32_t covers, bool whole)
{
    struct songs_header h;
    const int fd = open(COVERS_SONGS, O_RDWR);
    bool ok = mk.songs_file && fd >= 0 && songs_header_read(fd, &h);
    if (ok)
    {
        h.covers = covers;
        h.whole = whole;
        h.revision = whole ? SONGS_REVISION : 0;
        h.making = 0;
        h.making_mtime = h.making_tries = 0;
        ok = lseek(fd, 0, SEEK_SET) == 0
             && write(fd, &h, sizeof(h)) == sizeof(h);
    }
    if (fd >= 0)
        close(fd);
    if (ok || mk.songs_file)
        return ok;
    /* none of the making's: the songs' of none, with the window empty */
    const bool window = mk.window;
    const int count = songs_count;
    mk.window = false;
    songs_count = 0;
    ok = songs_write(whole);
    mk.window = window;
    songs_count = count;
    return ok;
}

static int cmp_cover(const void *a, const void *b)
{
    uint64_t x = ((const struct cover_work *)a)->e.key;
    uint64_t y = ((const struct cover_work *)b)->e.key;
    return (x > y) - (x < y);
}

/* the round's entries by key, as the table on disk: work_find() then finds
   all of them by key */
static void work_sort(void)
{
    making_pin();
    qsort(work_entries(), work_count, sizeof(struct cover_work), cmp_cover);
    making_unpin();
    work_old = work_count;
}

/* covers.dat of the n entries the table loaded has, as the making takes
   them (cover_fix()), and the album given up among them: said cut short */
static bool covers_write_fixed(int n, bool give_up)
{
    struct covers_header h = { .magic = COVERS_MAGIC,
                               .version = COVERS_VERSION,
                               .commitid = COVERS_CUT_SHORT };
    const int fd = whole_file_open(COVERS_FILE);
    if (fd < 0)
    {
        work_disk_count = -1;
        return false;
    }
    lock_art();
    struct songs_out out = { fd, 0, write(fd, &h, sizeof(h)) == sizeof(h) };
    uint32_t sum = 2166136261u;
    const struct cover_entry up = { .key = work_prev, .stamp = work_prev_stamp,
                                    .width = COVER_GIVEN_UP,
                                    .colour = COVER_COLOUR_UNKNOWN };
    if (n)
        core_pin(covers_index.handle);
    const struct cover_entry *old = n ? core_get_data(covers_index.handle)
                                      : NULL;
    for (int i = 0; i < n || give_up; i++)
    {
        if (give_up && (i >= n || old[i].key >= work_prev))
        {
            songs_out_put(&out, &up, sizeof(up), &sum);
            h.count++;
            give_up = false;
            work_changed = true;
            /* its place for another */
            if (i < n && old[i].key == work_prev)
            {
                release_slot(old[i].slot);
                continue;
            }
        }
        if (i >= n)
            break;
        struct cover_entry e = old[i];
        cover_fix(&e);
        songs_out_put(&out, &e, sizeof(e), &sum);
        h.count++;
    }
    if (n)
        core_unpin(covers_index.handle);
    work_prev = 0;
    songs_out_flush(&out);
    mutex_unlock(&art_lock);
    const bool ok = whole_file_close(fd, COVERS_FILE,
                                     out.ok && lseek(fd, 0, SEEK_SET) == 0
                                     && write(fd, &h, sizeof(h))
                                        == sizeof(h));
    work_disk_count = ok ? (int)h.count : -1;
    if (ok)
    {
        work_disk_sum = h.count ? sum : 0;
        work_marked = true;
        mk.written = true;
        songs_said(work_disk_sum, false);
    }
    return ok;
}

/* covers.dat of the file as the making last wrote it with the round's
   entries in place of its own of that stretch, those not seen gone once
   it's done; then the songs' file said to go with it */
static bool covers_round_write(bool done, bool whole)
{
    struct covers_header ih;
    int in = -1;
    if (work_disk_count > 0)
    {
        in = open(COVERS_FILE, O_RDONLY);
        if (in < 0 || read(in, &ih, sizeof(ih)) != sizeof(ih)
            || ih.magic != COVERS_MAGIC || ih.version != COVERS_VERSION
            || ih.count != (uint32_t)work_disk_count)
        {
            if (in >= 0)
                close(in);
            return false;
        }
    }
    struct covers_header h = { .magic = COVERS_MAGIC,
                               .version = COVERS_VERSION,
                               .commitid = whole ? 0 : COVERS_CUT_SHORT };
    const int fd = whole_file_open(COVERS_FILE);
    if (fd < 0)
    {
        if (in >= 0)
            close(in);
        return false;
    }
    work_sort();
    making_pin();
    lock_art();
    struct songs_out out = { fd, 0, write(fd, &h, sizeof(h)) == sizeof(h) };
    uint32_t sum = 2166136261u;
    struct file_in fi;
    file_in_start(&fi, in, sizeof(ih), in >= 0 ? ih.count : 0,
                  sizeof(struct cover_entry));
    const struct cover_entry *f = file_in_next(&fi);
    for (; f && f->key < mk.from; f = file_in_next(&fi), h.count++)
        songs_out_put(&out, f, sizeof(*f), &sum);
    const struct cover_work *w = work_entries();
    for (int i = 0; i < work_count; i++)
    {
        if (done && !w[i].seen)
        {
            mk.freed |= w[i].e.slot != 0;
            continue;
        }
        songs_out_put(&out, &w[i].e, sizeof(w[i].e), &sum);
        h.count++;
    }
    /* the round's own of the file in place, but those of a round with none
       loaded, all gone once it's done */
    for (; f; f = file_in_next(&fi))
    {
        if (in_round(f->key) && mk.round_gone && done)
            mk.freed |= f->slot != 0;
        if (in_round(f->key) && (done || !mk.round_gone))
            continue;
        songs_out_put(&out, f, sizeof(*f), &sum);
        h.count++;
    }
    out.ok &= fi.ok;
    songs_out_flush(&out);
    mutex_unlock(&art_lock);
    making_unpin();
    if (in >= 0)
        close(in);
    /* a failed one leaves the file as last written, still the making's */
    if (!whole_file_close(fd, COVERS_FILE,
                          out.ok && lseek(fd, 0, SEEK_SET) == 0
                          && write(fd, &h, sizeof(h)) == sizeof(h)))
        return false;
    work_disk_count = h.count;
    work_disk_sum = h.count ? sum : 0;
    work_marked = !whole;
    work_changed = false;
    mk.written = true;
    if (done)
        mk.round_gone = 0;
    return songs_said(work_disk_sum, whole && mk.songs_ok);
}

/* The making so far, said cut short, while it goes on: the window's songs
   and the round's albums, neither those not seen yet taken for gone */
static void covers_save(void)
{
    if (mk.window && (songs_changed || !mk.songs_file))
        mk.songs_ok &= songs_write(false);
#ifdef ITUNESDB_FINDER_LARGE
    if (mk.window)
        finder_window_save();
#endif
    if (mk.round && work_changed)
        covers_round_write(false, false);
}

static void covers_progress(bool decoded)
{
    if (!making_on())
        return;
    covers_decoded += decoded;
    if (!covers_dirty || (covers_decoded < COVERS_SAVE_PICTURES
                          && TIME_BEFORE(current_tick,
                                         covers_saved_at + COVERS_SAVE_TICKS)))
        return;
    covers_save();
    covers_saved_at = current_tick;
    covers_decoded = 0;
    covers_dirty = false;
}

/* covers.dat said whole, or cut short, as it is otherwise */
static bool covers_said(bool whole)
{
    struct covers_header h;
    const int fd = open(COVERS_FILE, O_RDWR);
    bool ok = fd >= 0 && read(fd, &h, sizeof(h)) == sizeof(h)
              && h.magic == COVERS_MAGIC && h.version == COVERS_VERSION
              && work_disk_count >= 0 && h.count == (uint32_t)work_disk_count;
    if (ok && (h.commitid != (whole ? 0 : COVERS_CUT_SHORT) || h.making))
    {
        h.commitid = whole ? 0 : COVERS_CUT_SHORT;
        h.making = 0;
        h.making_stamp = h.making_tries = 0;
        ok = lseek(fd, 0, SEEK_SET) == 0
             && write(fd, &h, sizeof(h)) == sizeof(h);
    }
    if (fd >= 0)
        close(fd);
    if (ok)
        return true;
    /* none, or not the making's: one of no album */
    ok = write_covers(NULL, 0, whole);
    work_disk_count = ok ? 0 : -1;
    work_disk_sum = 0;
    mk.written |= ok;
    return ok;
}

void itunesdb_covers_later(void)
{
    covers_said_cut();
}

void itunesdb_covers_end(int how)
{
    waiting_free();
    if (!making_on())
        return;
    /* the computer's done with after every song was looked at, or for want
       of room, which they'd take; kept for the rest of one cut short */
    inbox_making_over(how != COVERS_CUT || covers_no_room);
    const bool whole = how != COVERS_CUT;
    /* the window and the round going on, the round done if every album was
       looked at; then both files said whole, or cut short, the songs' with
       covers.dat as it is then */
    if (mk.window)
        songs_window_end();
    bool covers_ok = true;
    if (mk.round)
    {
        bool unseen = false;
        for (int i = 0; i < work_old && !unseen; i++)
            unseen = !work_entries()[i].seen;
        const bool done = how == COVERS_WHOLE;
        if (work_changed || (done && (unseen || mk.round_gone)))
            covers_ok = covers_round_write(done, whole && mk.songs_ok);
        mk.round = false;
    }
    covers_ok = covers_ok && covers_said(whole && mk.songs_ok);
    /* a write that failed, as on a full disk: the table as last written,
       said cut short, made again at the next Updating Library */
    if (!covers_ok)
        covers_said_cut();
    const bool songs_saved = covers_ok && mk.songs_ok
                             && songs_said(work_disk_sum, whole);
    const bool written = mk.written;
    if (mk.no_place)
        health_note("covers: %d songs and albums with none, all %d slots "
                    "taken%s", mk.no_place, COVERS_SLOTS_MAX,
                    whole && mk.freed ? "; some let go of, for the next boot"
                                      : "");
    /* their slots as the next making begins with them, those let go of
       free then */
    if (whole && mk.no_place && mk.freed)
        covers_said_cut();
    making_free();
    /* before Finder's, which takes its table in memory again */
    itunesdb_scan_forget();
#ifdef ITUNESDB_FINDER_LARGE
    finder_work_end(how);
#endif
    if (whole && songs_saved)
        covers_images_made();
    /* the new tables in memory, for the tracks played from now on, and none
       of the copies of the covers before */
    if (written)
    {
        forget_index(&covers_index);
        covers_load();
        skin_forget_db_art();
#ifdef HAVE_TAGCACHE
        album_header_forget_cover();
        list_covers_forget();
#endif
    }
#ifdef HAVE_SYNCED_MENU_COVERS
    old_covers_end(how, songs_saved);
#endif
}

/* the large picture's place of the song's picture in our slot, 0 for none */
static uint32_t slot_large(uint32_t slot, struct song_picture *p)
{
    return songs_trusted && slot && slot <= COVERS_SLOTS_MAX
           && song_picture_of(slot, p) && p->large <= COVERS_LARGE_MAX
           ? p->large : 0;
}

/* The large picture of our slot, if its file has it and goes with the
   table: its record, with the frame's size it was made for */
static bool find_large_slot(uint32_t slot, int frame_w, int frame_h,
                            struct itunesdb_large_art *large)
{
    struct song_picture p;
    const uint32_t at = slot_large(slot, &p);
    if (!at)
        return false;
    int lw = COVER_LARGE_SIDE, lh = COVER_LARGE_SIDE;
    covers_fit(frame_w, frame_h, &lw, &lh);
    struct large_slot head;
    const off_t pos = (off_t)(at - 1) * COVER_LARGE_SLOT;
    const int fd = open(COVERS_LARGE, O_RDONLY);
    const bool ok = fd >= 0 && lseek(fd, pos, SEEK_SET) == pos
                    && read(fd, &head, sizeof(head)) == sizeof(head)
                    && head.magic == COVER_LARGE_MAGIC
                    && head.width == lw && head.height == lh
                    /* the song's picture's, as the table has its sum */
                    && head.crc == p.crc;
    if (fd >= 0)
        close(fd);
    if (!ok)
        return false;
    strmemccpy(large->path, COVERS_LARGE, sizeof(large->path));
    large->offset = pos + sizeof(head);
    large->pitch = lw;
    large->x = large->y = 0;
    large->width = lw;
    large->height = lh;
    large->turned = false;
#ifdef ITUNESDB_LARGE_REDUCED
    large->reduced = false;
#endif
    return true;
}

/* the slot of our cover at art, 0 for one of Finder's */
static uint32_t art_slot(const struct itunesdb_art *art)
{
    if (strcmp(art->path, COVERS_FRAMES) || art->offset % COVER_SLOT)
        return 0;
    return art->offset / COVER_SLOT + 1;
}

#ifdef ITUNESDB_FINDER_LARGE
/** The slideshow's pictures of the songs Finder has a cover of but no large
    frame the slideshow takes, on the iPod photo (itunesdb.h): each such
    song's record, by its path, in COVERS_FINDER; its picture in a place of
    COVERS_LARGE, which the songs' own pictures share. Made in the covers'
    making; read for the slideshow by itunesdb_find_large_of(), only while
    COVERS_FINDER goes with Finder's artwork as it is. **/
#define COVERS_FINDER   ROCKBOX_DIR "/covers_finder.dat"
#define FINDER_MAGIC    0x46434252 /* "RBCF" */
#define FINDER_VERSION  1
/* in the making, never in the file */
#define FINDER_SEEN     1   /* known, or made */
#define FINDER_OWN      2   /* the song has Finder's large frame now: its
                               record goes, as checked */
/* in the file too: no pane's picture, all of COVERS_LARGE's places taken.
   An older firmware takes it for a record of none. */
#define FINDER_NO_PLACE 4

struct finder_header {
    uint32_t magic;
    uint32_t version;
    uint32_t count;
    uint32_t sum;       /* of the records */
    /* finder_artwork_stamp() of the artwork every record was made or checked
       with: 0 for records not checked since it changed, which aren't shown
       until a making checks them by their frames' sums */
    uint32_t art;
    uint32_t whole;     /* 0 for a making cut short: the rest at the next */
};

struct finder_record {
    uint64_t path;      /* itunesdb_path_hash() */
    uint32_t mtime;     /* of the file, as the database has it; 0 to be made */
    uint32_t check;     /* covers_file_check() */
    uint32_t art;       /* Finder's frame of it: finder_art_stamp() */
    uint32_t frame_crc; /* of that frame's pixels */
    uint32_t pic_size, crc, adler; /* the song's own picture, 0 for none */
    uint16_t large;     /* its pane's picture in COVERS_LARGE, from 1; 0 for
                           none, as of a picture not Finder's cover */
    uint16_t flags;
};

/* in memory, of the songs with a pane's picture: sorted by path */
struct finder_ram {
    uint64_t path;
    uint32_t art, crc, adler, frame_crc;
    uint16_t large;
    uint16_t unused;
};

/* a picture of the making: by its bytes' sums and its Finder's frame, the
   place made of it or 0 for none */
struct finder_pic {
    uint32_t crc, adler, size, frame_crc;
    uint32_t large;
    bool used;
};

/* The making's part of Finder's songs, in the making's block
   (finder_layout()): the file's records by their paths' buckets, the bits of
   finder_own_load(), the pictures' table, and the window's records, those of
   the file in the window's stretch by path, then those put since. The file
   is the making's as it goes, every part of it but the window's as last
   written (finder_window_write()). */
static struct {
    bool on;            /* begun with the making */
    bool file;          /* COVERS_FINDER is the making's, to merge with */
    bool ok;            /* none of its writes failed */
    bool changed;       /* the window's, since it was written */
    /* Finder's artwork changed since the file was made: each record's frame
       is summed again before it's kept */
    bool art_changed;
    bool all_seen;      /* every record the windows kept was seen */
    bool large_left;    /* a large picture's place free as the making began */
    bool large_out;     /* none free as it began or found since */
    bool large_freed;   /* a record with a place gone, its place free at the
                           next making */
    uint32_t file_art;  /* the file's finder_header.art */
    uint32_t making_art; /* finder_artwork_stamp() as it began */
    int file_count;     /* the file's records as it began */
    int old, count;     /* the window's records */
    int pics_room, pics, pics_limit;
    int pics_planned;   /* pics_room as finder_work_prepare() planned it */
    /* a bit for each entry of the covers' index, set for a song whose frame
       itunesdb_find_large_art() gives, which needs no picture made; 0 bytes
       without Finder's large frames */
    int own_size;
    int no_place;       /* songs without the pane's picture for want of a
                           place */
} fw;
/* in the pictures' table, of a picture with none for want of a place */
#define FINDER_PIC_NO_PLACE 0xffffffffu
/* the least of the pictures' table, which is halved for a block that
   doesn't fit: a picture not in it is decoded again for each of its songs */
#define FINDER_PICS_MIN 1024
/* the last frame summed, by its stamp */
static uint32_t finder_sum_art, finder_sum_crc;
static bool finder_sum_known;

static struct index finder_index = { 0, 0, sizeof(struct finder_ram) };

/* Finder's frame: its file, place and size. One shown from the artwork set
   aside by its path in Artwork, where it was: the same file, moved. */
static uint32_t finder_art_stamp(const struct itunesdb_art *art)
{
    const char *path = art->path;
    char moved[sizeof(art->path)];
    const size_t aside_len = sizeof(SYNCED_COVERS_ASIDE_DIR) - 1;
    if (!strncmp(path, SYNCED_COVERS_ASIDE_DIR "/", aside_len + 1))
    {
        snprintf(moved, sizeof(moved), ARTWORK_DIR "%s", path + aside_len);
        path = moved;
    }
    uint32_t h = index_hash(path, strlen(path), 2166136261u);
    const uint32_t v[3] = { art->offset, (uint32_t)art->width,
                            (uint32_t)art->height };
    h = index_hash(v, sizeof(v), h);
    return h ? h : 1;
}

/* Finder's artwork as it is: the imported index's sum (art_sum(), the
   frames' places), and the size and time of ArtworkDB and of each ithmb file,
   which change when Finder writes a cover again in its place; 0 without
   artwork */
static uint32_t finder_artwork_stamp(void)
{
    const uint32_t art = art_sum();
    if (!art)
        return 0;
    uint32_t h = index_hash(&art, sizeof(art), 2166136261u);
    DIR *dir = opendir(ARTWORK_DIR);
    if (!dir)
        return h ? h : 1;
    struct dirent *e;
    while ((e = readdir(dir)) != NULL)
    {
        const char *name = (const char *)e->d_name;
        const size_t len = strlen(name);
        if (strcasecmp(name, "ArtworkDB")
            && (len < 6 || strcasecmp(name + len - 6, ".ithmb")))
            continue;
        const struct dirinfo info = dir_get_info(dir, e);
        const uint32_t v[2] = { (uint32_t)info.size, (uint32_t)info.mtime };
        h = index_hash(name, len, h);
        h = index_hash(v, sizeof(v), h);
    }
    closedir(dir);
    return h ? h : 1;
}

/* the sum of Finder's frame's pixels: false without the frame */
static bool finder_frame_crc(const struct itunesdb_art *art, uint32_t *crc)
{
    const uint32_t stamp = finder_art_stamp(art);
    if (finder_sum_known && finder_sum_art == stamp)
    {
        *crc = finder_sum_crc;
        return true;
    }
    lock_art();
    const fb_data *frame = get_frame(art);
    if (frame)
        *crc = covers_crc32(COVERS_CRC32_INIT, frame,
                            art->width * art->height * sizeof(fb_data));
    mutex_unlock(&art_lock);
    if (!frame)
        return false;
    finder_sum_art = stamp;
    finder_sum_crc = *crc;
    finder_sum_known = true;
    return true;
}

/* the file's header, if it's of this version and whole; false without */
static bool finder_header_read(int fd, struct finder_header *h)
{
    return read(fd, h, sizeof(*h)) == sizeof(*h) && h->magic == FINDER_MAGIC
           && h->version == FINDER_VERSION && h->count <= COUNT_MAX
           && ffilesize(fd) == (off_t)(sizeof(*h)
                                       + h->count * sizeof(struct finder_record));
}

/* not cut short, and made for Finder's artwork as it is, or said not
   checked since it changed (art 0: finder_said_whole(), or a making not of
   every song after it changed, COVERS_PARTLY), or of the artwork set aside
   for a sync with none in its place: a making with nothing to make isn't
   asked for at every boot */
static bool finder_whole(void)
{
    struct finder_header h;
    const int fd = open(COVERS_FINDER, O_RDONLY);
    bool whole = fd >= 0 && finder_header_read(fd, &h) && h.whole;
    if (fd >= 0)
        close(fd);
    if (whole && h.art)
    {
        const uint32_t stamp = finder_artwork_stamp();
        whole = h.art == stamp;
#ifdef HAVE_SYNCED_MENU_COVERS
        /* of the artwork set aside, with none in its place: nothing to make
           until a sync, or the artwork put back, changes the stamp */
        whole = whole || (!stamp && synced_covers_waiting());
#endif
    }
    return whole;
}

/* The songs with a pane's picture into memory, for the pane: with the
   covers, at boot and after a making; none unless every record goes with
   Finder's artwork as it is */
static void finder_load(void)
{
    forget_index(&finder_index);
    struct finder_header h;
    const int fd = open(COVERS_FINDER, O_RDONLY);
    if (fd < 0)
        return;
    if (!finder_header_read(fd, &h) || !h.art
        || h.art != finder_artwork_stamp() || !h.count)
    {
        close(fd);
        return;
    }
    /* a record at a time through a small buffer, those with a picture kept */
    int shown = 0;
    struct finder_record r[16];
    uint32_t sum = 2166136261u;
    for (uint32_t i = 0; i < h.count; )
    {
        const int n = MIN(16, (int)(h.count - i));
        if (read(fd, r, n * sizeof(r[0])) != (ssize_t)(n * sizeof(r[0])))
        {
            close(fd);
            return;
        }
        sum = index_hash(r, n * sizeof(r[0]), sum);
        for (int k = 0; k < n; k++)
            shown += r[k].large && r[k].large <= COVERS_LARGE_MAX;
        i += n;
    }
    const int handle = shown && sum == h.sum
        ? db_alloc(shown * sizeof(struct finder_ram)) : 0;
    if (handle <= 0 || lseek(fd, sizeof(h), SEEK_SET) != sizeof(h))
    {
        if (handle > 0)
            core_free(handle);
        close(fd);
        return;
    }
    core_pin(handle);
    struct finder_ram *e = core_get_data(handle);
    int at = 0;
    bool ok = true;
    for (uint32_t i = 0; ok && i < h.count; )
    {
        const int n = MIN(16, (int)(h.count - i));
        ok = read(fd, r, n * sizeof(r[0])) == (ssize_t)(n * sizeof(r[0]));
        for (int k = 0; ok && k < n; k++)
        {
            if (!r[k].large || r[k].large > COVERS_LARGE_MAX || at >= shown)
                continue;
            e[at].path = r[k].path;
            e[at].art = r[k].art;
            e[at].crc = r[k].crc;
            e[at].adler = r[k].adler;
            e[at].frame_crc = r[k].frame_crc;
            e[at].large = r[k].large;
            e[at].unused = 0;
            at++;
        }
        i += n;
    }
    core_unpin(handle);
    close(fd);
    if (!ok || at != shown)
    {
        core_free(handle);
        return;
    }
    finder_index.handle = handle;
    finder_index.count = shown;
}

static size_t finder_bytes(void)
{
    return finder_index.handle > 0
           ? finder_index.count * sizeof(struct finder_ram) : 0;
}

/* the pane's picture of Finder's song at path, whose cover is art: the
   record's, if the song still has that frame of Finder's, its pixels as they
   were (a cover written again in its place with the file's size and time as
   they were isn't seen by finder_artwork_stamp()), and the picture's place
   is still its picture's. Reads the disk, as the pane asks only while it
   spins: Finder's frame and the place's header. */
static bool finder_find_large(const char *path, const struct itunesdb_art *art,
                              struct itunesdb_large_art *large)
{
    struct finder_ram e;
    uint32_t frame_crc;
    /* read now, not a making's sum of it */
    finder_sum_known = false;
    if (!find_in_index(&finder_index, itunesdb_path_hash(path), &e)
        || e.art != finder_art_stamp(art)
        || !finder_frame_crc(art, &frame_crc) || frame_crc != e.frame_crc)
        return false;
    int lw = COVER_LARGE_SIDE, lh = COVER_LARGE_SIDE;
    covers_fit(art->width, art->height, &lw, &lh);
    struct large_slot head;
    const off_t pos = (off_t)(e.large - 1) * COVER_LARGE_SLOT;
    const int fd = open(COVERS_LARGE, O_RDONLY);
    const bool ok = fd >= 0 && lseek(fd, pos, SEEK_SET) == pos
                    && read(fd, &head, sizeof(head)) == sizeof(head)
                    && head.magic == COVER_LARGE_MAGIC
                    && head.width == lw && head.height == lh
                    && head.crc == e.crc && head.adler == e.adler;
    if (fd >= 0)
        close(fd);
    if (!ok)
        return false;
    strmemccpy(large->path, COVERS_LARGE, sizeof(large->path));
    large->offset = pos + sizeof(head);
    large->pitch = lw;
    large->x = large->y = 0;
    large->width = lw;
    large->height = lh;
    large->turned = false;
#ifdef ITUNESDB_LARGE_REDUCED
    large->reduced = false;
#endif
    return true;
}

static bool finder_has_large(const char *path, const struct itunesdb_art *art)
{
    struct finder_ram e;
    return find_in_index(&finder_index, itunesdb_path_hash(path), &e)
           && e.art == finder_art_stamp(art);
}

static uint32_t *finder_counts(void)
{
    return (uint32_t *)((char *)making_data() + mk.finder_counts_at);
}

static uint8_t *finder_own(void)
{
    return (uint8_t *)making_data() + mk.finder_own_at;
}

static struct finder_pic *finder_pics(void)
{
    return (struct finder_pic *)((char *)making_data() + mk.finder_pics_at);
}

static struct finder_record *finder_records(void)
{
    return (struct finder_record *)((char *)making_data() + mk.finder_at);
}

/* the Finder's parts of the making's block from at, for a window of songs_n:
   past their end */
static size_t finder_layout(size_t at, int songs_n)
{
    mk.finder_counts_at = at;
    at += ITUNESDB_COVERS_BUCKETS * sizeof(uint32_t);
    mk.finder_own_at = at;
    at += ALIGN_UP(fw.own_size, 8);
    mk.finder_pics_at = at;
    at += ALIGN_UP(fw.pics_room * sizeof(struct finder_pic), 8);
    mk.finder_at = at;
    return at + (size_t)songs_n * sizeof(struct finder_record);
}

/* the file's records of the bucket, for the windows' plan */
static uint32_t finder_bucket(int b)
{
    return fw.on ? finder_counts()[b] : 0;
}

/* the pictures' table halved for a block that doesn't fit: false at its
   least */
static bool finder_pics_smaller(void)
{
    if (fw.pics_room <= FINDER_PICS_MIN)
        return false;
    fw.pics_room = MAX(fw.pics_room / 2, FINDER_PICS_MIN);
    return true;
}

/* the pictures' table as planned again, for another block to try */
static void finder_pics_whole(void)
{
    fw.pics_room = fw.pics_planned;
}

/* A LARGE_FILE entry that itunesdb_find_large_art() gives, by its checks: of
   a frame as read_image() takes them, and its picture square if it is stored
   turned, as load() turns it in place */
static bool finder_entry_shown(const struct large_entry *e)
{
    return e->file && (!(e->file & ART_ASIDE) || art_aside_shown)
           && e->width >= 2 && e->height >= 2
           && LARGE_TAKEN(e->width, e->height)
           && e->x + e->width <= large_hdr.pitch
           && (e->width == e->height || !large_format_turned(large_hdr.format));
}

/* finder_own()'s bits, from LARGE_FILE's entries, which go with the index in
   memory (load_large()); a read that fails leaves the rest clear, their
   pictures made */
static void finder_own_load(void)
{
    if (!fw.own_size)
        return;
    making_pin();
    uint8_t *own = finder_own();
    memset(own, 0, fw.own_size);
    const int fd = open(LARGE_FILE, O_RDONLY);
    const off_t pos = sizeof(struct large_header);
    const uint32_t count = MIN(art_index.count, (uint32_t)fw.own_size * 8);
    if (fd >= 0 && lseek(fd, pos, SEEK_SET) == pos)
    {
        struct large_entry e[16];
        for (uint32_t i = 0; i < count; )
        {
            const int n = MIN(16, (int)(count - i));
            if (read(fd, e, n * sizeof(e[0])) != (ssize_t)(n * sizeof(e[0])))
                break;
            for (int k = 0; k < n; k++, i++)
            {
                if (finder_entry_shown(&e[k]))
                    own[i / 8] |= 1 << (i % 8);
            }
        }
    }
    if (fd >= 0)
        close(fd);
    making_unpin();
}

/* The song of that path hash has Finder's large frame that the pane takes
   first (itunesdb_find_large_of()): its entry's bit, by its place in the
   index as itunesdb_find_large_art() finds it */
static bool finder_own_large(uint64_t path)
{
    if (!fw.own_size || art_index.handle <= 0)
        return false;
    core_pin(art_index.handle);
    const struct art_entry *entries = core_get_data(art_index.handle);
    int lo = 0, hi = (int)art_index.count - 1, at = -1;
    while (lo <= hi && at < 0)
    {
        const int mid = (lo + hi) / 2;
        if (entries[mid].hash == path)
            at = mid;
        else if (entries[mid].hash < path)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    core_unpin(art_index.handle);
    return at >= 0 && at < fw.own_size * 8
           && (finder_own()[at / 8] & (1 << (at % 8)));
}

/* the picture's place in the table, by its sums and Finder's frame: its
   entry, or a free one to put it in; NULL with the table full */
static struct finder_pic *finder_pic_place(uint32_t crc, uint32_t adler,
                                           uint32_t size, uint32_t frame_crc)
{
    struct finder_pic *t = finder_pics();
    const uint32_t start = (crc ^ adler ^ frame_crc) % fw.pics_room;
    for (int n = 0; n < fw.pics_room; n++)
    {
        struct finder_pic *p = &t[(start + n) % fw.pics_room];
        if (!p->used || (p->crc == crc && p->adler == adler && p->size == size
                         && p->frame_crc == frame_crc))
            return p;
    }
    return NULL;
}

/* a picture and its place into the table, if it isn't there and the table
   has room: a fifth of it left free, for the looks that find none */
static void finder_pic_add(uint32_t crc, uint32_t adler, uint32_t size,
                           uint32_t frame_crc, uint32_t large)
{
    if (!size || fw.pics >= fw.pics_limit)
        return;
    struct finder_pic *p = finder_pic_place(crc, adler, size, frame_crc);
    if (p && !p->used)
    {
        *p = (struct finder_pic){ crc, adler, size, frame_crc, large, true };
        fw.pics++;
    }
}

static void finder_pic_note(const struct finder_record *r)
{
    finder_pic_add(r->crc, r->adler, r->pic_size, r->frame_crc,
                   r->flags & FINDER_NO_PLACE ? FINDER_PIC_NO_PLACE
                                              : r->large);
}

/* the record of path: those of the window in order, then those put since,
   TAIL_MERGED at most (tail_merge()) */
static int finder_find(uint64_t path)
{
    const struct finder_record *r = finder_records();
    int lo = 0, hi = fw.old - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (r[mid].path == path)
            return mid;
        if (r[mid].path < path)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    for (int i = fw.old; i < fw.count; i++)
    {
        if (r[i].path == path)
            return i;
    }
    return -1;
}

static bool finder_write(const struct finder_record *r, int n, uint32_t art,
                         bool whole);

/* Before the making's block is planned: the file's records, which the
   windows plan room for, and the rooms of the parts that don't go by the
   window */
static int finder_work_prepare(void)
{
    memset(&fw, 0, sizeof(fw));
    struct finder_header h;
    const int fd = open(COVERS_FINDER, O_RDONLY);
    const bool valid = fd >= 0 && finder_header_read(fd, &h);
    if (fd >= 0)
        close(fd);
    fw.file_count = valid ? (int)h.count : 0;
    fw.file_art = valid ? h.art : 0;
    const int covers = art_index.handle > 0 ? (int)art_index.count : 0;
    fw.own_size = itunesdb_has_large_art() ? (covers + 7) / 8 : 0;
    /* a picture for each of the songs, at most one for each place, a fifth
       of the table free */
    const int pics = MIN(fw.file_count + covers + 1,
                         (int)COVERS_LARGE_MAX + 1);
    fw.pics_room = fw.pics_planned = pics + pics / 4 + 1;
    return fw.file_count;
}

/* A record of the file that's made again: its place gone with COVERS_LARGE,
   past the bounds or past the file's end, or one the songs' pictures have,
   as after a reset in the making that took the places of a file before
   (only those are marked yet) */
static bool finder_record_bad(const struct finder_record *r, off_t large_end)
{
    const uint32_t l = r->large;
    const uint8_t *used = large_used();
    const bool songs = l && l <= COVERS_LARGE_MAX
                       && (used[l / 8] & (1 << (l % 8)));
    const bool past = l && l <= COVERS_LARGE_MAX
                      && (off_t)(l - 1) * COVER_LARGE_SLOT
                         + (off_t)sizeof(struct large_slot) > large_end;
    return l && (finder_large_gone || l > COVERS_LARGE_MAX || past || songs);
}

/* The file's records looked at once: their counts by bucket, and whether any
   is to be made again; false for one damaged */
static bool finder_scan(int fd, const struct finder_header *h,
                        off_t large_end, bool *fix)
{
    struct file_in in;
    uint32_t sum = 2166136261u;
    uint64_t last = 0;
    bool sorted = true;
    making_pin();
    file_in_start(&in, fd, sizeof(*h), h->count, sizeof(struct finder_record));
    const struct finder_record *r;
    while ((r = file_in_next(&in)) != NULL)
    {
        sum = index_hash(r, sizeof(*r), sum);
        sorted = sorted && r->path >= last;
        last = r->path;
        finder_counts()[BUCKET_OF(r->path)]++;
        *fix |= finder_record_bad(r, large_end);
    }
    making_unpin();
    return in.ok && !in.left && sum == h->sum && sorted;
}

/* The file again at once with the records to make again made so, said cut
   short: their places may be given out again in this making, and after a
   reset before its end the next one, trusting the songs' file then, would
   have taken the old records' as theirs again */
static bool finder_fix(int in, const struct finder_header *ih,
                       off_t large_end)
{
    struct finder_header h = { .magic = FINDER_MAGIC,
                               .version = FINDER_VERSION, .count = 0,
                               .art = ih->art, .whole = 0 };
    const int fd = whole_file_open(COVERS_FINDER);
    if (fd < 0)
        return false;
    making_pin();
    lock_art();
    struct songs_out out = { fd, 0, write(fd, &h, sizeof(h)) == sizeof(h) };
    uint32_t sum = 2166136261u;
    struct file_in fi;
    file_in_start(&fi, in, sizeof(*ih), ih->count, sizeof(struct finder_record));
    const struct finder_record *r;
    while ((r = file_in_next(&fi)) != NULL)
    {
        struct finder_record c = *r;
        if (finder_record_bad(&c, large_end))
        {
            c.large = 0;
            c.mtime = 0;
        }
        songs_out_put(&out, &c, sizeof(c), &sum);
        h.count++;
    }
    out.ok &= fi.ok;
    songs_out_flush(&out);
    mutex_unlock(&art_lock);
    making_unpin();
    h.sum = sum;
    return whole_file_close(fd, COVERS_FINDER,
                            out.ok && lseek(fd, 0, SEEK_SET) == 0
                            && write(fd, &h, sizeof(h)) == sizeof(h));
}

/* the large places the file's records have taken, none given to another in
   this making, as the songs' are not; several songs of one picture have
   one place */
static bool finder_mark(int fd, const struct finder_header *h)
{
    struct file_in in;
    uint8_t *used;
    making_pin();
    used = large_used();
    file_in_start(&in, fd, sizeof(*h), h->count, sizeof(struct finder_record));
    const struct finder_record *r;
    while ((r = file_in_next(&in)) != NULL)
    {
        if (r->large && r->large <= COVERS_LARGE_MAX)
            used[r->large / 8] |= 1 << (r->large % 8);
    }
    making_unpin();
    return in.ok && !in.left;
}

/* a large picture's place no picture has */
static bool large_left(void)
{
    const uint8_t *used = large_used();
    for (uint32_t l = 1; l <= COVERS_LARGE_MAX; l++)
    {
        if (!(used[l / 8] & (1 << (l % 8))))
            return true;
    }
    return false;
}

/* The making's part of Finder's songs, after the songs' file's places are
   taken: the file looked at, made again where it must be, its places taken.
   One damaged is none, all made again. */
static void finder_work_begin(void)
{
    fw.on = true;
    fw.ok = true;
    fw.all_seen = true;
    finder_sum_known = false;
    fw.making_art = finder_artwork_stamp();
    fw.art_changed = fw.file_art != fw.making_art;
    fw.pics_limit = fw.pics_room - fw.pics_room / 5;
    making_pin();
    memset(finder_counts(), 0, ITUNESDB_COVERS_BUCKETS * sizeof(uint32_t));
    memset(finder_pics(), 0, fw.pics_room * sizeof(struct finder_pic));
    making_unpin();
    finder_own_load();
    /* how far COVERS_LARGE goes */
    const int lfd = open(COVERS_LARGE, O_RDONLY);
    const off_t large_end = lfd >= 0 ? ffilesize(lfd) : 0;
    if (lfd >= 0)
        close(lfd);
    struct finder_header h;
    int fd = open(COVERS_FINDER, O_RDONLY);
    bool valid = fd >= 0 && finder_header_read(fd, &h);
    bool fix = false;
    if (valid && !finder_scan(fd, &h, large_end, &fix))
    {
        /* damaged: all made again */
        valid = false;
        making_pin();
        memset(finder_counts(), 0, ITUNESDB_COVERS_BUCKETS * sizeof(uint32_t));
        making_unpin();
    }
    if (valid && fix)
    {
        valid = finder_fix(fd, &h, large_end);
        close(fd);
        fd = open(COVERS_FINDER, O_RDONLY);
        valid = valid && fd >= 0 && finder_header_read(fd, &h);
    }
    if (valid)
        valid = finder_mark(fd, &h);
    if (fd >= 0)
        close(fd);
    /* else none, rather than the old ones, whose places may be given out */
    fw.file = valid || finder_write(NULL, 0, fw.file_art, false);
    if (!valid && !fw.file)
        remove(COVERS_FINDER);
    fw.large_left = large_left();
    fw.large_out = !fw.large_left;
}

/* The file's records of the window's stretch into it: false for a failed
   read, or more than the room, which the counts kept from */
static bool finder_window_load(void)
{
    fw.old = fw.count = 0;
    fw.changed = false;
    if (!fw.on || !fw.file)
        return true;
    struct finder_header h;
    const int fd = open(COVERS_FINDER, O_RDONLY);
    bool ok = fd >= 0 && finder_header_read(fd, &h);
    if (ok)
    {
        const uint32_t first = file_first_from(fd, sizeof(h), h.count,
                                               sizeof(struct finder_record),
                                               mk.lo);
        struct file_in in;
        making_pin();
        file_in_start(&in, fd, sizeof(h)
                               + (off_t)first * sizeof(struct finder_record),
                      h.count - MIN(first, h.count),
                      sizeof(struct finder_record));
        struct finder_record *w = finder_records();
        const struct finder_record *r;
        while (ok && (r = file_in_next(&in)) != NULL
               && (!mk.hi || r->path < mk.hi))
        {
            ok = fw.count < songs_room;
            if (ok)
            {
                w[fw.count] = *r;
                w[fw.count].flags &= FINDER_NO_PLACE;
                fw.count++;
            }
        }
        ok = ok && in.ok;
        making_unpin();
    }
    if (fd >= 0)
        close(fd);
    fw.old = fw.count;
    if (!ok)
        fw.ok = false;
    return ok;
}

/* Finder's artwork set aside for the next sync to make again, and none in
   its place: no song has its cover until then, which may be days. The
   records stay as they are, of the artwork set aside: put back, it shows
   them as before; a sync's new artwork has a making check them by their
   frames' places and sums (finder_whole()): one whose frame moved is made
   again, and that of a song with its own 1013 frame now is dropped. */
static bool finder_aside(void)
{
#ifdef HAVE_SYNCED_MENU_COVERS
    return !fw.making_art && synced_covers_waiting();
#else
    return false;
#endif
}

/* a window's record as the file keeps it: none of a song with Finder's own
   large frame now, nor, with drop, as every song of the window was looked
   at, one not seen, of a song gone or changed */
static bool finder_kept(const struct finder_record *r, bool drop)
{
    if (r->flags & FINDER_OWN)
        return false;
    return !drop || (r->flags & FINDER_SEEN) || finder_aside();
}

static int cmp_finder_record(const void *a, const void *b)
{
    const uint64_t x = ((const struct finder_record *)a)->path;
    const uint64_t y = ((const struct finder_record *)b)->path;
    return (x > y) - (x < y);
}

/* The window's records merged into the file, by path: those of the file
   below the window's stretch, the window's kept, those of the file above
   it. Said cut short until the making ends (finder_work_end()). */
static bool finder_window_write(bool drop)
{
    struct finder_header ih;
    int in = -1;
    if (fw.file)
    {
        in = open(COVERS_FINDER, O_RDONLY);
        if (in < 0 || !finder_header_read(in, &ih))
        {
            if (in >= 0)
                close(in);
            fw.ok = false;
            return false;
        }
    }
    struct finder_header h = { .magic = FINDER_MAGIC,
                               .version = FINDER_VERSION, .count = 0,
                               .art = fw.file_art, .whole = 0 };
    const int fd = whole_file_open(COVERS_FINDER);
    if (fd < 0)
    {
        if (in >= 0)
            close(in);
        fw.ok = false;
        return false;
    }
    making_pin();
    struct finder_record *w = finder_records();
    qsort(w, fw.count, sizeof(*w), cmp_finder_record);
    fw.old = fw.count;
    lock_art();
    struct songs_out out = { fd, 0, write(fd, &h, sizeof(h)) == sizeof(h) };
    uint32_t sum = 2166136261u;
    struct file_in fi;
    file_in_start(&fi, in, sizeof(ih), in >= 0 ? ih.count : 0,
                  sizeof(struct finder_record));
    const struct finder_record *f = file_in_next(&fi);
    for (; f && f->path < mk.lo; f = file_in_next(&fi), h.count++)
        songs_out_put(&out, f, sizeof(*f), &sum);
    for (int i = 0; i < fw.count; i++)
    {
        if (!finder_kept(&w[i], drop))
            continue;
        struct finder_record c = w[i];
        c.flags &= FINDER_NO_PLACE;
        songs_out_put(&out, &c, sizeof(c), &sum);
        h.count++;
    }
    for (; f; f = file_in_next(&fi))
    {
        if (in_window(f->path))
            continue;
        songs_out_put(&out, f, sizeof(*f), &sum);
        h.count++;
    }
    out.ok &= fi.ok;
    songs_out_flush(&out);
    mutex_unlock(&art_lock);
    making_unpin();
    if (in >= 0)
        close(in);
    h.sum = sum;
    const bool ok = whole_file_close(fd, COVERS_FINDER,
                                     out.ok && lseek(fd, 0, SEEK_SET) == 0
                                     && write(fd, &h, sizeof(h))
                                        == sizeof(h));
    if (ok)
    {
        fw.file = true;
        fw.changed = false;
    }
    else
        fw.ok = false;
    return ok;
}

/* the window as it is, none of it dropped, while the making goes on */
static void finder_window_save(void)
{
    if (fw.on && fw.changed)
        finder_window_write(false);
}

/* the window let go of, written if it changed or drops records; whether its
   records were all seen, for the art the file is said to be of */
static void finder_window_end(bool drop)
{
    if (!fw.on)
        return;
    bool due = fw.changed;
    const struct finder_record *w = finder_records();
    for (int i = 0; i < fw.count; i++)
    {
        const bool kept = finder_kept(&w[i], drop);
        due |= !kept;
        fw.large_freed |= !kept && w[i].large != 0;
        fw.all_seen &= !kept || (w[i].flags & FINDER_SEEN) != 0;
    }
    if (due)
        finder_window_write(drop);
    fw.old = fw.count = 0;
}

int itunesdb_finder_large_known(uint64_t path, uint32_t mtime,
                                const struct itunesdb_art *art)
{
    /* none to make without the making */
    if (!fw.on)
        return 1;
    const int i = finder_find(path);
    /* nor for a song with Finder's large frame that the pane takes, its 1013
       as the photo's description lists it: a picture made before Finder
       wrote that frame goes. Every other song is decided by its record:
       Finder may have that frame for some songs only, as those it wrote
       before the format was listed have none until it writes them again,
       and a frame that isn't square isn't taken (read_image()). */
    if (finder_own_large(path))
    {
        if (i >= 0)
            finder_records()[i].flags |= FINDER_OWN;
        return 1;
    }
    if (i < 0)
        return 0;
    struct finder_record *r = &finder_records()[i];
    if (!r->mtime || r->mtime != mtime || r->art != finder_art_stamp(art))
    {
        /* changed: no picture until it's made again, which a making cut
           short may leave for the next */
        if (r->large || r->mtime)
        {
            r->large = 0;
            r->mtime = 0;
            fw.changed = true;
        }
        return 0;
    }
    if (fw.art_changed)
    {
        /* Finder's artwork written again: the frame as it was made with */
        uint32_t crc;
        if (!finder_frame_crc(art, &crc) || crc != r->frame_crc)
        {
            r->large = 0;
            r->mtime = 0;
            fw.changed = true;
            return 0;
        }
    }
    /* none for want of a place: made again by a making that begins with one
       free */
    if ((r->flags & FINDER_NO_PLACE) && fw.large_left && !fw.large_out)
        return 0;
    r->flags |= FINDER_SEEN;
    fw.no_place += !!(r->flags & FINDER_NO_PLACE);
    finder_pic_note(r);
    return 1;
}

/* the song's record as given, with its frame's sum, its picture's place and
   whether it has none for want of one */
static bool finder_record_put(const struct itunesdb_finder_song *song,
                              const struct itunesdb_art *art,
                              uint32_t frame_crc, uint32_t large,
                              uint16_t flags)
{
    int i = finder_find(song->path);
    if (i < 0)
    {
        if (fw.count >= songs_room)
            return false;
        making_pin();
        fw.old = tail_merge(finder_records(), fw.old, fw.count, songs_room,
                            sizeof(struct finder_record), cmp_finder_record);
        making_unpin();
        i = fw.count++;
    }
    struct finder_record *r = &finder_records()[i];
    *r = (struct finder_record){
        .path = song->path, .mtime = song->mtime, .check = song->check,
        .art = finder_art_stamp(art), .frame_crc = frame_crc,
        .pic_size = song->pic_size, .crc = song->crc, .adler = song->adler,
        .large = large, .flags = FINDER_SEEN | flags };
    fw.changed = true;
    fw.no_place += !!(flags & FINDER_NO_PLACE);
    return true;
}

int itunesdb_finder_large_picture(const struct itunesdb_finder_song *song,
                                  const struct itunesdb_art *art)
{
    if (!fw.on || !making_on())
        return 0;
    uint32_t frame_crc = 0;
    /* a decode of it cut short twice, by a crash or a hang: none */
    if (songs_prev_given_up && song->path == songs_prev
        && song->mtime == songs_prev_mtime)
    {
        finder_frame_crc(art, &frame_crc);
        finder_record_put(song, art, frame_crc, 0, 0);
        return -1;
    }
    if (!song->pic_size || !finder_frame_crc(art, &frame_crc))
        return 0;
    const struct finder_pic *p = finder_pic_place(song->crc, song->adler,
                                                  song->pic_size, frame_crc);
    /* a picture not made yet, with no place left for it: none, not
       decoded, as for a picture with none already */
    const bool no_place = p && p->used ? p->large == FINDER_PIC_NO_PLACE
                                       : fw.large_out;
    if (no_place)
        return finder_record_put(song, art, frame_crc, 0, FINDER_NO_PLACE)
               ? 1 : 0;
    if (!p || !p->used)
        return 0;
    return finder_record_put(song, art, frame_crc, p->large, 0) ? 1 : 0;
}

/* The picture, w by h, shrunk to lw by lh into the place large of
   COVERS_LARGE, its header last; with art_lock held, for slide_slot. bm's
   pixels are changed. */
static bool finder_write_large(struct bitmap *bm, int lw, int lh,
                               uint32_t crc, uint32_t adler, uint32_t large)
{
    if (lw != bm->width || lh != bm->height)
    {
        cpu_boost(true);
        covers_area_scale((const fb_data *)bm->data, bm->width, bm->height,
                          (fb_data *)bm->data, lw, lh, (uint32_t *)slide_slot);
        cpu_boost(false);
    }
    const struct large_slot head = { COVER_LARGE_MAGIC, lw, lh, crc, adler };
    static const struct large_slot none;
    const off_t pos = (off_t)(large - 1) * COVER_LARGE_SLOT;
    const int fd = open(COVERS_LARGE, O_RDWR | O_CREAT, 0666);
    bool ok = fd >= 0 && write_slot(fd, pos, &none, sizeof(none))
              && write_slot(fd, pos + sizeof(head), bm->data,
                            lw * lh * sizeof(fb_data))
              && lseek(fd, pos, SEEK_SET) == pos
              && write(fd, &head, sizeof(head)) == sizeof(head);
    if (fd >= 0)
        ok = close(fd) == 0 && ok;
    return ok;
}

int itunesdb_finder_large_put(const struct itunesdb_finder_song *song,
                              const struct itunesdb_art *art,
                              struct bitmap *bm)
{
    if (!fw.on || !making_on())
        return 0;
    if (!work_marked)
        mark_making(0, 0);
    uint32_t frame_crc;
    uint32_t large = 0;
    int lw = COVER_LARGE_SIDE, lh = COVER_LARGE_SIDE;
    covers_fit(art->width, art->height, &lw, &lh);
    lock_art();
    const fb_data *frame = get_frame(art);
    bool same = false;
    if (frame)
    {
        frame_crc = covers_crc32(COVERS_CRC32_INIT, frame,
                                 art->width * art->height * sizeof(fb_data));
        /* Finder's cover: the picture as large as the pane takes it, and
           like Finder's frame of it */
        same = bm && song->pic_size && bm->width <= COVER_LARGE_SIDE
               && bm->height <= COVER_LARGE_SIDE && lw <= bm->width
               && lh <= bm->height
               && frames_agree((const fb_data *)bm->data, bm->width,
                               bm->height, frame, art->width, art->height);
    }
    if (!frame)
    {
        /* not put: tried again at the next making */
        mutex_unlock(&art_lock);
        return 0;
    }
    if (same)
    {
        large = free_large();
        /* no place left, COVERS_LARGE_MAX taken: none, noted, made again
           by a making that begins with one free */
        if (!large)
        {
            mutex_unlock(&art_lock);
            fw.large_out = true;
            finder_pic_add(song->crc, song->adler, song->pic_size, frame_crc,
                           FINDER_PIC_NO_PLACE);
            return finder_record_put(song, art, frame_crc, 0, FINDER_NO_PLACE)
                   ? 1 : 0;
        }
        if (!covers_room_at(0, large)
            || !finder_write_large(bm, lw, lh, song->crc, song->adler, large))
        {
            mutex_unlock(&art_lock);
            drop_large(large);
            return -1;
        }
    }
    mutex_unlock(&art_lock);
    finder_pic_add(song->crc, song->adler, song->pic_size, frame_crc, large);
    return finder_record_put(song, art, frame_crc, large, 0) ? 1 : 0;
}

/* the file, of n records */
static bool finder_write(const struct finder_record *r, int n, uint32_t art,
                         bool whole)
{
    struct finder_header h = { .magic = FINDER_MAGIC,
                               .version = FINDER_VERSION, .count = n,
                               .art = art, .whole = whole };
    h.sum = index_hash(r, n * sizeof(*r), 2166136261u);
    const int fd = whole_file_open(COVERS_FINDER);
    if (fd < 0)
        return false;
    const ssize_t size = n * sizeof(*r);
    const bool ok = write(fd, &h, sizeof(h)) == sizeof(h)
                    && (!n || write(fd, r, size) == size);
    return whole_file_close(fd, COVERS_FINDER, ok);
}

/* None made for this database (itunesdb_covers_skip()): the file said
   whole, its records kept, rather than a making at every boot. Of Finder's
   artwork as it is, they're shown as before; else not until a making checks
   them by their frames' sums (art 0), which decodes nothing for a frame
   unchanged. Without a file, or for one damaged or unreadable, an empty
   one. */
static void finder_said_whole(void)
{
    struct finder_header h;
    const uint32_t stamp = finder_artwork_stamp();
    const int fd = open(COVERS_FINDER, O_RDWR);
    const bool kept = fd >= 0 && finder_header_read(fd, &h);
    if (kept)
    {
        h.whole = 1;
        if (h.art != stamp)
            h.art = 0;
        if (lseek(fd, 0, SEEK_SET) == 0)
            write(fd, &h, sizeof(h));
    }
    if (fd >= 0)
        close(fd);
    if (!kept)
        finder_write(NULL, 0, stamp, true);
}

/* The file said of the artwork every record was checked with, and whole or
   cut short: the window's records were written as it ended. Records not
   seen after Finder's artwork changed weren't checked, nor those of windows
   not reached. */
static void finder_work_end(int how)
{
    if (!fw.on)
        return;
    fw.on = false;
    const bool checked = fw.all_seen && mk.next >= ITUNESDB_COVERS_BUCKETS;
    const uint32_t art = finder_aside() ? fw.file_art
                         : fw.art_changed && !checked ? 0 : fw.making_art;
    const bool whole = how != COVERS_CUT && fw.ok;
    struct finder_header h;
    const int fd = open(COVERS_FINDER, O_RDWR);
    const bool kept = fd >= 0 && finder_header_read(fd, &h);
    if (kept && (h.art != art || h.whole != (uint32_t)whole))
    {
        h.art = art;
        h.whole = whole;
        if (lseek(fd, 0, SEEK_SET) == 0)
            write(fd, &h, sizeof(h));
    }
    if (fd >= 0)
        close(fd);
    /* none to say it of, as after a write that failed at the start */
    if (!kept)
        finder_write(NULL, 0, art, whole);
    if (fw.no_place)
        health_note("covers: %d of Finder's songs without the pane's picture,"
                    " all %lu large places taken%s", fw.no_place,
                    (unsigned long)COVERS_LARGE_MAX,
                    whole && fw.large_freed ? "; some let go of, for the next"
                                              " boot" : "");
    /* their places as the next making begins with them, those let go of
       free then */
    if (whole && fw.no_place && fw.large_freed)
        covers_said_cut();
    finder_load();
}
#endif /* ITUNESDB_FINDER_LARGE */

bool itunesdb_find_large_of(const char *path, const struct itunesdb_art *art,
                            struct itunesdb_large_art *large)
{
    const uint32_t slot = art_slot(art);
#ifdef ITUNESDB_FINDER_LARGE
    /* Finder's, or the one made of its song's own picture */
    if (!slot)
        return itunesdb_find_large_art(path, large)
               || finder_find_large(path, art, large);
#endif
    return slot ? find_large_slot(slot, art->width, art->height, large)
                : itunesdb_find_large_art(path, large);
}

bool itunesdb_has_large_of(const char *path, const struct itunesdb_art *art)
{
    struct song_picture p;
    if (art_slot(art))
        return slot_large(art_slot(art), &p) != 0;
#ifdef ITUNESDB_FINDER_LARGE
    if (finder_has_large(path, art))
        return true;
#endif
    struct itunesdb_art finders;
    return itunesdb_has_large_art() && itunesdb_find_art(path, &finders)
           && finders.offset == art->offset && !strcmp(finders.path, art->path);
}
#else /* !ITUNESDB_HAVE_ART */
bool itunesdb_import_kept_art(void)
{
    return false;
}

static unsigned char *notes_room(size_t *size)
{
    (void)size;
    return NULL;
}

static void notes_room_done(void)
{
}
#endif /* ITUNESDB_HAVE_ART */

/* Songs Finder wrote again under another path, as it does a few hundred a
   week and all of them after the iPod is restored: by their dbid, which stays.
   The dbid and path hash of each song of the last sync are kept, sorted by
   dbid; one of this sync with that dbid and another path is noted in the
   moved list by its old path, for the playlists made on the iPod to keep it. */
#define IDS_FILE    ITUNESDB_IDS_FILE
#define IDS_MAGIC   ITUNESDB_IDS_MAGIC
struct id_track {       /* and with the track, to find its path */
    uint64_t dbid;
    uint64_t hash;
    uint32_t track;
};

static int cmp_id_track(const void *a, const void *b)
{
    return cmp_u64(&((const struct id_track *)a)->dbid,
                   &((const struct id_track *)b)->dbid);
}

#define KEY_DBID(e) ((e).dbid)
RADIX_SORT(sort_id_track, struct id_track, KEY_DBID, sort_yield)

static int cmp_moved(const void *a, const void *b)
{
    return cmp_u64(&((const struct itunesdb_moved *)a)->old_hash,
                   &((const struct itunesdb_moved *)b)->old_hash);
}

/* The moved list by old path, to be looked up in on the disk: written whole
   in its place, the unsorted one kept until then (FW_KEEP), as with the
   ids its songs can't be told again after this sync */
static void sort_moved_list(void)
{
    int fd = open(ITUNESDB_MOVED_LIST, O_RDONLY);
    if (fd < 0)
        return;
    const off_t size = ffilesize(fd);
    const int n = size / sizeof(struct itunesdb_moved);
    const int handle = n > 1 ? db_alloc(n * sizeof(struct itunesdb_moved)) : 0;
    if (handle <= 0)
    {
        close(fd);
        return;
    }
    core_pin(handle);
    struct itunesdb_moved *m = core_get_data(handle);
    const size_t bytes = n * sizeof(*m);
    const bool whole = read(fd, m, bytes) == (ssize_t)bytes;
    close(fd);
    if (whole)
    {
        qsort(m, n, sizeof(*m), cmp_moved);
        struct fw w;
        fw_open(&w, ITUNESDB_MOVED_LIST, FW_KEEP, NULL, 0);
        fw_put(&w, m, bytes);
        fw_close(&w, true);
    }
    core_unpin(handle);
    core_free(handle);
}

bool itunesdb_moved_to(uint64_t old_hash, char *path, size_t size)
{
    const int fd = open(ITUNESDB_MOVED_LIST, O_RDONLY);
    if (fd < 0)
        return false;
    struct itunesdb_moved m;
    int lo = 0, hi = ffilesize(fd) / sizeof(m) - 1;
    bool found = false;
    while (lo <= hi && !found)
    {
        const int mid = (lo + hi) / 2;
        if (lseek(fd, (off_t)mid * sizeof(m), SEEK_SET) < 0
            || read(fd, &m, sizeof(m)) != sizeof(m))
            break;
        if (m.old_hash == old_hash)
            found = true;
        else if (m.old_hash < old_hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    close(fd);
    if (found)
    {
        m.path[sizeof(m.path) - 1] = '\0';
        strmemccpy(path, m.path, size);
    }
    return found;
}

/* Where itunesdb_moved_to()'s probes find old_hash among count hashes in
   memory, each step bytes after the one before: the same lo, hi and mid,
   so the same entry of one there twice. -1 if they don't */
static int moved_probe(const char *first, size_t step, int count,
                       uint64_t old_hash)
{
    int lo = 0, hi = count - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        uint64_t hash;
        memcpy(&hash, first + (size_t)mid * step, sizeof(hash));
        if (hash == old_hash)
            return mid;
        if (hash < old_hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

/* Read whole in one go, where each itunesdb_moved_to() opens the list and
   reads a sector at each probe, about 12 of them for a few thousand songs
   moved: one playlist's cleaning took 25.7 s on the iPod Video, in a pass
   whose lines had 3149 the database hadn't (health.log, J84, 2026-12-11).
   The hashes alone are read a block at a time, through the room after
   them. */
#define MOVED_BLOCK 64 /* entries */

void itunesdb_moved_begin(struct itunesdb_moved_run *run, void *room,
                          size_t size)
{
    memset(run, 0, sizeof(*run));
    run->fd = -1;
    const int fd = open(ITUNESDB_MOVED_LIST, O_RDONLY);
    if (fd < 0)
    {
        /* none only where there's no list: any other failure leaves each
           lookup itunesdb_moved_to()'s own, which opens it again, as before,
           rather than one failure taking every move of the playlist */
        run->none = errno == ENOENT;
        return;
    }
    const size_t entry = sizeof(struct itunesdb_moved);
    const off_t bytes = ffilesize(fd);
    const long n = bytes >= 0 ? (long)(bytes / entry) : -1;
    if (n == 0)
    {
        /* none in it: no probe */
        close(fd);
        run->none = true;
        return;
    }
    char *start = room ? (char *)ALIGN_UP((uintptr_t)room, sizeof(uint64_t))
                       : NULL;
    size = start && (size_t)(start - (char *)room) < size
           ? size - (start - (char *)room) : 0;
    if (n > 0 && (size_t)n <= size / entry)
    {
        /* whole: one read */
        const ssize_t want = (ssize_t)(n * entry);
        if (read(fd, start, want) == want)
        {
            struct itunesdb_moved *m = (struct itunesdb_moved *)start;
            for (long i = 0; i < n; i++)
                m[i].path[sizeof(m[i].path) - 1] = '\0';
            run->list = m;
            run->count = n;
        }
        close(fd);
        return;
    }
    if (n > 0 && (size_t)n <= (size - MIN(size, MOVED_BLOCK * entry))
                              / sizeof(uint64_t))
    {
        /* the hashes, the list kept open for their paths */
        uint64_t *hashes = (uint64_t *)start;
        struct itunesdb_moved *block =
            (struct itunesdb_moved *)(start + n * sizeof(uint64_t));
        long at = 0;
        while (at < n)
        {
            const long k = MIN(n - at, MOVED_BLOCK);
            const ssize_t want = k * entry;
            if (read(fd, block, want) != want)
                break;
            for (long i = 0; i < k; i++)
                hashes[at + i] = block[i].old_hash;
            at += k;
        }
        if (at == n)
        {
            run->hashes = hashes;
            run->count = n;
            run->fd = fd;
            return;
        }
    }
    /* each from the disk */
    close(fd);
}

bool itunesdb_moved_find(struct itunesdb_moved_run *run, uint64_t old_hash,
                         char *path, size_t size)
{
    if (run->none)
        return false;
    const size_t entry = sizeof(struct itunesdb_moved);
    if (run->list)
    {
        const int at = moved_probe((const char *)&run->list[0].old_hash,
                                   entry, run->count, old_hash);
        if (at < 0)
            return false;
        strmemccpy(path, run->list[at].path, size);
        return true;
    }
    if (run->hashes)
    {
        const int at = moved_probe((const char *)run->hashes,
                                   sizeof(uint64_t), run->count, old_hash);
        struct itunesdb_moved m;
        if (at < 0 || lseek(run->fd, (off_t)at * entry, SEEK_SET) < 0
            || read(run->fd, &m, entry) != (ssize_t)entry)
            return false;
        m.path[sizeof(m.path) - 1] = '\0';
        strmemccpy(path, m.path, size);
        return true;
    }
    return itunesdb_moved_to(old_hash, path, size);
}

void itunesdb_moved_end(struct itunesdb_moved_run *run)
{
    if (run->fd >= 0)
        close(run->fd);
    memset(run, 0, sizeof(*run));
    run->fd = -1;
}

int itunesdb_same_song(uint64_t hash)
{
    if (meta.songs_handle <= 0)
        return -1;
    const uint64_t *h = core_get_data(meta.songs_handle);
    if (known_hash(h + meta.songs_same, meta.songs_other, hash))
        return 0;
    return known_hash(h, meta.songs_same, hash) ? 1 : -1;
}

/* the paths of the last sync's songs, as note_moved_songs() reads them, by
   whether each still has the same song: the same from the front of room for
   capacity, the others from its back, until same_songs_end() */
static int same_songs_capacity;

static void same_songs_begin(uint32_t capacity)
{
    if (meta.songs_handle > 0)
        core_free(meta.songs_handle);
    meta.songs_handle = meta.songs_same = meta.songs_other = 0;
    same_songs_capacity = 0;
    if (capacity == 0 || capacity > 2 * COUNT_MAX)
        return;
    meta.songs_handle = db_alloc(capacity * sizeof(uint64_t));
    if (meta.songs_handle <= 0)
    {
        meta.songs_handle = 0;
        return;
    }
    core_pin(meta.songs_handle);
    same_songs_capacity = capacity;
}

static void same_songs_note(uint64_t hash, bool same)
{
    if (meta.songs_handle <= 0
        || meta.songs_same + meta.songs_other >= same_songs_capacity)
        return;
    uint64_t *h = core_get_data(meta.songs_handle);
    if (same)
        h[meta.songs_same++] = hash;
    else
        h[same_songs_capacity - ++meta.songs_other] = hash;
}

/* the two sorted, the others right after the same, the room given back; or
   none, if the last sync's weren't all read */
static void same_songs_end(bool whole)
{
    if (meta.songs_handle <= 0)
        return;
    if (!whole)
    {
        core_unpin(meta.songs_handle);
        core_free(meta.songs_handle);
        meta.songs_handle = meta.songs_same = meta.songs_other = 0;
        return;
    }
    uint64_t *h = core_get_data(meta.songs_handle);
    memmove(h + meta.songs_same, h + same_songs_capacity - meta.songs_other,
            meta.songs_other * sizeof(*h));
    sort_u64(h, meta.songs_same);
    sort_u64(h + meta.songs_same, meta.songs_other);
    core_unpin(meta.songs_handle);
    core_shrink(meta.songs_handle, h,
                MAX(meta.songs_same + meta.songs_other, 1) * sizeof(*h));
}

static void note_moved_songs(void)
{
    const int n = db.count;
    if (n <= 0)
        return;
    /* with a block behind them for the last sync's, if there's room */
    size_t block = READ_BLOCK;
    int handle = db_alloc_spare(n * sizeof(struct id_track) + block);
    if (handle <= 0)
    {
        block = 0;
        handle = db_alloc(n * sizeof(struct id_track));
    }
    if (handle <= 0)
        return;
    core_pin(handle);
    struct id_track *ids = core_get_data(handle);
    int count = 0;
    for (int pass = 0; pass < 2; pass++)
    {
        count = 0;
        for (int i = 0; i < n; i++)
        {
            if (db.tracks[i].dbid && db.tracks[i].path)
            {
                ids[count].dbid = db.tracks[i].dbid;
                ids[count].hash = db.tracks[i].st.hash;
                ids[count].track = i;
                count++;
            }
        }
        /* in linear time; a dbid twice, by qsort() from the tracks' order,
           as before, whose order of the two the walk below goes by */
        if (pass == 0)
        {
            sort_id_track(ids, count);
            if (sort_id_track_distinct(ids, count))
                break;
        }
        else
            qsort_yielding(ids, count, sizeof(*ids), cmp_id_track);
    }

    /* the last sync's, a block at a time: of the same dbid and another hash,
       moved */
    struct itunesdb_moved moved[16];
    int n_moved = 0, moved_fd = -1;
    bool changed = true, any_moved = false;
    int fd = open(IDS_FILE, O_RDONLY);
    uint32_t head[2];
    if (fd >= 0 && read(fd, head, sizeof(head)) == sizeof(head)
        && head[0] == IDS_MAGIC)
    {
        changed = head[1] != (uint32_t)count;
        same_songs_begin(head[1]);
        struct itunesdb_id_pair small[64];
        struct itunesdb_id_pair *old =
            block ? (struct itunesdb_id_pair *)(ids + n) : small;
        const size_t old_size = block ? block : sizeof(small);
        int at = 0;
        ssize_t got;
        uint32_t pairs = 0;
        while ((got = read(fd, old, old_size)) > 0)
        {
            const int k = got / sizeof(*old);
            pairs += k;
            for (int j = 0; j < k; j++)
            {
                while (at < count && ids[at].dbid < old[j].dbid)
                {
                    changed = true; /* one new */
                    at++;
                }
                if (at >= count || ids[at].dbid != old[j].dbid)
                {
                    changed = true; /* gone: its path has another or none */
                    same_songs_note(old[j].hash, false);
                    continue;
                }
                same_songs_note(old[j].hash, ids[at].hash == old[j].hash);
                if (ids[at].hash == old[j].hash)
                    continue;
                changed = true;
                /* a path longer than a record holds isn't noted: cut, it
                   would be another */
                const char *now = db.pool + db.tracks[ids[at].track].path;
                if (strlen(now) >= sizeof(moved[n_moved].path))
                    continue;
                moved[n_moved].old_hash = old[j].hash;
                strmemccpy(moved[n_moved].path, now, sizeof(moved[n_moved].path));
                if (++n_moved == (int)ARRAYLEN(moved))
                {
                    if (moved_fd < 0)
                        moved_fd = open(ITUNESDB_MOVED_LIST,
                                        O_WRONLY | O_CREAT | O_APPEND, 0666);
                    if (moved_fd >= 0)
                        write(moved_fd, moved, sizeof(moved));
                    any_moved = true;
                    n_moved = 0;
                }
            }
            yield();
        }
        same_songs_end(got == 0 && pairs == head[1]);
    }
    if (fd >= 0)
        close(fd);
    if (n_moved)
    {
        if (moved_fd < 0)
            moved_fd = open(ITUNESDB_MOVED_LIST, O_WRONLY | O_CREAT | O_APPEND, 0666);
        if (moved_fd >= 0)
            write(moved_fd, moved, n_moved * sizeof(*moved));
        any_moved = true;
    }
    if (moved_fd >= 0)
        close(moved_fd);
    if (any_moved)
        sort_moved_list();
    /* kept over a cut: the songs a sync moves are found by it, which the
       next sync's can't tell again */
    if (changed && out_open(IDS_FILE, FW_KEEP))
    {
        head[0] = IDS_MAGIC;
        head[1] = count;
        fw_put(&out, head, sizeof(head));
        for (int i = 0; i < count; i++)
        {
            const struct itunesdb_id_pair pair = { ids[i].dbid, ids[i].hash };
            fw_put(&out, &pair, sizeof(pair));
        }
        fw_close(&out, true);
    }
    core_unpin(handle);
    core_free(handle);
}

/* Whether a "<file>.new" a cut left may take the name. Only the marks' save
   of an older firmware wrote a .new of its own, in place, which a cut may
   have left short; every other's is fw_close()'s, whole. */
static bool kept_new_whole(const char *new)
{
    if (strcasecmp(new, FLAGS_FILE ".new"))
        return true;
    struct flags_header hdr;
    const int fd = open(new, O_RDONLY);
    if (fd < 0)
        return false;
    const bool whole = read(fd, &hdr, sizeof(hdr)) == sizeof(hdr)
        && hdr.magic == FLAGS_MAGIC && hdr.count <= COUNT_MAX
        && ffilesize(fd) == (off_t)(sizeof(hdr)
                                    + hdr.count * sizeof(struct flags_entry));
    close(fd);
    return whole;
}

void itunesdb_files_boot(void)
{
    static const char *const kept[] = {
        STATE_FILE, PENDING_FILE, UNSENT_FILE, FLAGS_FILE, NOTES_FILE,
        IDS_FILE, ITUNESDB_MOVED_LIST, OTG_FILE
    };
    fw_recover_files(ROCKBOX_DIR, kept, ARRAYLEN(kept), kept_new_whole);
    lp_files_boot();
}

/* itunesdb_covers_short() */
static bool covers_short;

int itunesdb_import_tracks(bool synced, bool (*room)(void),
                           volatile int *done, volatile int *total)
{
    /* a sync may have changed the name */
    device_name_read = false;

    int count = 0;
    read_done = done;
    read_total = total;
    import_room = room;
    import_thread = thread_self();
    memory_short = false;
    if (synced)
    {
        otg_cleanup();
        metadata_begin();
    }
    else
        itunesdb_forget_metadata();
    /* the pass made again over the same iTunesDB (itunesdb_pass_due()) has
       nothing new from the Mac: no place of its to take over the iPod's.
       One without a sync over an iTunesDB whose sync is still to be taken
       in, as Rebuild Synced Covers' then, takes them as that sync's would:
       its import after keeps them, and would see no bookmark moved */
    flags_import_begin(itunesdb_changed());
#ifdef ITUNESDB_HAVE_ART
    /* the old covers point into ithmb files Finder has rewritten; their
       slides are kept where they are the same */
    uint32_t old_slides_count;
    int old_slides_handle = read_old_slides(&old_slides_count);
    struct art_sum old_art;
    art_file_sum(&old_art);
    art_kept = false;
    kept_commitid = tagcache_get_commitid();
    bool art_placed = false;
    forget_art();
    /* with artwork there, or set aside, an index of no version until the
       new one is in place: cut short, the next boot's import makes it
       (itunesdb_load_tracks()), also when nothing else is left to make */
    if (file_exists(ARTWORKDB_FILE)
#ifdef HAVE_SYNCED_MENU_COVERS
        || synced_covers_aside()
#endif
        )
        itunesdb_art_due();
    else
        remove(ART_FILE);
    remove(LARGE_FILE);
#endif
    sort_fields_begin();
    notes_begin();
    uint32_t stamp_size, stamp_mtime;
    copyrights_writing = db_stamp(&stamp_size, &stamp_mtime);
    if (copyrights_writing)
        album_copyright_finder_begin(stamp_size, stamp_mtime);
    bool loaded = db_load();
    /* What it would write is left as it was, for the next import: the
       iTunesDB stays new to the state (itunesdb_changed()) */
    const bool read_short = !loaded && memory_short;
    /* its songs not counted yet when the read's cache found none */
    if (read_short && db.capacity > 0)
        health_note("import: iTunesDB not read, no memory for its %d songs;"
                    " its files left for the next import", db.capacity);
    else if (read_short)
        health_note("import: iTunesDB not read, no memory to read it; its"
                    " files left for the next import");
    copyrights_writing = false;
    sort_fields_end(loaded);
    notes_end(loaded);
    /* the songs with one, by their hashes; of the iTunesDB read, as the
       file's stamp says: one read whole alone, or a song left out would
       seem to have none */
    if (loaded && db.complete && stamp_size == db_size
        && stamp_mtime == db_mtime)
    {
        for (int i = 0; i < db.count; i++)
        {
            const struct track *t = &db.tracks[db.by_hash[i]];
            if (t->copyright && t->st.hash)
                album_copyright_finder_song(t->st.hash, t->copyright);
        }
        album_copyright_finder_end(true);
    }
    else
        album_copyright_finder_end(false);
    /* not over a file that couldn't be read: it still knows the tracks this
       import couldn't tell changed, and an import with the database in
       memory compares them all anyway */
    if (loaded && synced && meta.digesting
        && (!meta.tags_unread || meta.compare_all))
        write_tags_pending();
    else if (synced)
        remove(TAGS_PENDING);
    sync_songs_changed = synced ? songs_compare(loaded) : "no sync read";
    if (!synced)
        sync_songs_summed = false;
    metadata_end();
    bool art_short = false;
    if (loaded)
    {
        count = db.count;
        write_flags();
        write_gains();
        if (synced)
        {
            write_playlists(playlists_list, playlists_end, false);
            pool_trim();
            write_pending();
            /* only from all of iTunesDB: a song missing would seem gone */
            if (db.complete)
                note_moved_songs();
        }
#ifdef ITUNESDB_HAVE_ART
        /* last, as it reads ArtworkDB through the same cache */
        art_placed = write_art_index(old_slides_handle, old_slides_count,
                                     &old_art, &art_short);
#endif
    }
    /* none of an iTunesDB that is gone or can't be read */
    else if (!read_short)
        remove(GAINS_FILE);
    /* Short of memory, the index of the covers there stays due, its slides
       kept, for the next import to make (itunesdb_load_tracks()). So it does
       with no memory for the index itself after a sync's import given all
       there was, for one without the sync's tables for its scan; not after
       any other, which would only try again at every boot. */
#ifdef ITUNESDB_HAVE_ART
    const bool art_due = read_short || (art_short && synced && room);
    if (old_slides_handle > 0)
        core_free(old_slides_handle);
    /* no index of this artwork: none due either */
    if (!art_placed && !art_due)
    {
#ifdef HAVE_TAGCACHE
        list_covers_forget();
#endif
        remove(ART_FILE);
    }
#endif
    /* no iTunesDB: no flags, as before. One that couldn't be read leaves
       the old ones, with the marks made on the iPod, for the next try */
    if (!loaded && !itunesdb_exists())
    {
        remove(FLAGS_FILE);
#ifdef ITUNESDB_HAVE_ART
        /* nor songs waiting for Finder's covers */
        remove(COVERS_WAITING);
#endif
    }
    flags_import_end();
    db_unload();
    import_room = NULL;
    covers_short = art_short && synced && room;
    itunesdb_load_tracks();
    read_done = read_total = NULL;
    return count;
}

bool itunesdb_covers_short(void)
{
    return covers_short;
}

struct playlists_failed {
    uint32_t size, mtime;   /* of iTunesDB, as db_stamp() has them */
};

bool itunesdb_playlists_due(void)
{
    uint32_t size, mtime;
    if (!db_stamp(&size, &mtime))
        return false;
    /* not over this iTunesDB again if its playlists couldn't be read: asked
       first, as what follows may read the playlists' folder */
    struct playlists_failed failed;
    int fd = open(PLAYLISTS_FAILED, O_RDONLY);
    if (fd >= 0)
    {
        const bool this_one =
            read(fd, &failed, sizeof(failed)) == sizeof(failed)
            && failed.size == size && failed.mtime == mtime;
        close(fd);
        if (this_one)
            return false;
    }
    fd = open(PLAYLISTS_FILE, O_RDONLY);
    if (fd < 0)
    {
        /* lost, as by a cut as it was written again (FW_CACHE), with files
           of ours left: made again, rather than gone by their marks alone
           until the next sync */
        char dir[MAX_PATH];
        playlist_dir(dir, sizeof(dir));
        return own_file_in(dir, strlen(dir), 0);
    }
    char line[16];
    const bool due = read_line(fd, line, sizeof(line)) <= 0
                     || strncmp(line, "version ", 8)
                     || strtoul(line + 8, NULL, 10) < PLAYLISTS_VERSION;
    close(fd);
    return due;
}

/* tries of the pass with no memory for iTunesDB's songs, a quarter of a
   second apart: the boot's menus hold all that's free only while
   tagtree_init() reads them */
#define PLAYLISTS_TRIES 5

void itunesdb_import_playlists(bool (*room)(void), volatile int *done,
                               volatile int *total)
{
    read_done = done;
    read_total = total;
    /* the songs read for their paths: none of their notes go to a file,
       which notes_end() of an import before may have left ok but closed */
    notes_out.ok = false;
    bool readable;
    for (int tries = 1; ; tries++)
    {
        memory_short = false;
        /* the database's memory once that moment is past */
        import_room = tries == PLAYLISTS_TRIES ? room : NULL;
        import_thread = thread_self();
        readable = db_load() && write_playlists(playlists_list, playlists_end,
                                                true);
        db_unload();
        import_room = NULL;
        if (!memory_short || tries == PLAYLISTS_TRIES)
            break;
        sleep(HZ / 4);
    }
    read_done = read_total = NULL;
    /* as it would be the next time: noted, and left for the next sync, also
       when the songs found no memory at any try. A list that couldn't be
       written, as with the disk full, is tried again at the next boot, and so
       are the playlists with no room for the old list or the folders */
    struct playlists_failed failed;
    if (!readable && db_stamp(&failed.size, &failed.mtime))
    {
        whole_file_write(PLAYLISTS_FAILED, &failed, sizeof(failed));
    }
}

bool itunesdb_load_tracks(void)
{
    struct flags_header hdr = { 0 };
    uint32_t size, mtime;
#ifdef ITUNESDB_HAVE_ART
    /* the covers of songs outside Finder's folder, whatever iTunesDB is */
    covers_load();
#endif
    load_index(&flags_index, FLAGS_FILE, &hdr, sizeof(hdr),
               FLAGS_MAGIC, FLAGS_VERSION);
    /* version 4's, without the compilations' album artists, or 3's, without
       the compilations: its flags and marks meanwhile, until the import it
       has at once writes this version's. Not saved: the mark of one changed
       is taken by the import from memory */
    bool flags_old = false;
    for (int v = FLAGS_VERSION_4;
         flags_index.handle <= 0 && v >= FLAGS_VERSION_3; v--)
    {
        load_index(&flags_index, FLAGS_FILE, &hdr, sizeof(hdr),
                   FLAGS_MAGIC, v);
        flags_old = flags_index.handle > 0;
    }
    if (flags_index.handle > 0)
        flags_hdr = hdr;
    /* what an older firmware didn't note */
    if (flags_old || !itunesdb_gains_ready())
        return false;
#ifdef ITUNESDB_HAVE_ART
    load_index(&art_index, ART_FILE, &index_hdr, sizeof(index_hdr),
               ART_MAGIC, ART_VERSION);
    load_slides_index();
    load_colours();
#ifdef HAVE_SYNCED_MENU_COVERS
    aside_load();
#endif
    /* an index of artwork that is gone, as set aside and the import after
       it cut: the import now, which has none then */
    if (itunesdb_art_orphaned())
        return false;
    /* the larger frames go with this index or not at all; an index without
       their file, as one an older firmware made: the import once more */
    if (art_index.handle > 0 && !load_large())
        return false;
    /* an index of covers of an older version: made again with the flags,
       once, as it isn't there or is of this one after */
    if (art_index.handle <= 0)
    {
        struct art_header old = { 0 };
        int fd = open(ART_FILE, O_RDONLY);
        if (fd >= 0)
        {
            read(fd, &old, 2 * sizeof(uint32_t));
            close(fd);
        }
        if (old.magic == ART_MAGIC && old.version != ART_VERSION)
            return false;
    }
#endif
    /* and the Sort fields, which the covers don't wait for */
    if (!itunesdb_sort_ready())
        return false;
    /* and the notes of podcasts, audiobooks and songs (NOTES_VERSION) */
    if (!itunesdb_notes_ready())
        return false;
    if (flags_index.handle > 0 || !db_stamp(&size, &mtime))
        return true;
    /* none with flags, from this iTunesDB? */
    return hdr.magic == FLAGS_MAGIC && hdr.version == FLAGS_VERSION
           && hdr.db_size == size && hdr.db_mtime == mtime;
}
