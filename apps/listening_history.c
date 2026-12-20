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
/* Listening History's log of plays (listening_history.h has the format).

   A play's record is made as it ends, from what the scrobbler measured
   (scrobbler.c), and waits in a small slot, open, until the database has
   counted it or not (history_counted(), right after on the same thread);
   it goes to the memory at the next of the history's events. A stop that
   leaves a track in the middle holds its record: the next track tells
   whether it is the rest (CUT, and CONTINUED on the rest) or other music
   (SKIPPED); USB, a power-off or a sleep before that write it as CUT, and
   keep where it stopped for the rest, over a power-off in CUT_FILE. */

#include <stdio.h>
#include <string.h>
#include <time.h>
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "dir.h"
#include "rbpaths.h"
#include "audio.h"
#include "core_alloc.h"
#include "timefuncs.h"
#include "settings.h"
#include "playlist.h"
#include "ata_idle_notify.h"
#include "itunesdb.h"
#include "health_log.h"
#include "listening_history.h"
#include "history_build.h"
#include "debug.h"

#define RECORD_SIZE     16
#define HEAD_SIZE       16
/* about 17 hours of music between two flushes, which come at each spin-up
   of the disk for the music itself */
#define HISTORY_RECORDS 256
/* the records, then the year of each, from BASE_YEAR */
#define HISTORY_ALLOC   (HISTORY_RECORDS * (RECORD_SIZE + 1))
#define YEARS(buf)      ((buf) + HISTORY_RECORDS * RECORD_SIZE)
#define BASE_YEAR       2000
/* a play heard less than this that the database didn't count isn't logged,
   as Next pressed through a list */
#define HEARD_MIN_MS    500

/* Where a play a stop cut short stopped, for its rest after a power-off:
   u32 "RWHC", u32 place (ms), u64 key, u32 start, u32 0. One longer, or
   with its last u32 set, is of a later format: left alone. */
#define CUT_FILE        HISTORY_DIR "/cut.dat"
#define CUT_MAGIC       0x43485752 /* "RWHC" */
#define CUT_SIZE        24

/* A later format of a plays file takes a new name (history_cache.h): one
   met with a higher version, or a longer head (a rollback), is left alone,
   never appended to */
static const uint8_t plays_head[HEAD_SIZE] = {
    'R', 'W', 'H', 'P', 1, 0, HEAD_SIZE, 0, /* magic, version, head size */
    0, 0, 0, 0, 0, 0, 0, 0                  /* count and crc: 0 */
};

/* The records' memory, core_alloc()ed with the setting on and the music
   stopped, 0 without; pinned while used, as it may move. Its handle is set
   under log_mtx and given back under flush_mtx too, which every write to
   the files holds: nothing frees it under a write. */
static int log_handle;
static size_t log_used;             /* records waiting, from its start */
static unsigned long log_dropped;   /* not kept for want of room since the
                                       last flush */
static struct mutex log_mtx;        /* the memory, play, pend and cut */
static struct mutex flush_mtx;      /* one writer of the files at a time */
static bool mutexes_ready;
static bool cut_read;               /* CUT_FILE read, once a boot */
static bool deferred;               /* switched on as music played, or the
                                       memory refused: taken as music next
                                       starts */
static bool taking;                 /* core_alloc() for it under way */
static bool write_failed;           /* health.log told, once a boot */
static bool later_told;             /* of a later plays file: the same */
static bool cut_later;              /* CUT_FILE of a later format */
static uint8_t last_year;           /* the clock's last year since boot,
                                       from BASE_YEAR; 0 none */

/* The play under way: logged if the setting was on and the memory there as
   it began, and the setting not switched off before it ends */
static struct {
    bool logging;
    uint32_t start;
    uint8_t year;
    uint8_t flags;                  /* SHUFFLE, CONTINUED */
} play;

/* The play that ended, before its record goes to the memory */
enum { PEND_NONE, PEND_OPEN, PEND_HELD };
static struct {
    int state;
    uint64_t key;
    uint32_t start;
    unsigned long heard;            /* ms */
    unsigned long place;            /* ms: where it stopped */
    uint8_t year;
    uint8_t flags;
} pend;

/* A play written as CUT, which the next track may be the rest of: by key,
   0 for none. gen counts its changes, for a write of CUT_FILE to tell
   whether it wrote the latest. */
static struct {
    uint64_t key;
    unsigned long place;
    uint32_t start;
    unsigned int gen;
    bool dirty;                     /* CUT_FILE is behind it */
    bool on_disk;                   /* CUT_FILE holds one */
} cut;

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = v;
    p[1] = v >> 8;
}

static void put_le32(uint8_t *p, uint32_t v)
{
    put_le16(p, v);
    put_le16(p + 2, v >> 16);
}

static uint32_t get_le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Local seconds since 2000-01-01 by the clock's fields, as the iPod keeps
   the local time without its zone; 0 when the clock is unset, by the
   scrobbler's rule: not valid, or before this firmware was built. Its year
   in *year, from BASE_YEAR: with the clock unset, the last one it gave
   since boot, else the firmware's. */
static uint32_t history_time(uint8_t *year)
{
    static const uint16_t before[12] = {
        0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334
    };
    struct tm *tm = get_time();
    if (!valid_time(tm) || tm->tm_year + 1900 < YEAR)
    {
        *year = last_year ? last_year : YEAR - BASE_YEAR;
        return 0;
    }
    const int y = tm->tm_year + 1900 - BASE_YEAR; /* 0 to 99: valid_time() */
    const bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    uint32_t days = y * 365 + (y + 3) / 4 - (y + 99) / 100 + (y + 399) / 400
                    + before[tm->tm_mon] + (leap && tm->tm_mon > 1)
                    + tm->tm_mday - 1;
    last_year = *year = y;
    return ((days * 24 + tm->tm_hour) * 60 + tm->tm_min) * 60 + tm->tm_sec;
}

uint32_t history_now(int *year)
{
    uint8_t y;
    uint32_t t = history_time(&y);
    *year = BASE_YEAR + y;
    return t;
}

static void history_idle(void);

/* pend's record to the memory, and pend empty: true if kept, false for a
   play too short to log or no room, which is counted. Under log_mtx. */
static bool commit(void)
{
    if (pend.state == PEND_NONE)
        return false;
    pend.state = PEND_NONE;
    if (log_handle <= 0
        || (!(pend.flags & HISTORY_COUNTED) && pend.heard < HEARD_MIN_MS))
        return false;
    if (log_used >= HISTORY_RECORDS)
    {
        /* the oldest kept: the file then has no gap but at its end */
        log_dropped++;
        return false;
    }
    uint8_t *const buf = core_get_data_pinned(log_handle);
    uint8_t *const r = buf + log_used * RECORD_SIZE;
    const unsigned long heard = (pend.heard + 500) / 1000;
    put_le32(r, (uint32_t)pend.key);
    put_le32(r + 4, (uint32_t)(pend.key >> 32));
    put_le32(r + 8, pend.start);
    put_le16(r + 12, MIN(heard, 0xffff));
    r[14] = pend.flags;
    r[15] = 0;
    YEARS(buf)[log_used] = pend.year;
    core_put_data_pinned(buf);
    log_used++;
    /* at the disk's next idle: it spins then anyway, for the music too, and
       nothing wakes it */
    register_storage_idle_func(history_idle);
    return true;
}

/* the play under way as cut's, for its rest: by commit()'s result, which
   kept its record, or by its own CONTINUED, which an earlier CUT has */
static void cut_from_pend(bool kept)
{
    cut.key = kept || (pend.flags & HISTORY_CONTINUED) ? pend.key : 0;
    cut.place = pend.place;
    cut.start = pend.start;
    cut.gen++;
    cut.dirty = cut.key || cut.on_disk;
}

void history_begin(void)
{
    if (!mutexes_ready)
        return;
    uint8_t year;
    const uint32_t start = history_time(&year);
    const uint8_t flags =
        playlist_shuffle_order(global_settings.playlist_shuffle) != SHUFFLE_OFF
        ? HISTORY_SHUFFLE : 0;
    mutex_lock(&log_mtx);
    play.logging = log_handle > 0 && global_settings.listening_history;
    play.start = start;
    play.year = year;
    play.flags = flags;
    mutex_unlock(&log_mtx);
}

/* The rest of a play goes on: by the scrobbler's rule, with the clock set
   as it began and now. The place it stopped at is the floor of what counts
   as heard, Rewind on Resume's replay left out; CONTINUED only after a CUT
   kept, its own or one before it. */
bool history_track_change(const struct mp3entry *id3, unsigned long *floor)
{
    if (!mutexes_ready)
        return false;
    bool goes_on = false, continued = false;
    mutex_lock(&log_mtx);
    if (pend.state == PEND_HELD)
    {
        /* the stop's play: its rest begins, or other music */
        goes_on = pend.start && play.start
                  && scrobbler_goes_on(pend.key, pend.place, pend.start, id3,
                                       play.start);
        const bool after_cut = pend.flags & HISTORY_CONTINUED;
        *floor = pend.place;
        pend.flags |= goes_on ? HISTORY_CUT : HISTORY_SKIPPED;
        continued = (commit() || after_cut) && goes_on;
    }
    else
    {
        commit();
        if (cut.key)
        {
            /* the first track after a CUT written is its rest, or never */
            goes_on = cut.start && play.start
                      && scrobbler_goes_on(cut.key, cut.place, cut.start, id3,
                                           play.start);
            continued = goes_on;
            *floor = cut.place;
            cut.key = 0;
            cut.gen++;
            cut.dirty = cut.on_disk;
        }
    }
    if (continued)
        play.flags |= HISTORY_CONTINUED;
    mutex_unlock(&log_mtx);
    return goes_on;
}

void history_track_finish(const struct mp3entry *id3, unsigned int flags,
                          unsigned long heard, bool stopped)
{
    if (!mutexes_ready)
        return;
    mutex_lock(&log_mtx);
    /* a stop's play that no track change has told the rest of: left */
    if (pend.state == PEND_HELD)
        pend.flags |= HISTORY_SKIPPED;
    commit();
    if (play.logging && id3 && global_settings.listening_history)
    {
        pend.state = stopped ? PEND_HELD : PEND_OPEN;
        pend.key = itunesdb_path_hash(id3->path);
        pend.start = play.start;
        pend.year = play.year;
        pend.heard = heard;
        pend.place = id3->elapsed;
        pend.flags = play.flags;
        if (flags & TEF_AUTO_SKIP)
            pend.flags |= HISTORY_ENDED;
        else if (!(flags & TEF_REWIND) && !stopped)
            pend.flags |= HISTORY_SKIPPED;
    }
    play.logging = false;
    mutex_unlock(&log_mtx);
}

void history_counted(const struct mp3entry *id3)
{
    if (!mutexes_ready || !id3)
        return;
    mutex_lock(&log_mtx);
    if (pend.state != PEND_NONE && pend.key == itunesdb_path_hash(id3->path))
        pend.flags |= HISTORY_COUNTED;
    mutex_unlock(&log_mtx);
}

void history_stopped(void)
{
    if (!mutexes_ready)
        return;
    mutex_lock(&log_mtx);
    if (pend.state == PEND_OPEN)
        commit();
    mutex_unlock(&log_mtx);
}

/* A play opened paused, as a resume is, begins as it first sounds */
void history_sounds(void)
{
    if (!mutexes_ready)
        return;
    uint8_t year;
    const uint32_t start = history_time(&year);
    mutex_lock(&log_mtx);
    if (play.logging)
    {
        play.start = start;
        play.year = year;
    }
    mutex_unlock(&log_mtx);
}

enum { PLAYS_FAILED, PLAYS_WRITTEN, PLAYS_LATER };

/* a plays file's first 8 bytes: of a later format */
static bool plays_later(const uint8_t *h)
{
    const unsigned version = h[4] | h[5] << 8, head = h[6] | h[7] << 8;
    return !memcmp(h, plays_head, 4)
           && (version > 1 || (version == 1 && head > HEAD_SIZE));
}

/* Records to the end of plays-<year>.dat: a new file gets its head, one
   with a head cut short a new head, and a record cut short, by a reset or
   a full disk, is cut off first. What fails is taken back. One of a later
   format is left alone: PLAYS_LATER. */
static int append_plays(int year, const uint8_t *recs, size_t n)
{
    char path[MAX_PATH];
    snprintf(path, sizeof(path), HISTORY_DIR "/plays-%d.dat", year);
    int fd = open(path, O_RDWR|O_CREAT, 0666);
    if (fd < 0)
    {
        mkdir(HISTORY_DIR);
        fd = open(path, O_RDWR|O_CREAT, 0666);
        if (fd < 0)
            return PLAYS_FAILED;
    }
    const off_t size = lseek(fd, 0, SEEK_END);
    bool ok = size >= 0;
    off_t end = 0;
    if (ok)
    {
        /* magic, version and head size; a damaged head is written again,
           the records after it kept */
        uint8_t head[8];
        const bool got = size >= 8 && lseek(fd, 0, SEEK_SET) == 0
                         && read(fd, head, 8) == 8;
        if (got && plays_later(head))
        {
            close(fd);
            return PLAYS_LATER;
        }
        const bool head_ok = got && size >= HEAD_SIZE
                             && !memcmp(head, plays_head, 8);
        if (size >= HEAD_SIZE)
            end = HEAD_SIZE + (size - HEAD_SIZE) / RECORD_SIZE * RECORD_SIZE;
        if (end != size)
            ok = ftruncate(fd, end) == 0;
        if (ok && !head_ok)
        {
            ok = lseek(fd, 0, SEEK_SET) == 0
                 && write(fd, plays_head, HEAD_SIZE) == HEAD_SIZE;
            if (ok)
                end = MAX(end, HEAD_SIZE);
        }
        const ssize_t len = n * RECORD_SIZE;
        ok = ok && lseek(fd, end, SEEK_SET) == end
             && write(fd, recs, len) == len;
        if (!ok)
            ftruncate(fd, end);
    }
    return close(fd) == 0 && ok ? PLAYS_WRITTEN : PLAYS_FAILED;
}

/* the records, each to its year's file, in order: how many were written,
   or dropped for a file of a later format, up to the first that wasn't */
static size_t write_plays(const uint8_t *buf, size_t n)
{
    size_t done = 0;
    while (done < n)
    {
        const uint8_t year = YEARS(buf)[done];
        size_t run = 1;
        while (done + run < n && YEARS(buf)[done + run] == year)
            run++;
        const int r = append_plays(BASE_YEAR + year,
                                   buf + done * RECORD_SIZE, run);
        if (r == PLAYS_FAILED)
            break;
        if (r == PLAYS_LATER && !later_told)
        {
            later_told = true;
            health_note("Listening History: plays-%d.dat of a later format, "
                        "left alone: its plays not logged", BASE_YEAR + year);
        }
        done += run;
    }
    return done;
}

/* CUT_FILE as cut was when taken, c; removed for none. One of a later
   format is left alone, as if written. */
static bool write_cut(const uint8_t *c, bool none)
{
    if (cut_later)
        return true;
    if (none)
        return remove(CUT_FILE) == 0 || !file_exists(CUT_FILE);
    const int fd = open(CUT_FILE, O_WRONLY|O_CREAT|O_TRUNC, 0666);
    if (fd < 0)
        return false;
    const bool ok = write(fd, c, CUT_SIZE) == CUT_SIZE;
    return close(fd) == 0 && ok;
}

/* with the setting off, the memory goes once nothing waits in it. Under
   both mutexes; nothing here yields. */
static void free_if_off(void)
{
    if (!global_settings.listening_history && log_handle > 0 && !log_used
        && pend.state == PEND_NONE)
    {
        log_handle = core_free(log_handle);
        DEBUGF("history: memory given back\n");
    }
}

/* What waits to the disk. A hand-over (USB, power-off, sleep) writes the
   play that just ended too, once the music has stopped: the database has
   counted it by then. */
static void write_records(bool hand_over)
{
    if (!mutexes_ready)
        return;
    mutex_lock(&flush_mtx);
    mutex_lock(&log_mtx);
    if (hand_over && pend.state != PEND_NONE && !audio_status())
    {
        if (pend.state == PEND_HELD)
        {
            pend.flags |= HISTORY_CUT;
            cut_from_pend(commit());
        }
        else
            commit();
    }
    const size_t n = log_used;
    /* pinned through the writes, which yield: records added meanwhile come
       after these, which stay where they are */
    uint8_t *const buf = log_handle > 0 && n ? core_get_data_pinned(log_handle)
                                             : NULL;
    const unsigned long dropped = log_dropped;
    log_dropped = 0;
    uint8_t c[CUT_SIZE];
    const bool cut_due = cut.dirty;
    const bool cut_none = !cut.key;
    const unsigned int cut_gen = cut.gen;
    put_le32(c, CUT_MAGIC);
    put_le32(c + 4, cut.place);
    put_le32(c + 8, (uint32_t)cut.key);
    put_le32(c + 12, (uint32_t)(cut.key >> 32));
    put_le32(c + 16, cut.start);
    put_le32(c + 20, 0);
    mutex_unlock(&log_mtx);

    const size_t written = buf ? write_plays(buf, n) : 0;
    const bool cut_written = cut_due && write_cut(c, cut_none);
    DEBUGF("history: %d of %d records written%s\n", (int)written, (int)n,
           cut_due ? (cut_written ? ", cut" : ", cut not written") : "");

    mutex_lock(&log_mtx);
    if (buf)
    {
        memmove(buf, buf + written * RECORD_SIZE,
                (log_used - written) * RECORD_SIZE);
        memmove(YEARS(buf), YEARS(buf) + written, log_used - written);
        log_used -= written;
        core_put_data_pinned(buf);
    }
    if (cut_written && cut.gen == cut_gen)
    {
        cut.dirty = false;
        cut.on_disk = !cut_none;
    }
    if (written < n && !write_failed)
    {
        write_failed = true;
        health_note("Listening History: %d plays not written, kept in memory",
                    (int)(n - written));
    }
    if (dropped)
        health_note("Listening History: %lu plays not logged, the memory full",
                    dropped);
    free_if_off();
    mutex_unlock(&log_mtx);
    mutex_unlock(&flush_mtx);
}

/* At the disk's idle, as it would sleep, playing or not */
static void history_idle(void)
{
    write_records(false);
}

void history_flush(void)
{
    write_records(true);
}

/* CUT_FILE into cut, with the music stopped, once a boot; the file stays
   until cut changes, and is written or removed then at the next flush */
static void read_cut(void)
{
    cut_read = true;
    const int fd = open(CUT_FILE, O_RDONLY);
    if (fd < 0)
        return;
    uint8_t c[CUT_SIZE + 1];
    const ssize_t got = read(fd, c, CUT_SIZE + 1);
    close(fd);
    if (got >= 4 && get_le32(c) == CUT_MAGIC
        && (got > CUT_SIZE || (got == CUT_SIZE && get_le32(c + 20))))
    {
        cut_later = true;
        health_note("Listening History: cut.dat of a later format, "
                    "left alone");
        return;
    }
    const bool ok = got == CUT_SIZE && get_le32(c) == CUT_MAGIC;
    mutex_lock(&log_mtx);
    cut.on_disk = true;
    if (ok && !cut.key)
    {
        cut.key = get_le32(c + 8) | (uint64_t)get_le32(c + 12) << 32;
        cut.place = get_le32(c + 4);
        cut.start = get_le32(c + 16);
        cut.gen++;
    }
    else if (!ok)
        cut.dirty = true;
    mutex_unlock(&log_mtx);
    DEBUGF("history: %s read: %s\n", CUT_FILE, ok ? "yes" : "no");
}

static void init_mutexes(void)
{
    if (!mutexes_ready)
    {
        mutex_init(&log_mtx);
        mutex_init(&flush_mtx);
        mutexes_ready = true;
    }
}

void history_apply(bool on)
{
    init_mutexes();
    if (on)
    {
        /* not under music, which the audio buffer giving way would stop */
        if (audio_status())
        {
            deferred = log_handle <= 0;
            return;
        }
        if (log_handle > 0)
            deferred = false;
        else if (!taking)
        {
            /* core_alloc() yields as the audio buffer gives way: a start or
               a switch on another thread meanwhile takes no second, and one
               switched off is undone here. Refused, as while a database
               commit holds the memory, the next start from stopped tries
               again. */
            taking = true;
            const int handle = core_alloc(HISTORY_ALLOC);
            mutex_lock(&flush_mtx);
            mutex_lock(&log_mtx);
            log_handle = MAX(handle, 0);
            free_if_off();
            mutex_unlock(&log_mtx);
            mutex_unlock(&flush_mtx);
            deferred = handle <= 0 && global_settings.listening_history;
            taking = false;
            DEBUGF("history: %d bytes of memory %s\n", HISTORY_ALLOC,
                   handle > 0 ? "taken" : "refused");
        }
        if (!cut_read)
            read_cut();
        return;
    }
    /* Off: the play under way isn't logged, should it be switched on again
       before it ends; a play a stop left in the middle is CUT, its rest not
       to be logged; what waits goes at the disk's next idle, which then
       gives the memory back, at once without any */
    deferred = false;
    mutex_lock(&flush_mtx);
    mutex_lock(&log_mtx);
    play.logging = false;
    if (pend.state == PEND_HELD)
    {
        pend.flags |= HISTORY_CUT;
        commit();
    }
    if (cut.key)
    {
        cut.key = 0;
        cut.gen++;
        cut.dirty = cut.on_disk;
    }
    free_if_off();
    mutex_unlock(&log_mtx);
    mutex_unlock(&flush_mtx);
}

/* On the thread that starts the music, before it does: the stop's other
   points run on the audio thread, or the storage thread's, where the audio
   buffer giving way would drop a start queued meanwhile (playback.c's
   shrink_callback()); here nothing is queued yet, nothing plays to stop */
void history_start(void)
{
    if (deferred && global_settings.listening_history && !audio_status())
        history_apply(true);
}

void history_clear(void)
{
    init_mutexes();
    /* a report being made writes to the folder: stopped first, and waited
       for until it has; one still asked for ends unmade as it begins */
    history_build_cancel();
    while (history_build_busy())
        sleep(HZ / 10);
    mutex_lock(&flush_mtx);
    mutex_lock(&log_mtx);
    log_used = 0;
    log_dropped = 0;
    pend.state = PEND_NONE;
    play.logging = false;
    cut.key = 0;
    cut.gen++;
    cut.dirty = false;
    cut.on_disk = false;
    cut_later = false;
    free_if_off();
    mutex_unlock(&log_mtx);
    /* every file of the folder, CUT_FILE too */
    DIR *dir = opendir(HISTORY_DIR);
    if (dir)
    {
        char path[MAX_PATH];
        struct dirent *e;
        while ((e = readdir(dir)))
        {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
                continue;
            if (snprintf(path, sizeof(path), HISTORY_DIR "/%s", e->d_name)
                < (int)sizeof(path))
                remove(path);
        }
        closedir(dir);
    }
    mutex_unlock(&flush_mtx);
    DEBUGF("history: cleared\n");
}
