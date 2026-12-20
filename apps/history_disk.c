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
/* The report's songs made on the disk (history_build.c's build_once()
   without Last.fm): the same files from the same sources, through sorted
   records (history_sort.c) in a few buffers, for a library and plays of
   any size. Each step is one of build_once()'s, its maps' lookups turned
   into joins of streams sorted by their key, the database's pass's order
   kept wherever it decides anything: a new song's number, a new name's
   place in the pool, which song a path's hash names first. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "dir.h"
#include "crc32.h"
#include "itunesdb.h"
#include "metadata.h"
#include "tagcache.h"
#include "health_log.h"
#include "listening_history.h"
#include "history_cache.h"
#include "history_int.h"
#include "history_sort.h"

#ifdef HAVE_LISTENING_HISTORY

#define NO      HB_NO_SONG
#define HD_BUF_MIN  (32 * 1024)
#define HD_BUF_MAX  (1024 * 1024)
/* the buffers' parts: 0-4 a step's own, 8-11 what the pass's zip fills
   meanwhile, the blob's two for as long as the build, the pool's window */
#define BUF_BLOB    5
#define BUF_BLOB_R  6
#define BUF_WIN     HD_BUF_WIN

/* the build's, for the steps below */
static struct hd *d;
static uint8_t *buf[HD_BUFS];
static size_t bsize;

static bool stopped(void)
{
    return d->stop && d->stop();
}

/* a step's failure, as health.log names it: xs_failed() is the disk's
   unless the build was stopped */
static bool fail(void)
{
    if (!d->why)
        d->why = xs_stopped() || stopped() ? "stopped"
                 : xs_failed() ? "disk full"
                 : hb_short ? "short of memory"
                 : "a file unreadable or not as written";
    return false;
}

/* a stream's records sorted in buffer i, given back sorted into q (buffer
   j), parked */
static bool sorted_to(struct xs_sort *s, struct xs_seq *q, int j)
{
    if (!xs_sort_end(s))
        return fail();
    xs_seq_open(q, s->rec, buf[j], bsize);
    const void *r;
    while ((r = xs_sort_get(s)))
        if (!xs_seq_put(q, r))
            break;
    xs_sort_close(s);
    if (xs_failed() || !xs_seq_park(q))
        return fail();
    return true;
}

static void sort_open(struct xs_sort *s, uint32_t rec, xs_cmp cmp, int i)
{
    xs_sort_open(s, rec, cmp, buf[i], bsize);
}

static bool read_from(struct xs_seq *q, int i)
{
    return xs_seq_unpark(q, buf[i], bsize) || fail();
}

#define CMP(a, b) ((a) < (b) ? -1 : (a) > (b))

/** The plays: their keys and counted plays **/


static int cmp_k(const void *pa, const void *pb)
{
    const struct hd_key *a = pa, *b = pb;
    return CMP(a->key, b->key);
}

/* a plays file's records through fn, read a piece at a time; its size and
   crc */
static bool plays_each(int y, void (*fn)(const uint8_t *r, void *data),
                       void *data)
{
    char path[MAX_PATH];
    snprintf(path, sizeof(path), HISTORY_DIR "/plays-%04d.dat", 2000 + y);
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return false;
    uint8_t *b = buf[BUF_WIN];
    const size_t piece = bsize / HB_RECORD * HB_RECORD;
    uint8_t head[HB_PLAYS_HEAD];
    uint32_t crc = 0xffffffff, size = 0;
    bool ok = read(fd, head, sizeof(head)) == sizeof(head);
    if (ok)
    {
        crc = crc_32(head, sizeof(head), crc);
        size = sizeof(head);
        ok = hb_le32(head) == HISTORY_MAGIC('R','W','H','P');
    }
    ssize_t got;
    while ((got = read(fd, b, piece)) > 0)
    {
        crc = crc_32(b, got, crc);
        size += got;
        if (ok && fn)
            for (ssize_t i = 0; i + HB_RECORD <= got; i += HB_RECORD)
                fn(b + i, data);
    }
    close(fd);
    d->plays_size[y] = size;
    d->plays_crc[y] = crc;
    return true;
}

static void key_put(const uint8_t *r, void *data)
{
    struct hd_key k = { hb_le64(r), (r[14] & HISTORY_COUNTED) ? 1 : 0, NO };
    xs_sort_put(data, &k);
}

/* the years' files, as plays_load() finds them, and every key once with
   its counted plays, by key */
static bool keys_make(void)
{
    d->first_year = d->last_year = 0;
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
    struct xs_sort s;
    sort_open(&s, sizeof(struct hd_key), cmp_k, 0);
    for (int y = 0; y < HB_YEARS_MAX; y++)
    {
        if (!have[y])
            continue;
        char path[MAX_PATH];
        snprintf(path, sizeof(path), HISTORY_DIR "/plays-%04d.dat", 2000 + y);
        const bool later = hb_later_file(path, HISTORY_MAGIC('R','W','H','P'),
                                         HB_PLAYS_HEAD);
        if (!plays_each(y, later ? NULL : key_put, &s))
            continue;
        d->plays_later |= later;
        d->plays_have[y] = !later;
        if (!later)
            d->plays_bytes += d->plays_size[y];
        if (!d->first_year)
            d->first_year = 2000 + y;
        d->last_year = 2000 + y;
    }
    if (!xs_sort_end(&s))
        return fail();
    xs_seq_open(&d->keys, sizeof(struct hd_key), buf[1], bsize);
    struct hd_key run = { 0, 0, NO };
    bool any = false;
    const struct hd_key *k;
    while ((k = xs_sort_get(&s)))
    {
        if (any && k->key == run.key)
        {
            run.counted += k->counted;
            continue;
        }
        if (any)
            xs_seq_put(&d->keys, &run);
        run = *k;
        any = true;
    }
    if (any)
        xs_seq_put(&d->keys, &run);
    xs_sort_close(&s);
    return xs_seq_park(&d->keys) || fail();
}

/** Small sources by id: itunesdb_ids.dat, firstseen.dat, macplays.dat **/


static int cmp_id(const void *pa, const void *pb)
{
    const struct hd_id *a = pa, *b = pb;
    if (a->key != b->key)
        return CMP(a->key, b->key);
    return CMP(a->i, b->i);
}

/* a source's rows of row bytes after head, each to fn, as rows_load() and
   ids_load() take them; its size and crc. True if it has a head of its
   magic. */
static bool rows_each(const char *name, size_t head_size, uint32_t magic,
                      size_t row, void (*fn)(const uint8_t *r, uint32_t i,
                                             void *data),
                      void *data, uint32_t *size_out, uint32_t *crc_out,
                      uint32_t *rows_out)
{
    *size_out = *crc_out = 0;
    if (rows_out)
        *rows_out = 0;
    const int fd = open(name, O_RDONLY);
    if (fd < 0)
        return false;
    uint8_t *b = buf[BUF_WIN];
    const size_t piece = bsize / row * row;
    uint8_t head[16];
    uint32_t crc = 0xffffffff, size = 0, n = 0, most = UINT32_MAX;
    ssize_t got = read(fd, head, head_size);
    bool ok = got == (ssize_t)head_size;
    if (got > 0)
    {
        crc = crc_32(head, got, crc);
        size = got;
    }
    ok = ok && hb_le32(head) == magic;
    if (ok && head_size == 8)
        most = hb_le32(head + 4);
    while ((got = read(fd, b, piece)) > 0)
    {
        crc = crc_32(b, got, crc);
        size += got;
        for (ssize_t i = 0; ok && i + (ssize_t)row <= got && n < most;
             i += row, n++)
            if (fn)
                fn(b + i, n, data);
    }
    close(fd);
    *size_out = size;
    *crc_out = crc;
    if (rows_out)
        *rows_out = n;
    return ok;
}

static void ids_row(const uint8_t *r, uint32_t i, void *data)
{
    struct hd_id x = { hb_le64(r + 8), hb_le64(r), i, 0 };
    xs_sort_put(data, &x);
}

static void first_row_put(const uint8_t *r, uint32_t i, void *data)
{
    struct hd_id x = { hb_le64(r), hb_le32(r + 12), i, 0 };
    xs_sort_put(data, &x);
}

static void mac_row_put(const uint8_t *r, uint32_t i, void *data)
{
    struct hd_id x = { hb_le64(r), 0, i, 0 };
    xs_sort_put(data, &x);
}

/* the first row of each key into q, by key */
static bool firsts_to(struct xs_sort *s, struct xs_seq *q, int j)
{
    if (!xs_sort_end(s))
        return fail();
    xs_seq_open(q, sizeof(struct hd_id), buf[j], bsize);
    const struct hd_id *r;
    uint64_t last = 0;
    bool any = false;
    while ((r = xs_sort_get(s)))
    {
        if (any && r->key == last)
            continue;
        any = true;
        last = r->key;
        xs_seq_put(q, r);
    }
    xs_sort_close(s);
    return xs_seq_park(q) || fail();
}

static bool sources_make(void)
{
    struct xs_sort s;
    sort_open(&s, sizeof(struct hd_id), cmp_id, 0);
    rows_each(ITUNESDB_IDS_FILE, 8, ITUNESDB_IDS_MAGIC, 16, ids_row, &s,
              &d->ids_size, &d->ids_crc, NULL);
    if (!firsts_to(&s, &d->ids, 1))
        return false;
    sort_open(&s, sizeof(struct hd_id), cmp_id, 0);
    d->first_ok = rows_each(HISTORY_FIRST_FILE, 16,
                            HISTORY_MAGIC('R','W','F','S'), 24, first_row_put,
                            &s, &d->first_size, &d->first_crc,
                            &d->first_rows);
    if (!firsts_to(&s, &d->firsts, 1))
        return false;
    sort_open(&s, sizeof(struct hd_id), cmp_id, 0);
    rows_each(HISTORY_MACPLAYS_FILE, 16, HISTORY_MAGIC('R','W','M','P'), 24,
              mac_row_put, &s, &d->mac_size, &d->mac_crc, &d->mac_rows);
    return firsts_to(&s, &d->macs, 1);
}

/** songs.dat and songs-names.dat as they are **/

/* a name read (struct hd_name): its hash, length and path's hash */
struct nv_rec { uint64_t h, path_hash; uint32_t s; uint16_t f, len; };
/* a song of songs.dat with its names' hashes and lengths */
struct ss_rec
{
    uint64_t id, path_hash;
    uint64_t nh[6];
    uint32_t off[6];
    uint16_t nlen[6];
    uint16_t flags, year;
    uint32_t len, gcrc, s;
};

int hd_cmp_name(const void *pa, const void *pb)
{
    const struct hd_name *a = pa, *b = pb;
    if (a->off != b->off)
        return CMP(a->off, b->off);
    if (a->s != b->s)
        return CMP(a->s, b->s);
    return CMP(a->f, b->f);
}

static int cmp_nv(const void *pa, const void *pb)
{
    const struct nv_rec *a = pa, *b = pb;
    if (a->s != b->s)
        return CMP(a->s, b->s);
    return CMP(a->f, b->f);
}

static uint64_t name_hash(const char *s, size_t len)
{
    return hb_fnv64(HB_FNV64_START, s, len);
}

/* Each name asked for in the sorted requests, read from the pool in its
   order through the last buffer: as hb_name() has it, "" past the pool.
   A read takes NAMES_READ bytes at most, far more than a name, so that
   names asked for far apart cost little. */
#define NAMES_READ 32768
bool hd_pool_walk(struct xs_sort *req,
                  void (*fn)(const struct hd_name *r, const char *str,
                             size_t len, void *data),
                  void *data)
{
    const int fd = open(HISTORY_NAMES_FILE, O_RDONLY);
    char *w = (char *)buf[BUF_WIN];
    const size_t wcap = bsize - 1;
    uint32_t w_at = 0, w_len = 0;
    /* a pool without its file can't be read, as one refused a descriptor */
    bool ok = fd >= 0 || d->pool_used <= 1;
    const struct hd_name *r;
    while ((r = xs_sort_get(req)))
    {
        const char *str = "";
        size_t len = 0;
        const uint32_t off = r->off;
        if (off && off < d->pool_used && fd >= 0 && ok)
        {
            if (off < w_at || off >= w_at + w_len
                || !memchr(w + (off - w_at), 0, w_at + w_len - off))
            {
                const uint32_t want = MIN(MIN(wcap, NAMES_READ),
                                          d->pool_used - off);
                w_at = off;
                w_len = 0;
                ok = lseek(fd, 16 + (off_t)off, SEEK_SET) == 16 + (off_t)off
                     && read(fd, w, want) == (ssize_t)want;
                if (ok)
                    w_len = want;
                w[w_len] = 0;
            }
            if (ok)
            {
                str = w + (off - w_at);
                len = strlen(str);
            }
        }
        fn(r, str, len, data);
    }
    if (fd >= 0)
        close(fd);
    if (!ok)
        d->why = "a file unreadable or not as written";
    return ok && !xs_failed();
}

static void old_name(const struct hd_name *r, const char *str, size_t len,
                     void *data)
{
    struct nv_rec v = { name_hash(str, len), 0, r->s, r->f, MIN(len, 0xffff) };
    if (r->f == 5 && (r->flags & HISTORY_SONG_ON_IPOD) && r->off)
        v.path_hash = itunesdb_path_hash(str);
    xs_sort_put(data, &v);
}

/* songs.dat's head and every byte after it checked, as songs_load() does,
   and songs-names.dat's; false if it can't be read at all */
static void songs_check(void)
{
    uint8_t head[32];
    uint32_t count = 0, aliases = 0, names_used = 1;
    d->counter = 0;
    d->created = 0;
    d->old_crc = 0;
    bool have = false;
    int fd = open(HISTORY_SONGS_FILE, O_RDONLY);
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
        if (have)
        {
            uint32_t crc = crc_32(head + 16, 16, 0xffffffff);
            ssize_t got;
            while ((got = read(fd, buf[BUF_WIN], bsize)) > 0)
                crc = crc_32(buf[BUF_WIN], got, crc);
            have = got == 0 && crc == hb_le32(head + 12);
            if (have)
            {
                names_used = hb_le32(head + 16);
                d->counter = hb_le32(head + 20);
                d->created = hb_le32(head + 28);
                d->old_crc = crc;
            }
            else
                health_note("history: songs.dat damaged, begun again");
        }
        close(fd);
        if (!have)
            count = aliases = 0;
    }
    /* Last.fm's own songs of a try short of memory left out
       (history_build.c songs_keep), and the names only they had */
    d->file_songs = count;
    const bool cut_short = count > d->songs_keep;
    if (cut_short)
        count = d->songs_keep;
    bool names_cut = count && d->names_keep < names_used;
    if (names_cut)
    {
        fd = open(HISTORY_SONGS_FILE, O_RDONLY);
        names_cut = fd >= 0 && lseek(fd, 32, SEEK_SET) == 32;
        uint8_t e[HISTORY_SONG_SIZE];
        for (uint32_t s = 0; names_cut && s < count; s++)
        {
            names_cut = read(fd, e, sizeof(e)) == sizeof(e);
            for (int f = HB_S_TITLE; names_cut && f <= HB_S_PATH; f += 4)
                names_cut = hb_le32(e + f) < d->names_keep;
        }
        if (fd >= 0)
            close(fd);
        if (names_cut)
            names_used = d->names_keep;
    }
    d->changed = cut_short || names_cut;
    bool named = !count;
    fd = open(HISTORY_NAMES_FILE, O_RDONLY);
    if (fd >= 0)
    {
        uint8_t nh[16];
        char first = 1, last = 1;
        named = ffilesize(fd) >= 16 + (off_t)names_used
                && read(fd, nh, 16) == 16
                && hb_le32(nh) == HISTORY_MAGIC('R','W','S','N')
                && names_used >= 1
                && read(fd, &first, 1) == 1
                && lseek(fd, 16 + (off_t)names_used - 1, SEEK_SET)
                   == 16 + (off_t)names_used - 1
                && read(fd, &last, 1) == 1 && !first && !last;
        close(fd);
    }
    if (!named)
    {
        health_note("history: songs-names.dat damaged, songs begun again");
        count = aliases = 0;
        d->old_crc = 0;
    }
    if (!count)
        names_used = 1;
    d->old_songs = count;
    d->old_aliases = aliases;
    d->pool_used = d->names_on_disk = names_used;
    if (!d->created)
        d->created = d->now ? d->now : 1;
}

/* the by_hash puts and an alias's question, in the order the in-memory
   build makes them (INIT_*: songs_load()'s; then the pass's, by entry) */
struct bh_rec { uint64_t hash, time; uint32_t s, kind; };
#define BH_PUT    0
#define BH_ALIAS  1      /* alias_add(): s's path leaving hash */
#define BH_PLAIN  2      /* of a song not Finder's whose id is hash */
#define BH_PASS   (1ull << 40)

static int cmp_bh(const void *pa, const void *pb)
{
    const struct bh_rec *a = pa, *b = pb;
    if (a->hash != b->hash)
        return CMP(a->hash, b->hash);
    return CMP(a->time, b->time);
}

static int cmp_ss_id(const void *pa, const void *pb)
{
    const struct hd_id *a = pa, *b = pb;
    if (a->key != b->key)
        return CMP(a->key, b->key);
    return CMP(a->val, b->val);
}

/* Every song of songs.dat with its names' hashes (SS), the first song of
   each id (by_id), every put songs_load() makes to by_hash (kept for the
   pass's), and the first of each hash (by_hash as the pass begins) */
static bool songs_read(void)
{
    struct xs_sort req, nv, ids, bh;
    sort_open(&req, sizeof(struct hd_name), hd_cmp_name, 0);
    sort_open(&bh, sizeof(struct bh_rec), cmp_bh, 2);
    xs_seq_open(&d->gcrc, sizeof(uint32_t) * 2, buf[3], bsize);
    xs_seq_open(&d->aliases0, sizeof(struct bh_rec), buf[4], bsize);
    const uint32_t n = d->old_songs;
    int fd = n ? open(HISTORY_SONGS_FILE, O_RDONLY) : -1;
    if (n && fd < 0)
        return fail();
    uint8_t e[HISTORY_SONG_SIZE];
    bool ok = fd < 0 || lseek(fd, 32, SEEK_SET) == 32;
    for (uint32_t s = 0; ok && s < n; s++)
    {
        ok = read(fd, e, sizeof(e)) == sizeof(e);
        const uint16_t flags = hb_le16(e + HB_S_FLAGS);
        for (uint32_t f = 0; f < 6; f++)
        {
            struct hd_name r = { hb_le32(e + HB_S_TITLE + f * 4), s, f, flags };
            xs_sort_put(&req, &r);
        }
        /* songs_load()'s song_index_add(): its id, then its path */
        if (!(flags & (HISTORY_SONG_FINDER | HISTORY_SONG_LASTFM)))
        {
            struct bh_rec b = { hb_le64(e + HB_S_ID), (uint64_t)s * 2, s,
                                BH_PUT };
            xs_sort_put(&bh, &b);
        }
    }
    /* the aliases of the songs kept, then each song's genre crc */
    const off_t at = 32 + (off_t)d->file_songs * HISTORY_SONG_SIZE;
    ok = ok && (fd < 0 || lseek(fd, at, SEEK_SET) == at);
    uint32_t kept = 0;
    for (uint32_t i = 0; ok && i < d->old_aliases; i++)
    {
        uint8_t a[16];
        ok = read(fd, a, 16) == 16;
        if (hb_le32(a + 8) >= n)
            continue;
        struct bh_rec b = { hb_le64(a), (uint64_t)n * 2 + kept++,
                            hb_le32(a + 8), BH_PUT };
        xs_sort_put(&bh, &b);
        xs_seq_put(&d->aliases0, &b);
    }
    d->old_aliases = kept;
    for (uint32_t s = 0; ok && s < n; s++)
    {
        uint8_t g[4];
        ok = read(fd, g, 4) == 4;
        const uint32_t r[2] = { s, hb_le32(g) };
        xs_seq_put(&d->gcrc, r);
    }
    if (fd >= 0)
        close(fd);
    if (!ok || !xs_sort_end(&req) || !xs_seq_park(&d->gcrc)
        || !xs_seq_park(&d->aliases0))
        return fail();
    /* the names, from the pool in its order */
    sort_open(&nv, sizeof(struct nv_rec), cmp_nv, 1);
    if (!hd_pool_walk(&req, old_name, &nv))
        return fail();
    xs_sort_close(&req);
    if (!xs_sort_end(&nv))
        return fail();
    /* SS, the songs by their number, with their names' */
    xs_seq_open(&d->ss, sizeof(struct ss_rec), buf[0], bsize);
    sort_open(&ids, sizeof(struct hd_id), cmp_ss_id, 5);
    if (!read_from(&d->gcrc, 3))
        return false;
    fd = n ? open(HISTORY_SONGS_FILE, O_RDONLY) : -1;
    ok = fd < 0 || lseek(fd, 32, SEEK_SET) == 32;
    for (uint32_t s = 0; ok && s < n; s++)
    {
        ok = read(fd, e, sizeof(e)) == sizeof(e);
        struct ss_rec x;
        memset(&x, 0, sizeof(x));
        x.s = s;
        x.id = hb_le64(e + HB_S_ID);
        x.len = hb_le32(e + HB_S_LENGTH);
        x.year = hb_le16(e + HB_S_YEAR);
        x.flags = hb_le16(e + HB_S_FLAGS);
        for (int f = 0; f < 6; f++)
        {
            x.off[f] = hb_le32(e + HB_S_TITLE + f * 4);
            const struct nv_rec *v = xs_sort_get(&nv);
            if (!v || v->s != s || v->f != f)
            {
                ok = false;
                break;
            }
            x.nh[f] = v->h;
            x.nlen[f] = v->len;
            if (f == 5)
                x.path_hash = v->path_hash;
        }
        const uint32_t *g = xs_seq_get(&d->gcrc);
        x.gcrc = g ? g[1] : 0;
        xs_seq_put(&d->ss, &x);
        struct hd_id id = { x.id, s, s, 0 };
        xs_sort_put(&ids, &id);
        if (x.path_hash)
        {
            struct bh_rec b = { x.path_hash, (uint64_t)s * 2 + 1, s, BH_PUT };
            xs_sort_put(&bh, &b);
        }
    }
    if (fd >= 0)
        close(fd);
    xs_sort_close(&nv);
    xs_seq_close(&d->gcrc);
    if (!ok || !xs_seq_park(&d->ss) || !firsts_to(&ids, &d->byid0, 3))
        return fail();
    /* by_hash's puts kept for the pass's, and the first of each */
    if (!sorted_to(&bh, &d->bh0, 4))
        return false;
    if (!read_from(&d->bh0, 4))
        return false;
    xs_seq_open(&d->byhash0, sizeof(struct hd_id), buf[2], bsize);
    const struct bh_rec *b;
    uint64_t last = 0;
    bool any = false;
    while ((b = xs_seq_get(&d->bh0)))
    {
        if (any && b->hash == last)
            continue;
        any = true;
        last = b->hash;
        struct hd_id w = { b->hash, b->s, 0, 0 };
        xs_seq_put(&d->byhash0, &w);
    }
    return (xs_seq_park(&d->bh0) && xs_seq_park(&d->byhash0)) || fail();
}

/* the keys with the song by_hash names as the pass begins (keys_resolve()
   before it) */
static bool keys_first(void)
{
    if (!read_from(&d->keys, 0) || !read_from(&d->byhash0, 1))
        return false;
    struct xs_seq out;
    xs_seq_open(&out, sizeof(struct hd_key), buf[2], bsize);
    const struct hd_id *h = xs_seq_get(&d->byhash0);
    const struct hd_key *k;
    while ((k = xs_seq_get(&d->keys)))
    {
        while (h && h->key < k->key)
            h = xs_seq_get(&d->byhash0);
        struct hd_key w = *k;
        w.song = h && h->key == k->key ? (uint32_t)h->val : NO;
        xs_seq_put(&out, &w);
    }
    xs_seq_close(&d->keys);
    d->keys = out;
    return xs_seq_park(&d->keys) || fail();
}

/** The database's passes **/

/* an entry as the pass gives it, by its place j in the pass */
struct p1_rec
{
    uint64_t hash;
    uint32_t j, length;
    int32_t year, count;
    uint32_t added, last, kind, pad;
};

static uint32_t pass_j;

static bool pass1_want(struct tagcache_history_entry *e, void *data)
{
    struct p1_rec r = {
        e->hash, pass_j++, (uint32_t)MAX(e->length, 0), (int32_t)e->year,
        (int32_t)e->playcount, (uint32_t)e->dateadded,
        (uint32_t)e->lastplayed, (uint32_t)e->kind, 0
    };
    xs_seq_put(data, &r);
    return false;
}

static void pass_take_none(struct tagcache_history_entry *e, void *data)
{
    (void)e;
    (void)data;
}

/* an entry with its id and key: by (id, j) */
struct pb_rec
{
    uint64_t id, hash;
    uint32_t j, flags, counted, song0;
    int32_t count;
    uint32_t pad;
};
#define PB_FINDER 0x01
#define PB_KEY    0x02

static int cmp_p1_hash(const void *pa, const void *pb)
{
    const struct p1_rec *a = pa, *b = pb;
    if (a->hash != b->hash)
        return CMP(a->hash, b->hash);
    return CMP(a->j, b->j);
}

static int cmp_pb(const void *pa, const void *pb)
{
    const struct pb_rec *a = pa, *b = pb;
    if (a->id != b->id)
        return CMP(a->id, b->id);
    return CMP(a->j, b->j);
}

/* what the pass does with an entry (want()): by j */
struct d_rec
{
    uint64_t id;
    uint32_t j, s, role, flags;
};
#define ROLE_SKIP      0
#define ROLE_KNOWN     1         /* of song s */
#define ROLE_CREATE    2         /* a new song: s once numbered */
#define ROLE_KNOWN_NEW 3         /* of the new song entry s made */
#define D_CAND    0x01           /* firstseen's row (cand_add()) */
#define D_KEYSET  0x02           /* its key names its song from now on */
#define D_FINDER  0x04
#define D_KEY     0x08

static int cmp_d(const void *pa, const void *pb)
{
    const struct d_rec *a = pa, *b = pb;
    return CMP(a->j, b->j);
}

/* the first pass: every entry, without its tags; then each entry's id
   (ids_dbid()) and key, by id */
static bool pass_first(void)
{
    xs_seq_open(&d->p1, sizeof(struct p1_rec), buf[0], bsize);
    pass_j = 0;
    if (d->entries > 0
        && !tagcache_history_pass(pass1_want, pass_take_none, &d->p1,
                                  d->bufs, d->stop))
    {
        if (!d->why)
            d->why = stopped() ? "stopped" : "database busy";
        return false;
    }
    d->n_entries = pass_j;
    if (xs_failed() || !xs_seq_park(&d->p1))
        return fail();
    struct xs_sort by_hash, by_id;
    sort_open(&by_hash, sizeof(struct p1_rec), cmp_p1_hash, 0);
    if (!read_from(&d->p1, 1))
        return false;
    const struct p1_rec *r;
    while ((r = xs_seq_get(&d->p1)))
        xs_sort_put(&by_hash, r);
    if (!xs_sort_end(&by_hash) || !read_from(&d->ids, 1)
        || !read_from(&d->keys, 2))
        return fail();
    sort_open(&by_id, sizeof(struct pb_rec), cmp_pb, 3);
    const struct hd_id *id = xs_seq_get(&d->ids);
    const struct hd_key *k = xs_seq_get(&d->keys);
    while ((r = xs_sort_get(&by_hash)))
    {
        while (id && id->key < r->hash)
            id = xs_seq_get(&d->ids);
        while (k && k->key < r->hash)
            k = xs_seq_get(&d->keys);
        const uint64_t dbid = id && id->key == r->hash ? id->val : 0;
        struct pb_rec b = { dbid ? dbid : r->hash, r->hash, r->j,
                            dbid ? PB_FINDER : 0, 0, NO, r->count, 0 };
        if (k && k->key == r->hash)
        {
            b.flags |= PB_KEY;
            b.counted = k->counted;
            b.song0 = k->song;
        }
        xs_sort_put(&by_id, &b);
    }
    xs_sort_close(&by_hash);
    return sorted_to(&by_id, &d->pb, 4);
}

/* want() for each entry, by id: a known song's, or one the pass makes
   new (the first of its id it needs: later ones of the id are of it) */
static bool decide(void)
{
    if (!read_from(&d->pb, 0) || !read_from(&d->byid0, 1)
        || !read_from(&d->firsts, 2) || !read_from(&d->macs, 3))
        return false;
    struct xs_sort by_j;
    sort_open(&by_j, sizeof(struct d_rec), cmp_d, 4);
    const struct hd_id *bi = xs_seq_get(&d->byid0);
    const struct hd_id *fi = xs_seq_get(&d->firsts);
    const struct hd_id *mi = xs_seq_get(&d->macs);
    const struct pb_rec *p;
    uint64_t group = 0;
    bool any = false;
    uint32_t created = NO;       /* the group's new song, by its entry */
    while ((p = xs_seq_get(&d->pb)))
    {
        if (!any || p->id != group)
        {
            any = true;
            group = p->id;
            created = NO;
            while (bi && bi->key < group)
                bi = xs_seq_get(&d->byid0);
            while (fi && fi->key < group)
                fi = xs_seq_get(&d->firsts);
            while (mi && mi->key < group)
                mi = xs_seq_get(&d->macs);
        }
        const bool known = bi && bi->key == group;
        const bool first = fi && fi->key == group;
        const bool mac = mi && mi->key == group;
        const bool key_open = (p->flags & PB_KEY) && p->song0 == NO;
        struct d_rec r = { p->id, p->j, NO, ROLE_SKIP,
                           ((p->flags & PB_FINDER) ? D_FINDER : 0)
                           | ((p->flags & PB_KEY) ? D_KEY : 0) };
        if (known || created != NO)
        {
            r.role = known ? ROLE_KNOWN : ROLE_KNOWN_NEW;
            r.s = known ? (uint32_t)bi->val : created;
            if (key_open)
                r.flags |= D_KEYSET;
            if (!first)
                r.flags |= D_CAND;
        }
        else
        {
            bool need = key_open || mac;
            if (first)
                need |= fi->val > 0;
            else
            {
                need |= p->count > (int32_t)(p->flags & PB_KEY ? p->counted
                                                               : 0);
                r.flags |= D_CAND;
            }
            if (need)
            {
                r.role = ROLE_CREATE;
                created = p->j;
            }
        }
        xs_sort_put(&by_j, &r);
    }
    xs_seq_close(&d->pb);
    if (!xs_sort_end(&by_j))
        return fail();
    /* the new songs numbered as the pass makes them; those of a new one's
       id after it, of it */
    struct xs_seq out, made;
    struct xs_sort late;
    xs_seq_open(&out, sizeof(struct d_rec), buf[0], bsize);
    xs_seq_open(&made, sizeof(struct hd_id), buf[1], bsize);
    sort_open(&late, sizeof(struct hd_id), cmp_id, 2);
    uint32_t next = d->old_songs, n_late = 0;
    const struct d_rec *r;
    while ((r = xs_sort_get(&by_j)))
    {
        struct d_rec w = *r;
        if (w.role == ROLE_CREATE)
        {
            w.s = next++;
            struct hd_id m = { w.j, w.s, w.j, 0 };
            xs_seq_put(&made, &m);
        }
        else if (w.role == ROLE_KNOWN_NEW)
        {
            struct hd_id l = { w.s, w.j, w.j, 0 };
            xs_sort_put(&late, &l);
            n_late++;
        }
        if (w.role != ROLE_SKIP)
            d->want[w.j / 8] |= 1 << (w.j % 8);
        xs_seq_put(&out, &w);
    }
    xs_sort_close(&by_j);
    d->songs = next;
    if (!xs_seq_park(&out) || !xs_seq_park(&made))
        return fail();
    d->dec = out;
    if (!n_late)
    {
        xs_sort_close(&late);
        xs_seq_close(&made);
        return true;
    }
    /* the few of a new song's id: their songs' numbers, by j */
    struct xs_sort fix;
    if (!xs_sort_end(&late) || !read_from(&made, 1))
        return fail();
    sort_open(&fix, sizeof(struct hd_id), cmp_id, 3);
    const struct hd_id *m = xs_seq_get(&made), *l;
    while ((l = xs_sort_get(&late)))
    {
        while (m && m->key < l->key)
            m = xs_seq_get(&made);
        struct hd_id f = { l->val, m && m->key == l->key ? m->val : NO,
                            (uint32_t)l->val, 0 };
        xs_sort_put(&fix, &f);
    }
    xs_sort_close(&late);
    xs_seq_close(&made);
    if (!xs_sort_end(&fix) || !read_from(&d->dec, 0))
        return fail();
    xs_seq_open(&out, sizeof(struct d_rec), buf[1], bsize);
    const struct hd_id *f = xs_sort_get(&fix);
    const struct d_rec *x;
    while ((x = xs_seq_get(&d->dec)))
    {
        struct d_rec w = *x;
        if (w.role == ROLE_KNOWN_NEW)
        {
            while (f && f->key < w.j)
                f = xs_sort_get(&fix);
            if (f && f->key == w.j)
                w.s = (uint32_t)f->val;
        }
        xs_seq_put(&out, &w);
    }
    xs_sort_close(&fix);
    xs_seq_close(&d->dec);
    d->dec = out;
    return xs_seq_park(&d->dec) || fail();
}

/* the second pass: the tags of the entries wanted, their names into the
   blob in the fields' order, each 0-terminated */
struct p2_rec
{
    uint64_t nh[6];
    uint64_t at;
    uint32_t j, gcrc;
    uint16_t nlen[6];
    uint32_t pad;
};

static bool pass2_want(struct tagcache_history_entry *e, void *data)
{
    (void)e;
    (void)data;
    const uint32_t j = pass_j++;
    return j < d->n_entries && (d->want[j / 8] & (1 << (j % 8)));
}

static void pass2_take(struct tagcache_history_entry *e, void *data)
{
    const char *v[6] = { e->title, e->artist, e->album, e->albumartist,
                         e->genre, e->path };
    struct p2_rec r;
    memset(&r, 0, sizeof(r));
    r.j = pass_j - 1;
    r.gcrc = crc_32(v[4] ? v[4] : "", v[4] ? strlen(v[4]) : 0, 0xffffffff);
    r.at = d->names.size;
    for (int f = 0; f < 6; f++)
    {
        const char *x = v[f] ? v[f] : "";
        const size_t len = MIN(strlen(x), 0xfffeu);
        r.nh[f] = name_hash(x, len);
        r.nlen[f] = len;
        if (xs_blob_put(&d->names, x, len) < 0
            || xs_blob_put(&d->names, "", 1) < 0)
            break;
    }
    xs_seq_put(data, &r);
}

static bool pass_second(void)
{
    xs_seq_open(&d->p2, sizeof(struct p2_rec), buf[0], bsize);
    xs_blob_open(&d->names, buf[BUF_BLOB], bsize);
    xs_blob_reader(&d->names, buf[BUF_BLOB_R], bsize);
    pass_j = 0;
    if (d->n_entries
        && !tagcache_history_pass(pass2_want, pass2_take, &d->p2, d->bufs,
                                  d->stop))
    {
        if (!d->why)
            d->why = stopped() ? "stopped" : "database busy";
        return false;
    }
    /* the same entries as the first pass's, or the database changed */
    if (pass_j != d->n_entries)
    {
        d->why = "database busy";
        return false;
    }
    return (!xs_failed() && xs_seq_park(&d->p2)) || fail();
}

/** take(): the songs made and changed **/

/* a name being made: its event, the pass's j and the field's turn in its
   take() (fo), which orders the pool's new strings */
#define EV_FLAG   (1ull << 63)
#define EV_KEY(j, fo) (EV_FLAG | (uint64_t)(j) << 3 | (fo))

/* a song as take() leaves it: names by pool offset or event */
struct st_rec
{
    uint64_t id, path_hash;
    uint64_t nh[6];
    uint64_t src[6];
    uint64_t at_path;            /* the pass's path in the blob, or ~0 */
    uint16_t nlen[6];
    uint16_t flags, year;
    uint32_t len, gcrc, s, counter;
    uint8_t seen, read_tags, changed, pad;
};

/* a known song's entry: by (s, j) */
struct ke_rec
{
    uint64_t hash, nh[6], at;
    uint32_t s, j, length, kind, gcrc;
    int32_t year;
    uint16_t nlen[6];
};

/* a string interned: the event, its hash and length, where it is */
struct ev_rec { uint64_t h, key, at; uint32_t len, pad; };

static int cmp_ev_key(const void *pa, const void *pb)
{
    const struct ev_rec *a = pa, *b = pb;
    return CMP(a->key, b->key);
}

static int cmp_ev_hash(const void *pa, const void *pb)
{
    const struct ev_rec *a = pa, *b = pb;
    if (a->h != b->h)
        return CMP(a->h, b->h);
    if (a->len != b->len)
        return CMP(a->len, b->len);
    return CMP(a->key, b->key);
}

/* a key's song set by the pass: want()'s (open keys), or take()'s for a
   new song, which wins */
struct ks_rec { uint64_t key; uint32_t s, take; };

/* firstseen's candidate (cand_add()), by j */
struct cand_rec { uint64_t id, hash; uint32_t j, count, added, last; };

static int cmp_ke(const void *pa, const void *pb)
{
    const struct ke_rec *a = pa, *b = pb;
    if (a->s != b->s)
        return CMP(a->s, b->s);
    return CMP(a->j, b->j);
}

static int cmp_ks(const void *pa, const void *pb)
{
    const struct ks_rec *a = pa, *b = pb;
    return CMP(a->key, b->key);
}

static struct xs_sort ev, bh_pass, ks;

/* names[f] of the blob's entry at at: the offsets of its strings */
static uint64_t field_at(uint64_t at, const uint16_t *nlen, int f)
{
    for (int k = 0; k < f; k++)
        at += nlen[k] + 1;
    return at;
}

/* intern() of field f's value (hash h, length len, in the blob at at) as
   event (j, fo): "" is 0 and no event */
static void name_set(struct st_rec *st, int f, uint64_t h, uint32_t len,
                     uint64_t at, uint32_t j, int fo)
{
    st->nh[f] = h;
    st->nlen[f] = len;
    if (!len)
    {
        st->src[f] = 0;
        return;
    }
    st->src[f] = EV_KEY(j, fo);
    struct ev_rec e = { h, EV_KEY(j, fo), at, len, 0 };
    xs_sort_put(&ev, &e);
}

static void bh_event(uint64_t hash, uint32_t j, int sub, uint32_t s,
                     uint32_t kind)
{
    if (!hash)
        return;
    struct bh_rec b = { hash, BH_PASS + (uint64_t)j * 4 + sub, s, kind };
    xs_sort_put(&bh_pass, &b);
}

/* take() of a known song's entry */
static void take_known(struct st_rec *st, const struct ke_rec *e)
{
    bool moved = false, retagged = false;
    const uint16_t flags = st->flags;
    st->seen = 1;
    if (!(flags & HISTORY_SONG_ON_IPOD) || st->path_hash != e->hash)
    {
        if (st->path_hash)
            bh_event(st->path_hash, e->j, 0, st->s,
                     BH_ALIAS | (!(flags & HISTORY_SONG_FINDER)
                                 && st->id == st->path_hash ? BH_PLAIN : 0));
        name_set(st, 5, e->nh[5], e->nlen[5], field_at(e->at, e->nlen, 5),
                 e->j, 0);
        st->at_path = field_at(e->at, e->nlen, 5);
        st->path_hash = e->hash;
        bh_event(e->hash, e->j, 1, st->s, BH_PUT);
        moved = true;
    }
    const uint16_t want_flags = (flags & ~(HISTORY_SONG_ON_IPOD
                                           | HISTORY_SONG_NOT_MUSIC))
                                | HISTORY_SONG_ON_IPOD
                                | (e->kind ? HISTORY_SONG_NOT_MUSIC : 0);
    if (want_flags != flags)
    {
        st->flags = want_flags;
        retagged |= (want_flags ^ flags) & HISTORY_SONG_NOT_MUSIC;
        moved = true;
    }
    if (st->len != e->length)
    {
        st->len = e->length;
        retagged = true;
    }
    const uint16_t year = e->year > 0 && e->year < 65536 ? e->year : 0;
    if (st->year != year)
    {
        st->year = year;
        retagged = true;
    }
    for (int f = 0; f < 4; f++)
    {
        if (st->nh[f] == e->nh[f] && st->nlen[f] == e->nlen[f])
            continue;
        name_set(st, f, e->nh[f], e->nlen[f], field_at(e->at, e->nlen, f),
                 e->j, f + 1);
        retagged = true;
    }
    const bool genre_name = (flags & HISTORY_SONG_FINDER)
                            || (st->gcrc != e->gcrc
                                && !(flags & HISTORY_SONG_ALL_GENRES));
    if (genre_name && (st->nh[4] != e->nh[4] || st->nlen[4] != e->nlen[4]))
    {
        name_set(st, 4, e->nh[4], e->nlen[4], field_at(e->at, e->nlen, 4),
                 e->j, 5);
        retagged = true;
    }
    if (!(flags & HISTORY_SONG_FINDER) && st->gcrc != e->gcrc)
    {
        if (flags & HISTORY_SONG_ALL_GENRES)
            st->read_tags = 1;
        st->gcrc = e->gcrc;
        retagged = true;
    }
    if (retagged)
        st->counter++;
    if (moved || retagged)
        st->changed = 1;
}

static void st_from_ss(struct st_rec *st, const struct ss_rec *x)
{
    memset(st, 0, sizeof(*st));
    st->id = x->id;
    st->path_hash = x->path_hash;
    for (int f = 0; f < 6; f++)
    {
        st->nh[f] = x->nh[f];
        st->nlen[f] = x->nlen[f];
        st->src[f] = x->off[f];
    }
    st->at_path = ~0ull;
    st->flags = x->flags;
    st->year = x->year;
    st->len = x->len;
    st->gcrc = x->gcrc;
    st->s = x->s;
}

/* The pass's entries in its order: new songs made (NS, by number), known
   songs' entries for take_known() (by song), the interning events, the
   by_hash events, the keys set and firstseen's candidates */
static bool zip_pass(void)
{
    if (!read_from(&d->dec, 0) || !read_from(&d->p1, 1)
        || !read_from(&d->p2, 2))
        return false;
    struct xs_sort ke;
    sort_open(&ke, sizeof(struct ke_rec), cmp_ke, 3);
    sort_open(&ev, sizeof(struct ev_rec), cmp_ev_hash, 4);
    sort_open(&bh_pass, sizeof(struct bh_rec), cmp_bh, 8);
    sort_open(&ks, sizeof(struct ks_rec), cmp_ks, 9);
    xs_seq_open(&d->ns, sizeof(struct st_rec), buf[10], bsize);
    xs_seq_open(&d->cand, sizeof(struct cand_rec), buf[11], bsize);
    const struct d_rec *x;
    const struct p2_rec *q = xs_seq_get(&d->p2);
    while ((x = xs_seq_get(&d->dec)))
    {
        const struct p1_rec *e = xs_seq_get(&d->p1);
        if (!e || e->j != x->j)
            return fail();
        const bool finder = x->flags & D_FINDER;
        if (x->flags & D_CAND)
        {
            struct cand_rec c = { x->id, e->hash, e->j, (uint32_t)e->count,
                                  e->added, e->last };
            xs_seq_put(&d->cand, &c);
        }
        if (x->role == ROLE_SKIP)
            continue;
        while (q && q->j < x->j)
            q = xs_seq_get(&d->p2);
        if (!q || q->j != x->j)
            return fail();
        if (x->role == ROLE_CREATE)
        {
            struct st_rec st;
            memset(&st, 0, sizeof(st));
            st.s = x->s;
            st.id = x->id;
            st.len = e->length;
            st.year = e->year > 0 && e->year < 65536 ? e->year : 0;
            st.flags = (finder ? HISTORY_SONG_FINDER | HISTORY_SONG_ALL_GENRES
                               : 0)
                       | HISTORY_SONG_ON_IPOD
                       | (e->kind ? HISTORY_SONG_NOT_MUSIC : 0);
            for (int f = 0; f < 6; f++)
                name_set(&st, f, q->nh[f], q->nlen[f],
                         field_at(q->at, q->nlen, f), x->j, f);
            st.at_path = field_at(q->at, q->nlen, 5);
            st.path_hash = e->hash;
            st.gcrc = finder ? 0 : q->gcrc;
            st.seen = 1;
            st.read_tags = !finder && (x->flags & D_KEY);
            st.changed = 1;
            if (!finder)
                bh_event(x->id, x->j, 0, x->s, BH_PUT);
            bh_event(e->hash, x->j, 1, x->s, BH_PUT);
            if (x->flags & D_KEY)
            {
                struct ks_rec k = { e->hash, x->s, 1 };
                xs_sort_put(&ks, &k);
            }
            xs_seq_put(&d->ns, &st);
            continue;
        }
        struct ke_rec k;
        memset(&k, 0, sizeof(k));
        k.hash = e->hash;
        memcpy(k.nh, q->nh, sizeof(k.nh));
        memcpy(k.nlen, q->nlen, sizeof(k.nlen));
        k.at = q->at;
        k.s = x->s;
        k.j = x->j;
        k.length = e->length;
        k.kind = e->kind;
        k.gcrc = q->gcrc;
        k.year = e->year;
        xs_sort_put(&ke, &k);
        if (x->flags & D_KEYSET)
        {
            struct ks_rec w = { e->hash, x->s, 0 };
            xs_sort_put(&ks, &w);
        }
    }
    xs_seq_close(&d->dec);
    xs_seq_close(&d->p1);
    xs_seq_close(&d->p2);
    if (xs_failed() || !xs_seq_park(&d->ns) || !xs_seq_park(&d->cand)
        || !xs_sort_end(&ke))
        return fail();
    /* the known songs' entries, song by song, onto SS's or NS's state */
    if (!read_from(&d->ss, 0) || !read_from(&d->ns, 1))
        return false;
    xs_seq_open(&d->upd, sizeof(struct st_rec), buf[2], bsize);
    const struct ss_rec *o = xs_seq_get(&d->ss);
    const struct st_rec *n = xs_seq_get(&d->ns);
    const struct ke_rec *k = xs_sort_get(&ke);
    while (k || n)
    {
        struct st_rec st;
        if (n && (!k || n->s <= k->s))
        {
            st = *n;
            n = xs_seq_get(&d->ns);
        }
        else
        {
            while (o && o->s < k->s)
                o = xs_seq_get(&d->ss);
            if (!o || o->s != k->s)
                return fail();
            st_from_ss(&st, o);
        }
        while (k && k->s == st.s)
        {
            take_known(&st, k);
            k = xs_sort_get(&ke);
        }
        xs_seq_put(&d->upd, &st);
    }
    xs_sort_close(&ke);
    xs_seq_close(&d->ns);
    return (!xs_failed() && xs_seq_park(&d->upd)) || fail();
}

/** intern(): the pool's new strings **/

/* a string of the pool: its hash and length, its offset */
struct op_rec { uint64_t h; uint32_t len, off; };

static int cmp_op(const void *pa, const void *pb)
{
    const struct op_rec *a = pa, *b = pb;
    if (a->h != b->h)
        return CMP(a->h, b->h);
    if (a->len != b->len)
        return CMP(a->len, b->len);
    return CMP(a->off, b->off);
}

/* an event's offset, or the event whose string it is (kind 1) */
struct eva_rec { uint64_t key, val; uint32_t kind, pad; };

static int cmp_eva_val(const void *pa, const void *pb)
{
    const struct eva_rec *a = pa, *b = pb;
    if (a->val != b->val)
        return CMP(a->val, b->val);
    return CMP(a->key, b->key);
}

static int cmp_eva_key(const void *pa, const void *pb)
{
    const struct eva_rec *a = pa, *b = pb;
    return CMP(a->key, b->key);
}

/* every string of the pool, by its first place (strtab_init()), into the
   sort at op */
static bool pool_strings(struct xs_sort *op)
{
    if (d->pool_used <= 1)
        return true;
    const int fd = open(HISTORY_NAMES_FILE, O_RDONLY);
    if (fd < 0 || lseek(fd, 17, SEEK_SET) != 17)
    {
        if (fd >= 0)
            close(fd);
        return fail();
    }
    char *w = (char *)buf[BUF_WIN];
    const size_t wcap = bsize - 1;
    uint32_t at = 1, have = 0;  /* the window's first offset, its bytes */
    size_t used = 0;
    bool ok = true;
    while (ok && !xs_failed() && at + used < d->pool_used)
    {
        /* the rest kept at the start, the window filled after it */
        memmove(w, w + used, have - used);
        at += used;
        have -= used;
        used = 0;
        const uint32_t want = MIN(wcap - have, d->pool_used - at - have);
        if (want && read(fd, w + have, want) != (ssize_t)want)
        {
            ok = false;
            break;
        }
        have += want;
        w[have] = 0;
        while (used < have)
        {
            const char *str = w + used;
            const char *z = memchr(str, 0, have - used);
            if (!z && at + have < d->pool_used && used)
                break;          /* cut by the window: read on */
            const size_t len = z ? (size_t)(z - str) : have - used;
            struct op_rec r = { name_hash(str, len), len, at + used };
            xs_sort_put(op, &r);
            used += len + 1;
        }
        if (used > have)
            used = have;
    }
    close(fd);
    return (ok && !xs_failed()) || fail();
}

/* The new names appended to songs-names.dat as songs_save() appends them,
   once the old ones are made sure of; false, the file cut back, if they
   couldn't be */
static int names_fd = -1;

static bool names_begin(void)
{
    int fd = open(HISTORY_NAMES_FILE, O_RDWR);
    if (fd >= 0 && ffilesize(fd) < 16 + (off_t)d->names_on_disk)
    {
        close(fd);
        fd = -1;
    }
    if (fd < 0)
    {
        if (d->names_on_disk > 1)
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
    names_fd = fd;
    return ftruncate(fd, 16 + d->names_on_disk) == 0
           && lseek(fd, 16 + d->names_on_disk, SEEK_SET)
              == (off_t)(16 + d->names_on_disk);
}

static bool names_put(const char *s, size_t len)
{
    return names_fd >= 0 && write(names_fd, s, len) == (ssize_t)len
           && write(names_fd, "", 1) == 1;
}

static bool names_end(bool ok)
{
    if (names_fd < 0)
        return ok && d->pool_used == d->names_on_disk;
    if (close(names_fd) < 0)
        ok = false;
    names_fd = -1;
    if (!ok)
    {
        const int fd = open(HISTORY_NAMES_FILE, O_RDWR);
        if (fd >= 0)
        {
            ftruncate(fd, 16 + d->names_on_disk);
            close(fd);
        }
    }
    return ok;
}

/* the events of one round, sorted by string, into their offsets (by
   event), new strings appended in the events' order through get(); the
   pool's strings as they are in op, sorted, the new ones put there too */
static bool intern_round(struct xs_sort *evs, struct xs_seq *op_first,
                         struct xs_sort *op_new, struct xs_seq *evo,
                         bool (*get)(const struct ev_rec *e, char *s))
{
    if (!xs_sort_end(evs) || !read_from(op_first, 0))
        return fail();
    struct xs_sort fresh, refs;
    sort_open(&fresh, sizeof(struct ev_rec), cmp_ev_key, 1);
    sort_open(&refs, sizeof(struct eva_rec), cmp_eva_val, 2);
    struct xs_seq olds;
    xs_seq_open(&olds, sizeof(struct eva_rec), buf[3], bsize);
    const struct op_rec *o = xs_seq_get(op_first);
    const struct ev_rec *e;
    uint64_t gh = 0, first_key = 0;
    uint32_t glen = 0, goff = 0;
    bool any = false, gold = false;
    while ((e = xs_sort_get(evs)))
    {
        if (!any || e->h != gh || e->len != glen)
        {
            any = true;
            gh = e->h;
            glen = e->len;
            while (o && (o->h < gh || (o->h == gh && o->len < glen)))
                o = xs_seq_get(op_first);
            gold = o && o->h == gh && o->len == glen;
            goff = gold ? o->off : 0;
            first_key = e->key;
            if (!gold)
                xs_sort_put(&fresh, e);
        }
        struct eva_rec a = { e->key, gold ? goff : first_key, gold ? 0 : 1,
                             0 };
        if (gold)
            xs_seq_put(&olds, &a);
        else
            xs_sort_put(&refs, &a);
    }
    xs_sort_close(evs);
    if (!xs_sort_end(&fresh) || !xs_seq_park(&olds))
        return fail();
    /* the new strings in the events' order: their offsets, appended */
    struct xs_seq noff;
    xs_seq_open(&noff, sizeof(struct eva_rec), buf[0], bsize);
    char str[TAG_MAXLEN + MAX_PATH + 2];
    bool ok = true;
    while ((e = xs_sort_get(&fresh)))
    {
        if (e->len >= sizeof(str) || !get(e, str))
        {
            ok = false;
            break;
        }
        struct eva_rec n = { e->key, d->pool_used, 0, 0 };
        struct op_rec p = { e->h, e->len, d->pool_used };
        ok = (names_fd >= 0 || names_begin()) && names_put(str, e->len);
        if (!ok)
            break;
        d->pool_used += e->len + 1;
        xs_seq_put(&noff, &n);
        xs_sort_put(op_new, &p);
    }
    xs_sort_close(&fresh);
    if (!ok)
    {
        d->why = "disk full";
        return false;
    }
    if (!xs_seq_park(&noff) || !xs_sort_end(&refs) || !read_from(&noff, 0))
        return fail();
    /* each event of a new string: that string's offset */
    struct xs_sort all;
    sort_open(&all, sizeof(struct eva_rec), cmp_eva_key, 1);
    const struct eva_rec *n = xs_seq_get(&noff), *r;
    while ((r = xs_sort_get(&refs)))
    {
        while (n && n->key < r->val)
            n = xs_seq_get(&noff);
        struct eva_rec w = { r->key, n && n->key == r->val ? n->val : 0, 0,
                             0 };
        xs_sort_put(&all, &w);
    }
    xs_sort_close(&refs);
    xs_seq_close(&noff);
    if (!read_from(&olds, 3))
        return false;
    while ((r = xs_seq_get(&olds)))
        xs_sort_put(&all, r);
    xs_seq_close(&olds);
    return sorted_to(&all, evo, 0);
}

static bool blob_string(const struct ev_rec *e, char *str)
{
    if (!xs_blob_get(&d->names, e->at, str, e->len))
        return false;
    str[e->len] = 0;
    return true;
}

static struct xs_blob genres_read;   /* tags_read()'s genres */

static bool genre_string(const struct ev_rec *e, char *str)
{
    if (!xs_blob_get(&genres_read, e->at, str, e->len))
        return false;
    str[e->len] = 0;
    return true;
}

/* the first of each string of op into first, the rest given back */
static bool op_firsts(struct xs_sort *op, struct xs_seq *first, int j)
{
    if (!xs_sort_end(op))
        return fail();
    xs_seq_open(first, sizeof(struct op_rec), buf[j], bsize);
    const struct op_rec *o;
    uint64_t h = 0;
    uint32_t len = 0;
    bool any = false;
    while ((o = xs_sort_get(op)))
    {
        if (any && o->h == h && o->len == len)
            continue;
        any = true;
        h = o->h;
        len = o->len;
        xs_seq_put(first, o);
    }
    xs_sort_close(op);
    return xs_seq_park(first) || fail();
}

/* field assignments of the songs' events, to their offsets: by (s, f) */
struct fa_rec { uint64_t key; uint32_t s, f, off, pad; };

static int cmp_fa_sf(const void *pa, const void *pb)
{
    const struct fa_rec *a = pa, *b = pb;
    if (a->s != b->s)
        return CMP(a->s, b->s);
    return CMP(a->f, b->f);
}

static int cmp_fa_key(const void *pa, const void *pb)
{
    const struct fa_rec *a = pa, *b = pb;
    return CMP(a->key, b->key);
}

static bool fa_resolve(struct xs_sort *fa, struct xs_seq *evo,
                       struct xs_seq *out)
{
    if (!xs_sort_end(fa) || !read_from(evo, 1))
        return fail();
    struct xs_sort by_sf;
    sort_open(&by_sf, sizeof(struct fa_rec), cmp_fa_sf, 2);
    const struct eva_rec *e = xs_seq_get(evo);
    const struct fa_rec *a;
    while ((a = xs_sort_get(fa)))
    {
        while (e && e->key < a->key)
            e = xs_seq_get(evo);
        struct fa_rec w = *a;
        w.off = e && e->key == a->key ? (uint32_t)e->val : 0;
        xs_sort_put(&by_sf, &w);
    }
    xs_sort_close(fa);
    xs_seq_close(evo);
    return sorted_to(&by_sf, out, 3);
}

/* tags_read(): every genre of the tags of a song played outside Finder,
   in the songs' order; the genres interned after the pass's names */
struct tr_rec { uint64_t key; uint32_t s, ok; };

static bool path_of(const struct st_rec *st, char *path, size_t size)
{
    const size_t len = st->nlen[5];
    path[0] = 0;
    if (len >= size)
        return false;
    if (st->at_path != ~0ull)
    {
        if (!xs_blob_get(&d->names, st->at_path, path, len))
            return false;
        path[len] = 0;
        return true;
    }
    const uint32_t off = (uint32_t)st->src[5];
    if (!off || off >= d->names_on_disk)
        return true;
    const int fd = open(HISTORY_NAMES_FILE, O_RDONLY);
    const bool ok = fd >= 0
                    && lseek(fd, 16 + (off_t)off, SEEK_SET) == 16 + (off_t)off
                    && read(fd, path, len) == (ssize_t)len;
    if (fd >= 0)
        close(fd);
    path[ok ? len : 0] = 0;
    return ok;
}

static bool tags_read(struct xs_sort *evs, struct xs_seq *tr)
{
    struct mp3entry *id3 = hb_take(sizeof(struct mp3entry));
    if (!id3)
        return fail();
    if (!read_from(&d->upd, 0))
        return false;
    xs_seq_open(tr, sizeof(struct tr_rec), buf[1], bsize);
    char path[MAX_PATH];
    const struct st_rec *st;
    uint32_t n = 0;
    while ((st = xs_seq_get(&d->upd)))
    {
        if (!st->read_tags)
            continue;
        if ((n++ & 15) == 0)
        {
            yield();
            if (stopped())
                return fail();
        }
        int fd = path_of(st, path, sizeof(path)) && *path
                 ? open(path, O_RDONLY) : -1;
        if (fd < 0)
            continue;
        memset(id3, 0, sizeof(*id3));
        const bool ok = get_metadata_ex(id3, fd, path, METADATA_ALL_GENRES);
        close(fd);
        struct tr_rec t = { 0, st->s, ok };
        if (ok)
        {
            const char *g = id3->genre_string ? id3->genre_string : "";
            const size_t len = MIN(strlen(g), 0xfffeu);
            t.key = EV_KEY(st->s, 0);
            if (len)
            {
                const int64_t at = xs_blob_put(&genres_read, g, len);
                struct ev_rec e = { name_hash(g, len), t.key, (uint64_t)at,
                                    len, 0 };
                if (at < 0)
                    return fail();
                xs_sort_put(evs, &e);
            }
            else
                t.key = 0;
        }
        xs_seq_put(tr, &t);
    }
    return (!xs_failed() && xs_seq_park(tr)) || fail();
}

/* The names of the pass and then tags_read()'s: their offsets by (s, f),
   and by song the genres read */
static bool names_make(void)
{
    struct xs_sort op, op_new, fa;
    struct xs_seq op_first, evo;
    sort_open(&op, sizeof(struct op_rec), cmp_op, 0);
    if (!pool_strings(&op) || !op_firsts(&op, &op_first, 1))
        return false;
    sort_open(&op_new, sizeof(struct op_rec), cmp_op, 7);
    if (!intern_round(&ev, &op_first, &op_new, &evo, blob_string))
        return names_end(false);
    /* each song's fields of the pass's events */
    sort_open(&fa, sizeof(struct fa_rec), cmp_fa_key, 0);
    if (!read_from(&d->upd, 2))
        return names_end(false);
    const struct st_rec *st;
    while ((st = xs_seq_get(&d->upd)))
        for (uint32_t f = 0; f < 6; f++)
            if (st->src[f] & EV_FLAG)
            {
                struct fa_rec a = { st->src[f], st->s, f, 0, 0 };
                xs_sort_put(&fa, &a);
            }
    if (!fa_resolve(&fa, &evo, &d->fao))
        return names_end(false);
    /* the genres read, interned against the pool as it is now */
    struct xs_sort evs;
    struct xs_seq tr;
    xs_blob_reader(&d->names, NULL, 0);
    xs_blob_open(&genres_read, buf[BUF_BLOB_R], bsize);
    sort_open(&evs, sizeof(struct ev_rec), cmp_ev_hash, 4);
    if (!tags_read(&evs, &tr))
        return names_end(false);
    d->tr = tr;
    struct xs_sort both;
    struct xs_seq all_first, evo2;
    sort_open(&both, sizeof(struct op_rec), cmp_op, 0);
    if (!read_from(&op_first, 1) || !xs_sort_end(&op_new))
        return names_end(false);
    const struct op_rec *o;
    while ((o = xs_seq_get(&op_first)))
        xs_sort_put(&both, o);
    while ((o = xs_sort_get(&op_new)))
        xs_sort_put(&both, o);
    xs_seq_close(&op_first);
    xs_sort_close(&op_new);
    if (!op_firsts(&both, &all_first, 2))
        return names_end(false);
    sort_open(&op_new, sizeof(struct op_rec), cmp_op, 7);
    const bool ok = intern_round(&evs, &all_first, &op_new, &evo2,
                                 genre_string);
    xs_sort_close(&op_new);
    xs_seq_close(&all_first);
    xs_blob_close(&genres_read);
    if (!ok)
        return names_end(false);
    d->evo2 = evo2;
    return true;
}

/** by_hash, the aliases and the keys as the pass leaves them **/

/* an alias: by (hash, order), the first of a hash kept (songs_save()) */
#define AL_GONE (1ull << 62)

/* by_hash's puts and alias_add()'s questions in their order, hash by hash:
   the aliases the pass adds, and the first song of each hash after it */
static bool by_hash_make(struct xs_sort *aliases)
{
    /* the zip's buffer, as d->ns is parked: the aliases sorted until
       aliases_final() */
    sort_open(aliases, sizeof(struct bh_rec), cmp_bh, 10);
    if (!xs_sort_end(&bh_pass) || !read_from(&d->bh0, 0))
        return fail();
    xs_seq_open(&d->byhash, sizeof(struct hd_id), buf[1], bsize);
    const struct bh_rec *a = xs_seq_get(&d->bh0);
    const struct bh_rec *b = xs_sort_get(&bh_pass);
    uint64_t hash = 0;
    uint32_t winner = NO;
    bool any = false;
    while (a || b)
    {
        const struct bh_rec *e = !b || (a && cmp_bh(a, b) <= 0) ? a : b;
        if (!any || e->hash != hash)
        {
            if (any && winner != NO)
            {
                struct hd_id w = { hash, winner, 0, 0 };
                xs_seq_put(&d->byhash, &w);
            }
            any = true;
            hash = e->hash;
            winner = NO;
        }
        if ((e->kind & BH_ALIAS) == 0)
        {
            if (winner == NO)
                winner = e->s;
        }
        else if (winner == NO || (winner == e->s && !(e->kind & BH_PLAIN)))
        {
            struct bh_rec al = { e->hash, e->time, e->s, 0 };
            xs_sort_put(aliases, &al);
            d->changed = true;
            if (winner == NO)
                winner = e->s;
        }
        if (e == a)
            a = xs_seq_get(&d->bh0);
        else
            b = xs_sort_get(&bh_pass);
    }
    if (any && winner != NO)
    {
        struct hd_id w = { hash, winner, 0, 0 };
        xs_seq_put(&d->byhash, &w);
    }
    xs_sort_close(&bh_pass);
    xs_seq_close(&d->bh0);
    return xs_seq_park(&d->byhash) || fail();
}

/* each key's song: take()'s for a new song, else as by_hash named it as
   the pass began, else want()'s, else by_hash's now (keys_resolve()) */
static bool keys_final(void)
{
    if (!xs_sort_end(&ks) || !read_from(&d->keys, 0)
        || !read_from(&d->byhash, 1))
        return fail();
    xs_seq_open(&d->res, sizeof(struct hd_key), buf[2], bsize);
    const struct ks_rec *x = xs_sort_get(&ks);
    const struct hd_id *h = xs_seq_get(&d->byhash);
    const struct hd_key *k;
    while ((k = xs_seq_get(&d->keys)))
    {
        while (x && x->key < k->key)
            x = xs_sort_get(&ks);
        struct hd_key w = *k;
        const bool set = x && x->key == k->key;
        if (set && x->take)
            w.song = x->s;
        else if (w.song == NO && set)
            w.song = x->s;
        if (w.song == NO)
        {
            while (h && h->key < k->key)
                h = xs_seq_get(&d->byhash);
            if (h && h->key == k->key)
                w.song = (uint32_t)h->val;
        }
        xs_seq_put(&d->res, &w);
    }
    xs_sort_close(&ks);
    return xs_seq_park(&d->res) || fail();
}

/** songs.dat written **/

/* a song as written: songs.dat's entry, and what the index, the genres
   and the years take of it */
struct fin_rec
{
    uint8_t e[HISTORY_SONG_SIZE];
    uint64_t path_hash;
    uint32_t gcrc, s;
};

/* Every song in its order, SS's or take()'s with its names' offsets and
   tags_read()'s genres, songs_gone() for those the pass didn't see; the
   gone ones' aliases */
static bool songs_final(struct xs_sort *aliases)
{
    if (!read_from(&d->ss, 0) || !read_from(&d->upd, 1)
        || !read_from(&d->fao, 2) || !read_from(&d->tr, 3)
        || !read_from(&d->evo2, 4))
        return false;
    xs_seq_open(&d->fin, sizeof(struct fin_rec), buf[7], bsize);
    const struct ss_rec *o = xs_seq_get(&d->ss);
    const struct st_rec *u = xs_seq_get(&d->upd);
    const struct fa_rec *fa = xs_seq_get(&d->fao);
    const struct tr_rec *tr = xs_seq_get(&d->tr);
    const struct eva_rec *g2 = xs_seq_get(&d->evo2);
    d->counter_add = 0;
    for (uint32_t s = 0; s < d->songs; s++)
    {
        struct fin_rec f;
        memset(&f, 0, sizeof(f));
        f.s = s;
        while (o && o->s < s)
            o = xs_seq_get(&d->ss);
        while (u && u->s < s)
            u = xs_seq_get(&d->upd);
        uint8_t *w = f.e;
        if (u && u->s == s)
        {
            hb_put64(w + HB_S_ID, u->id);
            hb_put32(w + HB_S_LENGTH, u->len);
            hb_put16(w + HB_S_YEAR, u->year);
            hb_put16(w + HB_S_FLAGS, u->flags);
            for (int k = 0; k < 6; k++)
                hb_put32(w + HB_S_TITLE + k * 4,
                         (u->src[k] & EV_FLAG) ? 0 : (uint32_t)u->src[k]);
            f.path_hash = u->path_hash;
            f.gcrc = u->gcrc;
            d->counter_add += u->counter;
            d->changed |= u->changed;
            while (fa && fa->s < s)
                fa = xs_seq_get(&d->fao);
            while (fa && fa->s == s)
            {
                hb_put32(w + HB_S_TITLE + fa->f * 4, fa->off);
                fa = xs_seq_get(&d->fao);
            }
            while (tr && tr->s < s)
                tr = xs_seq_get(&d->tr);
            if (tr && tr->s == s && tr->ok)
            {
                uint32_t genre = 0;
                if (tr->key)
                {
                    while (g2 && g2->key < tr->key)
                        g2 = xs_seq_get(&d->evo2);
                    genre = g2 && g2->key == tr->key ? (uint32_t)g2->val : 0;
                }
                const uint16_t flags = hb_le16(w + HB_S_FLAGS)
                                       | HISTORY_SONG_ALL_GENRES;
                if (genre != hb_le32(w + HB_S_GENRE)
                    || flags != hb_le16(w + HB_S_FLAGS))
                {
                    hb_put32(w + HB_S_GENRE, genre);
                    hb_put16(w + HB_S_FLAGS, flags);
                    d->changed = true;
                }
            }
        }
        else if (o && o->s == s)
        {
            hb_put64(w + HB_S_ID, o->id);
            hb_put32(w + HB_S_LENGTH, o->len);
            hb_put16(w + HB_S_YEAR, o->year);
            hb_put16(w + HB_S_FLAGS, o->flags);
            for (int k = 0; k < 6; k++)
                hb_put32(w + HB_S_TITLE + k * 4, o->off[k]);
            f.path_hash = o->path_hash;
            f.gcrc = o->gcrc;
            /* songs_gone() */
            if (o->flags & HISTORY_SONG_ON_IPOD)
            {
                if (o->path_hash)
                {
                    struct bh_rec al = { o->path_hash, AL_GONE + s, s, 0 };
                    xs_sort_put(aliases, &al);
                }
                f.path_hash = 0;
                hb_put32(w + HB_S_PATH, 0);
                hb_put16(w + HB_S_FLAGS, o->flags & ~HISTORY_SONG_ON_IPOD);
                d->changed = true;
            }
        }
        else
            return fail();
        xs_seq_put(&d->fin, &f);
    }
    xs_seq_close(&d->upd);
    xs_seq_close(&d->fao);
    xs_seq_close(&d->tr);
    xs_seq_close(&d->evo2);
    if (d->songs > d->old_songs)
        d->changed = true;
    return (!xs_failed() && xs_seq_park(&d->fin)) || fail();
}

/* the aliases sorted, a hash once (the first kept), into d->al */
static bool aliases_final(struct xs_sort *aliases)
{
    if (!read_from(&d->aliases0, 0))
        return false;
    const struct bh_rec *a;
    while ((a = xs_seq_get(&d->aliases0)))
    {
        /* the file's own first, in its order */
        struct bh_rec w = { a->hash, a->time - (uint64_t)d->old_songs * 2,
                            a->s, 0 };
        xs_sort_put(aliases, &w);
    }
    xs_seq_close(&d->aliases0);
    if (!xs_sort_end(aliases))
        return fail();
    xs_seq_open(&d->al, sizeof(struct bh_rec), buf[1], bsize);
    d->n_aliases = 0;
    uint64_t last = 0;
    bool any = false;
    while ((a = xs_sort_get(aliases)))
    {
        if (any && a->hash == last)
            continue;
        any = true;
        last = a->hash;
        xs_seq_put(&d->al, a);
        d->n_aliases++;
    }
    xs_sort_close(aliases);
    return xs_seq_park(&d->al) || fail();
}

/* songs-names.dat's new names made whole, then songs.dat, as songs_save()
   writes them: not at all if nothing changed */
static bool songs_write(void)
{
    if (!d->changed && d->pool_used == d->names_on_disk
        && file_exists(HISTORY_SONGS_FILE))
    {
        d->songs_crc = d->old_crc;
        d->counter += d->counter_add;
        return names_end(true);
    }
    if (names_fd < 0 && !names_begin())
        return names_end(false);
    if (!names_end(true))
        return false;
    d->names_on_disk = d->pool_used;
    d->counter += d->counter_add;
    uint8_t head[32];
    memset(head, 0, sizeof(head));
    hb_put32(head, HISTORY_MAGIC('R','W','S','G'));
    hb_put16(head + 4, 1);
    hb_put16(head + 6, 32);
    hb_put32(head + 8, d->songs);
    hb_put32(head + 16, d->pool_used);
    hb_put32(head + 20, d->counter);
    hb_put32(head + 24, d->n_aliases);
    hb_put32(head + 28, d->created);
    uint32_t crc = crc_32(head + 16, 16, 0xffffffff);
    struct hb_file out;
    if (!read_from(&d->fin, 0) || !read_from(&d->al, 2))
        return false;
    hb_file_open(&out, HISTORY_SONGS_FILE, true, buf[3], bsize);
    hb_file_put(&out, head, 32);
    const struct fin_rec *f;
    while ((f = xs_seq_get(&d->fin)))
    {
        crc = crc_32(f->e, HISTORY_SONG_SIZE, crc);
        hb_file_put(&out, f->e, HISTORY_SONG_SIZE);
    }
    const struct bh_rec *a;
    while ((a = xs_seq_get(&d->al)))
    {
        uint8_t r[16];
        hb_put64(r, a->hash);
        hb_put32(r + 8, a->s);
        hb_put32(r + 12, 0);
        crc = crc_32(r, 16, crc);
        hb_file_put(&out, r, 16);
    }
    const bool gcrcs = read_from(&d->fin, 0);
    while (gcrcs && (f = xs_seq_get(&d->fin)))
    {
        uint8_t g[4];
        hb_put32(g, f->gcrc);
        crc = crc_32(g, 4, crc);
        hb_file_put(&out, g, 4);
    }
    hb_put32(head + 12, crc);
    hb_file_put_at(&out, 0, head, 32);
    /* closed whatever came, kept only whole */
    const bool whole = gcrcs && !xs_failed();
    if (!hb_file_close(&out, whole))
    {
        if (!whole)
            return fail();
        d->why = "disk full";
        return false;
    }
    d->songs_crc = crc;
    return true;
}

/** firstseen.dat and songs-index.dat **/

/* each song's first id (by_id after the pass): songs.dat's, then the new
   ones', by id */
static bool by_id_final(void)
{
    struct xs_sort ids;
    sort_open(&ids, sizeof(struct hd_id), cmp_ss_id, 0);
    if (!read_from(&d->fin, 1))
        return false;
    const struct fin_rec *f;
    while ((f = xs_seq_get(&d->fin)))
    {
        struct hd_id r = { hb_le64(f->e + HB_S_ID), f->s, f->s, 0 };
        xs_sort_put(&ids, &r);
    }
    return firsts_to(&ids, &d->byid, 2);
}

/* a candidate on its way to its row */
struct cw_rec
{
    uint64_t id, hash;
    uint32_t j, count, added, last, s, counted;
};

static int cmp_cw_id(const void *pa, const void *pb)
{
    const struct cw_rec *a = pa, *b = pb;
    if (a->id != b->id)
        return CMP(a->id, b->id);
    return CMP(a->j, b->j);
}

static int cmp_cw_s(const void *pa, const void *pb)
{
    const struct cw_rec *a = pa, *b = pb;
    if (a->s != b->s)
        return CMP(a->s, b->s);
    return CMP(a->j, b->j);
}

static int cmp_cw_hash(const void *pa, const void *pb)
{
    const struct cw_rec *a = pa, *b = pb;
    if (a->hash != b->hash)
        return CMP(a->hash, b->hash);
    return CMP(a->j, b->j);
}

static int cmp_cw_j(const void *pa, const void *pb)
{
    const struct cw_rec *a = pa, *b = pb;
    return CMP(a->j, b->j);
}

static int cmp_k_song(const void *pa, const void *pb)
{
    const struct hd_key *a = pa, *b = pb;
    if (a->song != b->song)
        return CMP(a->song, b->song);
    return CMP(a->key, b->key);
}

/* firstseen_add(): a row for each candidate, in the pass's order, the
   plays its database counted before the history logged them */
static bool firstseen_make(void)
{
    if (!d->cand.count)
        return true;
    /* each candidate's song, by its id */
    struct xs_sort by_id, by_s, by_hash, by_j, ksong;
    sort_open(&by_id, sizeof(struct cw_rec), cmp_cw_id, 0);
    if (!read_from(&d->cand, 1))
        return false;
    const struct cand_rec *c;
    while ((c = xs_seq_get(&d->cand)))
    {
        struct cw_rec w = { c->id, c->hash, c->j, c->count, c->added,
                            c->last, NO, 0 };
        xs_sort_put(&by_id, &w);
    }
    xs_seq_close(&d->cand);
    if (!xs_sort_end(&by_id) || !read_from(&d->byid, 1))
        return fail();
    sort_open(&by_s, sizeof(struct cw_rec), cmp_cw_s, 2);
    sort_open(&by_hash, sizeof(struct cw_rec), cmp_cw_hash, 3);
    const struct hd_id *b = xs_seq_get(&d->byid);
    const struct cw_rec *w;
    while ((w = xs_sort_get(&by_id)))
    {
        while (b && b->key < w->id)
            b = xs_seq_get(&d->byid);
        struct cw_rec x = *w;
        x.s = b && b->key == w->id ? (uint32_t)b->val : NO;
        xs_sort_put(x.s != NO ? &by_s : &by_hash, &x);
    }
    xs_sort_close(&by_id);
    /* by_song[]: the counted plays of the keys each song has */
    sort_open(&ksong, sizeof(struct hd_key), cmp_k_song, 0);
    if (!read_from(&d->res, 1))
        return false;
    const struct hd_key *k;
    while ((k = xs_seq_get(&d->res)))
        if (k->song != NO)
            xs_sort_put(&ksong, k);
    if (!xs_sort_end(&ksong) || !xs_sort_end(&by_s))
        return fail();
    sort_open(&by_j, sizeof(struct cw_rec), cmp_cw_j, 4);
    k = xs_sort_get(&ksong);
    /* the same song's keys for each of its candidates: summed once */
    uint32_t at_song = NO, at_sum = 0;
    while ((w = xs_sort_get(&by_s)))
    {
        while (k && k->song < w->s)
            k = xs_sort_get(&ksong);
        if (w->s != at_song)
        {
            at_song = w->s;
            at_sum = 0;
            while (k && k->song == w->s)
            {
                at_sum += k->counted;
                k = xs_sort_get(&ksong);
            }
        }
        struct cw_rec x = *w;
        x.counted = at_sum;
        xs_sort_put(&by_j, &x);
    }
    xs_sort_close(&ksong);
    xs_sort_close(&by_s);
    /* those without a song: their key's own */
    if (!xs_sort_end(&by_hash) || !read_from(&d->res, 1))
        return fail();
    k = xs_seq_get(&d->res);
    while ((w = xs_sort_get(&by_hash)))
    {
        while (k && k->key < w->hash)
            k = xs_seq_get(&d->res);
        struct cw_rec x = *w;
        x.counted = k && k->key == w->hash ? k->counted : 0;
        xs_sort_put(&by_j, &x);
    }
    xs_sort_close(&by_hash);
    if (!xs_sort_end(&by_j))
        return fail();
    /* appended after the last whole row, as firstseen_add() does */
    int fd = d->first_ok ? open(HISTORY_FIRST_FILE, O_RDWR) : -1;
    uint32_t rows = d->first_rows;
    if (fd < 0)
    {
        if (d->first_size)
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
            xs_sort_close(&by_j);
            d->why = "disk full";
            return false;
        }
        rows = 0;
    }
    const off_t at = 16 + (off_t)rows * 24;
    struct hb_file out = { .fd = fd, .ok = true, .buf = buf[5],
                           .cap = bsize / 24 * 24 };
    out.ok = ftruncate(fd, at) == 0 && lseek(fd, at, SEEK_SET) == at;
    while ((w = xs_sort_get(&by_j)))
    {
        uint8_t r[24];
        const uint32_t plays = w->count > w->counted ? w->count - w->counted
                                                     : 0;
        hb_put64(r, w->id);
        hb_put32(r + 8, d->now);
        hb_put32(r + 12, plays);
        hb_put32(r + 16, w->added > 946684800 ? w->added - 946684800 : 0);
        hb_put32(r + 20, w->last >= 0x40000000 && w->last > 946684800
                         ? w->last - 946684800 : 0);
        hb_file_put(&out, r, 24);
    }
    xs_sort_close(&by_j);
    bool ok = out.ok;
    if (ok && out.len && write(fd, out.buf, out.len) != (ssize_t)out.len)
        ok = false;
    if (!ok)
        ftruncate(fd, at);
    close(fd);
    if (!ok || xs_failed())
    {
        d->why = "disk full";
        return false;
    }
    /* read again, for the years: its rows, size and crc */
    rows_each(HISTORY_FIRST_FILE, 16, HISTORY_MAGIC('R','W','F','S'), 24,
              NULL, NULL, &d->first_size, &d->first_crc, &d->first_rows);
    return true;
}

/* songs-index.dat, if songs.dat changed since it was made (index_write()) */
struct ix_rec { uint64_t key; uint32_t s, order; };

static int cmp_ix(const void *pa, const void *pb)
{
    const struct ix_rec *a = pa, *b = pb;
    if (a->key != b->key)
        return CMP(a->key, b->key);
    if (a->order != b->order)
        return CMP(a->order, b->order);
    return CMP(a->s, b->s);
}

/* a cache's head and crc read through the window: false if it isn't
   whole */
static bool cache_file_ok(const char *name, uint32_t magic, uint16_t version,
                          uint16_t head_size, uint8_t *head)
{
    const int fd = open(name, O_RDONLY);
    if (fd < 0)
        return false;
    bool ok = read(fd, head, head_size) == head_size
              && hb_le32(head) == magic && hb_le16(head + 4) == version
              && hb_le16(head + 6) == head_size;
    uint32_t crc = crc_32(head + 16, head_size - 16, 0xffffffff);
    ssize_t got = 0;
    while (ok && (got = read(fd, buf[BUF_WIN], bsize)) > 0)
        crc = crc_32(buf[BUF_WIN], got, crc);
    close(fd);
    return ok && got == 0 && crc == hb_le32(head + 12);
}

static bool index_make(void)
{
    uint8_t head[32];
    if (cache_file_ok(HISTORY_INDEX_FILE, HISTORY_MAGIC('R','W','S','I'), 1,
                      32, head)
        && hb_le32(head + 20) == d->songs_crc)
        return true;
    struct xs_sort ids, hashes;
    sort_open(&ids, sizeof(struct ix_rec), cmp_ix, 0);
    sort_open(&hashes, sizeof(struct ix_rec), cmp_ix, 1);
    if (!read_from(&d->fin, 2) || !read_from(&d->al, 3))
        return false;
    const struct fin_rec *f;
    while ((f = xs_seq_get(&d->fin)))
    {
        struct ix_rec r = { hb_le64(f->e + HB_S_ID), f->s, 0 };
        xs_sort_put(&ids, &r);
        if (f->path_hash)
        {
            struct ix_rec h = { f->path_hash, f->s, 0 };
            xs_sort_put(&hashes, &h);
        }
    }
    const struct bh_rec *a;
    uint32_t i = 1;
    while ((a = xs_seq_get(&d->al)))
    {
        struct ix_rec h = { a->hash, a->s, i++ };
        xs_sort_put(&hashes, &h);
    }
    if (!xs_sort_end(&ids) || !xs_sort_end(&hashes))
        return fail();
    /* the hashes once: counted before the file is written */
    struct xs_seq once;
    xs_seq_open(&once, sizeof(struct ix_rec), buf[2], bsize);
    const struct ix_rec *r;
    uint64_t last = 0;
    bool any = false;
    uint32_t n_hashes = 0;
    while ((r = xs_sort_get(&hashes)))
    {
        if (any && r->key == last)
            continue;
        any = true;
        last = r->key;
        xs_seq_put(&once, r);
        n_hashes++;
    }
    xs_sort_close(&hashes);
    if (!xs_seq_park(&once) || !read_from(&once, 1))
        return fail();
    memset(head, 0, sizeof(head));
    hb_put32(head, HISTORY_MAGIC('R','W','S','I'));
    hb_put16(head + 4, 1);
    hb_put16(head + 6, 32);
    hb_put32(head + 8, d->songs);
    hb_put32(head + 16, n_hashes);
    hb_put32(head + 20, d->songs_crc);
    uint32_t crc = crc_32(head + 16, 16, 0xffffffff);
    struct hb_file out;
    hb_file_open(&out, HISTORY_INDEX_FILE, false, buf[3], bsize);
    hb_file_put(&out, head, 32);
    for (int part = 0; part < 2; part++)
    {
        while ((r = part ? xs_seq_get(&once) : xs_sort_get(&ids)))
        {
            uint8_t p[16];
            hb_put64(p, r->key);
            hb_put32(p + 8, r->s);
            hb_put32(p + 12, 0);
            crc = crc_32(p, 16, crc);
            hb_file_put(&out, p, 16);
        }
    }
    xs_sort_close(&ids);
    xs_seq_close(&once);
    hb_put32(head + 12, crc);
    hb_file_put_at(&out, 0, head, 32);
    return hb_file_close(&out, !xs_failed()) || fail();
}

/** genres.dat, each song's keys, ratios.dat **/

static int cmp_u32(const void *pa, const void *pb)
{
    const uint32_t a = *(const uint32_t *)pa, b = *(const uint32_t *)pb;
    return CMP(a, b);
}

/* the genre strings' names, read in their order */
static char **gname;

static void genre_name_got(const struct hd_name *r, const char *str,
                           size_t len, void *data)
{
    (void)data;
    char *p = hb_take(len + 1);
    if (p)
    {
        memcpy(p, str, len + 1);
        gname[r->s] = p;
    }
}

static const char *genre_name_of(uint32_t i, void *data)
{
    (void)data;
    return gname[i] ? gname[i] : "";
}

/* genres_make(): the table, the songs' genre strings each once (as few
   as the library has names of genres), genres.dat */
static bool genres_make(void)
{
    if (!hb_genre_table(&d->genres, &d->table_crc))
        return fail();
    struct xs_sort offs;
    sort_open(&offs, sizeof(uint32_t), cmp_u32, 0);
    if (!read_from(&d->fin, 1))
        return false;
    const struct fin_rec *f;
    while ((f = xs_seq_get(&d->fin)))
    {
        const uint32_t g = hb_le32(f->e + HB_S_GENRE);
        xs_sort_put(&offs, &g);
    }
    if (!xs_sort_end(&offs))
        return fail();
    struct xs_seq once;
    xs_seq_open(&once, sizeof(uint32_t), buf[2], bsize);
    const uint32_t *o;
    uint32_t n = 0, last = 0;
    while ((o = xs_sort_get(&offs)))
    {
        if (n && *o == last)
            continue;
        last = *o;
        n++;
        xs_seq_put(&once, o);
    }
    xs_sort_close(&offs);
    uint32_t *raw = hb_take((n + 1) * sizeof(uint32_t));
    gname = hb_take((n + 1) * sizeof(char *));
    if (!raw || !gname || !xs_seq_rewind(&once))
        return fail();
    struct xs_sort req;
    sort_open(&req, sizeof(struct hd_name), hd_cmp_name, 0);
    for (uint32_t i = 0; i < n; i++)
    {
        const uint32_t *v = xs_seq_get(&once);
        if (!v)
            break;
        raw[i] = *v;
        gname[i] = NULL;
        struct hd_name r = { raw[i], i, 0, 0 };
        xs_sort_put(&req, &r);
    }
    xs_seq_close(&once);
    if (!xs_sort_end(&req) || !hd_pool_walk(&req, genre_name_got, NULL))
        return fail();
    xs_sort_close(&req);
    d->gdata = hb_genres_file(&d->genres, raw, n, genre_name_of, NULL,
                              d->songs_crc, d->table_crc);
    if (!d->gdata)
    {
        d->why = hb_short ? "short of memory" : "disk full";
        return false;
    }
    d->n_gstr = n;
    /* the members' shown genres, for the years */
    const uint32_t n_values = hb_le32(d->gdata + 16);
    const uint32_t n_members = hb_le32(d->gdata + 20);
    const uint8_t *vals = d->gdata + 32 + (size_t)n * 12;
    const uint8_t *mem = vals + n_values * 4;
    d->genres.members = hb_take(n_members * sizeof(uint16_t) + 2);
    if (!d->genres.members)
        return fail();
    for (uint32_t i = 0; i < n_members; i++)
    {
        const uint16_t vi = hb_le16(mem + i * 2);
        d->genres.members[i] = vi < n_values ? hb_le16(vals + vi * 4)
                                             : GENRE_NO_SHOWN;
    }
    d->n_members = n_members;
    return true;
}

/* a genre string's row of genres.dat: its members, their count, flags */
void hd_song_genre(const struct hd *h, uint32_t off, uint16_t *first,
                   uint8_t *n, uint8_t *flags)
{
    const uint8_t *rows = h->gdata + 32;
    uint32_t lo = 0, hi = h->n_gstr;
    while (lo < hi)
    {
        const uint32_t mid = (lo + hi) / 2;
        if (hb_le32(rows + mid * 12) < off)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < h->n_gstr && hb_le32(rows + lo * 12) == off)
    {
        const uint8_t *r = rows + lo * 12;
        *first = hb_le16(r + 4);
        *n = r[6];
        *flags = r[7];
        if (*first + *n > h->n_members)
            *n = 0;
    }
    else
    {
        *first = 0;
        *n = 0;
        *flags = HISTORY_GENRE_NONE;
    }
}

/* each song's keys of its names, by (s, f): artist, title, album, album
   artist's (else the artist's), and whether each is named */
struct sk_rec { uint32_t s, f, key, named; };

static int cmp_sk(const void *pa, const void *pb)
{
    const struct sk_rec *a = pa, *b = pb;
    if (a->s != b->s)
        return CMP(a->s, b->s);
    return CMP(a->f, b->f);
}

static void key_got(const struct hd_name *r, const char *str, size_t len,
                    void *data)
{
    struct sk_rec k = { r->s, r->f, hb_key(str), len > 0 };
    xs_sort_put(data, &k);
}

/* SR: what the years and ratios.dat take of each song, in its order */
static bool sr_make(void)
{
    struct xs_sort req, keys;
    sort_open(&req, sizeof(struct hd_name), hd_cmp_name, 0);
    if (!read_from(&d->fin, 1))
        return false;
    const struct fin_rec *f;
    static const int fields[4] = { HB_S_ARTIST, HB_S_TITLE, HB_S_ALBUM,
                                   HB_S_ALBUM_ARTIST };
    while ((f = xs_seq_get(&d->fin)))
        for (uint32_t k = 0; k < 4; k++)
        {
            struct hd_name r = { hb_le32(f->e + fields[k]), f->s, k, 0 };
            xs_sort_put(&req, &r);
        }
    sort_open(&keys, sizeof(struct sk_rec), cmp_sk, 2);
    if (!xs_sort_end(&req) || !hd_pool_walk(&req, key_got, &keys))
        return fail();
    xs_sort_close(&req);
    if (!xs_sort_end(&keys) || !read_from(&d->fin, 1))
        return fail();
    xs_seq_open(&d->sr, sizeof(struct hd_song), buf[3], bsize);
    while ((f = xs_seq_get(&d->fin)))
    {
        struct hd_song x;
        memset(&x, 0, sizeof(x));
        x.s = f->s;
        x.len = hb_le32(f->e + HB_S_LENGTH);
        x.flags = hb_le16(f->e + HB_S_FLAGS);
        x.year = hb_le16(f->e + HB_S_YEAR);
        x.id = hb_le64(f->e + HB_S_ID);
        x.genre = hb_le32(f->e + HB_S_GENRE);
        for (int k = 0; k < 6; k++)
            x.off[k] = hb_le32(f->e + HB_S_TITLE + k * 4);
        hd_song_genre(d, x.genre, &x.gfirst, &x.gn, &x.gflags);
        struct sk_rec v[4];
        for (int k = 0; k < 4; k++)
        {
            const struct sk_rec *r = xs_sort_get(&keys);
            if (!r || r->s != f->s)
                return fail();
            v[k] = *r;
        }
        x.k_artist = v[0].key;
        x.k_title = v[1].key;
        x.k_album = v[2].key;
        x.k_aa = v[3].named ? v[3].key : v[0].key;
        x.named = (v[0].named ? HD_NAMED_ARTIST : 0)
                  | (v[1].named ? HD_NAMED_TITLE : 0)
                  | (v[2].named ? HD_NAMED_ALBUM : 0);
        x.ratio = 0;
        xs_seq_put(&d->sr, &x);
    }
    xs_sort_close(&keys);
    return (!xs_failed() && xs_seq_park(&d->sr)) || fail();
}

/* a counted play logged: its key and seconds heard, then its song */
struct lp_rec { uint64_t key; uint32_t s, heard; };

static int cmp_lp_key(const void *pa, const void *pb)
{
    const struct lp_rec *a = pa, *b = pb;
    return CMP(a->key, b->key);
}

static int cmp_lp_s(const void *pa, const void *pb)
{
    const struct lp_rec *a = pa, *b = pb;
    return CMP(a->s, b->s);
}

static void logged_put(const uint8_t *r, void *data)
{
    if (!(r[14] & HISTORY_COUNTED))
        return;
    struct lp_rec p = { hb_le64(r), NO, hb_le16(r + 12) };
    xs_sort_put(data, &p);
}

static bool music_of(const struct hd_song *x)
{
    return x->len && !(x->flags & HISTORY_SONG_NOT_MUSIC)
           && !(x->gflags & HISTORY_GENRE_NOT_MUSIC);
}

static uint32_t artist_at(const uint32_t *keys, uint32_t n, uint32_t key)
{
    uint32_t lo = 0, hi = n;
    while (lo < hi)
    {
        const uint32_t mid = (lo + hi) / 2;
        if (keys[mid] < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

static off_t file_size_of(const char *name)
{
    const int fd = open(name, O_RDONLY);
    const off_t size = fd >= 0 ? ffilesize(fd) : -1;
    if (fd >= 0)
        close(fd);
    return size;
}

/* ratios.dat made again from the sums (hs: each song's heard, length,
   number and artist) */
static bool ratios_write(int year, uint32_t logged, uint64_t H, uint64_t D,
                         const uint64_t *h_a, struct xs_seq *hs)
{
    const bool learn = logged >= RATIO_PLAYS_MIN;
    const uint32_t g = learn && D ? (uint32_t)MIN(H * 65536 / D,
                                                  0xffffffffull)
                                  : RATIO_GLOBAL_START;
    const uint32_t g15 = MIN(g / 2, 65535u);
    uint32_t songs = 0, artists = 0;
    for (uint32_t a = 0; a < d->n_art_keys; a++)
    {
        d->art_ratio[a] = h_a[a * 2 + 1] && learn
            ? MIN((h_a[a * 2] * 32768 + (uint64_t)RATIO_K_ARTIST * g15)
                  / (h_a[a * 2 + 1] + RATIO_K_ARTIST), 65535u)
            : g15;
        artists += learn && h_a[a * 2 + 1] != 0;
    }
    if (learn)
        songs = hs->count;
    uint8_t head[RATIO_HEAD];
    memset(head, 0, sizeof(head));
    hb_put32(head + 16, artists);
    hb_put32(head + 20, g);
    hb_put32(head + 24, logged);
    hb_put32(head + 28, year);
    /* Last.fm's, as of none: the start */
    hb_put32(head + 32, MIN((uint64_t)RATIO_K_LASTFM * RATIO_GLOBAL_START
                            / RATIO_K_LASTFM, 0xffffffffull));
    hb_put32(head + 36, 0);
    uint32_t crc = crc_32(head + 16, RATIO_HEAD - 16, 0xffffffff);
    struct hb_file out;
    hb_file_open(&out, HISTORY_RATIOS_FILE, false, buf[4], bsize);
    hb_file_put(&out, head, RATIO_HEAD);
    if (learn)
    {
        if (!read_from(hs, 3))
            return false;
        const uint64_t *r;
        while ((r = xs_seq_get(hs)))
        {
            const uint32_t a = r[2] >> 32;
            const uint32_t q = MIN((r[0] * 32768
                                    + (uint64_t)RATIO_K_SONG * d->art_ratio[a])
                                   / (r[1] + RATIO_K_SONG), 65535u);
            uint8_t p[8];
            hb_put32(p, (uint32_t)r[2]);
            hb_put16(p + 4, q);
            hb_put16(p + 6, 0);
            crc = crc_32(p, 8, crc);
            hb_file_put(&out, p, 8);
        }
        for (uint32_t a = 0; a < d->n_art_keys; a++)
        {
            if (!h_a[a * 2 + 1])
                continue;
            uint8_t p[8];
            hb_put32(p, d->art_keys[a]);
            hb_put16(p + 4, d->art_ratio[a]);
            hb_put16(p + 6, 0);
            crc = crc_32(p, 8, crc);
            hb_file_put(&out, p, 8);
        }
    }
    hb_put32(head, HISTORY_MAGIC('R','W','R','A'));
    hb_put16(head + 4, 2);
    hb_put16(head + 6, RATIO_HEAD);
    hb_put32(head + 8, songs);
    hb_put32(head + 12, crc);
    hb_file_put_at(&out, 0, head, RATIO_HEAD);
    if (!hb_file_close(&out, !xs_failed()))
    {
        d->why = "disk full";
        return false;
    }
    return true;
}

/* each song's ratio as ratios.dat has it: its own, else its artist's, else
   the whole's; SR given them */
static bool ratios_apply(struct xs_seq *hs)
{
    xs_seq_close(hs);
    uint8_t head[RATIO_HEAD];
    const int fd = open(HISTORY_RATIOS_FILE, O_RDONLY);
    if (fd < 0 || read(fd, head, RATIO_HEAD) != RATIO_HEAD)
    {
        if (fd >= 0)
            close(fd);
        return fail();
    }
    const uint32_t songs = hb_le32(head + 8), artists = hb_le32(head + 16);
    const uint16_t g15 = MIN(hb_le32(head + 20) / 2, 65535u);
    d->ratios_stamp = hb_le32(head + 12);
    /* the artists', after the songs': few */
    uint8_t *arows = hb_take((size_t)artists * 8 + 8);
    bool ok = arows
              && lseek(fd, RATIO_HEAD + (off_t)songs * 8, SEEK_SET)
                 == RATIO_HEAD + (off_t)songs * 8
              && read(fd, arows, (size_t)artists * 8)
                 == (ssize_t)((size_t)artists * 8)
              && lseek(fd, RATIO_HEAD, SEEK_SET) == RATIO_HEAD;
    if (!ok || !read_from(&d->sr, 0))
    {
        close(fd);
        return fail();
    }
    struct xs_seq out;
    xs_seq_open(&out, sizeof(struct hd_song), buf[1], bsize);
    uint8_t *rows = buf[BUF_WIN];
    const uint32_t piece = bsize / 8;
    uint32_t have = 0, at = 0, read_rows = 0;
    const struct hd_song *x;
    while ((x = xs_seq_get(&d->sr)))
    {
        struct hd_song w = *x;
        uint32_t lo = 0, hi = artists;
        while (lo < hi)
        {
            const uint32_t mid = (lo + hi) / 2;
            if (hb_le32(arows + mid * 8) < x->k_artist)
                lo = mid + 1;
            else
                hi = mid;
        }
        w.ratio = lo < artists && hb_le32(arows + lo * 8) == x->k_artist
                  ? hb_le16(arows + lo * 8 + 4) : g15;
        /* the songs' rows in order: of this song, its own */
        for (;;)
        {
            if (at == have && read_rows < songs)
            {
                const uint32_t n = MIN(piece, songs - read_rows);
                if (read(fd, rows, n * 8) != (ssize_t)(n * 8))
                {
                    ok = false;
                    break;
                }
                read_rows += n;
                have = n;
                at = 0;
            }
            if (at == have || hb_le32(rows + at * 8) > x->s)
                break;
            if (hb_le32(rows + at * 8) == x->s)
                w.ratio = hb_le16(rows + at * 8 + 4);
            at++;
        }
        xs_seq_put(&out, &w);
    }
    close(fd);
    xs_seq_close(&d->sr);
    d->sr = out;
    return (ok && xs_seq_park(&d->sr)) || fail();
}

/* ratios_make() without Last.fm: the logged plays' heard to length, of
   each song, artist and the whole; each song's ratio into SR */
static bool ratios_make(int year)
{
    /* the plays, each its song */
    struct xs_sort by_key, by_s, akeys;
    sort_open(&by_key, sizeof(struct lp_rec), cmp_lp_key, 0);
    for (int y = 0; y < HB_YEARS_MAX; y++)
        if (d->plays_have[y])
            plays_each(y, logged_put, &by_key);
    if (!xs_sort_end(&by_key) || !read_from(&d->res, 1))
        return fail();
    sort_open(&by_s, sizeof(struct lp_rec), cmp_lp_s, 2);
    const struct hd_key *k = xs_seq_get(&d->res);
    const struct lp_rec *p;
    while ((p = xs_sort_get(&by_key)))
    {
        while (k && k->key < p->key)
            k = xs_seq_get(&d->res);
        if (!k || k->key != p->key || k->song == NO)
            continue;
        struct lp_rec w = *p;
        w.s = k->song;
        xs_sort_put(&by_s, &w);
    }
    xs_sort_close(&by_key);
    /* the artists' keys, each once: as many as the library has artists */
    sort_open(&akeys, sizeof(uint32_t), cmp_u32, 0);
    if (!read_from(&d->sr, 1))
        return false;
    const struct hd_song *x;
    while ((x = xs_seq_get(&d->sr)))
        xs_sort_put(&akeys, &x->k_artist);
    if (!xs_sort_end(&akeys))
        return fail();
    uint32_t n_art = 0;
    {
        struct xs_seq once;
        xs_seq_open(&once, sizeof(uint32_t), buf[3], bsize);
        const uint32_t *a;
        uint32_t last = 0;
        while ((a = xs_sort_get(&akeys)))
        {
            if (n_art && *a == last)
                continue;
            last = *a;
            n_art++;
            xs_seq_put(&once, a);
        }
        xs_sort_close(&akeys);
        d->art_keys = hb_take((n_art + 1) * sizeof(uint32_t));
        if (!d->art_keys || !xs_seq_rewind(&once))
            return fail();
        for (uint32_t i = 0; i < n_art; i++)
        {
            const uint32_t *v = xs_seq_get(&once);
            if (!v)
                break;
            d->art_keys[i] = *v;
        }
        xs_seq_close(&once);
    }
    d->n_art_keys = n_art;
    uint64_t *h_a = hb_take((n_art + 1) * 16);
    d->art_ratio = hb_take((n_art + 1) * sizeof(uint16_t));
    if (!h_a || !d->art_ratio || !xs_sort_end(&by_s) || !read_from(&d->sr, 1))
        return fail();
    memset(h_a, 0, (n_art + 1) * 16);
    /* each song's sums, in its order, the artists' and the whole's */
    struct xs_seq hs;
    xs_seq_open(&hs, 3 * sizeof(uint64_t), buf[3], bsize);
    uint64_t H = 0, D = 0;
    uint32_t logged = 0;
    p = xs_sort_get(&by_s);
    while ((x = xs_seq_get(&d->sr)))
    {
        uint64_t heard = 0, length = 0;
        bool any = false;
        while (p && p->s < x->s)
            p = xs_sort_get(&by_s);
        for (; p && p->s == x->s; p = xs_sort_get(&by_s))
        {
            if (!music_of(x))
                continue;
            logged++;
            heard += (uint64_t)p->heard * 1000;
            length += x->len;
            any = true;
        }
        if (!any)
            continue;
        const uint32_t a = artist_at(d->art_keys, n_art, x->k_artist);
        h_a[a * 2] += heard;
        h_a[a * 2 + 1] += length;
        H += heard;
        D += length;
        uint64_t r[3] = { heard, length, x->s | (uint64_t)a << 32 };
        xs_seq_put(&hs, r);
    }
    xs_sort_close(&by_s);
    if (!xs_seq_park(&hs))
        return fail();
    uint8_t old[RATIO_HEAD];
    const bool valid = cache_file_ok(HISTORY_RATIOS_FILE,
                                     HISTORY_MAGIC('R','W','R','A'), 2,
                                     RATIO_HEAD, old)
                       && file_size_of(HISTORY_RATIOS_FILE)
                          == RATIO_HEAD + ((off_t)hb_le32(old + 8)
                                           + (off_t)hb_le32(old + 16)) * 8;
    const uint32_t learned = valid ? hb_le32(old + 24) : 0;
    const bool due = !valid || hb_le32(old + 28) != (uint32_t)year
                     || (logged > learned
                         && (uint64_t)logged * 10 >= (uint64_t)learned * 11);
    if (due && !ratios_write(year, logged, H, D, h_a, &hs))
        return false;
    return ratios_apply(&hs);
}

/** For the years **/

bool hd_plays_each(int y, void (*fn)(const uint8_t *r, void *data),
                   void *data)
{
    return plays_each(y, fn, data);
}

bool hd_rows_each(const char *name, size_t head, uint32_t magic, size_t row,
                  void (*fn)(const uint8_t *r, uint32_t i, void *data),
                  void *data)
{
    uint32_t size, crc;
    return rows_each(name, head, magic, row, fn, data, &size, &crc, NULL);
}

/** The build **/

static struct xs_seq *streams(int i)
{
    struct xs_seq *const all[] = {
        &d->keys, &d->ids, &d->firsts, &d->macs, &d->gcrc, &d->aliases0,
        &d->ss, &d->byid0, &d->bh0, &d->byhash0, &d->p1, &d->pb, &d->dec,
        &d->p2, &d->ns, &d->cand, &d->upd, &d->fao, &d->tr, &d->evo2,
        &d->byhash, &d->res, &d->fin, &d->al, &d->byid, &d->sr
    };
    return i < (int)ARRAYLEN(all) ? all[i] : NULL;
}

/* the buffers: half the build's memory at most, the rest for the tables
   of artists and genres; a test's cap makes the sorts merge */
static bool bufs_take(void)
{
    size_t each = hb_free() / 2 / HD_BUFS;
    if (d->buf_size && each > d->buf_size)
        each = d->buf_size;
    each = MIN(each, HD_BUF_MAX) & ~(size_t)4095;
    if (each < HD_BUF_MIN)
        return false;
    for (int i = 0; i < HD_BUFS; i++)
        if (!(buf[i] = d->buf[i] = hb_take(each)))
            return false;
    bsize = d->bsize = each;
    return true;
}

/* a step that failed named, for health.log; none begun once the build is
   stopped, as safe as a cut there */
#define STEP(x) \
    do { if (stopped() || !(x)) { d->step = #x; return fail(); } } while (0)

bool hd_build(struct hd *h, int year)
{
    d = h;
    xs_begin(h->stop);
    struct xs_seq *q;
    for (int i = 0; (q = streams(i)); i++)
        xs_seq_open(q, 1, NULL, 0);
    xs_blob_open(&d->names, NULL, 0);
    names_fd = -1;
    if (!bufs_take())
    {
        hb_short = true;
        return false;
    }
    songs_check();
    STEP(keys_make());
    STEP(sources_make());
    STEP(songs_read());
    STEP(keys_first());
    STEP(pass_first());
    d->want = hb_take(d->n_entries / 8 + 1);
    if (!d->want)
    {
        hb_short = true;
        return false;
    }
    memset(d->want, 0, d->n_entries / 8 + 1);
    STEP(decide());
    STEP(pass_second());
    STEP(zip_pass());
    STEP(names_make());
    struct xs_sort aliases;
    STEP(by_hash_make(&aliases));
    STEP(songs_final(&aliases));
    STEP(aliases_final(&aliases));
    STEP(songs_write());
    STEP(keys_final());
    STEP(by_id_final());
    STEP(firstseen_make());
    STEP(index_make());
    STEP(genres_make());
    STEP(sr_make());
    STEP(ratios_make(year ? year : d->last_year));
    /* what the years read */
    for (int i = 0; (q = streams(i)); i++)
        if (q != &d->res && q != &d->byid && q != &d->sr)
            xs_seq_close(q);
    xs_blob_close(&d->names);
    return !stopped() || fail();
}

void hd_end(struct hd *h)
{
    (void)h;
    if (names_fd >= 0)
        names_end(false);
    xs_clean();
}

#endif /* HAVE_LISTENING_HISTORY */
