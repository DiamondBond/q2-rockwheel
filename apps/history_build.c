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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "dir.h"
#include "crc32.h"
#include "settings.h"
#include "audio.h"
#include "playback.h"
#include "metadata.h"
#include "metadata_parsers.h"
#include "tagcache.h"
#include "itunesdb.h"
#include "health_log.h"
#include "listening_history.h"
#include "history_build.h"
#include "history_cache.h"
#include "history_int.h"

#ifdef HAVE_LISTENING_HISTORY

/* The build's memory, the database's own (allocate_tempbuf()): taken from
   the bottom up, given back to a mark */
static uint8_t *arena;
static size_t arena_size, arena_used, arena_top, arena_peak;
bool hb_short;

static void arena_init(void *buf, size_t size)
{
    uintptr_t a = ((uintptr_t)buf + 7) & ~(uintptr_t)7;
    arena = (uint8_t *)a;
    arena_size = size > a - (uintptr_t)buf
                 ? (size - (a - (uintptr_t)buf)) & ~(size_t)7 : 0;
    arena_used = arena_peak = 0;
    arena_top = arena_size;
    hb_short = false;
}

static void arena_peak_note(void)
{
    const size_t used = arena_used + (arena_size - arena_top);
    if (used > arena_peak)
        arena_peak = used;
}

void *hb_take(size_t size)
{
    size = (size + 7) & ~(size_t)7;
    if (size > arena_top - arena_used)
    {
        hb_short = true;
        return NULL;
    }
    void *p = arena + arena_used;
    arena_used += size;
    arena_peak_note();
    return p;
}

size_t hb_mark(void)
{
    return arena_used;
}

size_t hb_free(void)
{
    return arena_top - arena_used;
}

void hb_release(size_t mark)
{
    arena_used = mark;
}

void *hb_take_top(size_t size)
{
    size = (size + 7) & ~(size_t)7;
    if (size > arena_top - arena_used)
    {
        hb_short = true;
        return NULL;
    }
    arena_top -= size;
    arena_peak_note();
    return arena + arena_top;
}

size_t hb_top_mark(void)
{
    return arena_top;
}

void hb_top_release(size_t mark)
{
    arena_top = mark;
}


uint32_t hb_crc32(uint32_t crc, uint32_t v)
{
    uint8_t b[4];
    hb_put32(b, v);
    return crc_32(b, 4, crc);
}

/* The database's commit id, which a deleted database begins again, and the
   sizes of its strings' files */
static uint32_t db_stamp(int32_t commitid, size_t strings)
{
    return hb_crc32(hb_crc32(0xffffffff, commitid), strings);
}

uint32_t hb_key(const char *s)
{
    uint32_t h = 2166136261u;
    bool space = false, any = false;
    for (; *s; s++)
    {
        unsigned char c = *s;
        if (c == ' ' || c == '\t')
        {
            space = any;
            continue;
        }
        if (space)
            h = (h ^ ' ') * 16777619u;
        space = false;
        any = true;
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        h = (h ^ c) * 16777619u;
    }
    return h;
}

/* Dates: days from 2000-01-01, a Saturday */
static bool leap(int y)
{
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

uint32_t hb_days_before_year(int year)
{
    const int y = year - 2000;
    return y * 365 + (y + 3) / 4 - (y + 99) / 100 + (y + 399) / 400;
}

static const uint16_t days_before_month[13] = {
    0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, 365
};

void hb_date(uint32_t t, struct hb_date *d)
{
    uint32_t days = t / 86400;
    d->hour = t % 86400 / 3600;
    d->wday = (days + 6) % 7;
    int y = 2000 + days / 366;
    while (hb_days_before_year(y + 1) <= days)
        y++;
    d->year = y;
    d->yday = days - hb_days_before_year(y);
    int m = 0;
    const int l = leap(y) ? 1 : 0;
    while (m < 11
           && d->yday >= days_before_month[m + 1] + (m + 1 >= 2 ? l : 0))
        m++;
    d->month = m;
    d->day = d->yday - days_before_month[m] - (m >= 2 ? l : 0) + 1;
}

int hb_year_of(uint32_t t)
{
    struct hb_date d;
    hb_date(t, &d);
    return d.year;
}

/* A time's month from 2000 (years since 2000 x 12 + 0-11), and a month's
   first second */
static int month_of(uint32_t t)
{
    struct hb_date d;
    hb_date(t, &d);
    return (d.year - 2000) * 12 + d.month;
}

static uint32_t month_start(int m)
{
    const int y = 2000 + m / 12;
    return (hb_days_before_year(y) + days_before_month[m % 12]
            + (m % 12 >= 2 && leap(y))) * 86400u;
}

void hb_head(uint8_t *data, size_t size, uint32_t magic, uint16_t version,
             uint16_t head, uint32_t count)
{
    hb_put32(data, magic);
    hb_put16(data + 4, version);
    hb_put16(data + 6, head);
    hb_put32(data + 8, count);
    hb_put32(data + 12, crc_32(data + 16, size - 16, 0xffffffff));
}

/* A file written whole: under "<name>.new", then put in the old one's
   place. A source's .new that couldn't take the place is left, for
   recover() to put there at the next build. */
bool hb_file_open(struct hb_file *f, const char *name, bool source,
                  void *buf, size_t cap)
{
    f->name = name;
    f->source = source;
    f->buf = buf;
    f->cap = buf ? cap : 0;
    f->len = 0;
    snprintf(f->tmp, sizeof(f->tmp), "%s.new", name);
    f->fd = open(f->tmp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    f->ok = f->fd >= 0;
    return f->ok;
}

static void file_flush(struct hb_file *f)
{
    if (f->ok && f->len && write(f->fd, f->buf, f->len) != (ssize_t)f->len)
        f->ok = false;
    f->len = 0;
}

bool hb_file_put(struct hb_file *f, const void *p, size_t n)
{
    if (!f->ok || !n)
        return f->ok;
    if (f->len + n > f->cap)
        file_flush(f);
    if (n > f->cap)
    {
        if (f->ok && write(f->fd, p, n) != (ssize_t)n)
            f->ok = false;
        return f->ok;
    }
    memcpy(f->buf + f->len, p, n);
    f->len += n;
    return f->ok;
}

bool hb_file_put_at(struct hb_file *f, off_t at, const void *p, size_t n)
{
    file_flush(f);
    if (f->ok && (lseek(f->fd, at, SEEK_SET) != at
                  || write(f->fd, p, n) != (ssize_t)n
                  || lseek(f->fd, 0, SEEK_END) < 0))
        f->ok = false;
    return f->ok;
}

bool hb_file_close(struct hb_file *f, bool keep)
{
    if (f->fd < 0)
        return false;
    file_flush(f);
    if (close(f->fd) < 0)
        f->ok = false;
    f->fd = -1;
    if (!f->ok || !keep)
    {
        remove(f->tmp);
        return false;
    }
    remove(f->name);
    if (rename(f->tmp, f->name) < 0)
    {
        if (!f->source)
            remove(f->tmp);
        return false;
    }
    return true;
}

static bool write_parts(const char *name, const void *const *parts,
                        const size_t *sizes, int n, bool source)
{
    struct hb_file f;
    if (!hb_file_open(&f, name, source, NULL, 0))
        return false;
    for (int i = 0; i < n; i++)
        hb_file_put(&f, parts[i], sizes[i]);
    return hb_file_close(&f, true);
}

bool hb_write_file(const char *name, const void *data, size_t size)
{
    return write_parts(name, &data, &size, 1, false);
}

/* A file's size and the crc of all of it, read through buf */
bool hb_file_crc(const char *name, uint32_t *size, uint32_t *crc,
                     void *buf, size_t bufsize)
{
    *size = 0;
    *crc = 0;
    int fd = open(name, O_RDONLY);
    if (fd < 0)
        return false;
    uint32_t c = 0xffffffff, n = 0;
    ssize_t got;
    while ((got = read(fd, buf, bufsize)) > 0)
    {
        c = crc_32(buf, got, c);
        n += got;
    }
    close(fd);
    if (got < 0)
        return false;
    *size = n;
    *crc = c;
    return true;
}

/* A source's first 8 bytes: its magic, and a later format than this
   firmware's (history_cache.h), which it leaves alone */
static bool later_head(const uint8_t *h, uint32_t magic, unsigned head)
{
    return hb_le32(h) == magic
           && (hb_le16(h + 4) > 1
               || (hb_le16(h + 4) == 1 && hb_le16(h + 6) > head));
}

bool hb_later_file(const char *name, uint32_t magic, unsigned head)
{
    uint8_t h[8];
    const int fd = open(name, O_RDONLY);
    if (fd < 0)
        return false;
    const bool later = read(fd, h, 8) == 8 && later_head(h, magic, head);
    close(fd);
    return later;
}

/* A whole file into the build's memory: its size, or -1 */
static ssize_t load_file(const char *name, uint8_t **data, size_t extra)
{
    *data = NULL;
    int fd = open(name, O_RDONLY);
    if (fd < 0)
        return -1;
    const off_t size = ffilesize(fd);
    uint8_t *p = size >= 0 ? hb_take(size + extra + 1) : NULL;
    if (!p || read(fd, p, size) != size)
    {
        close(fd);
        return -1;
    }
    close(fd);
    *data = p;
    return size;
}

/* A cache's head and crc, of size bytes loaded whole */
static bool cache_valid(const uint8_t *data, ssize_t size, uint32_t magic,
                        uint16_t version, uint16_t head)
{
    return data && size >= head && hb_le32(data) == magic
           && hb_le16(data + 4) == version && hb_le16(data + 6) == head
           && hb_le32(data + 12) == crc_32(data + 16, size - 16, 0xffffffff);
}

/* What a build, or a phase, does with the files: a ".new" left by one cut
   short put in its file's place if that is a source's and whole, else
   removed */
static void recover(void)
{
    static const char *const sources[] = { "songs.dat", "counts.dat" };
    char path[MAX_PATH], name[MAX_PATH];
    DIR *dir = opendir(HISTORY_DIR);
    if (!dir)
        return;
    struct dirent *e;
    char found[8][32];
    int n = 0;
    while ((e = readdir(dir)) && n < 8)
    {
        const size_t len = strlen(e->d_name);
        if (len > 4 && len < sizeof(found[0])
            && !strcmp(e->d_name + len - 4, ".new"))
            strcpy(found[n++], e->d_name);
    }
    closedir(dir);
    for (int i = 0; i < n; i++)
    {
        memcpy(path, HISTORY_DIR "/", sizeof(HISTORY_DIR));
        strcpy(path + sizeof(HISTORY_DIR), found[i]);
        bool keep = false;
        for (size_t s = 0; s < ARRAYLEN(sources); s++)
        {
            snprintf(name, sizeof(name), "%s.new", sources[s]);
            if (strcmp(found[i], name))
                continue;
            snprintf(name, sizeof(name), HISTORY_DIR "/%s", sources[s]);
            if (file_exists(name))
                break;
            const size_t mark = hb_mark();
            uint8_t *data;
            const ssize_t size = load_file(path, &data, 0);
            keep = size >= 32 && hb_le16(data + 6) >= 16
                   && hb_le32(data + 12)
                      == crc_32(data + 16, size - 16, 0xffffffff);
            hb_release(mark);
            if (keep)
                rename(path, name);
            break;
        }
        if (!keep)
            remove(path);
    }
}

/* u64 keys (0 none) to u32 values, open addressing */
struct map
{
    uint64_t *keys;
    uint32_t *vals;
    uint32_t mask, used;
};

static uint32_t map_slot(const struct map *m, uint64_t key)
{
    uint32_t h = (uint32_t)(key ^ (key >> 32)) * 0x9e3779b1u;
    h ^= h >> 15;
    return h & m->mask;
}

static bool map_init(struct map *m, uint32_t want)
{
    uint32_t size = 64;
    while (size / 10 * 7 < want + 1)
        size <<= 1;
    m->keys = hb_take(size * sizeof(uint64_t));
    m->vals = hb_take(size * sizeof(uint32_t));
    if (!m->keys || !m->vals)
        return false;
    memset(m->keys, 0, size * sizeof(uint64_t));
    m->mask = size - 1;
    m->used = 0;
    return true;
}

static uint32_t map_get(const struct map *m, uint64_t key)
{
    if (!key || !m->keys)
        return HB_NO_SONG;
    for (uint32_t i = map_slot(m, key);; i = (i + 1) & m->mask)
    {
        if (m->keys[i] == key)
            return m->vals[i];
        if (!m->keys[i])
            return HB_NO_SONG;
    }
}

/* put: false if short of memory. A key there already keeps its value
   unless replace. */
static bool map_put(struct map *m, uint64_t key, uint32_t val, bool replace)
{
    if (!key)
        return true;
    if ((m->used + 1) > (m->mask + 1) / 10 * 7)
    {
        struct map bigger;
        if (!map_init(&bigger, (m->mask + 1) / 10 * 14))
            return false;
        for (uint32_t i = 0; i <= m->mask; i++)
            if (m->keys[i])
                map_put(&bigger, m->keys[i], m->vals[i], true);
        *m = bigger;
    }
    uint32_t i = map_slot(m, key);
    for (; m->keys[i]; i = (i + 1) & m->mask)
    {
        if (m->keys[i] == key)
        {
            if (replace)
                m->vals[i] = val;
            return true;
        }
    }
    m->keys[i] = key;
    m->vals[i] = val;
    m->used++;
    return true;
}

/* The build's state */
static struct
{
    struct hb_songs songs;
    uint32_t cap;                /* songs room */
    uint32_t names_cap;          /* pool room */
    uint32_t names_on_disk;      /* of the pool, in songs-names.dat */
    uint32_t counter;            /* songs.dat's changes */
    bool songs_changed;
    uint64_t *path_hash;         /* each song's path's, 0 none */
    uint32_t *genre_crc;
    uint8_t *seen;               /* by the database's pass */
    uint8_t *read_tags;          /* its tags to read, every genre */
    struct { uint64_t hash; uint32_t index; } *aliases;
    uint32_t n_aliases, cap_aliases;
    struct map by_id, by_hash;
    /* strings of the pool, by their hash */
    uint32_t *strtab;
    uint32_t strtab_mask, strtab_used;
    /* the keys the plays have: counted plays and song of each */
    struct map key_map;
    uint64_t *key;
    uint32_t *key_counted, *key_song;
    uint32_t n_keys;
    /* the plays files, whole; HB_YEARS_MAX each, by plays_load(true). One of
       a later format isn't loaded (NULL): only its size and crc. */
    uint8_t **plays;
    uint32_t *plays_size, *plays_crc;
    int first_year, last_year;
    uint32_t plays_bytes;
    bool plays_later;             /* one of a later format */
    /* itunesdb_ids.dat, by hash */
    struct map ids;
    uint32_t ids_size, ids_crc;
    /* macplays.dat, firstseen.dat */
    uint8_t *mac, *first;
    uint32_t mac_rows, first_rows, mac_size, first_size, mac_crc, first_crc;
    struct map first_ids, mac_ids;
    /* songs firstseen.dat doesn't have yet */
    struct cand { uint64_t id, hash; uint32_t count, added, last; } *cand;
    uint32_t n_cand, cap_cand;
    uint32_t cand_wanted;        /* the pass's, with room for them or not */
    /* the database's */
    long entries;
    uint32_t live;                /* of them not deleted, a pass's songs */
    int32_t commitid;
    size_t db_strings;            /* the bytes of its strings' files */
    bool phase_a;
    bool (*stop)(void);
    char *bufs;
    uint32_t now;
    int now_year;
} hb;

static bool stopped(void)
{
    return hb.stop && hb.stop();
}

/* songs-names.dat's pool: each string once */
static uint32_t str_hash(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s)
        h = (h ^ (unsigned char)*s++) * 16777619u;
    return h;
}

static bool strtab_init(uint32_t more)
{
    /* the pool's strings and those to come */
    uint32_t want = more + 64;
    for (uint32_t off = 1; off < hb.songs.pool_used; want++)
        off += strlen(hb.songs.pool + off) + 1;
    uint32_t size = 1024;
    while (size / 10 * 7 < want + 8)
        size <<= 1;
    uint32_t *t = hb_take(size * sizeof(uint32_t));
    if (!t)
        return false;
    memset(t, 0, size * sizeof(uint32_t));
    hb.strtab = t;
    hb.strtab_mask = size - 1;
    hb.strtab_used = 0;
    for (uint32_t off = 1; off < hb.songs.pool_used;)
    {
        const char *s = hb.songs.pool + off;
        const size_t len = strlen(s);
        uint32_t i = str_hash(s) & hb.strtab_mask;
        while (hb.strtab[i] && strcmp(hb.songs.pool + hb.strtab[i], s))
            i = (i + 1) & hb.strtab_mask;
        if (!hb.strtab[i])
        {
            hb.strtab[i] = off;
            hb.strtab_used++;
        }
        off += len + 1;
        if (hb.strtab_used * 10 > hb.strtab_mask * 7)
            return false;
    }
    return true;
}

/* the offset of s in the pool, added if new; 0 for "" or no room */
static uint32_t intern(const char *s)
{
    if (!s || !*s)
        return 0;
    uint32_t i = str_hash(s) & hb.strtab_mask;
    while (hb.strtab[i])
    {
        if (!strcmp(hb.songs.pool + hb.strtab[i], s))
            return hb.strtab[i];
        i = (i + 1) & hb.strtab_mask;
    }
    const size_t len = strlen(s) + 1;
    if ((hb.strtab_used + 1) * 10 > hb.strtab_mask * 7
        || hb.songs.pool_used + len > hb.names_cap)
    {
        hb_short = true;
        return 0;
    }
    const uint32_t off = hb.songs.pool_used;
    memcpy((char *)hb.songs.pool + off, s, len);
    hb.songs.pool_used += len;
    hb.strtab[i] = off;
    hb.strtab_used++;
    return off;
}

static uint8_t *song_w(uint32_t i)
{
    return hb.songs.entries + (size_t)i * HISTORY_SONG_SIZE;
}

static void song_index_add(uint32_t s)
{
    const uint8_t *e = hb_song(&hb.songs, s);
    const uint64_t id = hb_le64(e + HB_S_ID);
    map_put(&hb.by_id, id, s, false);
    if (!(hb_le16(e + HB_S_FLAGS)
          & (HISTORY_SONG_FINDER | HISTORY_SONG_LASTFM)))
        map_put(&hb.by_hash, id, s, false);
    if (hb.path_hash[s])
        map_put(&hb.by_hash, hb.path_hash[s], s, false);
}

/* a path's hash that names song s from now on: one that names nothing yet,
   or the path s is leaving, unless that is the id it is named by anyway */
static void alias_add(uint64_t hash, uint32_t s)
{
    if (!hash || hb.n_aliases >= hb.cap_aliases)
        return;
    const uint32_t was = map_get(&hb.by_hash, hash);
    const uint8_t *e = hb_song(&hb.songs, s);
    if (was != HB_NO_SONG
        && (was != s || hb.path_hash[s] != hash
            || (!(hb_le16(e + HB_S_FLAGS) & HISTORY_SONG_FINDER)
                && hb_le64(e + HB_S_ID) == hash)))
        return;
    hb.aliases[hb.n_aliases].hash = hash;
    hb.aliases[hb.n_aliases].index = s;
    hb.n_aliases++;
    map_put(&hb.by_hash, hash, s, false);
    hb.songs_changed = true;
}

/* A build made again without Last.fm, after one that ran short of memory
   with it (history_build()): songs.dat's songs from songs_keep on, and the
   names from names_keep on that only they name, are Last.fm's own that the
   one short made: left out, in memory too */
static bool lf_left_out;
static uint32_t songs_keep = UINT32_MAX, names_keep = UINT32_MAX;

/* songs.dat and songs-names.dat into memory, room for more songs and
   names, and for strings beyond the seven a song new (its six names and
   its genres read) that known songs' new names may bring; false if short
   of memory. A songs.dat that isn't whole is begun again (health.log says
   so), as nothing else can be made of it. */
static bool songs_load(uint32_t more_songs, uint32_t more_names,
                       uint32_t more_strings)
{
    uint8_t head[32];
    uint32_t count = 0, aliases = 0, names_used = 1;
    hb.counter = 0;
    hb.songs.created = 0;
    hb.songs.crc = 0;
    int fd = open(HISTORY_SONGS_FILE, O_RDONLY);
    bool have = false;
    if (fd >= 0)
    {
        const off_t size = ffilesize(fd);
        have = read(fd, head, 32) == 32
               && hb_le32(head) == HISTORY_MAGIC('R','W','S','G')
               && hb_le16(head + 4) == 1 && hb_le16(head + 6) == 32;
        count = have ? hb_le32(head + 8) : 0;
        aliases = have ? hb_le32(head + 24) : 0;
        have = have && (uint64_t)size == 32 + (uint64_t)count
                                             * (HISTORY_SONG_SIZE + 4)
                                        + (uint64_t)aliases * 16;
        if (!have)
        {
            close(fd);
            fd = -1;
            count = aliases = 0;
        }
    }
    const uint32_t keep = MIN(count, songs_keep);
    hb.cap = keep + more_songs + 16;
    hb.cap_aliases = aliases + hb.cap;
    hb.songs.entries = hb_take((size_t)hb.cap * HISTORY_SONG_SIZE);
    hb.path_hash = hb_take(hb.cap * sizeof(uint64_t));
    hb.genre_crc = hb_take(hb.cap * sizeof(uint32_t));
    hb.seen = hb_take(hb.cap);
    hb.read_tags = hb_take(hb.cap);
    hb.aliases = hb_take(hb.cap_aliases * sizeof(*hb.aliases));
    if (!hb.songs.entries || !hb.path_hash || !hb.genre_crc || !hb.seen
        || !hb.read_tags || !hb.aliases)
    {
        if (fd >= 0)
            close(fd);
        return false;
    }
    if (fd >= 0)
    {
        /* the rest through the end of the memory, then into place; the
           songs not kept read only for the crc */
        const size_t rest = (size_t)aliases * 16 + (size_t)count * 4;
        const size_t mark = hb_mark();
        uint8_t *tail = hb_take(rest + 1);
        uint8_t *skip = keep < count ? hb_take(4096) : tail;
        if (!tail || !skip)
        {
            close(fd);
            return false;
        }
        const size_t entries = (size_t)keep * HISTORY_SONG_SIZE;
        const size_t all = (size_t)count * HISTORY_SONG_SIZE;
        uint32_t crc = crc_32(head + 16, 16, 0xffffffff);
        have = read(fd, hb.songs.entries, entries) == (ssize_t)entries;
        crc = crc_32(hb.songs.entries, entries, crc);
        for (size_t at = entries; have && at < all;)
        {
            const size_t n = MIN(all - at, 4096u);
            have = read(fd, skip, n) == (ssize_t)n;
            crc = crc_32(skip, n, crc);
            at += n;
        }
        have = have && read(fd, tail, rest) == (ssize_t)rest;
        close(fd);
        crc = crc_32(tail, rest, crc);
        have = have && crc == hb_le32(head + 12);
        if (have)
        {
            names_used = hb_le32(head + 16);
            hb.counter = hb_le32(head + 20);
            hb.songs.created = hb_le32(head + 28);
            hb.songs.crc = crc;
            for (uint32_t i = 0; i < aliases; i++)
            {
                hb.aliases[i].hash = hb_le64(tail + i * 16);
                hb.aliases[i].index = hb_le32(tail + i * 16 + 8);
            }
            const uint8_t *g = tail + (size_t)aliases * 16;
            for (uint32_t i = 0; i < keep; i++)
                hb.genre_crc[i] = hb_le32(g + i * 4);
        }
        hb_release(mark);
    }
    if (fd >= 0 && !have)
    {
        health_note("history: songs.dat damaged, begun again");
        count = aliases = 0;
    }
    const bool cut_short = count > songs_keep;
    if (cut_short)
    {
        count = songs_keep;
        uint32_t kept = 0;
        for (uint32_t i = 0; i < aliases; i++)
            if (hb.aliases[i].index < count)
                hb.aliases[kept++] = hb.aliases[i];
        aliases = kept;
    }
    hb.songs.count = count;
    hb.n_aliases = aliases;
    memset(hb.seen, 0, hb.cap);
    memset(hb.read_tags, 0, hb.cap);

    /* the names: as far as songs.dat names them, less those after
       names_keep if no song kept names one */
    bool names_cut = count && names_keep < names_used;
    for (uint32_t s = 0; names_cut && s < count; s++)
        for (int f = HB_S_TITLE; names_cut && f <= HB_S_PATH; f += 4)
            names_cut = hb_le32(hb_song(&hb.songs, s) + f) < names_keep;
    if (names_cut)
        names_used = names_keep;
    hb.names_cap = names_used + more_names + 1;
    uint8_t *names = hb_take(hb.names_cap);
    if (!names)
        return false;
    bool named = !count;
    fd = open(HISTORY_NAMES_FILE, O_RDONLY);
    if (fd >= 0)
    {
        uint8_t nh[16];
        named = ffilesize(fd) >= 16 + (off_t)names_used
                && read(fd, nh, 16) == 16
                && hb_le32(nh) == HISTORY_MAGIC('R','W','S','N')
                && names_used >= 1
                && read(fd, names, names_used) == (ssize_t)names_used
                && !names[0] && !names[names_used - 1];
        close(fd);
    }
    if (!named)
    {
        /* songs that can't be named: begun again */
        health_note("history: songs-names.dat damaged, songs begun again");
        hb.songs.count = count = 0;
        hb.n_aliases = 0;
        hb.songs.crc = 0;
    }
    if (!count)
    {
        names_used = 1;
        names[0] = 0;
    }
    hb.songs.pool = (const char *)names;
    hb.songs.pool_used = names_used;
    hb.names_on_disk = names_used;
    if (!hb.songs.created)
        hb.songs.created = hb.now ? hb.now : 1;
    hb.songs_changed = cut_short || names_cut;

    /* the index by id and by path */
    if (!map_init(&hb.by_id, hb.cap) || !map_init(&hb.by_hash, hb.cap_aliases))
        return false;
    for (uint32_t s = 0; s < count; s++)
    {
        const uint8_t *e = hb_song(&hb.songs, s);
        const uint32_t path = hb_le32(e + HB_S_PATH);
        hb.path_hash[s] = (hb_le16(e + HB_S_FLAGS) & HISTORY_SONG_ON_IPOD)
                          && path ? itunesdb_path_hash(hb_name(&hb.songs, path))
                                  : 0;
        song_index_add(s);
    }
    for (uint32_t i = 0; i < hb.n_aliases; i++)
        map_put(&hb.by_hash, hb.aliases[i].hash, hb.aliases[i].index, false);
    return strtab_init((hb.cap - count) * 7 + more_strings);
}

/* songs-names.dat's new names, then songs.dat: the songs never name a
   string the names file hasn't */
static int cmp_alias(const void *a, const void *b)
{
    const uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}

static bool songs_save(void)
{
    if (!hb.songs_changed && hb.songs.pool_used == hb.names_on_disk
        && file_exists(HISTORY_SONGS_FILE))
        return true;
    /* the names, appended after the last that songs.dat names */
    int fd = open(HISTORY_NAMES_FILE, O_RDWR);
    if (fd >= 0 && ffilesize(fd) < 16 + (off_t)hb.names_on_disk)
    {
        close(fd);
        fd = -1;
    }
    if (fd < 0)
    {
        if (hb.names_on_disk > 1)
            return false;
        fd = open(HISTORY_NAMES_FILE, O_RDWR | O_CREAT | O_TRUNC, 0666);
        uint8_t head[16];
        memset(head, 0, sizeof(head));
        hb_put32(head, HISTORY_MAGIC('R','W','S','N'));
        hb_put16(head + 4, 1);
        hb_put16(head + 6, 16);
        if (fd < 0 || write(fd, head, 16) != 16 || write(fd, "", 1) != 1)
        {
            if (fd >= 0)
                close(fd);
            remove(HISTORY_NAMES_FILE);
            return false;
        }
    }
    const uint32_t add = hb.songs.pool_used - hb.names_on_disk;
    bool ok = ftruncate(fd, 16 + hb.names_on_disk) == 0
              && lseek(fd, 16 + hb.names_on_disk, SEEK_SET)
                 == (off_t)(16 + hb.names_on_disk)
              && (!add || write(fd, hb.songs.pool + hb.names_on_disk, add)
                          == (ssize_t)add);
    if (close(fd) < 0)
        ok = false;
    if (!ok)
    {
        /* the names cut back to what songs.dat names */
        fd = open(HISTORY_NAMES_FILE, O_RDWR);
        if (fd >= 0)
        {
            ftruncate(fd, 16 + hb.names_on_disk);
            close(fd);
        }
        return false;
    }
    hb.names_on_disk = hb.songs.pool_used;

    qsort(hb.aliases, hb.n_aliases, sizeof(*hb.aliases), cmp_alias);
    /* a path had twice, as by a song moved back: once */
    uint32_t u = 0;
    for (uint32_t i = 0; i < hb.n_aliases; i++)
        if (!u || hb.aliases[u - 1].hash != hb.aliases[i].hash)
            hb.aliases[u++] = hb.aliases[i];
    hb.n_aliases = u;
    const size_t n = hb.songs.count;
    uint8_t *tail = hb_take(hb.n_aliases * 16 + n * 4 + 8);
    if (!tail)
        return false;
    for (uint32_t i = 0; i < hb.n_aliases; i++)
    {
        hb_put64(tail + i * 16, hb.aliases[i].hash);
        hb_put32(tail + i * 16 + 8, hb.aliases[i].index);
        hb_put32(tail + i * 16 + 12, 0);
    }
    uint8_t *g = tail + hb.n_aliases * 16;
    for (uint32_t i = 0; i < n; i++)
        hb_put32(g + i * 4, hb.genre_crc[i]);
    uint8_t head[32];
    memset(head, 0, sizeof(head));
    hb_put32(head, HISTORY_MAGIC('R','W','S','G'));
    hb_put16(head + 4, 1);
    hb_put16(head + 6, 32);
    hb_put32(head + 8, n);
    hb_put32(head + 16, hb.songs.pool_used);
    hb_put32(head + 20, hb.counter);
    hb_put32(head + 24, hb.n_aliases);
    hb_put32(head + 28, hb.songs.created);
    uint32_t crc = crc_32(head + 16, 16, 0xffffffff);
    crc = crc_32(hb.songs.entries, n * HISTORY_SONG_SIZE, crc);
    crc = crc_32(tail, hb.n_aliases * 16 + n * 4, crc);
    hb_put32(head + 12, crc);
    const void *parts[3] = { head, hb.songs.entries, tail };
    const size_t sizes[3] = { 32, n * HISTORY_SONG_SIZE,
                              hb.n_aliases * 16 + n * 4 };
    if (!write_parts(HISTORY_SONGS_FILE, parts, sizes, 3, true))
        return false;
    hb.songs.crc = crc;
    hb.songs_changed = false;
    return true;
}

/* The plays files, whole, with their sizes and crcs; every key's counted
   plays */
#define PLAYS_READ (1024 * HB_RECORD)
static bool records_each(bool (*fn)(const uint8_t *r))
{
    for (int y = 0; y < HB_YEARS_MAX; y++)
    {
        const uint8_t *data = hb.plays[y];
        if (!data || hb.plays_size[y] < HB_PLAYS_HEAD
            || hb_le32(data) != HISTORY_MAGIC('R','W','H','P'))
            continue;
        const uint32_t n = (hb.plays_size[y] - HB_PLAYS_HEAD) / HB_RECORD;
        for (uint32_t i = 0; i < n; i++)
            if (!fn(data + HB_PLAYS_HEAD + i * HB_RECORD))
                return false;
    }
    return true;
}

/* each key once, numbered as first met */
static bool key_number(const uint8_t *r)
{
    const uint64_t key = hb_le64(r);
    if (map_get(&hb.key_map, key) != HB_NO_SONG)
        return true;
    return map_put(&hb.key_map, key, hb.n_keys++, false);
}

static bool key_count(const uint8_t *r)
{
    const uint32_t k = map_get(&hb.key_map, hb_le64(r));
    if (k >= hb.n_keys)
        return false;
    hb.key[k] = hb_le64(r);
    if (r[14] & HISTORY_COUNTED)
        hb.key_counted[k]++;
    return true;
}

/* health.log told of a plays file, and of another source, of a later
   format: once a boot each */
static bool later_plays_told, later_source_told;

/* the first records of each plays file read through buf, n[y] of year y's
   (none: 0), as records_each() has them: the files of a phase, which needs
   their keys alone. The count of a file is fixed by the first sweep, as a
   record appended meanwhile would be a key not numbered. */
static bool records_read(const uint32_t *n, bool (*fn)(const uint8_t *r),
                         uint8_t *buf, size_t cap)
{
    for (int y = 0; y < HB_YEARS_MAX; y++)
    {
        if (!n[y])
            continue;
        char path[MAX_PATH];
        snprintf(path, sizeof(path), HISTORY_DIR "/plays-%04d.dat", 2000 + y);
        const int fd = open(path, O_RDONLY);
        if (fd < 0)
            return false;
        bool ok = lseek(fd, HB_PLAYS_HEAD, SEEK_SET) == HB_PLAYS_HEAD;
        for (uint32_t done = 0; ok && done < n[y];)
        {
            const uint32_t want = MIN(n[y] - done, cap / HB_RECORD);
            ok = read(fd, buf, want * HB_RECORD) == (ssize_t)(want * HB_RECORD);
            for (uint32_t i = 0; ok && i < want; i++)
                ok = fn(buf + i * HB_RECORD);
            done += want;
        }
        close(fd);
        if (!ok)
            return false;
    }
    return true;
}

/* keep: the files whole, with their crcs, for a build; else read through,
   their sizes alone, for a phase */
static bool plays_load(bool keep)
{
    hb.first_year = hb.last_year = 0;
    hb.plays_bytes = 0;
    hb.plays = hb_take(HB_YEARS_MAX * sizeof(*hb.plays));
    hb.plays_size = hb_take(HB_YEARS_MAX * sizeof(uint32_t));
    hb.plays_crc = hb_take(HB_YEARS_MAX * sizeof(uint32_t));
    if (!hb.plays || !hb.plays_size || !hb.plays_crc)
        return false;
    memset(hb.plays, 0, HB_YEARS_MAX * sizeof(*hb.plays));
    memset(hb.plays_size, 0, HB_YEARS_MAX * sizeof(uint32_t));
    memset(hb.plays_crc, 0, HB_YEARS_MAX * sizeof(uint32_t));
    DIR *dir = opendir(HISTORY_DIR);
    if (!dir)
        return true;
    struct dirent *e;
    bool have[HB_YEARS_MAX];
    memset(have, 0, sizeof(have));
    while ((e = readdir(dir)))
    {
        int y;
        char rest[8];
        if (strlen(e->d_name) == 14 && !strncmp(e->d_name, "plays-", 6)
            && sscanf(e->d_name + 6, "%4d%7s", &y, rest) == 2
            && !strcmp(rest, ".dat") && y >= 2000 && y < 2000 + HB_YEARS_MAX)
            have[y - 2000] = true;
    }
    closedir(dir);
    uint32_t *records = keep ? NULL
                        : hb_take(HB_YEARS_MAX * sizeof(uint32_t));
    uint8_t *rbuf = keep ? NULL : hb_take(PLAYS_READ);
    if (!keep && (!records || !rbuf))
        return false;
    if (records)
        memset(records, 0, HB_YEARS_MAX * sizeof(uint32_t));
    for (int y = 0; y < HB_YEARS_MAX; y++)
    {
        if (!have[y])
            continue;
        char path[MAX_PATH];
        snprintf(path, sizeof(path), HISTORY_DIR "/plays-%04d.dat", 2000 + y);
        if (hb_later_file(path, HISTORY_MAGIC('R','W','H','P'), HB_PLAYS_HEAD))
        {
            /* left out of the report: only its size and crc, for the
               state */
            uint8_t cbuf[256];
            if (!hb_file_crc(path, &hb.plays_size[y], &hb.plays_crc[y], cbuf,
                          sizeof(cbuf)))
                continue;
            hb.plays_later = true;
            if (!later_plays_told)
            {
                later_plays_told = true;
                health_note("history: %s of a later format: left out, no "
                            "snapshot made", path);
            }
        }
        else if (!keep)
        {
            uint8_t head[HB_PLAYS_HEAD];
            const int fd = open(path, O_RDONLY);
            if (fd < 0)
                continue;
            const off_t size = ffilesize(fd);
            if (size >= HB_PLAYS_HEAD && read(fd, head, HB_PLAYS_HEAD)
                                         == HB_PLAYS_HEAD
                && hb_le32(head) == HISTORY_MAGIC('R','W','H','P'))
                records[y] = (size - HB_PLAYS_HEAD) / HB_RECORD;
            close(fd);
            if (size < 0)
                continue;
            hb.plays_size[y] = size;
            hb.plays_bytes += size;
        }
        else
        {
            uint8_t *data;
            const ssize_t size = load_file(path, &data, 0);
            if (size < 0)
            {
                if (hb_short)
                    return false;
                continue;
            }
            hb.plays[y] = data;
            hb.plays_size[y] = size;
            hb.plays_crc[y] = crc_32(data, size, 0xffffffff);
            hb.plays_bytes += size;
        }
        if (!hb.first_year)
            hb.first_year = 2000 + y;
        hb.last_year = 2000 + y;
    }
    /* the keys counted, numbered again in a map of their number, which
       the grown one's arrays left behind no longer take; then their
       arrays as many */
    for (int round = 0; round < 2; round++)
    {
        const size_t mark = hb_mark();
        const uint32_t want = round ? hb.n_keys : 4096;
        hb.n_keys = 0;
        if (!map_init(&hb.key_map, want)
            || !(keep ? records_each(key_number)
                      : records_read(records, key_number, rbuf, PLAYS_READ)))
            return false;
        if (!round)
            hb_release(mark);
    }
    hb.key = hb_take((hb.n_keys + 1) * sizeof(uint64_t));
    hb.key_counted = hb_take((hb.n_keys + 1) * sizeof(uint32_t));
    hb.key_song = hb_take((hb.n_keys + 1) * sizeof(uint32_t));
    if (!hb.key || !hb.key_counted || !hb.key_song)
        return false;
    memset(hb.key_counted, 0, (hb.n_keys + 1) * sizeof(uint32_t));
    memset(hb.key_song, 0xff, (hb.n_keys + 1) * sizeof(uint32_t));
    return keep ? records_each(key_count)
                : records_read(records, key_count, rbuf, PLAYS_READ);
}

static uint32_t resolve(uint64_t key)
{
    uint32_t k = map_get(&hb.key_map, key);
    if (k != HB_NO_SONG && hb.key_song[k] != HB_NO_SONG)
        return hb.key_song[k];
    return map_get(&hb.by_hash, key);
}

static uint32_t song_of_id(uint64_t id)
{
    return map_get(&hb.by_id, id);
}

static void keys_resolve(void)
{
    for (uint32_t k = 0; k < hb.n_keys; k++)
        if (hb.key_song[k] == HB_NO_SONG)
            hb.key_song[k] = map_get(&hb.by_hash, hb.key[k]);
}

/* songs.dat read through, for keys_by_songs() */
#define SONGS_READ   (128 * HISTORY_SONG_SIZE)
#define PATHS_WINDOW 32768

static int cmp_u64(const void *a, const void *b)
{
    const uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}

/* by_hash's put of a hash for song s (entry e, NULL for an alias): the
   song of a key with none yet, and its Finder id */
static void key_song_first(uint64_t hash, uint32_t s, const uint8_t *e,
                           uint64_t *finder_id)
{
    const uint32_t k = map_get(&hb.key_map, hash);
    if (k >= hb.n_keys || hb.key_song[k] != HB_NO_SONG)
        return;
    hb.key_song[k] = s;
    if (finder_id && e)
        finder_id[k] = hb_le16(e + HB_S_FLAGS) & HISTORY_SONG_FINDER
                       ? hb_le64(e + HB_S_ID) : 0;
}

/* each song's path's hash (0 none) as songs_load() makes it, the paths
   read in the order of their offsets in songs-names.dat */
static bool path_hashes(int fd, uint32_t count, uint32_t names_used,
                        uint64_t *ph, uint8_t *chunk)
{
    uint64_t *at = hb_take((size_t)count * sizeof(uint64_t) + 8);
    char *w = hb_take(PATHS_WINDOW + 1);
    if (!at || !w || lseek(fd, 32, SEEK_SET) != 32)
        return false;
    uint32_t n = 0;
    for (uint32_t s = 0; s < count;)
    {
        const uint32_t want = MIN(count - s, SONGS_READ / HISTORY_SONG_SIZE);
        if (read(fd, chunk, want * HISTORY_SONG_SIZE)
            != (ssize_t)(want * HISTORY_SONG_SIZE))
            return false;
        for (uint32_t i = 0; i < want; i++, s++)
        {
            const uint8_t *e = chunk + i * HISTORY_SONG_SIZE;
            ph[s] = 0;
            if ((hb_le16(e + HB_S_FLAGS) & HISTORY_SONG_ON_IPOD)
                && hb_le32(e + HB_S_PATH))
                at[n++] = (uint64_t)hb_le32(e + HB_S_PATH) << 32 | s;
        }
    }
    qsort(at, n, sizeof(*at), cmp_u64);
    const int nfd = n ? open(HISTORY_NAMES_FILE, O_RDONLY) : -1;
    if (n && nfd < 0)
        return false;
    uint32_t w_at = 0, w_len = 0;
    bool ok = true;
    for (uint32_t i = 0; ok && i < n; i++)
    {
        const uint32_t off = at[i] >> 32;
        const char *str = "";
        if (off < names_used)
        {
            if (off < w_at || off >= w_at + w_len
                || !memchr(w + (off - w_at), 0, w_at + w_len - off))
            {
                const uint32_t want = MIN(PATHS_WINDOW, names_used - off);
                ok = lseek(nfd, 16 + (off_t)off, SEEK_SET) == 16 + (off_t)off
                     && read(nfd, w, want) == (ssize_t)want;
                w_at = off;
                w_len = ok ? want : 0;
                w[w_len] = 0;
            }
            str = w + (off - w_at);
        }
        ph[(uint32_t)at[i]] = itunesdb_path_hash(str);
    }
    if (nfd >= 0)
        close(nfd);
    return ok;
}

/* songs.dat and songs-names.dat whole, as songs_load() checks them */
static bool songs_files_whole(int fd, uint8_t *head, uint32_t *count,
                              uint32_t *aliases, uint32_t *names_used)
{
    const off_t size = ffilesize(fd);
    if (read(fd, head, 32) != 32
        || hb_le32(head) != HISTORY_MAGIC('R','W','S','G')
        || hb_le16(head + 4) != 1 || hb_le16(head + 6) != 32)
        return false;
    *count = hb_le32(head + 8);
    *aliases = hb_le32(head + 24);
    *names_used = hb_le32(head + 16);
    if (!*count || (uint64_t)size != 32 + (uint64_t)*count
                                          * (HISTORY_SONG_SIZE + 4)
                                     + (uint64_t)*aliases * 16)
        return false;
    uint8_t nh[16], first = 1, last = 1;
    const int nfd = open(HISTORY_NAMES_FILE, O_RDONLY);
    const off_t end = 16 + (off_t)*names_used - 1;
    const bool named = nfd >= 0 && *names_used >= 1
                       && ffilesize(nfd) > end && read(nfd, nh, 16) == 16
                       && hb_le32(nh) == HISTORY_MAGIC('R','W','S','N')
                       && read(nfd, &first, 1) == 1
                       && lseek(nfd, end, SEEK_SET) == end
                       && read(nfd, &last, 1) == 1 && !first && !last;
    if (nfd >= 0)
        close(nfd);
    return named;
}

/* the aliases' songs' Finder ids: res of (song << 32 | key), songs.dat
   read once more in the songs' order */
static bool alias_ids(int fd, uint32_t count, uint64_t *res, uint32_t n,
                      uint64_t *finder_id, uint8_t *chunk)
{
    qsort(res, n, sizeof(*res), cmp_u64);
    uint32_t c_at = 0, c_n = 0;
    for (uint32_t i = 0; i < n; i++)
    {
        const uint32_t s = res[i] >> 32, k = (uint32_t)res[i];
        finder_id[k] = 0;
        if (s >= count)
            continue;
        if (s < c_at || s >= c_at + c_n)
        {
            c_at = s;
            c_n = MIN(count - s, SONGS_READ / HISTORY_SONG_SIZE);
            const off_t at = 32 + (off_t)s * HISTORY_SONG_SIZE;
            if (lseek(fd, at, SEEK_SET) != at
                || read(fd, chunk, c_n * HISTORY_SONG_SIZE)
                   != (ssize_t)(c_n * HISTORY_SONG_SIZE))
                return false;
        }
        const uint8_t *e = chunk + (s - c_at) * HISTORY_SONG_SIZE;
        if (hb_le16(e + HB_S_FLAGS) & HISTORY_SONG_FINDER)
            finder_id[k] = hb_le64(e + HB_S_ID);
    }
    return true;
}

/* each key's song as songs_load() and keys_resolve() find it, with
   songs.dat and songs-names.dat read through rather than loaded: by_hash's
   puts in their order (song_index_add() song by song, then the aliases),
   the first for a key's hash its song. With finder_id, that song's Finder
   id (0 none) by key; songs, the songs it has. Either file not whole: no
   songs, as songs_load() begins them again. False if short of memory or a
   read failed. */
static bool keys_by_songs(uint64_t *finder_id, uint32_t *songs)
{
    uint8_t head[32];
    uint32_t count = 0, aliases = 0, names_used = 0;
    *songs = 0;
    const int fd = open(HISTORY_SONGS_FILE, O_RDONLY);
    if (fd < 0)
        return true;
    if (!songs_files_whole(fd, head, &count, &aliases, &names_used))
    {
        close(fd);
        return true;
    }
    const size_t mark = hb_mark();
    const uint32_t cap_res = MIN(aliases, hb.n_keys);
    uint8_t *chunk = hb_take(SONGS_READ);
    uint64_t *ph = hb_take((size_t)count * sizeof(uint64_t));
    uint64_t *res = hb_take((size_t)cap_res * sizeof(uint64_t) + 8);
    bool ok = chunk && ph && res
              && path_hashes(fd, count, names_used, ph, chunk)
              && lseek(fd, 32, SEEK_SET) == 32;
    /* the puts, and the crc of every byte after the head's first half */
    uint32_t crc = crc_32(head + 16, 16, 0xffffffff), n_res = 0;
    for (uint32_t s = 0; ok && s < count;)
    {
        const uint32_t want = MIN(count - s, SONGS_READ / HISTORY_SONG_SIZE);
        ok = read(fd, chunk, want * HISTORY_SONG_SIZE)
             == (ssize_t)(want * HISTORY_SONG_SIZE);
        crc = crc_32(chunk, want * HISTORY_SONG_SIZE, crc);
        for (uint32_t i = 0; ok && i < want; i++, s++)
        {
            const uint8_t *e = chunk + i * HISTORY_SONG_SIZE;
            if (!(hb_le16(e + HB_S_FLAGS)
                  & (HISTORY_SONG_FINDER | HISTORY_SONG_LASTFM)))
                key_song_first(hb_le64(e + HB_S_ID), s, e, finder_id);
            if (ph[s])
                key_song_first(ph[s], s, e, finder_id);
        }
    }
    for (uint32_t i = 0; ok && i < aliases;)
    {
        const uint32_t want = MIN(aliases - i, SONGS_READ / 16);
        ok = read(fd, chunk, want * 16) == (ssize_t)(want * 16);
        crc = crc_32(chunk, want * 16, crc);
        for (uint32_t j = 0; ok && j < want; j++, i++)
        {
            const uint64_t hash = hb_le64(chunk + j * 16);
            const uint32_t s = hb_le32(chunk + j * 16 + 8);
            const uint32_t k = map_get(&hb.key_map, hash);
            if (k >= hb.n_keys || hb.key_song[k] != HB_NO_SONG)
                continue;
            key_song_first(hash, s, NULL, NULL);
            if (finder_id && n_res < cap_res)
                res[n_res++] = (uint64_t)s << 32 | k;
        }
    }
    for (uint32_t i = 0; ok && i < count;)
    {
        const uint32_t want = MIN(count - i, SONGS_READ / 4);
        ok = read(fd, chunk, want * 4) == (ssize_t)(want * 4);
        crc = crc_32(chunk, want * 4, crc);
        i += want;
    }
    const bool whole = ok && crc == hb_le32(head + 12);
    if (whole && n_res)
        ok = alias_ids(fd, count, res, n_res, finder_id, chunk);
    close(fd);
    hb_release(mark);
    if (!ok || !whole)
    {
        memset(hb.key_song, 0xff, (hb.n_keys + 1) * sizeof(uint32_t));
        if (finder_id)
            memset(finder_id, 0, (hb.n_keys + 1) * sizeof(uint64_t));
    }
    else
        *songs = count;
    return ok;
}

/* itunesdb_ids.dat: Finder's dbid of a path's hash */
static uint64_t *ids_dbids;

/* the file read through IDS_READ bytes (a multiple of its rows' 16) */
#define IDS_READ 4096

static bool ids_load(void)
{
    hb.ids_size = hb.ids_crc = 0;
    ids_dbids = NULL;
    const int fd = open(ITUNESDB_IDS_FILE, O_RDONLY);
    if (fd < 0)
        return map_init(&hb.ids, 16);
    const off_t size = ffilesize(fd);
    uint8_t head[8];
    const size_t top = hb_top_mark();
    uint8_t *chunk = hb_take_top(IDS_READ);
    bool ok = size >= 0 && chunk;
    const size_t got = ok && size >= 8 && read(fd, head, 8) == 8 ? 8 : 0;
    uint32_t n = got && hb_le32(head) == ITUNESDB_IDS_MAGIC
                 ? hb_le32(head + 4) : 0;
    if ((uint64_t)n * 16 + 8 > (uint64_t)size)
        n = size >= 8 ? (size - 8) / 16 : 0;
    ids_dbids = ok ? hb_take((size_t)n * sizeof(uint64_t) + 8) : NULL;
    ok = ok && ids_dbids && map_init(&hb.ids, n + 16);
    /* the crc of all of it, its rows up to n */
    uint32_t crc = crc_32(head, got, 0xffffffff), i = 0;
    for (ssize_t r = 1; ok && r > 0;)
    {
        r = read(fd, chunk, IDS_READ);
        ok = r >= 0;
        if (r > 0)
            crc = crc_32(chunk, r, crc);
        for (ssize_t at = 0; ok && at + 16 <= r && i < n; at += 16, i++)
        {
            ids_dbids[i] = hb_le64(chunk + at);
            ok = map_put(&hb.ids, hb_le64(chunk + at + 8), i, false);
        }
    }
    close(fd);
    hb_top_release(top);
    if (!ok)
        return false;
    hb.ids_size = size;
    hb.ids_crc = crc;
    return i == n;
}

/* a dbid of the ids file by a path's hash, 0 for none */
static uint64_t ids_dbid(uint64_t hash)
{
    const uint32_t i = map_get(&hb.ids, hash);
    return i == HB_NO_SONG || !ids_dbids ? 0 : ids_dbids[i];
}

/* macplays.dat, firstseen.dat: a short tail is left out */
static bool rows_load(const char *name, uint32_t magic, uint8_t **rows,
                      uint32_t *n, uint32_t *size, uint32_t *crc)
{
    uint8_t *data;
    const ssize_t got = load_file(name, &data, 0);
    *rows = NULL;
    *n = *size = *crc = 0;
    if (got < 0)
        return !hb_short;
    *size = got;
    *crc = crc_32(data, got, 0xffffffff);
    if (got < 16 || hb_le32(data) != magic)
        return true;
    *rows = data + 16;
    *n = (got - 16) / 24;
    return true;
}

static bool sources_load(void)
{
    if (!rows_load(HISTORY_MACPLAYS_FILE, HISTORY_MAGIC('R','W','M','P'),
                   &hb.mac, &hb.mac_rows, &hb.mac_size, &hb.mac_crc)
        || !rows_load(HISTORY_FIRST_FILE, HISTORY_MAGIC('R','W','F','S'),
                      &hb.first, &hb.first_rows, &hb.first_size,
                      &hb.first_crc))
        return false;
    if (!map_init(&hb.first_ids, hb.first_rows + 16)
        || !map_init(&hb.mac_ids, hb.mac_rows + 16))
        return false;
    for (uint32_t i = 0; i < hb.first_rows; i++)
        if (!map_put(&hb.first_ids, hb_le64(hb.first + i * 24), i, false))
            return false;
    for (uint32_t i = 0; i < hb.mac_rows; i++)
        if (!map_put(&hb.mac_ids, hb_le64(hb.mac + i * 24), i, false))
            return false;
    return true;
}

/* Last.fm's tracks no song has yet, while the database's pass runs: an
   entry of the same names is taken as a song (below) */
static bool lf_probing;
static bool lf_probe_hit(const char *artist, const char *title);

/* The database's pass: each entry's id, and what is done with it */
static struct
{
    uint32_t song;               /* its song, HB_NO_SONG for a new one */
    uint64_t id;
    bool finder;
    bool probe;                  /* wanted only for its names */
} cur;

/* a song firstseen.dat hasn't: its row, if there is room for it */
static void cand_add(const struct tagcache_history_entry *e)
{
    hb.cand_wanted++;
    if (hb.n_cand >= hb.cap_cand)
        return;
    struct cand *c = &hb.cand[hb.n_cand++];
    c->id = cur.id;
    c->hash = e->hash;
    c->count = e->playcount;
    c->added = e->dateadded;
    c->last = e->lastplayed;
}

static bool want(struct tagcache_history_entry *e, void *data)
{
    (void)data;
    const uint64_t dbid = ids_dbid(e->hash);
    cur.id = dbid ? dbid : e->hash;
    cur.finder = dbid != 0;
    cur.song = song_of_id(cur.id);
    cur.probe = false;
    const uint32_t k = map_get(&hb.key_map, e->hash);
    const bool key_open = k != HB_NO_SONG && hb.key_song[k] == HB_NO_SONG;
    if (hb.phase_a)
    {
        /* only Finder's songs, whose names and ids a sync can take away;
           the rest at the next build */
        if (!key_open || !cur.finder)
            return false;
        if (cur.song != HB_NO_SONG)
        {
            hb.key_song[k] = cur.song;
            alias_add(e->hash, cur.song);
            return false;
        }
        return true;
    }
    if (cur.song != HB_NO_SONG)
    {
        hb.seen[cur.song] = 1;
        if (key_open)
            hb.key_song[k] = cur.song;
        if (map_get(&hb.first_ids, cur.id) == HB_NO_SONG)
            cand_add(e);
        return true;
    }
    bool need = key_open || map_get(&hb.mac_ids, cur.id) != HB_NO_SONG;
    const uint32_t f = map_get(&hb.first_ids, cur.id);
    if (f != HB_NO_SONG)
        need |= hb_le32(hb.first + f * 24 + 12) > 0;
    else
    {
        const uint32_t counted = k != HB_NO_SONG ? hb.key_counted[k] : 0;
        need |= e->playcount > (long)counted;
        cand_add(e);
    }
    /* its names, for a Last.fm track of the same */
    cur.probe = !need && lf_probing;
    return need || cur.probe;
}

static uint16_t song_flags(const struct tagcache_history_entry *e, bool finder)
{
    return (finder ? HISTORY_SONG_FINDER | HISTORY_SONG_ALL_GENRES : 0)
           | HISTORY_SONG_ON_IPOD | (e->kind ? HISTORY_SONG_NOT_MUSIC : 0);
}

static void set_name(uint8_t *s, int field, const char *value, bool *changed)
{
    const uint32_t old = hb_le32(s + field);
    if (!strcmp(hb_name(&hb.songs, old), value ? value : ""))
        return;
    hb_put32(s + field, intern(value));
    *changed = true;
}

static void take(struct tagcache_history_entry *e, void *data)
{
    (void)data;
    const uint32_t gcrc = crc_32(e->genre, strlen(e->genre), 0xffffffff);
    const uint32_t k = map_get(&hb.key_map, e->hash);
    if (cur.song == HB_NO_SONG)
    {
        if (hb.songs.count >= hb.cap || hb_short
            || (cur.probe && !lf_probe_hit(e->artist, e->title)))
            return;
        const uint32_t s = hb.songs.count++;
        uint8_t *w = song_w(s);
        memset(w, 0, HISTORY_SONG_SIZE);
        hb_put64(w + HB_S_ID, cur.id);
        hb_put32(w + HB_S_LENGTH, MAX(e->length, 0));
        hb_put16(w + HB_S_YEAR, e->year > 0 && e->year < 65536 ? e->year : 0);
        hb_put16(w + HB_S_FLAGS, song_flags(e, cur.finder));
        hb_put32(w + HB_S_TITLE, intern(e->title));
        hb_put32(w + HB_S_ARTIST, intern(e->artist));
        hb_put32(w + HB_S_ALBUM, intern(e->album));
        hb_put32(w + HB_S_ALBUM_ARTIST, intern(e->albumartist));
        hb_put32(w + HB_S_GENRE, intern(e->genre));
        hb_put32(w + HB_S_PATH, intern(e->path));
        hb.path_hash[s] = e->hash;
        hb.genre_crc[s] = cur.finder ? 0 : gcrc;
        hb.seen[s] = 1;
        /* a song played outside Finder: every genre of its tags */
        hb.read_tags[s] = !cur.finder && k != HB_NO_SONG;
        song_index_add(s);
        if (k != HB_NO_SONG)
            hb.key_song[k] = s;
        hb.songs_changed = true;
        return;
    }
    /* known: what changed of it */
    const uint32_t s = cur.song;
    uint8_t *w = song_w(s);
    bool moved = false, retagged = false;
    uint16_t flags = hb_le16(w + HB_S_FLAGS);
    if (!(flags & HISTORY_SONG_ON_IPOD) || hb.path_hash[s] != e->hash)
    {
        if (hb.path_hash[s])
            alias_add(hb.path_hash[s], s);
        hb_put32(w + HB_S_PATH, intern(e->path));
        hb.path_hash[s] = e->hash;
        map_put(&hb.by_hash, e->hash, s, false);
        moved = true;
    }
    const uint16_t want_flags = (flags & ~(HISTORY_SONG_ON_IPOD
                                           | HISTORY_SONG_NOT_MUSIC))
                                | HISTORY_SONG_ON_IPOD
                                | (e->kind ? HISTORY_SONG_NOT_MUSIC : 0);
    if (want_flags != flags)
    {
        hb_put16(w + HB_S_FLAGS, want_flags);
        retagged |= (want_flags ^ flags) & HISTORY_SONG_NOT_MUSIC;
        moved = true;
    }
    if ((long)hb_le32(w + HB_S_LENGTH) != MAX(e->length, 0))
    {
        hb_put32(w + HB_S_LENGTH, MAX(e->length, 0));
        retagged = true;
    }
    const uint16_t year = e->year > 0 && e->year < 65536 ? e->year : 0;
    if (hb_le16(w + HB_S_YEAR) != year)
    {
        hb_put16(w + HB_S_YEAR, year);
        retagged = true;
    }
    set_name(w, HB_S_TITLE, e->title, &retagged);
    set_name(w, HB_S_ARTIST, e->artist, &retagged);
    set_name(w, HB_S_ALBUM, e->album, &retagged);
    set_name(w, HB_S_ALBUM_ARTIST, e->albumartist, &retagged);
    if (flags & HISTORY_SONG_FINDER)
        set_name(w, HB_S_GENRE, e->genre, &retagged);
    else if (hb.genre_crc[s] != gcrc)
    {
        /* the file's tags changed: every genre read again if it was */
        if (flags & HISTORY_SONG_ALL_GENRES)
            hb.read_tags[s] = 1;
        else
            set_name(w, HB_S_GENRE, e->genre, &retagged);
        hb.genre_crc[s] = gcrc;
        retagged = true;
    }
    if (retagged)
        hb.counter++;
    if (moved || retagged)
        hb.songs_changed = true;
}

static bool db_pass(void)
{
    cur.song = HB_NO_SONG;
    return tagcache_history_pass(want, take, NULL, hb.bufs, hb.stop);
}

/* What a build takes beyond songs.dat, counted by a pass (need_count())
   for one short of memory with a database entry's share of it: the songs
   new, the bytes of the names take() and tags_read() may add, the strings
   known songs' new names bring, and firstseen.dat's candidates. Not
   counted: that share. */
struct hb_need
{
    uint32_t songs, names, strings, cand;
    bool counted;
};

/* a genre read from the tags, of every genre (tags_read()) */
#define HB_GENRES_READ 64

static void name_need(struct hb_need *n, const char *s)
{
    if (!s || !*s)
        return;
    n->names += strlen(s) + 1;
    n->strings++;
}

/* what take() would add, the same entries wanted (want()) */
static void take_count(struct tagcache_history_entry *e, void *data)
{
    struct hb_need *n = data;
    if (cur.song == HB_NO_SONG)
    {
        if (cur.probe && !lf_probe_hit(e->artist, e->title))
            return;
        /* its seven strings are a new song's share (songs_load()) */
        const uint32_t strings = n->strings;
        n->songs++;
        name_need(n, e->title);
        name_need(n, e->artist);
        name_need(n, e->album);
        name_need(n, e->albumartist);
        name_need(n, e->genre);
        name_need(n, e->path);
        if (!cur.finder && map_get(&hb.key_map, e->hash) != HB_NO_SONG)
            n->names += HB_GENRES_READ;
        n->strings = strings;
        return;
    }
    const uint32_t s = cur.song;
    const uint8_t *w = hb_song(&hb.songs, s);
    const uint16_t flags = hb_le16(w + HB_S_FLAGS);
    if (!(flags & HISTORY_SONG_ON_IPOD) || hb.path_hash[s] != e->hash)
        name_need(n, e->path);
    static const int fields[] = { HB_S_TITLE, HB_S_ARTIST, HB_S_ALBUM,
                                  HB_S_ALBUM_ARTIST, HB_S_GENRE };
    const char *values[] = { e->title, e->artist, e->album, e->albumartist,
                             e->genre };
    for (unsigned i = 0; i < ARRAYLEN(fields); i++)
        if (strcmp(hb_name(&hb.songs, hb_le32(w + fields[i])),
                   values[i] ? values[i] : ""))
            name_need(n, values[i]);
    if (!(flags & HISTORY_SONG_FINDER) && (flags & HISTORY_SONG_ALL_GENRES)
        && hb.genre_crc[s] != crc_32(e->genre, strlen(e->genre), 0xffffffff))
    {
        n->names += HB_GENRES_READ;
        n->strings++;
    }
}

/* Every genre of a played song's tags, as the database keeps the first */
static void tags_read(volatile int *done)
{
    struct mp3entry *id3 = hb_take(sizeof(struct mp3entry));
    if (!id3)
        return;
    for (uint32_t s = 0; s < hb.songs.count && !hb_short; s++)
    {
        if (!hb.read_tags[s])
            continue;
        if ((s & 15) == 0)
        {
            yield();
            if (stopped())
                return;
        }
        uint8_t *w = song_w(s);
        const char *path = hb_name(&hb.songs, hb_le32(w + HB_S_PATH));
        int fd = *path ? open(path, O_RDONLY) : -1;
        if (fd < 0)
            continue;
        memset(id3, 0, sizeof(*id3));
        const bool ok = get_metadata_ex(id3, fd, path, METADATA_ALL_GENRES);
        close(fd);
        hb.read_tags[s] = 0;
        if (!ok)
            continue;
        /* no room left for its names: the database's genre kept, as
           Finder's would be */
        const char *g = id3->genre_string ? id3->genre_string : "";
        if (hb.songs.pool_used + strlen(g) + 1 > hb.names_cap)
            continue;
        uint16_t flags = hb_le16(w + HB_S_FLAGS) | HISTORY_SONG_ALL_GENRES;
        const uint32_t genre = intern(g);
        if (genre != hb_le32(w + HB_S_GENRE)
            || flags != hb_le16(w + HB_S_FLAGS))
        {
            hb_put32(w + HB_S_GENRE, genre);
            hb_put16(w + HB_S_FLAGS, flags);
            hb.songs_changed = true;
        }
        if (done)
            (*done)++;
    }
}

/* The songs the pass didn't find left the iPod: their paths kept as
   aliases, for their plays */
static void songs_gone(void)
{
    for (uint32_t s = 0; s < hb.songs.count; s++)
    {
        uint8_t *w = song_w(s);
        const uint16_t flags = hb_le16(w + HB_S_FLAGS);
        if (hb.seen[s] || !(flags & HISTORY_SONG_ON_IPOD))
            continue;
        if (hb.path_hash[s])
        {
            /* in by_hash already, as its path's: an alias of its own now */
            if (hb.n_aliases < hb.cap_aliases)
            {
                hb.aliases[hb.n_aliases].hash = hb.path_hash[s];
                hb.aliases[hb.n_aliases].index = s;
                hb.n_aliases++;
            }
        }
        hb.path_hash[s] = 0;
        hb_put32(w + HB_S_PATH, 0);
        hb_put16(w + HB_S_FLAGS, flags & ~HISTORY_SONG_ON_IPOD);
        hb.songs_changed = true;
    }
}

/* firstseen.dat: a row for each song the database has that it hasn't, with
   the plays the database counted before the history logged them */
static uint32_t counted_of_song(uint32_t s, const uint32_t *by_song)
{
    return s == HB_NO_SONG ? 0 : by_song[s];
}

static void first_row(uint8_t *r, const struct cand *c, const uint32_t *by_song)
{
    const uint32_t s = song_of_id(c->id);
    uint32_t counted;
    if (s != HB_NO_SONG)
        counted = counted_of_song(s, by_song);
    else
    {
        const uint32_t k = map_get(&hb.key_map, c->hash);
        counted = k != HB_NO_SONG ? hb.key_counted[k] : 0;
    }
    const uint32_t plays = c->count > counted ? c->count - counted : 0;
    hb_put64(r, c->id);
    hb_put32(r + 8, hb.now);
    hb_put32(r + 12, plays);
    /* the database's are unix times, of the local clock */
    hb_put32(r + 16, c->added > 946684800 ? c->added - 946684800 : 0);
    hb_put32(r + 20, c->last >= 0x40000000 && c->last > 946684800
                     ? c->last - 946684800 : 0);
}

/* the rows written a piece at a time */
#define FIRST_PIECE 512

/* With the candidates on the top of the memory (a counted build's), they
   are given back to top before the file is read again for the years */
static bool firstseen_add(bool cand_on_top, size_t top)
{
    if (!hb.n_cand)
    {
        if (cand_on_top)
            hb_top_release(top);
        return true;
    }
    const size_t mark = hb_mark();
    uint32_t *by_song = hb_take((hb.songs.count + 1) * sizeof(uint32_t));
    uint8_t *rows = hb_take(FIRST_PIECE * 24);
    if (!by_song || !rows)
        return false;
    memset(by_song, 0, (hb.songs.count + 1) * sizeof(uint32_t));
    for (uint32_t k = 0; k < hb.n_keys; k++)
        if (hb.key_song[k] != HB_NO_SONG)
            by_song[hb.key_song[k]] += hb.key_counted[k];
    /* appended after the last whole row; a file whose head isn't whole has
       no rows that can be read, and is begun again */
    int fd = hb.first ? open(HISTORY_FIRST_FILE, O_RDWR) : -1;
    if (fd < 0)
    {
        if (hb.first_size)
            health_note("history: firstseen.dat damaged, begun again");
        fd = open(HISTORY_FIRST_FILE, O_RDWR | O_CREAT | O_TRUNC, 0666);
        uint8_t head[16];
        memset(head, 0, 16);
        hb_put32(head, HISTORY_MAGIC('R','W','F','S'));
        hb_put16(head + 4, 1);
        hb_put16(head + 6, 16);
        if (fd < 0 || write(fd, head, 16) != 16)
        {
            if (fd >= 0)
                close(fd);
            remove(HISTORY_FIRST_FILE);
            return false;
        }
        hb.first_rows = 0;
    }
    const off_t at = 16 + (off_t)hb.first_rows * 24;
    bool ok = ftruncate(fd, at) == 0 && lseek(fd, at, SEEK_SET) == at;
    for (uint32_t i = 0; ok && i < hb.n_cand;)
    {
        const uint32_t n = MIN(hb.n_cand - i, FIRST_PIECE);
        for (uint32_t j = 0; j < n; j++)
            first_row(rows + j * 24, &hb.cand[i + j], by_song);
        ok = write(fd, rows, n * 24) == (ssize_t)(n * 24);
        i += n;
    }
    if (!ok)
        ftruncate(fd, at);
    close(fd);
    hb_release(mark);
    if (cand_on_top)
    {
        hb.cand = NULL;
        hb.n_cand = hb.cap_cand = 0;
        hb_top_release(top);
    }
    if (!ok)
        return false;
    /* read again, for the years */
    return rows_load(HISTORY_FIRST_FILE, HISTORY_MAGIC('R','W','F','S'),
                     &hb.first, &hb.first_rows, &hb.first_size,
                     &hb.first_crc);
}

/* songs-index.dat, if songs.dat changed since it was made */
static int cmp_pair(const void *a, const void *b)
{
    const uint64_t x = hb_le64(a), y = hb_le64(b);
    return x < y ? -1 : x > y;
}

/* songs-index.dat's rows: of a key, a song's own path before aliases (by
   their order, at +12 meanwhile), then by index, as the disk's build has
   them too */
static int cmp_index_row(const void *a, const void *b)
{
    const int c = cmp_pair(a, b);
    if (c)
        return c;
    const uint8_t *x = a, *y = b;
    if (hb_le32(x + 12) != hb_le32(y + 12))
        return hb_le32(x + 12) < hb_le32(y + 12) ? -1 : 1;
    return hb_le32(x + 8) < hb_le32(y + 8) ? -1
           : hb_le32(x + 8) > hb_le32(y + 8);
}

static bool index_write(void)
{
    const size_t mark = hb_mark();
    uint8_t *old;
    const ssize_t size = load_file(HISTORY_INDEX_FILE, &old, 0);
    if (cache_valid(old, size, HISTORY_MAGIC('R','W','S','I'), 1, 32)
        && hb_le32(old + 20) == hb.songs.crc)
    {
        hb_release(mark);
        return true;
    }
    hb_release(mark);
    uint32_t hashes = 0;
    for (uint32_t s = 0; s < hb.songs.count; s++)
        hashes += hb.path_hash[s] != 0;
    hashes += hb.n_aliases;
    size_t total = 32 + ((size_t)hb.songs.count + hashes) * 16;
    uint8_t *d = hb_take(total);
    if (!d)
        return false;
    memset(d, 0, total);
    uint8_t *p = d + 32;
    for (uint32_t s = 0; s < hb.songs.count; s++, p += 16)
    {
        hb_put64(p, hb_le64(hb_song(&hb.songs, s) + HB_S_ID));
        hb_put32(p + 8, s);
    }
    qsort(d + 32, hb.songs.count, 16, cmp_index_row);
    uint8_t *h = p;
    for (uint32_t s = 0; s < hb.songs.count; s++)
    {
        if (!hb.path_hash[s])
            continue;
        hb_put64(p, hb.path_hash[s]);
        hb_put32(p + 8, s);
        p += 16;
    }
    for (uint32_t i = 0; i < hb.n_aliases; i++, p += 16)
    {
        hb_put64(p, hb.aliases[i].hash);
        hb_put32(p + 8, hb.aliases[i].index);
        hb_put32(p + 12, i + 1);
    }
    qsort(h, hashes, 16, cmp_index_row);
    uint32_t u = 0;
    for (uint32_t i = 0; i < hashes; i++)
        if (!u || hb_le64(h + (u - 1) * 16) != hb_le64(h + i * 16))
            memmove(h + u++ * 16, h + i * 16, 16);
    hashes = u;
    for (uint32_t i = 0; i < hashes; i++)
        hb_put32(h + i * 16 + 12, 0);
    total = 32 + ((size_t)hb.songs.count + hashes) * 16;
    hb_put32(d + 16, hashes);
    hb_put32(d + 20, hb.songs.crc);
    hb_head(d, total, HISTORY_MAGIC('R','W','S','I'), 1, 32, hb.songs.count);
    const bool ok = hb_write_file(HISTORY_INDEX_FILE, d, total);
    hb_release(mark);
    return ok;
}

/* genres.dat: each genre string's shown genres, by genre-table.dat */
static char *genre_id3_name(unsigned int n)
{
    return (char *)id3_get_num_genre(n);
}

static struct hb_genres genres;

static int cmp_u32(const void *a, const void *b)
{
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

/* genre-table.dat into g: false only if short of memory for it */
bool hb_genre_table(struct hb_genres *g, uint32_t *table_crc)
{
    memset(g, 0, sizeof(*g));
    *table_crc = 0;
    uint8_t *tdata;
    const ssize_t tsize = load_file(HISTORY_GENRE_TABLE, &tdata, 0);
    if (tsize > 0 && genre_table_load(&g->table, tdata, tsize)
        && g->table.crc == crc_32(tdata + GENRE_TABLE_HEAD,
                                   tsize - GENRE_TABLE_HEAD, 0xffffffff))
    {
        g->table.id3_name = genre_id3_name;
        g->have_table = true;
        *table_crc = g->table.crc;
    }
    else if (hb_short)
        return false;
    return true;
}

/* genres.dat for the genre strings at the sorted pool offsets raw[] (each
   once), name(i) the i-th's: the old one if made of the same songs.dat
   and table, else made and written. Its data, or NULL if short of memory
   or room. */
const uint8_t *hb_genres_file(const struct hb_genres *g, const uint32_t *raw,
                              uint32_t strings,
                              const char *(*name)(uint32_t i, void *data),
                              void *data, uint32_t songs_crc,
                              uint32_t table_crc)
{
    const size_t mark = hb_mark();
    uint8_t *old;
    ssize_t osize = load_file(HISTORY_GENRES_FILE, &old, 0);
    const bool keep = cache_valid(old, osize, HISTORY_MAGIC('R','W','G','E'),
                                  1, 32)
                      && hb_le32(old + 24) == songs_crc
                      && hb_le32(old + 28) == table_crc
                      && hb_le32(old + 8) == strings;
    if (keep)
        return old;
    hb_release(mark);
    /* values: (shown, how) each once, in the strings' order */
    struct genre_work *w = hb_take(sizeof(struct genre_work));
    char *out = hb_take(1024);
    uint16_t *members = hb_take((size_t)strings * GENRE_MAX_VALUES
                                * sizeof(uint16_t) + 2);
    uint32_t *values = hb_take((size_t)strings * GENRE_MAX_VALUES
                               * sizeof(uint32_t) + 4);
    uint8_t *rows = hb_take((size_t)strings * 12 + 4);
    if (!w || !out || !members || !values || !rows)
        return NULL;
    uint32_t n_members = 0, n_values = 0;
    for (uint32_t i = 0; i < strings; i++)
    {
        const char *gs = name(i, data);
        uint8_t flags = 0, count = 0;
        bool not_music = false, music = false;
        const uint32_t first = n_members;
        /* members are u16s: a string past them has none */
        if (g->have_table && *gs
            && n_members + GENRE_MAX_VALUES <= 0xffff)
        {
            const int k = genre_split(&g->table, w, gs, strlen(gs), out,
                                      1024, NULL);
            const char *v = out;
            uint16_t shown_seen[GENRE_MAX_VALUES];
            int n_seen = 0;
            for (int j = 0; j < k; j++, v += strlen(v) + 1)
            {
                const struct genre_found f =
                    genre_lookup(&g->table, w, v, strlen(v));
                if (f.family == GENRE_NOT_MUSIC)
                {
                    not_music = true;
                    continue;
                }
                if (f.shown == GENRE_NO_SHOWN)
                    continue;
                music = true;
                bool dup = false;
                for (int q = 0; q < n_seen; q++)
                    dup |= shown_seen[q] == f.shown;
                if (dup)
                    continue;
                shown_seen[n_seen++] = f.shown;
                const uint32_t value = f.shown | (uint32_t)f.how << 16;
                uint32_t vi = 0;
                while (vi < n_values && values[vi] != value)
                    vi++;
                if (vi == n_values)
                    values[n_values++] = value;
                members[n_members++] = vi;
                count++;
            }
        }
        if (not_music && !music)
            flags |= HISTORY_GENRE_NOT_MUSIC;
        else if (!count)
            flags |= HISTORY_GENRE_NONE;
        uint8_t *r = rows + i * 12;
        hb_put32(r, raw[i]);
        hb_put16(r + 4, count ? first : 0);
        r[6] = count;
        r[7] = flags;
        hb_put32(r + 8, 0);
    }
    const size_t total = 32 + (size_t)strings * 12 + n_values * 4
                         + n_members * 2;
    uint8_t *d = hb_take(total);
    if (!d)
        return NULL;
    memset(d, 0, 32);
    memcpy(d + 32, rows, (size_t)strings * 12);
    uint8_t *p = d + 32 + (size_t)strings * 12;
    for (uint32_t i = 0; i < n_values; i++, p += 4)
    {
        hb_put16(p, values[i] & 0xffff);
        p[2] = values[i] >> 16;
        p[3] = 0;
    }
    for (uint32_t i = 0; i < n_members; i++, p += 2)
        hb_put16(p, members[i]);
    hb_put32(d + 16, n_values);
    hb_put32(d + 20, n_members);
    hb_put32(d + 24, songs_crc);
    hb_put32(d + 28, table_crc);
    hb_head(d, total, HISTORY_MAGIC('R','W','G','E'), 1, 32, strings);
    if (!hb_write_file(HISTORY_GENRES_FILE, d, total))
        return NULL;
    return d;
}

static const char *pool_genre(uint32_t i, void *data)
{
    return hb_name(&hb.songs, ((const uint32_t *)data)[i]);
}

static bool genres_make(uint32_t *table_crc)
{
    if (!hb_genre_table(&genres, table_crc))
        return false;
    /* the strings, sorted, each once */
    const uint32_t n = hb.songs.count;
    uint32_t *raw = hb_take((n + 1) * sizeof(uint32_t));
    genres.first = hb_take((n + 1) * sizeof(uint16_t));
    genres.n = hb_take(n + 1);
    genres.flags = hb_take(n + 1);
    if (!raw || !genres.first || !genres.n || !genres.flags)
        return false;
    uint32_t strings = 0;
    for (uint32_t s = 0; s < n; s++)
        raw[strings++] = hb_le32(hb_song(&hb.songs, s) + HB_S_GENRE);
    qsort(raw, strings, sizeof(uint32_t), cmp_u32);
    uint32_t u = 0;
    for (uint32_t i = 0; i < strings; i++)
        if (!u || raw[u - 1] != raw[i])
            raw[u++] = raw[i];
    strings = u;
    const uint8_t *d = hb_genres_file(&genres, raw, strings, pool_genre, raw,
                                      hb.songs.crc, *table_crc);
    if (!d)
        return false;
    /* each song's members, by its string */
    const uint8_t *rows = d + 32;
    const uint32_t n_values = hb_le32(d + 16), n_members = hb_le32(d + 20);
    const uint8_t *vals = rows + (size_t)strings * 12;
    const uint8_t *mem = vals + n_values * 4;
    genres.members = hb_take(n_members * sizeof(uint16_t) + 2);
    if (!genres.members)
        return false;
    for (uint32_t i = 0; i < n_members; i++)
    {
        const uint16_t vi = hb_le16(mem + i * 2);
        genres.members[i] = vi < n_values ? hb_le16(vals + vi * 4)
                                          : GENRE_NO_SHOWN;
    }
    for (uint32_t s = 0; s < n; s++)
    {
        const uint32_t g = hb_le32(hb_song(&hb.songs, s) + HB_S_GENRE);
        uint32_t lo = 0, hi = strings;
        while (lo < hi)
        {
            const uint32_t mid = (lo + hi) / 2;
            if (hb_le32(rows + mid * 12) < g)
                lo = mid + 1;
            else
                hi = mid;
        }
        if (lo < strings && hb_le32(rows + lo * 12) == g)
        {
            const uint8_t *r = rows + lo * 12;
            genres.first[s] = hb_le16(r + 4);
            genres.n[s] = r[6];
            genres.flags[s] = r[7];
            if (genres.first[s] + genres.n[s] > n_members)
                genres.n[s] = 0;
        }
        else
        {
            genres.first[s] = 0;
            genres.n[s] = 0;
            genres.flags[s] = HISTORY_GENRE_NONE;
        }
    }
    return true;
}

/* Last.fm's scrobbles: lastfm.dat (history_cache.h), which nothing writes,
   read only if it is there, as untrusted. Its scrobbles are read a block at
   a time through a small buffer, never whole; with the file's crc wrong,
   only the blocks whose own crc is right are read, and only the tracks
   whose names are all in such blocks. A scrobble counts in its year if
   - its track names a song: one of the library's of the same artist and
     title, keyed as lf_fold() has them (the album, then the iPod, telling
     several apart), else a song of Last.fm's own (HISTORY_SONG_LASTFM,
     whose id is the names' key), made here;
   - it isn't this iPod's own: the history logged no play of the same song
     within LF_NEAR seconds of it (one scrobble a play);
   - it is not from a year left out, short of memory (lf_needs()).
   Its time heard is the song's length times Last.fm's ratio, learned from
   the iPod's own scrobbles (ratios_make()). The estimates of the Mac's
   plays and of those before the history knew a song lose the scrobbles of
   the same song in their span: the same plays, counted once. */
#define LF_HEAD      32
#define LF_SBLOCK    256         /* scrobbles a block */
#define LF_TBLOCK    256         /* tracks a block */
#define LF_PBLOCK    4096        /* bytes of the pool a block */
#define LF_NEAR      600         /* this iPod's own: a logged play this near */
#define LF_END       (36525u * 86400u) /* 2100-01-01: past HB_YEARS_MAX */
/* The memory plan (bytes, measured in the sim with room to spare).
   songs.dat is loaded with room for a song more for each of the database's
   entries, which Last.fm's own share; or, if more, for as many of
   lastfm.dat's tracks as the memory allows (lf_slots()): what is left once
   each song and entry of the library has LF_LIB_COST, at LF_SLOT_COST a
   song. After the database's pass, a song costs the rest of the build
   LF_SONG_COST (the years' arrays above all), a new artist or album of
   Last.fm's own songs LF_NX_COST and 4 a year since 2000 (the years'
   tables of artists), a play of the largest year LF_PLAY_COST, and the
   rest LF_REST_COST: beyond what is left, the oldest months of Last.fm
   are left out (lf_needs()). What lastfm.dat itself takes while it is read
   is limited to a quarter of the memory (lf_open()); while the songs are
   matched, a track's keys take LF_KEY_COST (30, and 8 for its probe key
   in the pass or its place sorted by id after it, when the songs' maps are
   given back), its names are read again when needed, and the tracks whose
   keys don't fit beside LF_PASS_ROOM and the songs' maps (LF_INDEX_COST a
   song) are left out, the oldest months first (lf_keys_load()). Months, not years: a year too large for the memory
   still has its newest months. */
#define LF_LIB_COST    480
#define LF_SLOT_COST   640
#define LF_SONG_COST   176
#define LF_NX_COST     72
#define LF_PLAY_COST   28
#define LF_REST_COST   (1024 * 1024)
#define LF_NAME_BYTES  64            /* a song's names, kept room for */
#define LF_KEY_COST    38
#define LF_INDEX_COST  84
#define LF_PASS_ROOM   (256 * 1024)
#define LF_PCACHE      8             /* blocks of the pool kept read: twice
                                        the 16 KB a name points back */
#define LF_NAME_MAX    1024          /* a name this long: as unreadable */
#define LF_MONTHS      (HB_YEARS_MAX * 12) /* months from 2000 */
#define LF_NO_MONTH    0xffff

static struct
{
    bool on;                     /* a file whose head was right */
    bool whole;                  /* its crc right: every block too */
    uint32_t size, crc;          /* the file's size and head crc */
    uint32_t count, tracks, pool_size;
    uint32_t n_sb, n_tb, n_pb;
    uint32_t at_scr, at_trk, at_pool;
    uint32_t t_end;              /* scrobbles from this time on left out */
    uint32_t cutoff;             /* and before this one (lf_needs()) */
    uint32_t *crcs;              /* each block's */
    /* the scrobbles' blocks: read right, their first and last time */
    uint8_t *sb_ok;
    uint32_t *sb_first, *sb_last;
    uint8_t *buf;                /* a block of scrobbles */
    uint8_t *dup;                /* this iPod's own, a bit each */
    uint32_t *trk_song;          /* each track's song, HB_NO_SONG none */
    /* while the songs are matched, at the top: each track's newest month
       (month_of(); LF_NO_MONTH none, or left out), and the keys of the
       tracks kept, in the tracks' order: the track, its id and the id
       without what versions add, its album's key, its artist's (for the
       estimate) and its names' bytes */
    uint16_t *trk_month;
    uint32_t n_keys;
    uint32_t *k_trk, *k_album, *k_artist;
    uint64_t *k_id, *k_base;
    uint16_t *k_names;
    int key_cut;                 /* the oldest month of the tracks kept */
    /* what reads names again: each block of the tracks and of the pool,
       0 not read yet, 1 right, 2 not; a block of tracks and LF_PCACHE of
       the pool, kept read; three names of LF_NAME_MAX */
    uint8_t *tb_state, *pb_state, *tblock, *pcache;
    uint32_t tb_at, pc_block[LF_PCACHE], pc_age[LF_PCACHE], pc_clock;
    char *names;
    uint32_t year_plays[HB_YEARS_MAX]; /* counted, each year's */
    uint32_t pairs;              /* the iPod's own, matched to its plays */
    uint64_t pair_heard, pair_len; /* their logged time and length, ms */
    uint16_t ratio;              /* Last.fm's, x 32768 */
    size_t tracks_top, probe_top; /* the marks of the tracks' and the
                                     probe's memory */
    bool db_changed;             /* the database, since the last build */
    uint32_t made;               /* Last.fm's own songs made by this build */
    uint32_t songs_before;       /* the songs and the names' pool */
    uint32_t names_before;       /* before they were made */
    bool took_part;              /* read, for this build */
    bool short_out;              /* left out short of memory: the state */
    uint32_t out_entries;        /* says so, and the database's entries
                                    when it first was */
} lf;

/* A name's key, into h (FNV-1a-64): ASCII letters in lower case, digits,
   other bytes (UTF-8) as they are, "&" as "and", the rest (spaces,
   punctuation) left out; every byte, letters in lower case, if that
   leaves nothing */
static uint64_t lf_fold(uint64_t h, const char *s, size_t len)
{
    uint64_t k = h;
    bool kept = false;
    for (size_t i = 0; i < len; i++)
    {
        unsigned char c = s[i];
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        if (c == '&')
        {
            k = (k ^ 'a') * HB_FNV64_PRIME;
            k = (k ^ 'n') * HB_FNV64_PRIME;
            k = (k ^ 'd') * HB_FNV64_PRIME;
        }
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 0x80)
            k = (k ^ c) * HB_FNV64_PRIME;
        else
            continue;
        kept = true;
    }
    if (kept)
        return k;
    for (size_t i = 0; i < len; i++)
    {
        unsigned char c = s[i];
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        h = (h ^ c) * HB_FNV64_PRIME;
    }
    return h;
}

/* Where a word starts at s + i, letters in either case, followed by a
   space, a full stop or the end */
static bool lf_word(const char *s, size_t i, size_t len, const char *w)
{
    size_t n = strlen(w);
    if (i + n > len || strncasecmp(s + i, w, n))
        return false;
    return i + n == len || s[i + n] == ' ' || s[i + n] == '.';
}

/* A name without what versions add: from a bracket, " - ", or "feat.",
   "ft." or "featuring" on (title), or from those words alone (artist) */
static size_t lf_base_len(const char *s, bool title)
{
    const size_t len = strlen(s);
    for (size_t i = 1; i < len; i++)
    {
        if (title && (s[i] == '(' || s[i] == '['))
            return i;
        if (s[i - 1] != ' ')
            continue;
        if ((title && s[i] == '-' && i + 1 < len && s[i + 1] == ' ')
            || lf_word(s, i, len, "feat") || lf_word(s, i, len, "ft")
            || lf_word(s, i, len, "featuring"))
            return i;
    }
    return len;
}

/* The key of an artist and title: Last.fm's own song's id (report.md
   5.6), and their key without what versions add */
static uint64_t lf_id(const char *artist, const char *title, bool base)
{
    uint64_t h = lf_fold(HB_FNV64_START, artist,
                         base ? lf_base_len(artist, false) : strlen(artist));
    h = (h ^ 0) * HB_FNV64_PRIME;
    h = lf_fold(h, title, base ? lf_base_len(title, true) : strlen(title));
    return h ? h : 1;
}

static uint32_t lf_album_key(const char *album)
{
    if (!*album)
        return 0;
    const uint64_t h = lf_fold(HB_FNV64_START, album, strlen(album));
    return (uint32_t)(h ^ (h >> 32)) | 1;
}

/* a map at the top of the memory, for what is given back with it */
static bool map_init_top(struct map *m, uint32_t want)
{
    uint32_t size = 64;
    while (size / 10 * 7 < want + 1)
        size <<= 1;
    m->keys = hb_take_top(size * sizeof(uint64_t));
    m->vals = hb_take_top(size * sizeof(uint32_t));
    if (!m->keys || !m->vals)
        return false;
    memset(m->keys, 0, size * sizeof(uint64_t));
    m->mask = size - 1;
    m->used = 0;
    return true;
}

static bool lf_read(int fd, uint32_t at, void *buf, size_t size)
{
    return lseek(fd, at, SEEK_SET) == (off_t)at
           && read(fd, buf, size) == (ssize_t)size;
}

/* A scrobble of a block that can be read: in the years, of a track there
   is, not before the one before it in the block (prev) */
static bool lf_kept(uint32_t t, uint32_t track, uint32_t *prev)
{
    if (!t || t >= lf.t_end || track >= lf.tracks || t < *prev)
        return false;
    *prev = t;
    return true;
}

/* Block b's scrobbles into lf.buf: how many */
static uint32_t lf_block(int fd, uint32_t b)
{
    const uint32_t n = MIN(LF_SBLOCK, lf.count - b * LF_SBLOCK);
    return lf_read(fd, lf.at_scr + b * LF_SBLOCK * 8, lf.buf, n * 8) ? n : 0;
}

static const char why_short[] = "short of memory";

/* Last.fm left out of this build. Short of memory, the build goes on
   without it (the shortage handled), and the state keeps that, for the
   next builds not to try again with the same file (lf_open()). */
static void lf_off(const char *why)
{
    lf.on = false;
    if (why == why_short)
    {
        hb_short = false;
        if (!lf.short_out)
            lf.out_entries = MAX(hb.entries, 0);
        lf.short_out = true;
    }
    health_note("history: Last.fm left out, %s", why);
}

/* state.dat's head, if the file is whole: its crc checked over the rows */
static bool state_head(uint8_t *head)
{
    const int fd = open(HISTORY_STATE_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    const off_t size = ffilesize(fd);
    bool ok = size >= HISTORY_STATE_HEAD
              && read(fd, head, HISTORY_STATE_HEAD) == HISTORY_STATE_HEAD
              && hb_le32(head) == HISTORY_MAGIC('R','W','S','T')
              && hb_le16(head + 4) == 1
              && hb_le16(head + 6) == HISTORY_STATE_HEAD
              && size == HISTORY_STATE_HEAD
                         + (off_t)hb_le32(head + 8) * HISTORY_STATE_ROW;
    uint32_t crc = crc_32(head + 16, HISTORY_STATE_HEAD - 16, 0xffffffff);
    const uint32_t years = ok ? hb_le32(head + 8) : 0;
    /* the rows, one at a time, into the crc */
    for (uint32_t i = 0; ok && i < years; i++)
    {
        uint8_t row[HISTORY_STATE_ROW];
        ok = read(fd, row, sizeof(row)) == sizeof(row);
        crc = crc_32(row, sizeof(row), crc);
    }
    close(fd);
    return ok && crc == hb_le32(head + 12);
}

/* The last build's state: this lastfm.dat left out short of memory, and
   the database not a tenth smaller since (memory may fit then) */
static bool lf_short_before(void)
{
    uint8_t head[HISTORY_STATE_HEAD];
    if (!state_head(head) || hb_le32(head + HISTORY_ST_LASTFM_OUT) != 1
        || hb_le32(head + HISTORY_ST_LASTFM_SIZE) != lf.size
        || hb_le32(head + HISTORY_ST_LASTFM_CRC) != lf.crc)
        return false;
    const uint32_t then = hb_le32(head + HISTORY_ST_LASTFM_OUT_ENTRIES);
    if (then && (uint64_t)MAX(hb.entries, 0) * 10 <= (uint64_t)then * 9)
        return false;
    lf.out_entries = then;
    return true;
}

/* The file's head and blocks: what can be read of it, each block's times,
   in memory kept for the build. Last.fm is left out, with a note, if the
   file can't be read or takes too much of the memory. */
static void lf_open(void)
{
    memset(&lf, 0, sizeof(lf));
    lf.t_end = hb.now ? hb_days_before_year(hb.now_year + 1) * 86400u
                      : LF_END;
    if (lf.t_end > LF_END)
        lf.t_end = LF_END;
    int fd = open(HISTORY_LASTFM_FILE, O_RDONLY);
    if (fd < 0)
        return;
    uint8_t head[LF_HEAD];
    const off_t size = ffilesize(fd);
    lf.size = size > 0 ? size : 0;
    const bool got = size >= 16 && read(fd, head, LF_HEAD) >= 16;
    lf.crc = got ? hb_le32(head + 12) : 0;
    /* left out short of memory, by this build's first try or by the last
       build with this file: the state says so with its size and crc, and
       it isn't tried again until it changes, or the database has lost a
       tenth of its entries */
    if (lf_left_out || lf_short_before())
    {
        close(fd);
        if (!lf_left_out)
            health_note("history: Last.fm left out, %s with this lastfm.dat "
                        "before", why_short);
        else
            lf.out_entries = MAX(hb.entries, 0);
        lf.short_out = true;
        return;
    }
    bool ok = got && size >= LF_HEAD
              && hb_le32(head) == HISTORY_MAGIC('R','W','L','F')
              && hb_le16(head + 4) == 1 && hb_le16(head + 6) == LF_HEAD;
    if (ok)
    {
        lf.count = hb_le32(head + 8);
        lf.tracks = hb_le32(head + 16);
        lf.pool_size = hb_le32(head + 20);
        lf.n_sb = (lf.count + LF_SBLOCK - 1) / LF_SBLOCK;
        lf.n_tb = (lf.tracks + LF_TBLOCK - 1) / LF_TBLOCK;
        lf.n_pb = (lf.pool_size + LF_PBLOCK - 1) / LF_PBLOCK;
        const uint64_t want = LF_HEAD
            + 4 * ((uint64_t)lf.n_sb + lf.n_tb + lf.n_pb)
            + 8 * (uint64_t)lf.count + 16 * (uint64_t)lf.tracks
            + lf.pool_size;
        ok = lf.pool_size && want == (uint64_t)size;
    }
    if (!ok)
    {
        close(fd);
        if (lf.size)
            lf_off(got && later_head(head, HISTORY_MAGIC('R','W','L','F'),
                                     LF_HEAD)
                   ? "lastfm.dat of a later format" : "lastfm.dat unreadable");
        return;
    }
    const uint32_t blocks = lf.n_sb + lf.n_tb + lf.n_pb;
    const uint64_t takes = (uint64_t)blocks * 4 + lf.n_sb * 9ull
                           + lf.count / 8 + lf.tracks * 4ull + LF_SBLOCK * 8
                           + 128;
    if (takes > arena_size / 4)
    {
        close(fd);
        lf_off("lastfm.dat too large");
        return;
    }
    lf.at_scr = LF_HEAD + blocks * 4;
    lf.at_trk = lf.at_scr + lf.count * 8;
    lf.at_pool = lf.at_trk + lf.tracks * 16;
    const size_t mark = hb_mark(), top = hb_top_mark();
    lf.crcs = hb_take(blocks * 4 + 4);
    lf.sb_ok = hb_take(lf.n_sb + 1);
    lf.sb_first = hb_take(lf.n_sb * 4 + 4);
    lf.sb_last = hb_take(lf.n_sb * 4 + 4);
    lf.buf = hb_take(LF_SBLOCK * 8);
    lf.dup = hb_take(lf.count / 8 + 1);
    lf.trk_song = hb_take(lf.tracks * 4 + 4);
    uint8_t *cbuf = hb_take_top(4096);
    if (!lf.crcs || !lf.sb_ok || !lf.sb_first || !lf.sb_last || !lf.buf
        || !lf.dup || !lf.trk_song || !cbuf)
    {
        close(fd);
        hb_release(mark);
        hb_top_release(top);
        hb_short = false;
        lf_off(why_short);
        return;
    }
    memset(lf.dup, 0, lf.count / 8 + 1);
    memset(lf.trk_song, 0xff, lf.tracks * 4 + 4);
    /* the whole's crc, and each block's */
    uint32_t crc = crc_32(head + 16, 16, 0xffffffff);
    for (uint32_t at = LF_HEAD; ok && at < lf.size;)
    {
        const uint32_t n = MIN(4096u, lf.size - at);
        ok = read(fd, cbuf, n) == (ssize_t)n;
        crc = crc_32(cbuf, n, crc);
        at += n;
    }
    hb_top_release(top);
    lf.whole = ok && crc == lf.crc;
    ok = ok && lf_read(fd, LF_HEAD, lf.crcs, blocks * 4);
    for (uint32_t i = 0; ok && i < blocks; i++)
        lf.crcs[i] = hb_le32((uint8_t *)&lf.crcs[i]);
    /* the scrobbles' blocks: their times, and theirs in order */
    uint32_t last = 0;
    for (uint32_t b = 0; ok && b < lf.n_sb; b++)
    {
        const uint32_t n = lf_block(fd, b);
        bool good = n && (lf.whole
                          || crc_32(lf.buf, n * 8, 0xffffffff) == lf.crcs[b]);
        uint32_t prev = 0, first = 0;
        for (uint32_t i = 0; good && i < n; i++)
        {
            const uint8_t *r = lf.buf + i * 8;
            if (lf_kept(hb_le32(r), hb_le32(r + 4), &prev) && !first)
                first = prev;
        }
        good = good && first && first >= last;
        lf.sb_ok[b] = good;
        lf.sb_first[b] = good ? first : 0;
        lf.sb_last[b] = good ? prev : 0;
        if (good)
            last = prev;
        if ((b & 31) == 31)
            yield();
    }
    close(fd);
    if (!ok)
    {
        hb_release(mark);
        lf_off("lastfm.dat unreadable");
        return;
    }
    lf.on = lf.took_part = true;
    if (!lf.whole)
        health_note("history: lastfm.dat damaged, its whole blocks read");
}

/* The room songs.dat is loaded with for Last.fm's own songs beyond the
   entries', and for their names: as many of the tracks as fit what is left
   of the memory once the library has its part, less the entries' */
static uint32_t lf_slots(uint32_t entries, uint32_t *names)
{
    *names = 0;
    if (!lf.on || lf.tracks <= entries)
        return 0;
    uint32_t count = 0;
    uint8_t head[32];
    int fd = open(HISTORY_SONGS_FILE, O_RDONLY);
    if (fd >= 0)
    {
        if (read(fd, head, 32) == 32
            && hb_le32(head) == HISTORY_MAGIC('R','W','S','G'))
            count = hb_le32(head + 8);
        close(fd);
    }
    const uint64_t lib = ((uint64_t)count + entries) * LF_LIB_COST
                         + LF_REST_COST;
    const uint64_t room = arena_size - arena_used;
    const uint64_t slots = room > lib ? (room - lib) / LF_SLOT_COST : 0;
    const uint32_t n = MIN(slots, (uint64_t)lf.tracks) > entries
                       ? MIN(slots, (uint64_t)lf.tracks) - entries : 0;
    *names = MIN((uint64_t)n * LF_NAME_BYTES, (uint64_t)lf.pool_size);
    return n;
}

/* Block b of the pool, read and checked: NULL if it can't be read right */
static const uint8_t *lf_pool_block(int fd, uint32_t b)
{
    if (b >= lf.n_pb || lf.pb_state[b] == 2)
        return NULL;
    int old = 0;
    for (int k = 0; k < LF_PCACHE; k++)
    {
        if (lf.pc_block[k] == b)
        {
            lf.pc_age[k] = ++lf.pc_clock;
            return lf.pcache + k * LF_PBLOCK;
        }
        if (lf.pc_age[k] < lf.pc_age[old])
            old = k;
    }
    uint8_t *p = lf.pcache + old * LF_PBLOCK;
    const uint32_t n = MIN(LF_PBLOCK, lf.pool_size - b * LF_PBLOCK);
    const bool ok = lf_read(fd, lf.at_pool + b * LF_PBLOCK, p, n)
        && (lf.whole || lf.pb_state[b] == 1
            || crc_32(p, n, 0xffffffff) == lf.crcs[lf.n_sb + lf.n_tb + b]);
    lf.pb_state[b] = ok ? 1 : 2;
    lf.pc_block[old] = ok ? b : UINT32_MAX;
    lf.pc_age[old] = ok ? ++lf.pc_clock : 0;
    return ok ? p : NULL;
}

/* The pool's string at off into buf (LF_NAME_MAX): its length, or -1 if
   it isn't whole in blocks that can be read, or is that long */
static int lf_name(int fd, uint32_t off, char *buf)
{
    int len = 0;
    buf[0] = 0;
    if (!off)
        return 0;
    while (off < lf.pool_size)
    {
        const uint8_t *p = lf_pool_block(fd, off / LF_PBLOCK);
        if (!p)
            return -1;
        const uint32_t end = MIN((off / LF_PBLOCK + 1) * LF_PBLOCK,
                                 lf.pool_size);
        for (; off < end; off++)
        {
            if (len == LF_NAME_MAX)
                return -1;
            buf[len] = p[off % LF_PBLOCK];
            if (!buf[len])
                return len;
            len++;
        }
    }
    return -1;
}

/* Track i's names into lf.names (artist, title, album, LF_NAME_MAX
   apart): false if its block can't be read right, or its artist or title
   can't be read or is empty; an album that can't be read as none */
static bool lf_names_of(int fd, uint32_t i)
{
    const uint32_t b = i / LF_TBLOCK;
    if (lf.tb_state[b] == 2)
        return false;
    if (lf.tb_at != b)
    {
        const uint32_t n = MIN(LF_TBLOCK, lf.tracks - b * LF_TBLOCK);
        const bool ok = lf_read(fd, lf.at_trk + b * LF_TBLOCK * 16, lf.tblock,
                                n * 16)
            && (lf.whole || lf.tb_state[b] == 1
                || crc_32(lf.tblock, n * 16, 0xffffffff)
                   == lf.crcs[lf.n_sb + b]);
        lf.tb_state[b] = ok ? 1 : 2;
        lf.tb_at = ok ? b : UINT32_MAX;
        if (!ok)
            return false;
    }
    const uint8_t *t = lf.tblock + (i % LF_TBLOCK) * 16;
    char *artist = lf.names, *title = artist + LF_NAME_MAX;
    char *album = title + LF_NAME_MAX;
    if (lf_name(fd, hb_le32(t), artist) <= 0
        || lf_name(fd, hb_le32(t + 4), title) <= 0)
        return false;
    if (lf_name(fd, hb_le32(t + 8), album) < 0)
        album[0] = 0;
    return true;
}

/* Until the songs are matched, at the top: each track's newest month, and
   the keys of the tracks of the newest months that fit (LF_KEY_COST a
   track) beside the songs' maps and the pass, the names read a block at a
   time. False if short of memory for that. */
static bool lf_keys_load(void)
{
    const uint32_t nt = lf.tracks;
    lf.trk_month = hb_take_top((size_t)nt * 2 + 2);
    lf.tb_state = hb_take_top(lf.n_tb + 1);
    lf.pb_state = hb_take_top(lf.n_pb + 1);
    lf.tblock = hb_take_top(LF_TBLOCK * 16);
    lf.pcache = hb_take_top(LF_PCACHE * LF_PBLOCK);
    lf.names = hb_take_top(3 * LF_NAME_MAX);
    if (!lf.trk_month || !lf.tb_state || !lf.pb_state || !lf.tblock
        || !lf.pcache || !lf.names)
        return false;
    memset(lf.trk_month, 0xff, (size_t)nt * 2 + 2);
    memset(lf.tb_state, 0, lf.n_tb + 1);
    memset(lf.pb_state, 0, lf.n_pb + 1);
    for (int k = 0; k < LF_PCACHE; k++)
    {
        lf.pc_block[k] = UINT32_MAX;
        lf.pc_age[k] = 0;
    }
    lf.tb_at = UINT32_MAX;
    lf.n_keys = 0;
    int fd = open(HISTORY_LASTFM_FILE, O_RDONLY);
    if (fd < 0)
    {
        lf_off("lastfm.dat unreadable");
        return true;
    }
    /* each track's newest month, and the tracks of each */
    const size_t mark = hb_mark();
    uint32_t *per_month = hb_take(LF_MONTHS * 4);
    if (!per_month)
    {
        close(fd);
        return false;
    }
    memset(per_month, 0, LF_MONTHS * 4);
    for (uint32_t b = 0; b < lf.n_sb; b++)
    {
        if (!lf.sb_ok[b])
            continue;
        const uint32_t n = lf_block(fd, b);
        if (!n)
        {
            close(fd);
            hb_release(mark);
            lf_off("lastfm.dat unreadable");
            return true;
        }
        uint32_t prev = 0;
        for (uint32_t i = 0; i < n; i++)
        {
            const uint32_t t = hb_le32(lf.buf + i * 8);
            const uint32_t trk = hb_le32(lf.buf + i * 8 + 4);
            if (!lf_kept(t, trk, &prev))
                continue;
            const int m = month_of(t);
            if (lf.trk_month[trk] == LF_NO_MONTH || lf.trk_month[trk] < m)
                lf.trk_month[trk] = m;
        }
        if ((b & 31) == 31)
            yield();
    }
    for (uint32_t i = 0; i < nt; i++)
        if (lf.trk_month[i] != LF_NO_MONTH)
            per_month[lf.trk_month[i]]++;
    /* the newest months whose tracks' keys fit */
    const uint64_t index = ((uint64_t)hb.songs.count + hb.songs.count / 4)
                           * LF_INDEX_COST + LF_PASS_ROOM;
    const uint64_t avail = arena_top - arena_used;
    const uint64_t room = avail > index ? avail - index : 0;
    uint64_t keys = 0;
    int cut = LF_MONTHS;
    bool any = false;
    for (int m = LF_MONTHS; m-- > 0;)
    {
        if (!per_month[m])
            continue;
        any = true;
        if ((keys + per_month[m]) * LF_KEY_COST > room)
            break;
        keys += per_month[m];
        cut = m;
    }
    bool older = false;
    for (int m = 0; m < cut && !older; m++)
        older = per_month[m];
    hb_release(mark);
    if (any && cut == LF_MONTHS)
    {
        close(fd);
        lf_off(why_short);
        return true;
    }
    lf.key_cut = cut;
    if (older)
        health_note("history: Last.fm's tracks before %d-%02d left out, "
                    "short of memory", 2000 + cut / 12, cut % 12 + 1);
    lf.k_trk = hb_take_top((size_t)keys * 4 + 4);
    lf.k_album = hb_take_top((size_t)keys * 4 + 4);
    lf.k_artist = hb_take_top((size_t)keys * 4 + 4);
    lf.k_id = hb_take_top((size_t)keys * 8 + 8);
    lf.k_base = hb_take_top((size_t)keys * 8 + 8);
    lf.k_names = hb_take_top((size_t)keys * 2 + 2);
    if (!lf.k_trk || !lf.k_album || !lf.k_artist || !lf.k_id || !lf.k_base
        || !lf.k_names)
    {
        close(fd);
        return false;
    }
    /* their keys, the names read once */
    for (uint32_t i = 0; i < nt; i++)
    {
        if (lf.trk_month[i] == LF_NO_MONTH || lf.trk_month[i] < cut
            || !lf_names_of(fd, i))
        {
            lf.trk_month[i] = LF_NO_MONTH;
            continue;
        }
        const char *a = lf.names, *t = a + LF_NAME_MAX;
        const char *al = t + LF_NAME_MAX;
        const uint32_t k = lf.n_keys++;
        lf.k_trk[k] = i;
        lf.k_id[k] = lf_id(a, t, false);
        lf.k_base[k] = lf_id(a, t, true);
        lf.k_album[k] = lf_album_key(al);
        lf.k_artist[k] = (uint32_t)lf_fold(HB_FNV64_START, a, strlen(a));
        lf.k_names[k] = MIN(strlen(a) + strlen(t) + strlen(al) + 3, 65535u);
        if ((i & 255) == 255)
            yield();
    }
    close(fd);
    return true;
}

/* The library's songs by their keys (not Last.fm's own), at the top: the
   first of each key, and the next of the same */
static struct map lf_exact, lf_base;
static uint32_t *lf_next_exact, *lf_next_base, *lf_song_album;

static bool lf_songs_index(void)
{
    const uint32_t n = hb.songs.count;
    lf_next_exact = hb_take_top((size_t)n * 4 + 4);
    lf_next_base = hb_take_top((size_t)n * 4 + 4);
    lf_song_album = hb_take_top((size_t)n * 4 + 4);
    if (!lf_next_exact || !lf_next_base || !lf_song_album
        || !map_init_top(&lf_exact, n) || !map_init_top(&lf_base, n))
        return false;
    for (uint32_t s = n; s-- > 0;)
    {
        const uint8_t *e = hb_song(&hb.songs, s);
        lf_next_exact[s] = lf_next_base[s] = HB_NO_SONG;
        if (hb_le16(e + HB_S_FLAGS) & HISTORY_SONG_LASTFM)
            continue;
        const char *artist = hb_name(&hb.songs, hb_le32(e + HB_S_ARTIST));
        const char *title = hb_name(&hb.songs, hb_le32(e + HB_S_TITLE));
        lf_song_album[s] =
            lf_album_key(hb_name(&hb.songs, hb_le32(e + HB_S_ALBUM)));
        const uint64_t id = lf_id(artist, title, false);
        const uint64_t base = lf_id(artist, title, true);
        lf_next_exact[s] = map_get(&lf_exact, id);
        lf_next_base[s] = map_get(&lf_base, base);
        map_put(&lf_exact, id, s, true);
        map_put(&lf_base, base, s, true);
        if ((s & 255) == 0)
            yield();
    }
    return true;
}

/* Of the songs of a key, the one of the track's album, then one on the
   iPod, then the first */
static uint32_t lf_pick(uint32_t s, const uint32_t *next, uint32_t album)
{
    uint32_t best = HB_NO_SONG;
    int best_score = -1;
    for (; s != HB_NO_SONG; s = next[s])
    {
        const int score = (album && lf_song_album[s] == album ? 2 : 0)
            + ((hb_le16(hb_song(&hb.songs, s) + HB_S_FLAGS)
                & HISTORY_SONG_ON_IPOD) ? 1 : 0);
        if (score > best_score)
        {
            best = s;
            best_score = score;
        }
    }
    return best;
}

/* Each track's song: the library's of its artist and title, else of the
   same without what versions add, else Last.fm's own made before. False if
   short of memory. */
static bool lf_match(void)
{
    const size_t top = hb_top_mark();
    if (!lf_songs_index())
        return false;
    for (uint32_t k = 0; k < lf.n_keys; k++)
    {
        uint32_t s = lf_pick(map_get(&lf_exact, lf.k_id[k]), lf_next_exact,
                             lf.k_album[k]);
        if (s == HB_NO_SONG)
            s = lf_pick(map_get(&lf_base, lf.k_base[k]), lf_next_base,
                        lf.k_album[k]);
        if (s == HB_NO_SONG)
        {
            s = song_of_id(lf.k_id[k]);
            if (s != HB_NO_SONG
                && !(hb_le16(hb_song(&hb.songs, s) + HB_S_FLAGS)
                     & HISTORY_SONG_LASTFM))
                s = HB_NO_SONG;
        }
        lf.trk_song[lf.k_trk[k]] = s;
    }
    hb_top_release(top);
    return true;
}

/* The keys of the tracks the library may have a song for, for the
   database's pass: those without a song, and, if the database changed,
   those of Last.fm's own songs. Their keys without what versions add,
   sorted: an entry whose own is one of them is the same song, which the
   matching after the pass finds by that key. */
static uint64_t *lf_probe_keys;
static uint32_t lf_n_probe;

static bool lf_probed(uint32_t k)
{
    const uint32_t s = lf.trk_song[lf.k_trk[k]];
    return s == HB_NO_SONG
           || (lf.db_changed
               && (hb_le16(hb_song(&hb.songs, s) + HB_S_FLAGS)
                   & HISTORY_SONG_LASTFM));
}

static bool lf_probe_init(void)
{
    uint32_t n = 0;
    for (uint32_t k = 0; k < lf.n_keys; k++)
        n += lf_probed(k);
    if (!n)
        return true;
    lf_probe_keys = hb_take_top((size_t)n * 8);
    if (!lf_probe_keys)
        return false;
    n = 0;
    for (uint32_t k = 0; k < lf.n_keys; k++)
        if (lf_probed(k))
            lf_probe_keys[n++] = lf.k_base[k];
    qsort(lf_probe_keys, n, sizeof(uint64_t), cmp_alias);
    lf_n_probe = 0;
    for (uint32_t i = 0; i < n; i++)
        if (!lf_n_probe || lf_probe_keys[lf_n_probe - 1] != lf_probe_keys[i])
            lf_probe_keys[lf_n_probe++] = lf_probe_keys[i];
    lf_probing = true;
    return true;
}

static bool lf_probe_hit(const char *artist, const char *title)
{
    const uint64_t k = lf_id(artist, title, true);
    uint32_t lo = 0, hi = lf_n_probe;
    while (lo < hi)
    {
        const uint32_t mid = (lo + hi) / 2;
        if (lf_probe_keys[mid] < k)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < lf_n_probe && lf_probe_keys[lo] == k;
}

static int cmp_key_id(const void *pa, const void *pb)
{
    const uint64_t x = lf.k_id[*(const uint32_t *)pa];
    const uint64_t y = lf.k_id[*(const uint32_t *)pb];
    return x < y ? -1 : x > y;
}

/* A new song's artist (bits 37-63) and album (11-36, 0 none) hashed, and
   2047 less its month: by album, or by artist alone, the newest first */
static int cmp_lf_album(const void *pa, const void *pb)
{
    const uint64_t x = *(const uint64_t *)pa, y = *(const uint64_t *)pb;
    return x < y ? -1 : x > y;
}

static int cmp_lf_artist(const void *pa, const void *pb)
{
    const uint64_t a = *(const uint64_t *)pa, b = *(const uint64_t *)pb;
    const uint64_t x = (a >> 37) << 11 | (a & 0x7ff);
    const uint64_t y = (b >> 37) << 11 | (b & 0x7ff);
    return x < y ? -1 : x > y;
}

/* Each month's new songs of Last.fm's own and scrobbles, the newest
   first; then the oldest month from which they fit the memory (lf.cutoff),
   and those songs made: in the slots of Last.fm's own songs no track names
   any more, then after the rest. A track without a song, and the
   scrobbles before the cutoff, count nowhere. */
static bool lf_needs(void)
{
    const size_t top = hb_top_mark();
    uint32_t *month = hb_take_top(5 * LF_MONTHS * 4);
    if (!month)
        return false;
    memset(month, 0, 5 * LF_MONTHS * 4);
    uint32_t *new_songs = month, *new_names = month + LF_MONTHS;
    uint32_t *plays = month + 2 * LF_MONTHS, *new_art = month + 3 * LF_MONTHS;
    uint32_t *new_alb = month + 4 * LF_MONTHS;
    uint32_t unmatched = 0;
    for (uint32_t k = 0; k < lf.n_keys; k++)
        unmatched += lf.trk_song[lf.k_trk[k]] == HB_NO_SONG;
    const size_t top_keys = hb_top_mark();
    uint32_t *by_id = hb_take_top((size_t)unmatched * 4 + 4);
    if (!by_id)
    {
        hb_top_release(top);
        return false;
    }
    int fd = open(HISTORY_LASTFM_FILE, O_RDONLY);
    if (fd < 0)
    {
        hb_top_release(top);
        lf_off("lastfm.dat unreadable");
        return true;
    }
    for (uint32_t b = 0; b < lf.n_sb; b++)
    {
        if (!lf.sb_ok[b])
            continue;
        const uint32_t n = lf_block(fd, b);
        uint32_t prev = 0;
        for (uint32_t i = 0; i < n; i++)
        {
            const uint32_t t = hb_le32(lf.buf + i * 8);
            const uint32_t trk = hb_le32(lf.buf + i * 8 + 4);
            if (lf_kept(t, trk, &prev) && lf.trk_month[trk] != LF_NO_MONTH)
                plays[month_of(t)]++;
        }
        if ((b & 31) == 31)
            yield();
    }
    close(fd);
    /* a song for each key, in the newest month of its tracks */
    uint32_t n = 0;
    for (uint32_t k = 0; k < lf.n_keys; k++)
        if (lf.trk_song[lf.k_trk[k]] == HB_NO_SONG)
            by_id[n++] = k;
    qsort(by_id, n, sizeof(uint32_t), cmp_key_id);
    /* and its artist and album, in the newest month of their songs: if
       there is no room to count them, each song's own */
    uint64_t *nx = hb_take_top((size_t)n * 8 + 8);
    if (!nx)
        hb_short = false;
    uint32_t groups = 0;
    for (uint32_t i = 0; i < n;)
    {
        uint16_t m = lf.trk_month[lf.k_trk[by_id[i]]];
        uint32_t j = i + 1;
        for (; j < n && lf.k_id[by_id[j]] == lf.k_id[by_id[i]]; j++)
            m = MAX(m, lf.trk_month[lf.k_trk[by_id[j]]]);
        const uint32_t k = by_id[i];
        new_songs[m]++;
        new_names[m] += lf.k_names[k];
        if (nx)
        {
            const uint64_t ka = lf.k_artist[k] >> 5;
            const uint64_t kl = lf.k_album[k]
                ? ((lf.k_album[k] ^ lf.k_artist[k] * 31) >> 6) | 1 : 0;
            nx[groups++] = ka << 37 | kl << 11 | (2047 - m);
        }
        else
        {
            new_art[m]++;
            new_alb[m]++;
        }
        i = j;
    }
    if (nx)
    {
        qsort(nx, groups, 8, cmp_lf_artist);
        for (uint32_t i = 0; i < groups; i++)
            if (!i || nx[i] >> 37 != nx[i - 1] >> 37)
                new_art[2047 - (nx[i] & 0x7ff)]++;
        qsort(nx, groups, 8, cmp_lf_album);
        for (uint32_t i = 0; i < groups; i++)
            if ((nx[i] >> 11) & 0x3ffffff
                && (!i || nx[i] >> 11 != nx[i - 1] >> 11))
                new_alb[2047 - (nx[i] & 0x7ff)]++;
    }
    hb_top_release(top_keys);
    /* the oldest month from which the songs fit, not before the tracks
       kept: the memory left once the tracks are given back, less what the
       build takes after; the plays of a year from that month on */
    uint32_t biggest = 0;
    int newest = hb.now ? hb.now_year - 2000 : 0;
    for (int y = 0; y < HB_YEARS_MAX; y++)
    {
        const uint32_t logged = hb.plays_size[y] > HB_PLAYS_HEAD
            ? (hb.plays_size[y] - HB_PLAYS_HEAD) / HB_RECORD : 0;
        biggest = MAX(biggest, logged);
        if (logged)
            newest = MAX(newest, y);
    }
    for (int m = 0; m < LF_MONTHS; m++)
        if (plays[m])
            newest = MAX(newest, m / 12);
    const uint64_t room = arena_size - arena_used;
    const uint64_t names_room = hb.names_cap - hb.songs.pool_used;
    const uint32_t nx_cost = LF_NX_COST + 4 * (newest + 1);
    uint64_t songs = hb.songs.count, names = 0, arts = 0, albs = 0;
    uint64_t year_plays = 0;
    int cut = LF_MONTHS, year = -1;
    for (int m = LF_MONTHS; m-- > lf.key_cut;)
    {
        if (!plays[m])
            continue;
        const int y = m / 12;
        if (y != year)
        {
            year = y;
            year_plays = 0;
        }
        const uint32_t logged = hb.plays_size[y] > HB_PLAYS_HEAD
            ? (hb.plays_size[y] - HB_PLAYS_HEAD) / HB_RECORD : 0;
        year_plays += plays[m];
        const uint64_t year_max = MAX(biggest, logged + year_plays);
        const uint64_t need = (songs + new_songs[m]) * LF_SONG_COST
                              + MAX(arts + new_art[m], albs + new_alb[m])
                                * nx_cost
                              + year_max * LF_PLAY_COST + LF_REST_COST;
        /* each string once: never more than lastfm.dat's pool */
        if (need > room || songs + new_songs[m] > hb.cap
            || MIN(names + new_names[m], (uint64_t)lf.pool_size) > names_room)
            break;
        songs += new_songs[m];
        arts += new_art[m];
        albs += new_alb[m];
        names += new_names[m];
        biggest = year_max;
        cut = m;
    }
    bool older = false;
    for (int m = 0; m < cut && !older; m++)
        older = plays[m];
    if (cut == LF_MONTHS)
    {
        hb_top_release(top);
        lf_off(why_short);
        return true;
    }
    lf.cutoff = month_start(cut);
    if (older)
        health_note("history: Last.fm before %d-%02d left out, short of memory",
                    2000 + cut / 12, cut % 12 + 1);
    /* the slots free: Last.fm's own songs no track names */
    const uint32_t count = hb.songs.count;
    uint8_t *named = hb_take_top(count / 8 + 1);
    fd = open(HISTORY_LASTFM_FILE, O_RDONLY);
    if (!named || fd < 0)
    {
        if (fd >= 0)
            close(fd);
        hb_top_release(top);
        lf_off(named ? "lastfm.dat unreadable" : why_short);
        return true;
    }
    memset(named, 0, count / 8 + 1);
    for (uint32_t i = 0; i < lf.tracks; i++)
        if (lf.trk_song[i] < count)
            named[lf.trk_song[i] / 8] |= 1 << (lf.trk_song[i] % 8);
    uint32_t slot = 0;
    lf.songs_before = count;
    lf.names_before = hb.songs.pool_used;
    /* the songs of Last.fm's own, in the tracks' order */
    for (uint32_t k = 0; k < lf.n_keys; k++)
    {
        const uint32_t i = lf.k_trk[k];
        if (lf.trk_song[i] != HB_NO_SONG || lf.trk_month[i] < cut)
            continue;
        uint32_t s = song_of_id(lf.k_id[k]);
        if (s != HB_NO_SONG)
        {
            /* one made for a track of the same key: the same song */
            if (hb_le16(hb_song(&hb.songs, s) + HB_S_FLAGS)
                & HISTORY_SONG_LASTFM)
                lf.trk_song[i] = s;
            continue;
        }
        if (!lf_names_of(fd, i))
            continue;
        const char *a = lf.names, *t = a + LF_NAME_MAX, *al = t + LF_NAME_MAX;
        for (; slot < count; slot++)
            if (!(named[slot / 8] & (1 << (slot % 8)))
                && (hb_le16(hb_song(&hb.songs, slot) + HB_S_FLAGS)
                    & HISTORY_SONG_LASTFM))
                break;
        if ((slot == count && hb.songs.count >= hb.cap)
            || hb.songs.pool_used + strlen(a) + strlen(t) + strlen(al) + 3
               > hb.names_cap
            || (hb.strtab_used + 4) * 10 > hb.strtab_mask * 7)
        {
            health_note("history: Last.fm's songs short of room");
            break;
        }
        if (slot < count)
        {
            /* its id no longer names it */
            s = slot++;
            map_put(&hb.by_id, hb_le64(hb_song(&hb.songs, s) + HB_S_ID),
                    HB_NO_SONG, true);
        }
        else
            s = hb.songs.count++;
        uint8_t *w = song_w(s);
        memset(w, 0, HISTORY_SONG_SIZE);
        hb_put64(w + HB_S_ID, lf.k_id[k]);
        hb_put16(w + HB_S_FLAGS, HISTORY_SONG_LASTFM);
        hb_put32(w + HB_S_TITLE, intern(t));
        hb_put32(w + HB_S_ARTIST, intern(a));
        hb_put32(w + HB_S_ALBUM, intern(al));
        hb.path_hash[s] = 0;
        hb.genre_crc[s] = 0;
        hb.seen[s] = 0;
        hb.read_tags[s] = 0;
        song_index_add(s);
        hb.songs_changed = true;
        lf.trk_song[i] = s;
        lf.made++;
    }
    close(fd);
    hb_top_release(top);
    return true;
}

/* Last.fm's part before songs.dat is written: the tracks matched to the
   songs there are, the database's pass told of those without one; after
   it, matched again and Last.fm's own songs made. Last.fm is left out if
   short of memory for it. */
static void lf_before_pass(void)
{
    if (!lf.on)
        return;
    /* the database since the last build's state */
    uint8_t head[HISTORY_STATE_HEAD];
    int fd = open(HISTORY_STATE_FILE, O_RDONLY);
    lf.db_changed = fd < 0
        || read(fd, head, sizeof(head)) != (ssize_t)sizeof(head)
        || hb_le32(head + HISTORY_ST_DB_ID) != db_stamp(hb.commitid,
                                                         hb.db_strings)
        || hb_le32(head + HISTORY_ST_DB_ENTRIES) != (uint32_t)MAX(hb.entries, 0);
    if (fd >= 0)
        close(fd);
    lf.tracks_top = hb_top_mark();
    if (lf_keys_load() && lf.on && lf_match())
    {
        lf.probe_top = hb_top_mark();
        if (lf_probe_init())
            return;
    }
    hb_top_release(lf.tracks_top);
    lf_probing = false;
    hb_short = false;
    if (lf.on)
        lf_off(why_short);
}

static void lf_after_pass(void)
{
    if (!lf.on)
        return;
    hb_top_release(lf.probe_top);
    lf_probing = false;
    const bool ok = lf_match() && lf_needs();
    hb_top_release(lf.tracks_top);
    if (!ok)
    {
        hb_short = false;
        lf_off(why_short);
    }
}

/* The logged plays with a start, by time: this iPod's own scrobbles are
   found among them */
struct lf_play
{
    uint32_t t, song;
    uint16_t heard;
    uint8_t used, pad;
};

static int cmp_lf_play(const void *pa, const void *pb)
{
    const struct lf_play *a = pa, *b = pb;
    if (a->t != b->t)
        return a->t < b->t ? -1 : 1;
    if (a->song != b->song)
        return a->song < b->song ? -1 : 1;
    return a->heard < b->heard ? -1 : a->heard > b->heard;
}

static struct lf_play *lf_plays;
static uint32_t lf_n_plays;

static bool lf_play_count(const uint8_t *r)
{
    lf_n_plays += hb_le32(r + 8) && resolve(hb_le64(r)) != HB_NO_SONG;
    return true;
}

static bool lf_play_add(const uint8_t *r)
{
    const uint32_t s = hb_le32(r + 8) ? resolve(hb_le64(r)) : HB_NO_SONG;
    if (s != HB_NO_SONG)
        lf_plays[lf_n_plays++] = (struct lf_play){ hb_le32(r + 8), s,
                                                   hb_le16(r + 12), 0, 0 };
    return true;
}

static bool lf_music(uint32_t s)
{
    return !(hb_le16(hb_song(&hb.songs, s) + HB_S_FLAGS)
             & HISTORY_SONG_NOT_MUSIC)
           && !(genres.flags[s] & HISTORY_GENRE_NOT_MUSIC);
}

/* The scrobbles against the logged plays, the oldest first: the iPod's own
   marked, with their plays' time heard and length for Last.fm's ratio;
   the others counted in their years, and taken from the estimates of the
   same song's plays in their span. Last.fm is left out if short of memory
   for it. */
static void lf_overlap(void)
{
    memset(lf.year_plays, 0, sizeof(lf.year_plays));
    lf.pairs = 0;
    lf.pair_heard = lf.pair_len = 0;
    if (!lf.on)
        return;
    const uint32_t n_songs = hb.songs.count;
    const size_t top = hb_top_mark();
    lf_n_plays = 0;
    records_each(lf_play_count);
    lf_plays = hb_take_top((size_t)lf_n_plays * sizeof(*lf_plays) + 8);
    uint64_t *key = hb_take_top((size_t)n_songs * 8 + 8);
    uint32_t *first_of = hb_take_top((size_t)n_songs * 4 + 4);
    uint64_t *mac = hb_take_top((size_t)hb.mac_rows * 8 + 8);
    uint32_t *first_lf = hb_take_top((size_t)hb.first_rows * 4 + 4);
    uint32_t *mac_lf = hb_take_top((size_t)hb.mac_rows * 4 + 4);
    if (!lf_plays || !key || !first_of || !mac || !first_lf || !mac_lf)
    {
        hb_top_release(top);
        hb_short = false;
        lf_off(why_short);
        return;
    }
    lf_n_plays = 0;
    records_each(lf_play_add);
    qsort(lf_plays, lf_n_plays, sizeof(*lf_plays), cmp_lf_play);
    for (uint32_t s = 0; s < n_songs; s++)
    {
        const uint8_t *e = hb_song(&hb.songs, s);
        key[s] = lf_id(hb_name(&hb.songs, hb_le32(e + HB_S_ARTIST)),
                       hb_name(&hb.songs, hb_le32(e + HB_S_TITLE)), false);
        first_of[s] = HB_NO_SONG;
    }
    for (uint32_t i = 0; i < hb.first_rows; i++)
    {
        const uint32_t s = song_of_id(hb_le64(hb.first + i * 24));
        if (s != HB_NO_SONG && first_of[s] == HB_NO_SONG)
            first_of[s] = i;
    }
    uint32_t n_mac = 0;
    for (uint32_t i = 0; i < hb.mac_rows; i++)
    {
        const uint32_t s = song_of_id(hb_le64(hb.mac + i * 24));
        if (s != HB_NO_SONG)
            mac[n_mac++] = (uint64_t)s << 32 | i;
    }
    qsort(mac, n_mac, sizeof(uint64_t), cmp_alias);
    memset(first_lf, 0, (size_t)hb.first_rows * 4 + 4);
    memset(mac_lf, 0, (size_t)hb.mac_rows * 4 + 4);

    int fd = open(HISTORY_LASTFM_FILE, O_RDONLY);
    bool ok = fd >= 0;
    uint32_t lo = 0;
    for (uint32_t b = 0; ok && b < lf.n_sb; b++)
    {
        if (!lf.sb_ok[b])
            continue;
        const uint32_t n = lf_block(fd, b);
        ok = n > 0;
        uint32_t prev = 0;
        for (uint32_t i = 0; i < n; i++)
        {
            const uint8_t *r = lf.buf + i * 8;
            const uint32_t t = hb_le32(r), trk = hb_le32(r + 4);
            if (!lf_kept(t, trk, &prev) || t < lf.cutoff
                || lf.trk_song[trk] == HB_NO_SONG)
                continue;
            const uint32_t s = lf.trk_song[trk];
            /* the nearest logged play of the same song not had yet */
            while (lo < lf_n_plays && lf_plays[lo].t + LF_NEAR < t)
                lo++;
            uint32_t best = HB_NO_SONG, best_d = LF_NEAR + 1;
            for (uint32_t k = lo; k < lf_n_plays && lf_plays[k].t <= t + LF_NEAR;
                 k++)
            {
                const struct lf_play *p = &lf_plays[k];
                if (p->used || (p->song != s && key[p->song] != key[s]))
                    continue;
                const uint32_t d = p->t > t ? p->t - t : t - p->t;
                if (d < best_d)
                {
                    best = k;
                    best_d = d;
                }
            }
            if (best != HB_NO_SONG)
            {
                struct lf_play *p = &lf_plays[best];
                const uint32_t idx = b * LF_SBLOCK + i;
                p->used = 1;
                lf.dup[idx / 8] |= 1 << (idx % 8);
                lf.pairs++;
                const uint32_t len =
                    hb_le32(hb_song(&hb.songs, p->song) + HB_S_LENGTH);
                if (len && lf_music(p->song))
                {
                    lf.pair_heard += (uint64_t)p->heard * 1000;
                    lf.pair_len += len;
                }
                continue;
            }
            lf.year_plays[hb_year_of(t) - 2000]++;
            /* the same play in an estimate: before the history knew the
               song, in the days its plays are spread over */
            const uint32_t f = first_of[s];
            if (f != HB_NO_SONG)
            {
                const uint8_t *row = hb.first + f * 24;
                uint32_t d0, d1;
                if (hb_le32(row + 12) && t < hb_le32(row + 8)
                    && hb_first_days(row, &d0, &d1) && t / 86400 >= d0
                    && t / 86400 <= d1)
                    first_lf[f]++;
            }
            /* or the Mac's, between two syncs */
            uint32_t m_lo = 0, m_hi = n_mac;
            while (m_lo < m_hi)
            {
                const uint32_t mid = (m_lo + m_hi) / 2;
                if ((uint32_t)(mac[mid] >> 32) < s)
                    m_lo = mid + 1;
                else
                    m_hi = mid;
            }
            for (uint32_t m = m_lo; m < n_mac && (uint32_t)(mac[m] >> 32) == s;
                 m++)
            {
                const uint32_t row = (uint32_t)mac[m];
                const uint8_t *r6 = hb.mac + row * 24;
                if (t > hb_le32(r6 + 8) && t <= hb_le32(r6 + 12))
                    mac_lf[row]++;
            }
        }
        if ((b & 31) == 31)
            yield();
    }
    if (fd >= 0)
        close(fd);
    if (!ok)
    {
        hb_top_release(top);
        memset(lf.year_plays, 0, sizeof(lf.year_plays));
        lf.pairs = 0;
        lf.pair_heard = lf.pair_len = 0;
        lf_off("lastfm.dat unreadable");
        return;
    }
    /* the estimates, less what Last.fm has dated (rows in memory only) */
    for (uint32_t i = 0; i < hb.first_rows; i++)
    {
        uint8_t *row = hb.first + i * 24;
        const uint32_t p = hb_le32(row + 12);
        hb_put32(row + 12, p - MIN(p, first_lf[i]));
    }
    for (uint32_t i = 0; i < hb.mac_rows; i++)
    {
        uint8_t *row = hb.mac + i * 24;
        const uint32_t p = hb_le16(row + 16);
        hb_put16(row + 16, p - MIN(p, mac_lf[i]));
    }
    hb_top_release(top);
    uint32_t counted = 0;
    for (int y = 0; y < HB_YEARS_MAX; y++)
        counted += lf.year_plays[y];
    struct hb_date from;
    hb_date(lf.cutoff, &from);
    health_note("history: Last.fm %lu scrobbles, %lu counted, %lu the iPod's, "
                "%lu songs made, from %d-%02d", (unsigned long)lf.count,
                (unsigned long)counted, (unsigned long)lf.pairs,
                (unsigned long)lf.made, from.year, from.month + 1);
}

/* For the years: each counted scrobble of a year, in order */
static bool lf_each(int year, void (*fn)(uint32_t t, uint32_t song,
                                         void *data), void *data)
{
    if (!lf.on || year < 2000 || year >= 2000 + HB_YEARS_MAX
        || !lf.year_plays[year - 2000])
        return true;
    const uint32_t y0 = hb_days_before_year(year) * 86400u;
    const uint32_t y1 = hb_days_before_year(year + 1) * 86400u;
    int fd = open(HISTORY_LASTFM_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    for (uint32_t b = 0; b < lf.n_sb; b++)
    {
        if (!lf.sb_ok[b] || lf.sb_last[b] < y0 || lf.sb_first[b] >= y1)
            continue;
        const uint32_t n = lf_block(fd, b);
        if (!n)
        {
            close(fd);
            return false;
        }
        uint32_t prev = 0;
        for (uint32_t i = 0; i < n; i++)
        {
            const uint8_t *r = lf.buf + i * 8;
            const uint32_t t = hb_le32(r), trk = hb_le32(r + 4);
            const uint32_t idx = b * LF_SBLOCK + i;
            if (!lf_kept(t, trk, &prev) || t < y0 || t >= y1
                || t < lf.cutoff || lf.trk_song[trk] == HB_NO_SONG
                || (lf.dup[idx / 8] & (1 << (idx % 8))))
                continue;
            fn(t, lf.trk_song[trk], data);
        }
    }
    close(fd);
    return true;
}

/* ratios.dat: of the time heard to the length, for the estimates: learned
   from the plays logged, again when those grew by a tenth or the year
   turned (report.md 4.3) */

static uint16_t *ratio;

/* the artists, each once, by the key of their name */
static uint32_t *artist_keys;
static uint32_t n_artist_keys;

static uint32_t artist_index(uint32_t key)
{
    uint32_t lo = 0, hi = n_artist_keys;
    while (lo < hi)
    {
        const uint32_t mid = (lo + hi) / 2;
        if (artist_keys[mid] < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

static bool ratios_make(int year, uint32_t *stamp)
{
    const uint32_t n = hb.songs.count;
    ratio = hb_take((n + 1) * sizeof(uint16_t));
    uint32_t *song_key = hb_take((n + 1) * sizeof(uint32_t));
    artist_keys = hb_take((n + 1) * sizeof(uint32_t));
    if (!ratio || !song_key || !artist_keys)
        return false;
    for (uint32_t s = 0; s < n; s++)
        song_key[s] = artist_keys[s] =
            hb_key(hb_name(&hb.songs,
                           hb_le32(hb_song(&hb.songs, s) + HB_S_ARTIST)));
    qsort(artist_keys, n, sizeof(uint32_t), cmp_u32);
    n_artist_keys = 0;
    for (uint32_t i = 0; i < n; i++)
        if (!n_artist_keys || artist_keys[n_artist_keys - 1] != artist_keys[i])
            artist_keys[n_artist_keys++] = artist_keys[i];

    /* the logged plays: counted, of a song of music of known length */
    uint32_t logged = 0;
    for (int y = 0; y < HB_YEARS_MAX; y++)
    {
        const uint8_t *data = hb.plays[y];
        if (!data || hb.plays_size[y] < HB_PLAYS_HEAD
            || hb_le32(data) != HISTORY_MAGIC('R','W','H','P'))
            continue;
        const uint32_t records = (hb.plays_size[y] - HB_PLAYS_HEAD) / HB_RECORD;
        for (uint32_t i = 0; i < records; i++)
        {
            const uint8_t *r = data + HB_PLAYS_HEAD + i * HB_RECORD;
            if (!(r[14] & HISTORY_COUNTED))
                continue;
            const uint32_t s = resolve(hb_le64(r));
            if (s == HB_NO_SONG)
                continue;
            const uint8_t *e = hb_song(&hb.songs, s);
            if (hb_le32(e + HB_S_LENGTH)
                && !(hb_le16(e + HB_S_FLAGS) & HISTORY_SONG_NOT_MUSIC)
                && !(genres.flags[s] & HISTORY_GENRE_NOT_MUSIC))
                logged++;
        }
    }
    const size_t mark = hb_mark();
    uint8_t *old;
    const ssize_t osize = load_file(HISTORY_RATIOS_FILE, &old, 0);
    const bool valid = cache_valid(old, osize, HISTORY_MAGIC('R','W','R','A'),
                                   2, RATIO_HEAD)
                       && osize == RATIO_HEAD + (ssize_t)(hb_le32(old + 8)
                                                          + hb_le32(old + 16))
                                                * 8;
    const uint32_t learned = valid ? hb_le32(old + 24) : 0;
    const uint32_t lf_learned = valid ? hb_le32(old + 36) : 0;
    const bool due = !valid || hb_le32(old + 28) != (uint32_t)year
                     || (logged > learned
                         && (uint64_t)logged * 10 >= (uint64_t)learned * 11)
                     || (lf.pairs > lf_learned
                         && (uint64_t)lf.pairs * 10
                            >= (uint64_t)lf_learned * 11);
    uint8_t *d = old;
    size_t total = osize;
    if (due)
    {
        hb_release(mark);
        /* heard and length of each song's and artist's counted plays */
        uint64_t *h_s = hb_take((n + 1) * 16);
        uint64_t *h_a = hb_take((n_artist_keys + 1) * 16);
        if (!h_s || !h_a)
            return false;
        memset(h_s, 0, (n + 1) * 16);
        memset(h_a, 0, (n_artist_keys + 1) * 16);
        uint64_t H = 0, D = 0;
        for (int y = 0; y < HB_YEARS_MAX; y++)
        {
            const uint8_t *data = hb.plays[y];
            if (!data || hb.plays_size[y] < HB_PLAYS_HEAD
                || hb_le32(data) != HISTORY_MAGIC('R','W','H','P'))
                continue;
            const uint32_t records =
                (hb.plays_size[y] - HB_PLAYS_HEAD) / HB_RECORD;
            for (uint32_t i = 0; i < records; i++)
            {
                const uint8_t *r = data + HB_PLAYS_HEAD + i * HB_RECORD;
                if (!(r[14] & HISTORY_COUNTED))
                    continue;
                const uint32_t s = resolve(hb_le64(r));
                if (s == HB_NO_SONG)
                    continue;
                const uint8_t *e = hb_song(&hb.songs, s);
                const uint32_t len = hb_le32(e + HB_S_LENGTH);
                if (!len || (hb_le16(e + HB_S_FLAGS) & HISTORY_SONG_NOT_MUSIC)
                    || (genres.flags[s] & HISTORY_GENRE_NOT_MUSIC))
                    continue;
                const uint64_t heard = (uint64_t)hb_le16(r + 12) * 1000;
                h_s[s * 2] += heard;
                h_s[s * 2 + 1] += len;
                const uint32_t a = artist_index(song_key[s]);
                h_a[a * 2] += heard;
                h_a[a * 2 + 1] += len;
                H += heard;
                D += len;
            }
        }
        const uint32_t g = logged >= RATIO_PLAYS_MIN && D
                           ? (uint32_t)MIN(H * 65536 / D, 0xffffffffull)
                           : RATIO_GLOBAL_START;
        const uint32_t g15 = MIN(g / 2, 65535u);
        uint32_t songs = 0, artists = 0;
        if (logged >= RATIO_PLAYS_MIN)
        {
            for (uint32_t s = 0; s < n; s++)
                songs += h_s[s * 2 + 1] != 0;
            for (uint32_t a = 0; a < n_artist_keys; a++)
                artists += h_a[a * 2 + 1] != 0;
        }
        total = RATIO_HEAD + (size_t)(songs + artists) * 8;
        d = hb_take(total);
        if (!d)
            return false;
        memset(d, 0, total);
        uint8_t *p = d + RATIO_HEAD;
        uint16_t *ra = hb_take((n_artist_keys + 1) * sizeof(uint16_t));
        if (!ra)
            return false;
        for (uint32_t a = 0; a < n_artist_keys; a++)
            ra[a] = h_a[a * 2 + 1] && logged >= RATIO_PLAYS_MIN
                    ? MIN((h_a[a * 2] * 32768 + (uint64_t)RATIO_K_ARTIST * g15)
                          / (h_a[a * 2 + 1] + RATIO_K_ARTIST), 65535u)
                    : g15;
        for (uint32_t s = 0; s < n && logged >= RATIO_PLAYS_MIN; s++)
        {
            if (!h_s[s * 2 + 1])
                continue;
            const uint32_t a = artist_index(song_key[s]);
            const uint32_t q = MIN((h_s[s * 2] * 32768
                                    + (uint64_t)RATIO_K_SONG * ra[a])
                                   / (h_s[s * 2 + 1] + RATIO_K_SONG), 65535u);
            hb_put32(p, s);
            hb_put16(p + 4, q);
            p += 8;
        }
        for (uint32_t a = 0; a < n_artist_keys && logged >= RATIO_PLAYS_MIN; a++)
        {
            if (!h_a[a * 2 + 1])
                continue;
            hb_put32(p, artist_keys[a]);
            hb_put16(p + 4, ra[a]);
            p += 8;
        }
        hb_put32(d + 16, artists);
        hb_put32(d + 20, g);
        hb_put32(d + 24, logged);
        hb_put32(d + 28, year);
        /* Last.fm's, from its scrobbles of the plays logged: towards the
           start until there are hours of them */
        hb_put32(d + 32, MIN((lf.pair_heard * 65536
                              + (uint64_t)RATIO_K_LASTFM * RATIO_GLOBAL_START)
                             / (lf.pair_len + RATIO_K_LASTFM), 0xffffffffull));
        hb_put32(d + 36, lf.pairs);
        hb_head(d, total, HISTORY_MAGIC('R','W','R','A'), 2, RATIO_HEAD, songs);
        if (!hb_write_file(HISTORY_RATIOS_FILE, d, total))
            return false;
    }
    /* each song's: its own, else its artist's, else the whole's */
    const uint32_t songs = hb_le32(d + 8), artists = hb_le32(d + 16);
    const uint32_t g15 = MIN(hb_le32(d + 20) / 2, 65535u);
    lf.ratio = MIN(hb_le32(d + 32) / 2, 65535u);
    const uint8_t *rs = d + RATIO_HEAD, *rart = rs + songs * 8;
    for (uint32_t s = 0; s < n; s++)
    {
        uint32_t lo = 0, hi = artists;
        while (lo < hi)
        {
            const uint32_t mid = (lo + hi) / 2;
            if (hb_le32(rart + mid * 8) < song_key[s])
                lo = mid + 1;
            else
                hi = mid;
        }
        ratio[s] = lo < artists && hb_le32(rart + lo * 8) == song_key[s]
                   ? hb_le16(rart + lo * 8 + 4) : g15;
    }
    for (uint32_t i = 0; i < songs; i++)
    {
        const uint32_t s = hb_le32(rs + i * 8);
        if (s < n)
            ratio[s] = hb_le16(rs + i * 8 + 4);
    }
    *stamp = hb_le32(d + 12);
    return true;
}

/* the colours of Cover Flow's slides: when it changes, their pictures may
   have */
static uint32_t colours_crc(uint8_t *buf, size_t bufsize)
{
    uint32_t size, crc;
    if (!hb_file_crc(ROCKBOX_DIR "/itunesdb_colours.dat", &size, &crc, buf,
                  bufsize))
        return 0;
    return crc ^ size;
}

/* state.dat */
static bool state_write(struct hb_input *in, uint32_t ratios_stamp)
{
    const int years = in->first_year ? in->last_year - in->first_year + 1 : 0;
    const size_t total = HISTORY_STATE_HEAD + (size_t)years * HISTORY_STATE_ROW;
    uint8_t *d = hb_take(total);
    if (!d)
        return false;
    memset(d, 0, HISTORY_STATE_HEAD);
    if (years)
        memcpy(d + HISTORY_STATE_HEAD, in->rows,
               (size_t)years * HISTORY_STATE_ROW);
    hb_put32(d + HISTORY_ST_BUILT, hb.now);
    hb_put32(d + HISTORY_ST_CURRENT, in->current);
    hb_put32(d + HISTORY_ST_SONGS_CRC, hb.songs.crc);
    hb_put32(d + HISTORY_ST_SONGS_COUNT, hb.songs.count);
    hb_put32(d + HISTORY_ST_NAMES_SIZE, hb.songs.pool_used);
    hb_put32(d + HISTORY_ST_MAC_SIZE, hb.mac_size);
    hb_put32(d + HISTORY_ST_MAC_CRC, hb.mac_crc);
    hb_put32(d + HISTORY_ST_FIRST_SIZE, hb.first_size);
    hb_put32(d + HISTORY_ST_FIRST_CRC, hb.first_crc);
    hb_put32(d + HISTORY_ST_TABLE_CRC, in->table_crc);
    hb_put32(d + HISTORY_ST_DB_ID, db_stamp(hb.commitid, hb.db_strings));
    hb_put32(d + HISTORY_ST_DB_ENTRIES, hb.entries);
    hb_put32(d + HISTORY_ST_IDS_SIZE, hb.ids_size);
    hb_put32(d + HISTORY_ST_IDS_CRC, hb.ids_crc);
    hb_put32(d + HISTORY_ST_COLOURS, in->colours_crc);
    hb_put32(d + HISTORY_ST_ALLTIME, in->alltime_stamp);
    hb_put32(d + HISTORY_ST_ALLTIME_SIZE, in->alltime_size);
    hb_put32(d + HISTORY_ST_ART_ALL, in->art_all_stamp);
    hb_put32(d + HISTORY_ST_ART_ALL_SIZE, in->art_all_size);
    hb_put32(d + HISTORY_ST_RATIOS, ratios_stamp);
    hb_put32(d + HISTORY_ST_LASTFM_SIZE, lf.size);
    hb_put32(d + HISTORY_ST_LASTFM_CRC, lf.crc);
    if (lf.short_out && lf.size)
    {
        hb_put32(d + HISTORY_ST_LASTFM_OUT, 1);
        hb_put32(d + HISTORY_ST_LASTFM_OUT_ENTRIES, lf.out_entries);
    }
    hb_head(d, total, HISTORY_MAGIC('R','W','S','T'), 1, HISTORY_STATE_HEAD,
            years);
    return hb_write_file(HISTORY_STATE_FILE, d, total);
}

/* songs.dat, songs-names.dat, counts.dat, macplays.dat and firstseen.dat,
   after recover(): if one is of a later format, no phase is made, which
   would write to it or to what goes with it (health.log told once a
   boot); true if none */
static bool sources_known(void)
{
    static const struct { const char *name; uint32_t magic; uint8_t head; }
    src[] = {
        { HISTORY_SONGS_FILE,    HISTORY_MAGIC('R','W','S','G'), 32 },
        { HISTORY_NAMES_FILE,    HISTORY_MAGIC('R','W','S','N'), 16 },
        { HISTORY_COUNTS_FILE,   HISTORY_MAGIC('R','W','C','N'), 32 },
        { HISTORY_MACPLAYS_FILE, HISTORY_MAGIC('R','W','M','P'), 16 },
        { HISTORY_FIRST_FILE,    HISTORY_MAGIC('R','W','F','S'), 16 },
    };
    for (size_t i = 0; i < ARRAYLEN(src); i++)
        if (hb_later_file(src[i].name, src[i].magic, src[i].head))
        {
            if (!later_source_told)
            {
                later_source_told = true;
                health_note("history: %s of a later format: left alone, no "
                            "report or snapshot made", src[i].name);
            }
            return false;
        }
    return true;
}

#ifdef SIMULATOR
/* tests: RBSIM_HISTORY_DISK=1 makes the report on the disk at once, =2 its
   songs' files alone; RBSIM_HISTORY_SORT_KB caps its buffers;
   RBSIM_HISTORY_NOW sets the clock, for two builds' files to compare */
static long sim_knob(const char *name)
{
    const char *v = getenv(name);
    return v ? atol(v) : 0;
}
#endif

/* What every phase does first: the clock, the folder, .new files */
static bool begin(void *buf, size_t size, bool (*stop)(void), bool phase_a)
{
    if (!global_settings.listening_history)
        return false;
    arena_init(buf, size);
    memset(&hb, 0, sizeof(hb));
    hb.stop = stop;
    hb.phase_a = phase_a;
    hb.now = history_now(&hb.now_year);
#ifdef SIMULATOR
    if (sim_knob("RBSIM_HISTORY_NOW") > 0)
    {
        hb.now = sim_knob("RBSIM_HISTORY_NOW");
        hb.now_year = hb_year_of(hb.now);
    }
#endif
    lf_probing = false;
    /* the plays waiting in memory, to the files first */
    history_flush();
    mkdir(HISTORY_DIR);
    recover();
    xs_clean();
    hb.bufs = hb_take(TAGCACHE_HISTORY_BUFS);
    hb.entries = tagcache_history_entries(&hb.commitid, &hb.db_strings);
    hb.live = MAX(tagcache_history_live(hb.entries), 0);
    return hb.bufs != NULL;
}

/* the bytes of the strings' files as many songs as a pass gives have, the
   deleted entries' left out: their strings stay in the files */
static uint32_t live_strings(void)
{
    if (hb.entries <= 0 || hb.live >= (uint32_t)hb.entries)
        return hb.db_strings;
    return (uint64_t)hb.db_strings * hb.live / hb.entries;
}

/* the names of as many songs new, at twice the library's own share of the
   strings each, for the longer: a pass whose songs need more is short of
   memory and saves none, so that a played song the same sync deletes is
   left without its names */
static uint32_t names_for(uint32_t songs)
{
    const uint64_t all = live_strings();
    if (!hb.live || songs >= hb.live)
        return all;
    return MIN(all, all * 2 * songs / hb.live + 1024);
}

static void note_short(const char *what)
{
    health_note("history: %s short of memory (%lu KB)", what,
                (unsigned long)(arena_size / 1024));
}

/* Phase A */
void history_phase_a(void *buf, size_t size, bool (*stop)(void))
{
    const long start = current_tick;
    if (!begin(buf, size, stop, true) || !sources_known())
        return;
    uint32_t known = 0;
    bool ok = plays_load(false) && ids_load() && keys_by_songs(NULL, &known);
    if (!ok)
    {
        note_short("phase A");
        return;
    }
    const uint32_t entries = hb.live;
    /* the keys no song has, and of them Finder's, the pass's only (want()):
       songs.dat is loaded for those alone, with room for a song each and
       every live string, as the songs the sync deletes are read now or
       never; else names_for() theirs */
    uint32_t open = 0, finder = 0;
    for (uint32_t k = 0; k < hb.n_keys; k++)
        if (hb.key_song[k] == HB_NO_SONG)
        {
            open++;
            finder += ids_dbid(hb.key[k]) != 0;
        }
    if (finder && entries)
    {
        const uint32_t songs = MIN(finder, entries);
        const size_t mark = hb_mark();
        memset(hb.key_song, 0xff, (hb.n_keys + 1) * sizeof(uint32_t));
        ok = songs_load(songs, live_strings(), 0);
        if (!ok)
        {
            hb_release(mark);
            hb_short = false;
            ok = songs_load(songs, names_for(songs), 0);
        }
        if (!ok)
        {
            note_short("phase A");
            return;
        }
        keys_resolve();
        if (db_pass() && !hb_short)
            ok = songs_save();
        else
            ok = false;
        known = hb.songs.count;
    }
    health_note("history: phase A %ld.%ld s, %lu of %lu KB, plays %lu B, "
                "%lu keys open, %lu songs%s",
                (current_tick - start) / HZ, (current_tick - start) % HZ * 10 / HZ,
                (unsigned long)(arena_peak / 1024),
                (unsigned long)(arena_size / 1024),
                (unsigned long)hb.plays_bytes, (unsigned long)open,
                (unsigned long)known,
                ok ? "" : hb_short ? ", short of memory" : ", not saved");
}

/* The counts snapshot: the Mac's plays since the last sync, by Finder's
   counts less the iPod's counted plays */
static struct
{
    struct map dbid;             /* to its row */
    uint32_t *count;
    uint64_t *ids;
    uint32_t n, cap;
} snap;

static bool snap_want(struct tagcache_history_entry *e, void *data)
{
    (void)data;
    const uint64_t dbid = ids_dbid(e->hash);
    if (!dbid || snap.n >= snap.cap
        || map_get(&snap.dbid, dbid) != HB_NO_SONG)
        return false;
    snap.ids[snap.n] = dbid;
    snap.count[snap.n] = MAX(e->playcount, 0);
    map_put(&snap.dbid, dbid, snap.n, false);
    snap.n++;
    return false;
}

static void snap_take(struct tagcache_history_entry *e, void *data)
{
    (void)e;
    (void)data;
}

/* the snapshot's files read and written through SNAP_IO bytes: half for
   reading, half for macplays.dat's rows */
#define SNAP_IO (8 * 1024)

/* counts.dat whole, as cache_valid() of it loaded would find it: its head
   and rows, the file left at its first row */
static bool counts_whole(int fd, uint8_t *head, uint32_t *n, uint8_t *io)
{
    const off_t size = ffilesize(fd);
    if (size < 32 || read(fd, head, 32) != 32
        || hb_le32(head) != HISTORY_MAGIC('R','W','C','N')
        || hb_le16(head + 4) != 1 || hb_le16(head + 6) != 32
        || size != 32 + (off_t)hb_le32(head + 8) * 16)
        return false;
    uint32_t crc = crc_32(head + 16, 16, 0xffffffff);
    ssize_t got;
    while ((got = read(fd, io, SNAP_IO / 2)) > 0)
        crc = crc_32(io, got, crc);
    *n = hb_le32(head + 8);
    return !got && crc == hb_le32(head + 12)
           && lseek(fd, 32, SEEK_SET) == 32;
}

/* macplays.dat's rows of this snapshot, written after the kept ones as
   they come */
struct mac_rows
{
    int fd;                      /* macplays.dat, -1 not open */
    uint32_t keep;               /* its rows kept */
    uint32_t n_rows, mac_plays;
    uint32_t then, serial;
    uint8_t *buf;                /* SNAP_IO / 2 */
    size_t len;
    bool begun;                  /* before the first row's write */
};

/* the rows so far after the kept ones, the file made or cut to them
   first */
static bool mac_rows_flush(struct mac_rows *m)
{
    if (m->begun)
    {
        m->begun = false;
        if (m->fd < 0)
        {
            m->fd = open(HISTORY_MACPLAYS_FILE, O_RDWR | O_CREAT | O_TRUNC,
                         0666);
            uint8_t head[16];
            memset(head, 0, 16);
            hb_put32(head, HISTORY_MAGIC('R','W','M','P'));
            hb_put16(head + 4, 1);
            hb_put16(head + 6, 16);
            m->keep = 0;
            if (m->fd >= 0 && write(m->fd, head, 16) != 16)
            {
                close(m->fd);
                remove(HISTORY_MACPLAYS_FILE);
                m->fd = -1;
            }
        }
        const off_t at = 16 + (off_t)m->keep * 24;
        if (m->fd < 0 || ftruncate(m->fd, at) != 0
            || lseek(m->fd, at, SEEK_SET) != at)
            return false;
    }
    const bool ok = write(m->fd, m->buf, m->len) == (ssize_t)m->len;
    m->len = 0;
    return ok;
}

/* each row of the last counts (fd at the first) whose song the Mac played
   since: Finder's count risen more than the iPod's counted plays */
static bool mac_rows_make(struct mac_rows *m, int fd, uint32_t old_n,
                          const uint32_t *ipod, uint8_t *io)
{
    for (uint32_t i = 0; i < old_n;)
    {
        const uint32_t want = MIN(old_n - i, SNAP_IO / 2 / 16);
        if (read(fd, io, want * 16) != (ssize_t)(want * 16))
            return false;
        for (uint32_t w = 0; w < want; w++, i++)
        {
            const uint8_t *r = io + w * 16;
            const uint32_t j = map_get(&snap.dbid, hb_le64(r));
            if (j == HB_NO_SONG)
                continue;
            const int64_t rise = (int64_t)snap.count[j] - hb_le32(r + 8);
            const int64_t mine = (int64_t)ipod[j] - hb_le32(r + 12);
            const int64_t mac = rise - mine;
            if (mac <= 0)
                continue;
            if (m->len + 24 > SNAP_IO / 2 && !mac_rows_flush(m))
                return false;
            uint8_t *o = m->buf + m->len;
            hb_put64(o, hb_le64(r));
            hb_put32(o + 8, m->then);
            hb_put32(o + 12, hb.now);
            hb_put16(o + 16, MIN(mac, 65535));
            hb_put16(o + 18, 0);
            hb_put32(o + 20, m->serial);
            m->len += 24;
            m->n_rows++;
            m->mac_plays += MIN(mac, 65535);
        }
    }
    return true;
}

static int cmp_snap_id(const void *a, const void *b)
{
    const uint64_t x = snap.ids[*(const uint32_t *)a];
    const uint64_t y = snap.ids[*(const uint32_t *)b];
    return x < y ? -1 : x > y;
}

/* counts.dat of the snapshot's rows in order, written through io */
static bool counts_write(const uint32_t *order, const uint32_t *ipod,
                         uint32_t serial, uint8_t *io)
{
    struct hb_file f;
    uint8_t head[32];
    memset(head, 0, 32);
    hb_put32(head + 16, hb.now);
    hb_put32(head + 20, serial);
    uint32_t crc = crc_32(head + 16, 16, 0xffffffff);
    if (!hb_file_open(&f, HISTORY_COUNTS_FILE, true, io, SNAP_IO))
        return false;
    hb_file_put(&f, head, 32);
    for (uint32_t i = 0; i < snap.n; i++)
    {
        uint8_t r[16];
        const uint32_t j = order[i];
        hb_put64(r, snap.ids[j]);
        hb_put32(r + 8, snap.count[j]);
        hb_put32(r + 12, ipod[j]);
        crc = crc_32(r, 16, crc);
        hb_file_put(&f, r, 16);
    }
    hb_put32(head, HISTORY_MAGIC('R','W','C','N'));
    hb_put16(head + 4, 1);
    hb_put16(head + 6, 32);
    hb_put32(head + 8, snap.n);
    hb_put32(head + 12, crc);
    hb_file_put_at(&f, 0, head, 32);
    return hb_file_close(&f, true);
}

void history_snapshot(void *buf, size_t size, bool (*stop)(void))
{
    const long start = current_tick;
    if (!begin(buf, size, stop, false) || !sources_known())
        return;
    /* its parts' ends, for its line */
    const long begun = current_tick;
    /* the iPod's plays in a plays file of a later format would be taken
       for the Mac's */
    bool ok = plays_load(false);
    if (hb.plays_later)
        return;
    /* the Finder id of each key's song, songs.dat read through */
    uint32_t known;
    uint64_t *finder_id = ok && ids_load()
                          ? hb_take((hb.n_keys + 1) * sizeof(uint64_t)) : NULL;
    if (finder_id)
        memset(finder_id, 0, (hb.n_keys + 1) * sizeof(uint64_t));
    ok = finder_id && keys_by_songs(finder_id, &known);
    const uint32_t entries = hb.live;
    memset(&snap, 0, sizeof(snap));
    /* a row a song of Finder's (snap_want()) */
    snap.cap = MIN(entries, hb.ids.used) + 16;
    snap.count = hb_take(snap.cap * sizeof(uint32_t));
    snap.ids = hb_take(snap.cap * sizeof(uint64_t));
    ok = ok && snap.count && snap.ids && map_init(&snap.dbid, snap.cap);
    if (!ok)
    {
        note_short("snapshot");
        return;
    }
    const long loaded = current_tick;
    if (!entries || !tagcache_history_pass(snap_want, snap_take, NULL, hb.bufs,
                                           stop))
        return;
    const long passed = current_tick;
    /* the iPod's counted plays of each, by its paths now and before */
    uint32_t *ipod = hb_take((snap.n + 1) * sizeof(uint32_t));
    if (!ipod)
    {
        note_short("snapshot");
        return;
    }
    memset(ipod, 0, (snap.n + 1) * sizeof(uint32_t));
    for (uint32_t k = 0; k < hb.n_keys; k++)
    {
        uint64_t dbid = ids_dbid(hb.key[k]);
        if (!dbid)
            dbid = finder_id[k];
        const uint32_t i = map_get(&snap.dbid, dbid);
        if (i != HB_NO_SONG)
            ipod[i] += hb.key_counted[k];
    }
    /* the last snapshot's counts, read through */
    uint8_t oh[32];
    uint32_t old_n = 0;
    uint8_t *io = hb_take(SNAP_IO);
    uint32_t *order = hb_take((snap.n + 1) * sizeof(uint32_t));
    if (!io || !order)
    {
        note_short("snapshot");
        return;
    }
    const int ofd = open(HISTORY_COUNTS_FILE, O_RDONLY);
    const bool have_old = ofd >= 0 && counts_whole(ofd, oh, &old_n, io);
    if (!have_old)
        old_n = 0;
    const uint32_t then = have_old ? hb_le32(oh + 16) : 0;
    /* macplays.dat's whole rows; one whose head isn't whole is begun again
       if there are rows to write */
    int fd = open(HISTORY_MACPLAYS_FILE, O_RDWR);
    uint32_t have = 0, last_serial = 0;
    if (fd >= 0)
    {
        uint8_t mh[24];
        const off_t fsize = ffilesize(fd);
        if (fsize >= 16 && read(fd, mh, 16) == 16
            && hb_le32(mh) == HISTORY_MAGIC('R','W','M','P'))
        {
            have = (fsize - 16) / 24;
            if (have && lseek(fd, 16 + (off_t)(have - 1) * 24, SEEK_SET) >= 0
                && read(fd, mh, 24) == 24)
                last_serial = hb_le32(mh + 20);
        }
        else
        {
            close(fd);
            fd = -1;
        }
    }
    /* each snapshot's number, in its rows. Rows numbered after counts.dat
       are of a snapshot cut short before its counts were written: they are
       made again from the same counts. Without counts.dat, no rows are
       made, and the number follows every row's. */
    const uint32_t serial = have_old ? hb_le32(oh + 20) + 1 : last_serial + 1;
    uint32_t keep = have;
    if (have_old)
    {
        uint8_t r[24];
        while (keep && lseek(fd, 16 + (off_t)(keep - 1) * 24, SEEK_SET) >= 0
               && read(fd, r, 24) == 24 && hb_le32(r + 20) == serial)
            keep--;
    }
    struct mac_rows m = { fd, keep, 0, 0, then, serial, io + SNAP_IO / 2, 0,
                          true };
    if (have_old)
        ok = mac_rows_make(&m, ofd, old_n, ipod, io);
    if (ofd >= 0)
        close(ofd);
    if (m.fd >= 0 && keep < have && !m.n_rows)
        ftruncate(m.fd, 16 + (off_t)keep * 24);
    if (m.n_rows && ok)
        ok = mac_rows_flush(&m);
    if (m.fd >= 0)
    {
        if (!ok)
            ftruncate(m.fd, 16 + (off_t)keep * 24);
        close(m.fd);
    }
    if (!ok)
    {
        /* the counts as they were: the next snapshot finds the rise */
        health_note("history: snapshot not written");
        return;
    }
    /* the counts now, for the next, by dbid */
    const long compared = current_tick;
    for (uint32_t i = 0; i < snap.n; i++)
        order[i] = i;
    qsort(order, snap.n, sizeof(*order), cmp_snap_id);
    const long sorted = current_tick;
    ok = counts_write(order, ipod, serial, io);
    const long end = current_tick;
    health_note("history: snapshot %ld.%ld s, %lu of %lu KB (begun %ld, "
                "loaded %ld, pass %ld, compared %ld, sorted %ld, written %ld "
                "ms), %lu songs, %lu Mac plays in %lu rows%s",
                (end - start) / HZ, (end - start) % HZ * 10 / HZ,
                (unsigned long)(arena_peak / 1024),
                (unsigned long)(arena_size / 1024), (begun - start) * 1000 / HZ,
                (loaded - begun) * 1000 / HZ, (passed - loaded) * 1000 / HZ,
                (compared - passed) * 1000 / HZ,
                (sorted - compared) * 1000 / HZ, (end - sorted) * 1000 / HZ,
                (unsigned long)snap.n, (unsigned long)m.mac_plays,
                (unsigned long)m.n_rows, ok ? "" : ", counts not written");
}

/* Phase B */
static volatile int build_state = HISTORY_BUILD_IDLE;
static volatile bool cancel_asked;

/* A build's need counted (struct hb_need), songs.dat and the sources
   loaded as build_once() loads them, with no room for more: false if even
   that is short of memory, or the pass couldn't be made or was stopped */
static bool need_count(void *buf, size_t size, bool (*stop)(void),
                       struct hb_need *n)
{
    memset(n, 0, sizeof(*n));
    if (!begin(buf, size, stop, false) || !sources_known()
        || !plays_load(true) || !ids_load() || !sources_load())
        return false;
    lf_open();
    if (!songs_load(0, 0, 0))
        return false;
    keys_resolve();
    lf_before_pass();
    cur.song = HB_NO_SONG;
    if (hb.live && (!tagcache_history_pass(want, take_count, n, hb.bufs, stop)
                    || hb_short))
        return false;
    n->cand = hb.cand_wanted;
    n->counted = true;
    return true;
}

/* One build: its result, and why if it failed (NULL: it couldn't begin) */
static int build_once(void *buf, size_t size, bool (*stop)(void),
                      volatile int *done, volatile int *total,
                      struct hb_input *in, const char **why_out,
                      const struct hb_need *need)
{
    *done = 0;
    *total = 8;
    memset(in, 0, sizeof(*in));
    if (!begin(buf, size, stop, false))
    {
        *why_out = NULL;
        return HISTORY_BUILD_FAILED;
    }
    if (!sources_known())
    {
        *why_out = "a source of a later format";
        return HISTORY_BUILD_FAILED;
    }
    int result = HISTORY_BUILD_FAILED;
    const char *why = why_short;
    const uint32_t entries = hb.live;
    uint32_t ratios_stamp = 0, table_crc = 0;
    if (!plays_load(true) || !ids_load() || !sources_load())
        goto out;
    lf_open();
    (*done)++;
    /* a song a database entry at most, its names at most the database's;
       and room for Last.fm's own. Or what a pass counted (history_build()),
       with no room for Last.fm's own. */
    uint32_t more = need->songs, names = need->names;
    uint32_t cand = need->cand;
    if (!need->counted)
    {
        uint32_t lf_names;
        const uint32_t lf_more = lf_slots(entries, &lf_names);
        more = entries + lf_more;
        names = live_strings() + MIN(hb.n_keys, entries) * 32 + lf_names;
        cand = entries;
    }
    if (!songs_load(more, names, need->strings))
        goto out;
    hb.cap_cand = cand + 16;
    /* a counted build's on the top, given back before the years */
    const size_t cand_top = hb_top_mark();
    hb.cand = need->counted ? hb_take_top(hb.cap_cand * sizeof(*hb.cand))
                            : hb_take(hb.cap_cand * sizeof(*hb.cand));
    if (!hb.cand)
        goto out;
    keys_resolve();
    lf_before_pass();
    (*done)++;
    if (stopped())
    {
        result = HISTORY_BUILD_CANCELLED;
        goto out;
    }
    /* the database as it is: no pass while a commit is under way */
    if (entries)
    {
        if (!db_pass())
        {
            result = stopped() ? HISTORY_BUILD_CANCELLED : HISTORY_BUILD_FAILED;
            why = "database busy";
            goto out;
        }
        if (hb_short)
            goto out;
        songs_gone();
        tags_read(NULL);
        if (hb_short)
            goto out;
        if (stopped())
        {
            result = HISTORY_BUILD_CANCELLED;
            goto out;
        }
    }
    lf_after_pass();
    (*done)++;
    why = "disk full";
    if (!songs_save())
        goto out;
    keys_resolve();
    if (!firstseen_add(need->counted, cand_top))
        goto out;
    hb.n_cand = 0;
    (*done)++;
    if (!index_write())
        goto out;
    in->current = hb.now ? hb.now_year : hb.last_year;
    bool made = genres_make(&table_crc);
    if (made)
    {
        lf_overlap();
        made = ratios_make(in->current, &ratios_stamp);
    }
    if (!made)
    {
        why = hb_short ? why_short : "disk full";
        goto out;
    }
    (*done)++;
    if (stopped())
    {
        result = HISTORY_BUILD_CANCELLED;
        goto out;
    }
    /* the years */
    in->songs = &hb.songs;
    in->genres = &genres;
    in->ratio = ratio;
    in->resolve = resolve;
    in->song_of_id = song_of_id;
    in->plays = (const uint8_t *const *)hb.plays;
    in->plays_size = hb.plays_size;
    in->plays_crc = hb.plays_crc;
    in->mac = hb.mac;
    in->mac_rows = hb.mac_rows;
    in->first = hb.first;
    in->first_rows = hb.first_rows;
    in->lastfm_each = lf_each;
    in->lastfm_plays = lf.on ? lf.year_plays : NULL;
    in->lastfm_ratio = lf.ratio;
    in->table_crc = table_crc;
    in->created = hb.songs.created;
    {
        uint8_t *cbuf = hb_take(4096);
        in->colours_crc = cbuf ? colours_crc(cbuf, 4096) : 0;
    }
    in->stop = stop;
    in->done = done;
    in->total = total;
    /* the last state, for the caches it says are whole: without it, or
       the memory for it, every one is made again */
    uint8_t *state;
    const ssize_t ssize = load_file(HISTORY_STATE_FILE, &state, 0);
    if (cache_valid(state, ssize, HISTORY_MAGIC('R','W','S','T'), 1,
                    HISTORY_STATE_HEAD))
    {
        in->state = state;
        in->state_size = ssize;
    }
    /* neither shortage above stops the build */
    hb_short = false;
    if (!hb_years(in))
    {
        result = stopped() ? HISTORY_BUILD_CANCELLED : HISTORY_BUILD_FAILED;
        why = hb_short ? why_short : "disk full";
        goto out;
    }
    why = "disk full";
    if (!state_write(in, ratios_stamp))
        goto out;
    result = HISTORY_BUILD_DONE;
out:
    if (hb_short)
        why = why_short;
    *why_out = why;
    return result;
}

/* The report made on the disk (history_disk.c), as build_once() would make
   it without Last.fm, for what it is short of memory for */
static int disk_build(void *buf, size_t size, bool (*stop)(void),
                      volatile int *done, volatile int *total,
                      struct hb_input *in, const char **why_out)
{
    *done = 0;
    *total = 8;
    memset(in, 0, sizeof(*in));
    if (!begin(buf, size, stop, false))
    {
        *why_out = NULL;
        return HISTORY_BUILD_FAILED;
    }
    if (!sources_known())
    {
        *why_out = "a source of a later format";
        return HISTORY_BUILD_FAILED;
    }
    lf_open();
    int result = HISTORY_BUILD_FAILED;
    const char *why = why_short;
    struct hd *h = hb_take(sizeof(*h));
    if (!h)
        goto out;
    memset(h, 0, sizeof(*h));
    h->stop = stop;
    h->bufs = hb.bufs;
    h->entries = hb.live;
    h->now = hb.now;
    h->songs_keep = songs_keep;
    h->names_keep = names_keep;
#ifdef SIMULATOR
    h->buf_size = (size_t)sim_knob("RBSIM_HISTORY_SORT_KB") * 1024;
#endif
    (*done)++;
    const bool made = hd_build(h, hb.now ? hb.now_year : 0);
    hb.plays_bytes = h->plays_bytes;
    hb.songs.count = h->songs;
    if (!made)
    {
        result = stopped() || xs_stopped() ? HISTORY_BUILD_CANCELLED
                                           : HISTORY_BUILD_FAILED;
        why = hb_short ? why_short : h->why ? h->why : "disk full";
        if (h->step)
            health_note("history: the report's songs not made at %s",
                        h->step);
        goto out;
    }
    *done = 4;
#ifdef SIMULATOR
    if (sim_knob("RBSIM_HISTORY_DISK") == 2)
    {
        why = "songs alone (test)";
        goto out;
    }
#endif
    hb.songs.crc = h->songs_crc;
    hb.songs.pool_used = h->pool_used;
    hb.songs.created = h->created;
    hb.mac_size = h->mac_size;
    hb.mac_crc = h->mac_crc;
    hb.first_size = h->first_size;
    hb.first_crc = h->first_crc;
    hb.ids_size = h->ids_size;
    hb.ids_crc = h->ids_crc;
    in->current = hb.now ? hb.now_year : h->last_year;
    in->table_crc = h->table_crc;
    in->created = h->created;
    in->plays_size = h->plays_size;
    in->plays_crc = h->plays_crc;
    in->first_year = h->first_year;
    in->last_year = h->last_year;
    {
        uint8_t *cbuf = hb_take(4096);
        in->colours_crc = cbuf ? colours_crc(cbuf, 4096) : 0;
    }
    in->stop = stop;
    in->done = done;
    in->total = total;
    uint8_t *state;
    const ssize_t ssize = load_file(HISTORY_STATE_FILE, &state, 0);
    if (cache_valid(state, ssize, HISTORY_MAGIC('R','W','S','T'), 1,
                    HISTORY_STATE_HEAD))
    {
        in->state = state;
        in->state_size = ssize;
    }
    hb_short = false;
    if (!hd_years(h, in))
    {
        result = stopped() || xs_stopped() ? HISTORY_BUILD_CANCELLED
                                           : HISTORY_BUILD_FAILED;
        why = hb_short ? why_short : h->why ? h->why : "disk full";
        goto out;
    }
    why = "disk full";
    if (state_write(in, h->ratios_stamp))
        result = HISTORY_BUILD_DONE;
out:
    if (h)
        hd_end(h);
    *why_out = why;
    return result;
}

static void build(void *buf, size_t size, bool (*stop)(void),
                  volatile int *done, volatile int *total)
{
    const long start = current_tick;
    struct hb_input in;
    struct hb_need need;
    const char *why;
    memset(&need, 0, sizeof(need));
    lf_left_out = false;
    songs_keep = names_keep = UINT32_MAX;
    int result = HISTORY_BUILD_FAILED;
    bool disk_now = false;
    why = why_short;
#ifdef SIMULATOR
    disk_now = sim_knob("RBSIM_HISTORY_DISK") != 0;
#endif
    if (!disk_now)
        result = build_once(buf, size, stop, done, total, &in, &why, &need);
    /* Last.fm never costs the history: short of memory with it, made
       again without it, and without the songs of its own this one made */
    if (!disk_now && result == HISTORY_BUILD_FAILED && why == why_short
        && lf.took_part)
    {
        health_note("history: Last.fm left out, %s", why_short);
        lf_left_out = true;
        if (lf.made)
        {
            songs_keep = lf.songs_before;
            names_keep = lf.names_before;
        }
        result = build_once(buf, size, stop, done, total, &in, &why, &need);
    }
    /* Short of memory with a database entry's share of it, as a large
       library is: made again in what a pass counts the build takes, which
       grows with the songs played rather than the library */
    if (!disk_now && result == HISTORY_BUILD_FAILED && why == why_short)
    {
        if (need_count(buf, size, stop, &need))
        {
            health_note("history: report sized by its songs, %lu new, %lu KB "
                        "of names, %lu songs first seen",
                        (unsigned long)need.songs,
                        (unsigned long)(need.names / 1024),
                        (unsigned long)need.cand);
            result = build_once(buf, size, stop, done, total, &in, &why,
                                &need);
        }
        else if (stop && stop())
            result = HISTORY_BUILD_CANCELLED;
    }
    /* still short: made on the disk, without Last.fm */
    if (result == HISTORY_BUILD_FAILED && why == why_short)
    {
        health_note("history: report made on the disk, %s", why_short);
        lf_left_out = true;
        result = disk_build(buf, size, stop, done, total, &in, &why);
    }
    lf_left_out = false;
    songs_keep = names_keep = UINT32_MAX;
    if (!why)
    {
        if (global_settings.listening_history)
            note_short("report");
        build_state = HISTORY_BUILD_FAILED;
        return;
    }
    {
        const long t = current_tick - start;
        health_note("history: report %ld.%ld s, %lu of %lu KB, plays %lu B, "
                    "%lu songs%s%s", t / HZ, t % HZ * 10 / HZ,
                    (unsigned long)(arena_peak / 1024),
                    (unsigned long)(arena_size / 1024),
                    (unsigned long)hb.plays_bytes,
                    (unsigned long)hb.songs.count,
                    result == HISTORY_BUILD_DONE ? ""
                    : result == HISTORY_BUILD_CANCELLED ? ", cancelled" : ", ",
                    result == HISTORY_BUILD_FAILED ? why : "");
        if (in.rebuilt[0])
            health_note("history: made%s", in.rebuilt);
    }
    build_state = result;
}

/* the thread inside history_build(), for history_clear() */
static volatile bool in_build;

void history_build(void *buf, size_t size, bool (*stop)(void),
                   volatile int *done, volatile int *total)
{
    in_build = true;
    /* one stopped before it began, as by Clear Listening History while it
       waited in the queue, writes nothing */
    if (stop && stop())
        build_state = HISTORY_BUILD_CANCELLED;
    else
        build(buf, size, stop, done, total);
    in_build = false;
}

bool history_build_busy(void)
{
    return in_build;
}

/* The check, the request and the cancel, for the screen */
static bool stale_file(const char *name, uint32_t size, uint32_t crc,
                       uint8_t *buf, size_t bufsize)
{
    uint32_t s, c;
    if (!hb_file_crc(name, &s, &c, buf, bufsize))
        return size != 0;
    return s != size || c != crc;
}

static bool size_differs(const char *name, uint32_t size)
{
    int fd = open(name, O_RDONLY);
    if (fd < 0)
        return size != 0;
    const off_t s = ffilesize(fd);
    close(fd);
    return (uint32_t)s != size;
}

bool history_report_stale(void)
{
    uint8_t buf[512];
    uint8_t head[HISTORY_STATE_HEAD];
    if (!global_settings.listening_history)
        return false;
    if (!state_head(head))
        return true;
    const uint32_t years = hb_le32(head + 8);
    bool stale = false;
    int fd;

    /* the year it was made for */
    int year;
    const uint32_t now = history_now(&year);
    if (now && (uint32_t)year != hb_le32(head + HISTORY_ST_CURRENT))
        return true;
    /* each plays file, and each year's caches */
    bool have[HB_YEARS_MAX];
    memset(have, 0, sizeof(have));
    DIR *dir = opendir(HISTORY_DIR);
    if (dir)
    {
        struct dirent *e;
        while ((e = readdir(dir)))
        {
            int y;
            char rest[8];
            if (strlen(e->d_name) == 14 && !strncmp(e->d_name, "plays-", 6)
                && sscanf(e->d_name + 6, "%4d%7s", &y, rest) == 2
                && !strcmp(rest, ".dat") && y >= 2000
                && y < 2000 + HB_YEARS_MAX)
                have[y - 2000] = true;
        }
        closedir(dir);
    }
    /* with the clock unset, the year it was made for is the last with
       plays */
    if (!now)
    {
        int last = 0;
        for (int y = 0; y < HB_YEARS_MAX; y++)
            if (have[y])
                last = 2000 + y;
        if ((uint32_t)last != hb_le32(head + HISTORY_ST_CURRENT))
            return true;
    }
    fd = open(HISTORY_STATE_FILE, O_RDONLY);
    if (fd < 0 || lseek(fd, HISTORY_STATE_HEAD, SEEK_SET) != HISTORY_STATE_HEAD)
    {
        if (fd >= 0)
            close(fd);
        return true;
    }
    char path[MAX_PATH];
    for (uint32_t i = 0; i < years && !stale; i++)
    {
        uint8_t row[HISTORY_STATE_ROW];
        if (read(fd, row, sizeof(row)) != sizeof(row))
        {
            stale = true;
            break;
        }
        const int y = hb_le16(row);
        if (y < 2000 || y >= 2000 + HB_YEARS_MAX)
        {
            stale = true;
            break;
        }
        snprintf(path, sizeof(path), HISTORY_DIR "/plays-%04d.dat", y);
        stale = stale_file(path, hb_le32(row + HISTORY_SR_PLAYS_SIZE),
                           hb_le32(row + HISTORY_SR_PLAYS_CRC), buf,
                           sizeof(buf));
        have[y - 2000] = false;
        if (!stale && hb_le32(row + HISTORY_SR_STAMP))
        {
            snprintf(path, sizeof(path), HISTORY_DIR "/year-%04d.dat", y);
            stale = size_differs(path, hb_le32(row + HISTORY_SR_SIZE));
#ifdef ITUNESDB_HAVE_ART
            snprintf(path, sizeof(path), HISTORY_DIR "/art-%04d.dat", y);
            stale |= size_differs(path, hb_le32(row + HISTORY_SR_ART_SIZE));
#endif
        }
    }
    close(fd);
    /* a plays file the report hasn't, unless of a later format */
    for (int y = 0; y < HB_YEARS_MAX && !stale; y++)
        if (have[y])
        {
            snprintf(path, sizeof(path), HISTORY_DIR "/plays-%04d.dat",
                     2000 + y);
            stale = !hb_later_file(path, HISTORY_MAGIC('R','W','H','P'),
                                HB_PLAYS_HEAD);
        }
    if (stale)
        return true;
    uint8_t sh[32];
    fd = open(HISTORY_SONGS_FILE, O_RDONLY);
    stale = fd < 0 ? hb_le32(head + HISTORY_ST_SONGS_COUNT) != 0
            : read(fd, sh, 32) != 32
              || hb_le32(sh + 12) != hb_le32(head + HISTORY_ST_SONGS_CRC)
              || hb_le32(sh + 8) != hb_le32(head + HISTORY_ST_SONGS_COUNT);
    if (fd >= 0)
        close(fd);
    if (stale
        || stale_file(HISTORY_MACPLAYS_FILE, hb_le32(head + HISTORY_ST_MAC_SIZE),
                      hb_le32(head + HISTORY_ST_MAC_CRC), buf, sizeof(buf))
        || stale_file(HISTORY_FIRST_FILE, hb_le32(head + HISTORY_ST_FIRST_SIZE),
                      hb_le32(head + HISTORY_ST_FIRST_CRC), buf, sizeof(buf))
        || stale_file(ITUNESDB_IDS_FILE, hb_le32(head + HISTORY_ST_IDS_SIZE),
                      hb_le32(head + HISTORY_ST_IDS_CRC), buf, sizeof(buf))
        || size_differs(HISTORY_ALLTIME_FILE,
                        hb_le32(head + HISTORY_ST_ALLTIME_SIZE)))
        return true;
    /* lastfm.dat: its size and its head's crc, of the rest */
    uint32_t lf_size = 0, lf_crc = 0;
    fd = open(HISTORY_LASTFM_FILE, O_RDONLY);
    if (fd >= 0)
    {
        const off_t s = ffilesize(fd);
        lf_size = s > 0 ? s : 0;
        if (s >= 16 && read(fd, sh, 16) == 16)
            lf_crc = hb_le32(sh + 12);
        close(fd);
    }
    if (lf_size != hb_le32(head + HISTORY_ST_LASTFM_SIZE)
        || lf_crc != hb_le32(head + HISTORY_ST_LASTFM_CRC))
        return true;
#ifdef ITUNESDB_HAVE_ART
    if (size_differs(HISTORY_ART_ALL_FILE, hb_le32(head + HISTORY_ST_ART_ALL_SIZE))
        || colours_crc(buf, sizeof(buf)) != hb_le32(head + HISTORY_ST_COLOURS))
        return true;
#endif
    /* the genre table's head crc */
    fd = open(HISTORY_GENRE_TABLE, O_RDONLY);
    uint32_t table = 0;
    if (fd >= 0)
    {
        if (read(fd, sh, 16) == 16)
            table = hb_le32(sh + 12);
        close(fd);
    }
    if (table != hb_le32(head + HISTORY_ST_TABLE_CRC))
        return true;
    /* the database: another commit, strings or count of songs */
    int32_t commitid;
    size_t strings;
    const long entries = tagcache_history_entries(&commitid, &strings);
    return db_stamp(commitid, strings) != hb_le32(head + HISTORY_ST_DB_ID)
           || (uint32_t)MAX(entries, 0) != hb_le32(head + HISTORY_ST_DB_ENTRIES);
}

int history_request(bool *music_stopped)
{
    *music_stopped = false;
    if (!global_settings.listening_history)
        return HISTORY_REQUEST_OFF;
    if (build_state == HISTORY_BUILD_RUNNING)
        return HISTORY_REQUEST_BUILDING;
    if (!history_report_stale())
        return HISTORY_REQUEST_FRESH;
    if (!sources_known())
        return HISTORY_REQUEST_FAILED;
    /* Stopped as Stop does: audio_stop() comes back once the audio thread
       has stopped it (audio_stop_playback()), its Fade on Stop over and its
       place noted for Play. Paused counts as playing: the memory taken
       stops it anyway. */
    if ((audio_status() & AUDIO_STATUS_PLAY) || audio_reload_held())
    {
        audio_stop();
        *music_stopped = true;
    }
    /* a start queued behind it, by the dock or a car: stopped again */
    const long until = current_tick + 2 * HZ;
    while (audio_status() || audio_reload_held())
    {
        if (TIME_AFTER(current_tick, until))
            return HISTORY_REQUEST_BUSY;
        audio_stop();
        *music_stopped = true;
        sleep(HZ / 20);
    }
    cancel_asked = false;
    build_state = HISTORY_BUILD_RUNNING;
    if (!tagcache_history_request())
    {
        build_state = HISTORY_BUILD_IDLE;
        return HISTORY_REQUEST_BUSY;
    }
    return HISTORY_REQUEST_BUILDING;
}

int history_build_state(int *done, int *total)
{
    const int state = build_state;
    if (state == HISTORY_BUILD_RUNNING)
    {
        if (tagcache_get_import(done, total) != TAGCACHE_IMPORT_HISTORY)
            *done = *total = 0;
    }
    else
        *done = *total = 0;
    return state;
}

void history_build_cancel(void)
{
    cancel_asked = true;
}

bool history_build_cancelled(void)
{
    return cancel_asked;
}

void history_build_began(void)
{
    build_state = HISTORY_BUILD_RUNNING;
}

/* a request the thread turned away before history_build(), which sets
   its own */
void history_build_ended(int state)
{
    build_state = state;
}

void history_build_dropped(void)
{
    if (build_state == HISTORY_BUILD_RUNNING)
        build_state = HISTORY_BUILD_CANCELLED;
}

#endif /* HAVE_LISTENING_HISTORY */
