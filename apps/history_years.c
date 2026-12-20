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
/* The years of Listening History's report and All Time, from the plays and
   the estimates, as history_cache.h has them. The rules, each in one place:
   - a play: a record of the plays file, and a CUT one with the next record
     of its key if that is CONTINUED (year_records()); its seconds count
     whether it was counted or skipped, its play only if counted;
   - its time: its start, if in the year; else the dated record before it,
     else the one after, else none: it then counts in the totals and tops
     but in no bar (year_records());
   - Last.fm's plays the history doesn't have (history_build.c): counted,
     at their time, among the year's records after those of the same time;
     seconds = length x Last.fm's ratio (year_records());
   - estimates: the Mac's plays at the year of their sync (mac_year()), and
     the plays a song had before the history knew it, spread from its date
     added to its last play, half of them in the first 30 days
     (first_milli()); seconds = plays x length x the ratio (est_seconds());
   - songs, podcasts and books left out (music[]);
   - songs Finder added again count as one where artist, title and album
     match and the lengths are within 2 s (group());
   - order: songs by plays then seconds, artists and albums by seconds;
   - genres: each song's seconds in equal shares among its genres, a song
     without its own taking its artist's top genre of the scope (genre
     rows; GENRE_ROW_PERMILLE).
   A year's stamp holds everything it is made of (year_stamp()), and the
   year before's: All Time holds every year's. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "crc32.h"
#include "itunesdb.h"
#include "health_log.h"
#include "genres.h"
#include "history_build.h"
#include "history_cache.h"
#include "history_int.h"

#ifdef HAVE_LISTENING_HISTORY

/* of the making: another makes every cache again */
#define HB_VERSION            1
/* open point 17: a genre under this many thousandths of the minutes goes
   into its family's row, and a family row under it into Other */
#define GENRE_ROW_PERMILLE    10
/* open point 16: songs added again count as one within this (ms) */
#define SAME_SONG_MS          2000
/* On Repeat: the days before the last play; Forgotten Favourites: plays
   at least, and the days since */
#define ON_REPEAT_DAYS        30
#define FORGOTTEN_PLAYS       5
#define FORGOTTEN_DAYS        180
#define FIRST_DAYS            30      /* half of the estimates in these */
#define MILESTONES_MAX        50
#define NO_INDEX              0xffffffffu
#define COLOUR_UNKNOWN        0xffffffffu

static struct hb_input *in;
static const struct hb_songs *songs;
static const struct hb_genres *gen;
static uint32_t n_songs;

/* each song's, once */
static uint8_t *music;
static uint32_t *art_of, *alb_of, *k_artist, *k_title, *k_album;
/* artists by key, albums by keys */
static uint32_t n_art, n_alb;
static uint32_t *art_key;
static uint64_t *alb_key;
static uint32_t n_shown;
/* across the years */
static int n_years;
static uint16_t *song_first, *art_first, *art_top10;
static uint8_t *art_top100, *gen_big;
static uint32_t *art_sec_y, *gen_sec_y;
static struct year_sum
{
    uint32_t sec, est, plays, est_milli, first, last;
    uint16_t flags;
    bool data;
    uint32_t top_artist_song;   /* the song its name is taken from */
} *ysum;
static uint32_t last_dated;
/* all time, each song's */
static uint32_t *t_sec, *t_cnt, *t_milli, *t_est, *t_last;
/* the fixed arrays below are the phase's memory too, taken by hb_years():
   T_BARS each */
static uint32_t *t_bar_sec, *t_bar_cnt;
static struct milestone
{
    uint8_t kind;
    uint32_t time, song, value;
} *ms;                                  /* MILESTONES_MAX */
static int n_ms;
static uint64_t cum_plays, cum_secs;
static bool first_play_seen;

/* the scope's: a year, or All Time */
static uint32_t *a_sec, *a_cnt, *a_milli, *a_est, *a_first, *a_last;
static uint32_t *leader;
static uint32_t *touched;           /* the songs of the scope, by index */
static uint32_t n_touched;
static uint32_t *as_sec, *as_milli; /* artists' */
static uint32_t *al_sec, *al_milli; /* albums' */
static uint32_t *as_name, *al_name; /* the song each takes its name from */
static uint32_t *g_sec;             /* each shown genre's seconds */
static uint32_t *art_genre;         /* each artist's top genre, or none */
static uint32_t *ranked;            /* the leaders, in order */
static uint32_t n_ranked;
static uint32_t *art_ranked, *alb_ranked;
static uint32_t n_art_ranked, n_alb_ranked;
static uint32_t *art_cover, *alb_cover;
static uint32_t *bar_sec, *bar_cnt;    /* BARS each */
#define BAR_MONTH 0
#define BAR_HOUR  12
#define BAR_WDAY  36
#define BAR_DAY   43
#define T_BARS    BAR_DAY               /* months, hours, weekdays */
#define BARS      (BAR_DAY + 366)       /* and days */

/* The song numbers the files hold: a song's own here, or, as a build on
   the disk lays out the songs of a scope's lists (hd_years()), each one's
   in songs.dat */
static const uint32_t *gsong;

static uint32_t gs(uint32_t s)
{
    return gsong && s < n_songs ? gsong[s] : s;
}

/* that build's lists, which the writers take from it */
struct hy_disk;
static struct hy_disk *disk;
static void disk_time_list(int what, int which, uint32_t *list, uint32_t *n);
static uint32_t disk_genre_group(uint32_t g, bool albums, uint32_t *list);

/* a year's plays, merged and dated: music only */
static uint32_t *rec_song, *rec_t, *rec_heard;
static uint8_t *rec_cnt;
static uint32_t n_rec;

/* sorts with a comparison of the build's tables: qsort() through these */
static int cmp_u32(const void *a, const void *b)
{
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static int cmp_u64(const void *a, const void *b)
{
    const uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}

static uint32_t find_u32(const uint32_t *a, uint32_t n, uint32_t v)
{
    uint32_t lo = 0, hi = n;
    while (lo < hi)
    {
        const uint32_t mid = (lo + hi) / 2;
        if (a[mid] < v)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < n && a[lo] == v ? lo : NO_INDEX;
}

static uint32_t find_u64(const uint64_t *a, uint32_t n, uint64_t v)
{
    uint32_t lo = 0, hi = n;
    while (lo < hi)
    {
        const uint32_t mid = (lo + hi) / 2;
        if (a[mid] < v)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < n && a[lo] == v ? lo : NO_INDEX;
}

static const char *song_str(uint32_t s, int field)
{
    return hb_name(songs, hb_le32(hb_song(songs, s) + field));
}

static const char *album_artist_str(uint32_t s)
{
    const char *aa = song_str(s, HB_S_ALBUM_ARTIST);
    return *aa ? aa : song_str(s, HB_S_ARTIST);
}

static uint32_t song_len(uint32_t s)
{
    return hb_le32(hb_song(songs, s) + HB_S_LENGTH);
}

/* The year of a sync's Mac plays (open point 12): the sync's own */
static int mac_year(const uint8_t *row)
{
    const uint32_t to = hb_le32(row + 12), from = hb_le32(row + 8);
    const uint32_t t = to ? to : from;
    return t ? hb_year_of(t) : 0;
}

static uint32_t overlap(uint32_t a, uint32_t b, uint32_t y0, uint32_t y1)
{
    const uint32_t lo = MAX(a, y0), hi = MIN(b, y1);
    return hi >= lo ? hi - lo + 1 : 0;
}

/* its plays in thousandths that fall in the year: half in its first
   FIRST_DAYS days and half across all of them, or all across them if
   fewer */
static uint32_t first_milli(const uint8_t *row, int year)
{
    uint32_t d0, d1;
    const uint32_t plays = hb_le32(row + 12);
    if (!plays || !hb_first_days(row, &d0, &d1))
        return 0;
    const uint64_t total = (uint64_t)plays * 1000;
    const uint32_t n = d1 - d0 + 1;
    const uint32_t y0 = hb_days_before_year(year);
    const uint32_t y1 = hb_days_before_year(year + 1) - 1;
    if (n >= FIRST_DAYS)
    {
        const uint64_t first = total / 2, rest = total - first;
        return first * overlap(d0, d0 + FIRST_DAYS - 1, y0, y1) / FIRST_DAYS
               + rest * overlap(d0, d1, y0, y1) / n;
    }
    return total * overlap(d0, d1, y0, y1) / n;
}

static uint32_t est_seconds(uint32_t s, uint32_t milli)
{
    const uint32_t len = song_len(s) ? song_len(s) : HB_UNKNOWN_LENGTH;
    return (uint64_t)milli * len / 1000 * in->ratio[s] / 32768000u;
}

/* firstseen rows: the first of each id, with a song */
static uint8_t *first_use;

static uint32_t first_song(uint32_t i)
{
    if (!first_use[i])
        return NO_INDEX;
    return in->song_of_id(hb_le64(in->first + i * 24));
}

/* The plays file's records of a year, merged and dated, into rec_*: the
   music's. Every record dates its neighbours, music or not. */
/* Last.fm's plays of the year, music only, into rec_* from lf_at on */
static uint32_t lf_at, lf_n, lf_max;

static void lf_rec(uint32_t t, uint32_t s, void *data)
{
    (void)data;
    if (s >= n_songs || !music[s] || lf_n >= lf_max)
        return;
    const uint32_t len = song_len(s) ? song_len(s) : HB_UNKNOWN_LENGTH;
    const uint32_t i = lf_at + lf_n++;
    rec_song[i] = s;
    rec_t[i] = t;
    rec_heard[i] = (uint64_t)len * in->lastfm_ratio / 32768000u;
    rec_cnt[i] = 1;
}

static bool year_records(int year, bool milestones)
{
    n_rec = 0;
    const int yi = year - 2000;
    const uint8_t *data = yi >= 0 && yi < HB_YEARS_MAX ? in->plays[yi] : NULL;
    const uint32_t nl = yi >= 0 && yi < HB_YEARS_MAX && in->lastfm_plays
                        ? in->lastfm_plays[yi] : 0;
    if (!data || in->plays_size[yi] < HB_PLAYS_HEAD
        || hb_le32(data) != HISTORY_MAGIC('R','W','H','P'))
        data = NULL;
    if (!data && !nl)
        return true;
    const uint32_t n = data ? (in->plays_size[yi] - HB_PLAYS_HEAD) / HB_RECORD
                            : 0;
    const uint8_t *r0 = data ? data + HB_PLAYS_HEAD : NULL;
    uint8_t *gone = hb_take(n + 1);
    uint32_t *m_key = hb_take((n + 1) * sizeof(uint32_t)); /* record index */
    uint32_t *m_start = hb_take((n + 1) * sizeof(uint32_t));
    uint32_t *m_heard = hb_take((n + 1) * sizeof(uint32_t));
    uint8_t *m_flags = hb_take(n + 1);
    /* and room for Last.fm's twice: read in after the merged ones' room */
    rec_song = hb_take((n + nl * 2 + 1) * sizeof(uint32_t));
    rec_t = hb_take((n + nl * 2 + 1) * sizeof(uint32_t));
    rec_heard = hb_take((n + nl * 2 + 1) * sizeof(uint32_t));
    rec_cnt = hb_take(n + nl * 2 + 1);
    if (!gone || !m_key || !m_start || !m_heard || !m_flags || !rec_song
        || !rec_t || !rec_heard || !rec_cnt)
        return false;
    memset(gone, 0, n + 1);
    uint32_t m = 0;
    for (uint32_t i = 0; i < n; i++)
    {
        if (gone[i])
            continue;
        const uint8_t *r = r0 + i * HB_RECORD;
        const uint64_t key = hb_le64(r);
        uint32_t start = hb_le32(r + 8), heard = hb_le16(r + 12);
        uint8_t flags = r[14];
        uint32_t from = i;
        while (flags & HISTORY_CUT)
        {
            uint32_t j = from + 1;
            while (j < n && (gone[j] || hb_le64(r0 + j * HB_RECORD) != key))
                j++;
            if (j >= n || !(r0[j * HB_RECORD + 14] & HISTORY_CONTINUED))
                break;
            const uint8_t *q = r0 + j * HB_RECORD;
            heard += hb_le16(q + 12);
            flags = (flags | q[14]) & ~HISTORY_CUT;
            flags |= q[14] & HISTORY_CUT;
            if (!start)
                start = hb_le32(q + 8);
            gone[j] = 1;
            from = j;
        }
        m_key[m] = i;
        m_start[m] = start && hb_year_of(start) == year ? start : 0;
        m_heard[m] = heard;
        m_flags[m] = flags;
        m++;
    }
    /* undated: the dated one before, else after */
    uint32_t prev = 0;
    for (uint32_t i = 0; i < m; i++)
    {
        if (m_start[i])
            prev = m_start[i];
        else
            rec_t[i] = prev;
    }
    uint32_t next = 0;
    for (uint32_t i = m; i-- > 0;)
    {
        if (m_start[i])
        {
            next = m_start[i];
            rec_t[i] = next;
        }
        else if (!rec_t[i])
            rec_t[i] = next;
    }
    /* the music's */
    for (uint32_t i = 0; i < m; i++)
    {
        const uint32_t s = in->resolve(hb_le64(r0 + m_key[i] * HB_RECORD));
        if (s != HB_NO_SONG && !music[s])
            continue;
        rec_song[n_rec] = s;
        rec_t[n_rec] = rec_t[i];
        rec_heard[n_rec] = m_heard[i];
        rec_cnt[n_rec] = (m_flags[i] & HISTORY_COUNTED) ? 1 : 0;
        n_rec++;
    }
    /* Last.fm's, by time, past the room of both (n_rec <= n, lf_n <= nl),
       then the two merged from the end: of the same time, the history's
       first */
    if (nl)
    {
        lf_at = n + nl;
        lf_n = 0;
        lf_max = nl;
        if (!in->lastfm_each(year, lf_rec, NULL))
            return false;
        uint32_t i = n_rec, j = lf_n, w = n_rec + lf_n;
        while (j)
        {
            const uint32_t l = lf_at + j - 1;
            if (i && rec_t[i - 1] > rec_t[l])
            {
                i--;
                w--;
                rec_song[w] = rec_song[i];
                rec_t[w] = rec_t[i];
                rec_heard[w] = rec_heard[i];
                rec_cnt[w] = rec_cnt[i];
            }
            else
            {
                j--;
                w--;
                rec_song[w] = rec_song[l];
                rec_t[w] = rec_t[l];
                rec_heard[w] = rec_heard[l];
                rec_cnt[w] = rec_cnt[l];
            }
        }
        n_rec += lf_n;
    }
    if (!milestones)
        return true;
    /* the milestones, as the plays go */
    static const uint32_t plays_at[] = { 100, 250, 500, 1000 };
    static const uint32_t minutes_at[] = { 10000, 50000, 100000 };
    for (uint32_t i = 0; i < n_rec; i++)
    {
        const uint32_t t = rec_t[i];
        if (t && !first_play_seen)
        {
            first_play_seen = true;
            if (n_ms < MILESTONES_MAX)
                ms[n_ms++] = (struct milestone){ HISTORY_MS_FIRST, t,
                                                 rec_song[i], 0 };
        }
        const uint64_t was_plays = cum_plays, was_secs = cum_secs;
        cum_plays += rec_cnt[i];
        cum_secs += rec_heard[i];
        for (size_t k = 0; k < ARRAYLEN(plays_at); k++)
            if (was_plays < plays_at[k] && cum_plays >= plays_at[k] && t
                && n_ms < MILESTONES_MAX)
                ms[n_ms++] = (struct milestone){ HISTORY_MS_PLAYS + k, t,
                                                 rec_song[i], plays_at[k] };
        for (size_t k = 0; k < ARRAYLEN(minutes_at); k++)
            if (was_secs < minutes_at[k] * 60ull
                && cum_secs >= minutes_at[k] * 60ull && t
                && n_ms < MILESTONES_MAX)
                ms[n_ms++] = (struct milestone){ HISTORY_MS_MINUTES + k, t,
                                                 rec_song[i], minutes_at[k] };
    }
    return true;
}

/* A year's stamp: every source of it, and the year before's. Its terms:
   the plays file, the Mac's plays, firstseen's, the songs it names (each
   one's entry, genres and ratio, and which song each record is), and the
   rest (the making's version, the year, whether it is the current one,
   the genre table, songs.dat's beginning, Last.fm's plays and ratio) */
#define TERMS 5
static uint8_t *stamp_ref;

static void lf_stamp(uint32_t t, uint32_t s, void *data)
{
    uint32_t *c = data;
    *c = hb_crc32(hb_crc32(*c, t), s);
    if (s < n_songs)
        stamp_ref[s / 8] |= 1 << (s % 8);
}

static uint32_t year_stamp(int year, uint32_t prev, uint32_t *terms,
                           uint8_t *ref)
{
    const int yi = year - 2000;
    memset(ref, 0, (n_songs + 7) / 8);
    uint32_t t = 0xffffffff;
    t = hb_crc32(t, in->plays_size[yi]);
    t = hb_crc32(t, in->plays_crc[yi]);
    terms[0] = t;
    /* which song each record is */
    uint32_t rc = 0xffffffff;
    const uint8_t *data = in->plays[yi];
    if (data && in->plays_size[yi] >= HB_PLAYS_HEAD
        && hb_le32(data) == HISTORY_MAGIC('R','W','H','P'))
    {
        const uint32_t n = (in->plays_size[yi] - HB_PLAYS_HEAD) / HB_RECORD;
        for (uint32_t i = 0; i < n; i++)
        {
            const uint32_t s =
                in->resolve(hb_le64(data + HB_PLAYS_HEAD + i * HB_RECORD));
            rc = hb_crc32(rc, s);
            if (s != HB_NO_SONG)
                ref[s / 8] |= 1 << (s % 8);
        }
    }
    uint32_t mc = 0xffffffff;
    for (uint32_t i = 0; i < in->mac_rows; i++)
    {
        const uint8_t *row = in->mac + i * 24;
        if (mac_year(row) != year)
            continue;
        mc = crc_32(row, 24, mc);
        const uint32_t s = in->song_of_id(hb_le64(row));
        if (s != HB_NO_SONG)
            ref[s / 8] |= 1 << (s % 8);
    }
    terms[1] = mc;
    uint32_t fc = 0xffffffff;
    for (uint32_t i = 0; i < in->first_rows; i++)
    {
        const uint8_t *row = in->first + i * 24;
        uint32_t d0, d1;
        if (!first_use[i] || !hb_le32(row + 12)
            || !hb_first_days(row, &d0, &d1)
            || d1 < hb_days_before_year(year)
            || d0 >= hb_days_before_year(year + 1))
            continue;
        fc = crc_32(row, 24, fc);
        const uint32_t s = first_song(i);
        if (s != HB_NO_SONG)
            ref[s / 8] |= 1 << (s % 8);
    }
    terms[2] = fc;
    /* Last.fm's: none, as a year without */
    uint32_t lc = 0;
    const uint32_t nl = in->lastfm_plays ? in->lastfm_plays[yi] : 0;
    if (nl)
    {
        uint32_t c = 0xffffffff;
        stamp_ref = ref;
        if (!in->lastfm_each(year, lf_stamp, &c))
            c = 0;
        lc = hb_crc32(hb_crc32(hb_crc32(0xffffffff, nl), in->lastfm_ratio), c);
    }
    uint32_t sc = hb_crc32(0xffffffff, rc);
    for (uint32_t s = 0; s < n_songs; s++)
    {
        if (!(ref[s / 8] & (1 << (s % 8))))
            continue;
        sc = hb_crc32(sc, s);
        sc = crc_32(hb_song(songs, s), HISTORY_SONG_SIZE, sc);
        sc = hb_crc32(sc, gen->flags[s] | gen->n[s] << 8);
        for (int k = 0; k < gen->n[s]; k++)
            sc = hb_crc32(sc, gen->members[gen->first[s] + k]);
        sc = hb_crc32(sc, in->ratio[s]);
    }
    terms[3] = sc;
    uint32_t x = 0xffffffff;
    x = hb_crc32(x, HB_VERSION);
    x = hb_crc32(x, year);
    x = hb_crc32(x, year == in->current);
    x = hb_crc32(x, in->table_crc);
    x = hb_crc32(x, in->created);
    x = hb_crc32(x, lc);
    terms[4] = x;
    uint32_t stamp = hb_crc32(0xffffffff, prev);
    for (int i = 0; i < TERMS; i++)
        stamp = hb_crc32(stamp, terms[i]);
    return stamp ? stamp : 1;
}

/* The output file, at the bottom of the memory as it grows: nothing else
   is taken from the bottom meanwhile */
static struct
{
    uint8_t *base;
    size_t len, cap;
    bool fail;
} out;

static void out_open(void)
{
    out.base = hb_take(8);
    out.cap = out.base ? 8 : 0;
    out.len = 0;
    out.fail = !out.base;
}

static uint8_t *out_reserve(size_t n)
{
    static uint8_t junk[64];
    if (out.fail)
        return junk;
    while (out.len + n > out.cap)
    {
        const size_t more = MAX(16384, (out.len + n - out.cap + 7) & ~7);
        uint8_t *p = hb_take(more);
        if (!p || p != out.base + out.cap)
        {
            out.fail = true;
            return junk;
        }
        out.cap += more;
    }
    uint8_t *p = out.base + out.len;
    out.len += n;
    return p;
}

/* Sections, each its entries and then its strings */
#define SECTIONS_MAX 4096
static struct dir_entry
{
    uint16_t type, key;
    uint32_t entries, offset, size;
} *dir;
static uint32_t n_dir;
static struct
{
    size_t start, strings;
    uint32_t rows, row_size;
    uint32_t *tab, mask;
    size_t top;
    uint16_t type, key;
} sec;

static uint32_t str_hash(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s)
        h = (h ^ (unsigned char)*s++) * 16777619u;
    return h;
}

static bool sec_begin(int type, int key, uint32_t rows, size_t entries)
{
    sec.type = type;
    sec.key = key;
    sec.rows = rows;
    sec.start = out.len;
    uint8_t *e = out_reserve(entries);
    if (out.fail)
        return false;
    memset(e, 0, entries);
    sec.strings = out.len;
    *out_reserve(1) = 0;
    uint32_t size = 64;
    while (size < (rows * 2 + 4) * 2)
        size <<= 1;
    sec.top = hb_top_mark();
    sec.tab = hb_take_top(size * sizeof(uint32_t));
    if (!sec.tab)
    {
        out.fail = true;
        return false;
    }
    memset(sec.tab, 0, size * sizeof(uint32_t));
    sec.mask = size - 1;
    return true;
}

static uint32_t sec_str(const char *s)
{
    if (!s || !*s || out.fail)
        return 0;
    uint32_t i = str_hash(s) & sec.mask;
    while (sec.tab[i])
    {
        if (!strcmp((const char *)out.base + sec.strings + sec.tab[i], s))
            return sec.tab[i];
        i = (i + 1) & sec.mask;
    }
    const size_t len = strlen(s) + 1;
    const uint32_t off = out.len - sec.strings;
    uint8_t *p = out_reserve(len);
    if (out.fail)
        return 0;
    memcpy(p, s, len);
    sec.tab[i] = off;
    return off;
}

static uint8_t *sec_entries(void)
{
    return out.base + sec.start;
}

static void sec_end(void)
{
    /* out_reserve() moves nothing once out.fail is set */
    while ((out.len & 3) && !out.fail)
        *out_reserve(1) = 0;
    if (out.fail || n_dir >= SECTIONS_MAX)
    {
        out.fail = true;
        return;
    }
    dir[n_dir++] = (struct dir_entry){ sec.type, sec.key, sec.rows, sec.start,
                                       out.len - sec.start };
    hb_top_release(sec.top);
}

/* The scope's accumulators, emptied */
static void scope_clear(void)
{
    memset(a_sec, 0, n_songs * sizeof(uint32_t));
    memset(a_cnt, 0, n_songs * sizeof(uint32_t));
    memset(a_milli, 0, n_songs * sizeof(uint32_t));
    memset(a_est, 0, n_songs * sizeof(uint32_t));
    memset(a_first, 0, n_songs * sizeof(uint32_t));
    memset(a_last, 0, n_songs * sizeof(uint32_t));
    memset(bar_sec, 0, BARS * sizeof(uint32_t));
    memset(bar_cnt, 0, BARS * sizeof(uint32_t));
}

static uint32_t milli_of(uint32_t s)
{
    return a_cnt[s] * 1000 + a_milli[s];
}

static uint32_t sec_of(uint32_t s)
{
    return a_sec[s] + a_est[s];
}

/* songs: plays, then seconds, then the first in songs.dat */
static int cmp_song(const void *pa, const void *pb)
{
    const uint32_t a = *(const uint32_t *)pa, b = *(const uint32_t *)pb;
    const uint32_t ma = milli_of(a), mb = milli_of(b);
    if (ma != mb)
        return ma > mb ? -1 : 1;
    const uint32_t sa = sec_of(a), sb = sec_of(b);
    if (sa != sb)
        return sa > sb ? -1 : 1;
    return a < b ? -1 : a > b;
}

/* songs a list counts its own plays and seconds of: list_* by song */
static uint32_t *l_cnt, *l_sec;

static int cmp_list_song(const void *pa, const void *pb)
{
    const uint32_t a = *(const uint32_t *)pa, b = *(const uint32_t *)pb;
    if (l_cnt[a] != l_cnt[b])
        return l_cnt[a] > l_cnt[b] ? -1 : 1;
    if (l_sec[a] != l_sec[b])
        return l_sec[a] > l_sec[b] ? -1 : 1;
    return a < b ? -1 : a > b;
}

static int cmp_artist(const void *pa, const void *pb)
{
    const uint32_t a = *(const uint32_t *)pa, b = *(const uint32_t *)pb;
    if (as_sec[a] != as_sec[b])
        return as_sec[a] > as_sec[b] ? -1 : 1;
    if (as_milli[a] != as_milli[b])
        return as_milli[a] > as_milli[b] ? -1 : 1;
    return art_key[a] < art_key[b] ? -1 : art_key[a] > art_key[b];
}

static int cmp_album(const void *pa, const void *pb)
{
    const uint32_t a = *(const uint32_t *)pa, b = *(const uint32_t *)pb;
    if (al_sec[a] != al_sec[b])
        return al_sec[a] > al_sec[b] ? -1 : 1;
    if (al_milli[a] != al_milli[b])
        return al_milli[a] > al_milli[b] ? -1 : 1;
    return alb_key[a] < alb_key[b] ? -1 : alb_key[a] > alb_key[b];
}

/* shares: by a value table, then the key */
static uint32_t *share;
static const uint32_t *share_key32;
static const uint64_t *share_key64;

static int cmp_share(const void *pa, const void *pb)
{
    const uint32_t a = *(const uint32_t *)pa, b = *(const uint32_t *)pb;
    if (share[a] != share[b])
        return share[a] > share[b] ? -1 : 1;
    if (share_key64)
        return share_key64[a] < share_key64[b] ? -1
               : share_key64[a] > share_key64[b];
    if (share_key32)
        return share_key32[a] < share_key32[b] ? -1
               : share_key32[a] > share_key32[b];
    return a < b ? -1 : a > b;
}

/* Songs Finder added again: one leader for each, which takes the others'
   plays (open point 16) */
static int cmp_group(const void *pa, const void *pb)
{
    const uint32_t a = *(const uint32_t *)pa, b = *(const uint32_t *)pb;
    if (k_artist[a] != k_artist[b])
        return k_artist[a] < k_artist[b] ? -1 : 1;
    if (k_title[a] != k_title[b])
        return k_title[a] < k_title[b] ? -1 : 1;
    if (k_album[a] != k_album[b])
        return k_album[a] < k_album[b] ? -1 : 1;
    return a < b ? -1 : a > b;
}

static bool same_names(uint32_t a, uint32_t b)
{
    return k_artist[a] == k_artist[b] && k_title[a] == k_title[b]
           && k_album[a] == k_album[b];
}

static bool group(void)
{
    /* every song its own, those of no play of the scope too, as the lists
       by time read them */
    for (uint32_t s = 0; s < n_songs; s++)
        leader[s] = s;
    const size_t top = hb_top_mark();
    uint32_t *order = hb_take_top((n_touched + 1) * sizeof(uint32_t));
    if (!order)
        return false;
    memcpy(order, touched, n_touched * sizeof(uint32_t));
    qsort(order, n_touched, sizeof(uint32_t), cmp_group);
    for (uint32_t i = 0; i < n_touched;)
    {
        uint32_t j = i + 1;
        while (j < n_touched && same_names(order[i], order[j]))
            j++;
        /* a run of the same names: each not yet taken leads those within
           SAME_SONG_MS of it */
        if (*song_str(order[i], HB_S_TITLE))
        {
            for (uint32_t a = i; a < j; a++)
            {
                const uint32_t l = order[a];
                if (leader[l] != l)
                    continue;
                for (uint32_t b = a + 1; b < j; b++)
                {
                    const uint32_t x = order[b];
                    if (leader[x] != x)
                        continue;
                    const uint32_t la = song_len(l), lb = song_len(x);
                    if ((la > lb ? la - lb : lb - la) > SAME_SONG_MS)
                        continue;
                    leader[x] = l;
                    a_sec[l] += a_sec[x];
                    a_cnt[l] += a_cnt[x];
                    a_milli[l] += a_milli[x];
                    a_est[l] += a_est[x];
                    if (a_first[x] && (!a_first[l] || a_first[x] < a_first[l]))
                        a_first[l] = a_first[x];
                    if (a_last[x] > a_last[l])
                        a_last[l] = a_last[x];
                    a_sec[x] = a_cnt[x] = a_milli[x] = a_est[x] = 0;
                    a_first[x] = a_last[x] = 0;
                }
            }
        }
        i = j;
    }
    hb_top_release(top);
    return true;
}

/* The scope's songs, leaders, artists and albums, once its plays are in
   a_* */
static uint32_t *disc;          /* per song: still a discovery of the year */

/* the artists and albums of any seconds or plays, in order */
static void entities_rank(void)
{
    n_art_ranked = n_alb_ranked = 0;
    for (uint32_t a = 0; a < n_art; a++)
        if (as_sec[a] || as_milli[a])
            art_ranked[n_art_ranked++] = a;
    for (uint32_t b = 0; b < n_alb; b++)
        if (al_sec[b] || al_milli[b])
            alb_ranked[n_alb_ranked++] = b;
    qsort(art_ranked, n_art_ranked, sizeof(uint32_t), cmp_artist);
    qsort(alb_ranked, n_alb_ranked, sizeof(uint32_t), cmp_album);
}

static bool scope_finish(void)
{
    n_touched = 0;
    for (uint32_t s = 0; s < n_songs; s++)
        if (a_sec[s] || a_cnt[s] || a_milli[s] || a_est[s])
            touched[n_touched++] = s;
    if (!group())
        return false;
    n_ranked = 0;
    for (uint32_t i = 0; i < n_touched; i++)
        if (leader[touched[i]] == touched[i])
            ranked[n_ranked++] = touched[i];
    qsort(ranked, n_ranked, sizeof(uint32_t), cmp_song);
    /* artists and albums: named by their first song of the scope */
    memset(as_sec, 0, n_art * sizeof(uint32_t));
    memset(as_milli, 0, n_art * sizeof(uint32_t));
    memset(al_sec, 0, n_alb * sizeof(uint32_t));
    memset(al_milli, 0, n_alb * sizeof(uint32_t));
    for (uint32_t a = 0; a < n_art; a++)
        as_name[a] = art_cover[a] = NO_INDEX;
    for (uint32_t a = 0; a < n_alb; a++)
        al_name[a] = alb_cover[a] = NO_INDEX;
    for (uint32_t i = 0; i < n_touched; i++)
    {
        const uint32_t s = touched[i];
        const uint32_t a = art_of[s], b = alb_of[s];
        if (a != NO_INDEX && as_name[a] == NO_INDEX)
            as_name[a] = s;
        if (b != NO_INDEX && al_name[b] == NO_INDEX)
            al_name[b] = s;
        if (leader[s] != s)
            continue;
        if (a != NO_INDEX)
        {
            as_sec[a] += sec_of(s);
            as_milli[a] += milli_of(s);
        }
        if (b != NO_INDEX)
        {
            al_sec[b] += sec_of(s);
            al_milli[b] += milli_of(s);
        }
    }
    entities_rank();
    for (uint32_t i = 0; i < n_ranked; i++)
    {
        const uint32_t s = ranked[i];
        if (art_of[s] != NO_INDEX && art_cover[art_of[s]] == NO_INDEX)
            art_cover[art_of[s]] = s;
        if (alb_of[s] != NO_INDEX && alb_cover[alb_of[s]] == NO_INDEX)
            alb_cover[alb_of[s]] = s;
    }
    return true;
}

/* Genres: each leader's own, else its artist's top genre of the scope */
static uint32_t *gkey;          /* each shown genre's genre_hash() */
static uint8_t *gfamily;        /* and family */
static uint32_t *pair_start, *pair_n, *pair_song, *pair_share;
static uint32_t n_pairs;
static uint32_t *fam_sec;       /* GENRE_FAMILIES, by hb_years() */
static uint32_t total_sec;      /* the scope's, both kinds, every play */
/* the rows of section 7/0: big genres, families, Other */
#define ROWS_MAX (1024 + GENRE_FAMILIES + 1)
static struct row
{
    uint8_t kind, family;
    uint16_t flags;
    uint32_t genre;             /* kind 0 */
    uint32_t sec, prev;
    uint32_t first, n;          /* kinds 1 and 2: their genres in small[] */
} *rows;
static uint32_t n_rows, n_big;
static uint32_t *small;         /* the small genres of the rows, in order */
static uint32_t n_small;

static int song_genres(uint32_t s, uint32_t *out)
{
    if (gen->n[s])
    {
        for (int k = 0; k < gen->n[s]; k++)
            out[k] = gen->members[gen->first[s] + k];
        return gen->n[s];
    }
    const uint32_t a = art_of[s];
    if ((gen->flags[s] & HISTORY_GENRE_NONE) && a != NO_INDEX
        && art_genre[a] != NO_INDEX)
    {
        out[0] = art_genre[a];
        return 1;
    }
    return 0;
}

static uint32_t share_of(uint32_t sec, int k, int j)
{
    return sec / k + ((uint32_t)j < sec % k ? 1 : 0);
}

static int cmp_triple(const void *pa, const void *pb)
{
    const uint32_t *a = pa, *b = pb;
    if (a[0] != b[0])
        return a[0] < b[0] ? -1 : 1;
    return a[1] < b[1] ? -1 : a[1] > b[1];
}

static uint32_t *g_order;

static int cmp_genre(const void *pa, const void *pb)
{
    const uint32_t a = *(const uint32_t *)pa, b = *(const uint32_t *)pb;
    if (g_sec[a] != g_sec[b])
        return g_sec[a] > g_sec[b] ? -1 : 1;
    return a < b ? -1 : a > b;
}

static int cmp_family_row(const void *pa, const void *pb)
{
    const struct row *a = pa, *b = pb;
    if (a->sec != b->sec)
        return a->sec > b->sec ? -1 : 1;
    return a->family < b->family ? -1 : a->family > b->family;
}

static void genre_rows(void);

static bool scope_genres(void)
{
    for (uint32_t a = 0; a < n_art; a++)
        art_genre[a] = NO_INDEX;
    memset(g_sec, 0, n_shown * sizeof(uint32_t));
    memset(fam_sec, 0, GENRE_FAMILIES * sizeof(uint32_t));
    n_rows = n_big = n_small = n_pairs = 0;
    if (!gen->have_table)
        return true;
    /* the artists' top genres, from their songs with genres of their own */
    const size_t top = hb_top_mark();
    uint32_t n_triples = 0;
    for (uint32_t i = 0; i < n_ranked; i++)
        if (art_of[ranked[i]] != NO_INDEX)
            n_triples += gen->n[ranked[i]];
    uint32_t *tri = hb_take_top((n_triples + 1) * 3 * sizeof(uint32_t));
    if (!tri)
        return false;
    uint32_t t = 0;
    for (uint32_t i = 0; i < n_ranked; i++)
    {
        const uint32_t s = ranked[i], a = art_of[s];
        const int k = gen->n[s];
        if (a == NO_INDEX || !k)
            continue;
        const uint32_t sec = sec_of(s);
        for (int j = 0; j < k; j++, t++)
        {
            tri[t * 3] = a;
            tri[t * 3 + 1] = gen->members[gen->first[s] + j];
            tri[t * 3 + 2] = share_of(sec, k, j);
        }
    }
    qsort(tri, n_triples, 3 * sizeof(uint32_t), cmp_triple);
    for (uint32_t i = 0; i < n_triples;)
    {
        const uint32_t a = tri[i * 3];
        uint32_t best = NO_INDEX, best_sec = 0;
        while (i < n_triples && tri[i * 3] == a)
        {
            const uint32_t g = tri[i * 3 + 1];
            uint32_t sum = 0;
            while (i < n_triples && tri[i * 3] == a && tri[i * 3 + 1] == g)
                sum += tri[i++ * 3 + 2];
            if (best == NO_INDEX || sum > best_sec)
            {
                best = g;
                best_sec = sum;
            }
        }
        art_genre[a] = best;
    }
    hb_top_release(top);
    /* each genre's leaders, in the songs' order, and their shares */
    memset(pair_n, 0, n_shown * sizeof(uint32_t));
    uint32_t gl[GENRE_MAX_VALUES];
    for (uint32_t i = 0; i < n_ranked; i++)
    {
        const int k = song_genres(ranked[i], gl);
        for (int j = 0; j < k; j++)
            if (gl[j] < n_shown)
                pair_n[gl[j]]++;
    }
    uint32_t at = 0;
    for (uint32_t g = 0; g < n_shown; g++)
    {
        pair_start[g] = at;
        at += pair_n[g];
        pair_n[g] = 0;
    }
    n_pairs = at;
    for (uint32_t i = 0; i < n_ranked; i++)
    {
        const uint32_t s = ranked[i];
        const int k = song_genres(s, gl);
        const uint32_t sec = sec_of(s);
        for (int j = 0; j < k; j++)
        {
            const uint32_t g = gl[j];
            if (g >= n_shown)
                continue;
            const uint32_t p = pair_start[g] + pair_n[g]++;
            pair_song[p] = s;
            pair_share[p] = share_of(sec, k, j);
            g_sec[g] += pair_share[p];
        }
    }
    genre_rows();
    return true;
}

/* rows: genres of GENRE_ROW_PERMILLE or more, then families, then Other,
   of the scope's g_sec */
static void genre_rows(void)
{
    uint32_t n_order = 0;
    for (uint32_t g = 0; g < n_shown; g++)
        if (g_sec[g])
            g_order[n_order++] = g;
    qsort(g_order, n_order, sizeof(uint32_t), cmp_genre);
    for (uint32_t i = 0; i < n_order; i++)
    {
        const uint32_t g = g_order[i];
        if (gfamily[g] < GENRE_FAMILIES)
            fam_sec[gfamily[g]] += g_sec[g];
        if ((uint64_t)g_sec[g] * 1000 >= (uint64_t)total_sec * GENRE_ROW_PERMILLE
            && n_rows < ROWS_MAX)
        {
            struct row *r = &rows[n_rows++];
            memset(r, 0, sizeof(*r));
            r->kind = 0;
            r->family = gfamily[g];
            r->genre = g;
            r->sec = g_sec[g];
        }
    }
    n_big = n_rows;
    uint32_t fam_small[GENRE_FAMILIES + 1];
    memset(fam_small, 0, sizeof(fam_small));
    for (uint32_t i = 0; i < n_order; i++)
    {
        const uint32_t g = g_order[i];
        if ((uint64_t)g_sec[g] * 1000 >= (uint64_t)total_sec * GENRE_ROW_PERMILLE)
            continue;
        fam_small[MIN(gfamily[g], GENRE_FAMILIES)] += g_sec[g];
    }
    struct row fam_rows[GENRE_FAMILIES];
    int n_fam = 0;
    uint32_t other = fam_small[GENRE_FAMILIES];
    for (int f = 0; f < GENRE_FAMILIES; f++)
    {
        if (!fam_small[f])
            continue;
        if ((uint64_t)fam_small[f] * 1000
            >= (uint64_t)total_sec * GENRE_ROW_PERMILLE)
        {
            struct row *r = &fam_rows[n_fam++];
            memset(r, 0, sizeof(*r));
            r->kind = 1;
            r->family = f;
            r->sec = fam_small[f];
            const uint32_t word = gen->table.family_word[f];
            for (uint32_t b = 0; b < n_big; b++)
                if (rows[b].genre == word)
                    r->flags = 0x0001;
        }
        else
            other += fam_small[f];
    }
    qsort(fam_rows, n_fam, sizeof(struct row), cmp_family_row);
    for (int i = 0; i < n_fam && n_rows < ROWS_MAX; i++)
        rows[n_rows++] = fam_rows[i];
    if (other && n_rows < ROWS_MAX)
    {
        struct row *r = &rows[n_rows++];
        memset(r, 0, sizeof(*r));
        r->kind = 2;
        r->family = 0xff;
        r->sec = other;
    }
    /* each family row's and Other's genres, in the genres' order */
    for (uint32_t ri = n_big; ri < n_rows; ri++)
    {
        struct row *r = &rows[ri];
        r->first = n_small;
        for (uint32_t i = 0; i < n_order; i++)
        {
            const uint32_t g = g_order[i];
            if ((uint64_t)g_sec[g] * 1000
                >= (uint64_t)total_sec * GENRE_ROW_PERMILLE)
                continue;
            const int f = MIN(gfamily[g], GENRE_FAMILIES);
            bool mine;
            if (r->kind == 1)
                mine = f == r->family;
            else
            {
                /* Other: the families without a row of their own */
                mine = true;
                for (uint32_t q = n_big; q < n_rows; q++)
                    if (rows[q].kind == 1 && rows[q].family == f)
                        mine = false;
            }
            if (mine)
                small[n_small++] = g;
        }
        r->n = n_small - r->first;
    }
}

/* the year before's seconds of a set of genres */
static uint32_t prev_genre(int yi, uint32_t g)
{
    return yi > 0 && g < n_shown ? gen_sec_y[(size_t)(yi - 1) * n_shown + g] : 0;
}

/* Section writers */
static void put_song_row(uint8_t *p, uint32_t s, uint32_t sec, uint32_t milli)
{
    const uint16_t flags = hb_le16(hb_song(songs, s) + HB_S_FLAGS);
    hb_put32(p, gs(s));
    hb_put32(p + 4, sec);
    hb_put16(p + 8, MIN(milli / 1000, 65535u));
    hb_put16(p + 10, (flags & HISTORY_SONG_ON_IPOD) ? 0 : 0x01);
    hb_put32(p + 12, sec_str(song_str(s, HB_S_TITLE)));
    hb_put32(p + 16, sec_str(song_str(s, HB_S_ARTIST)));
}

/* songs of list[], at most max, ON_IPOD only if mix; their own figures, or
   l_cnt and l_sec's */
static bool on_ipod(uint32_t s)
{
    return hb_le16(hb_song(songs, s) + HB_S_FLAGS) & HISTORY_SONG_ON_IPOD;
}

static void write_songs(int type, int key, const uint32_t *list, uint32_t n,
                        uint32_t max, bool mix, bool own)
{
    uint32_t rows_n = 0;
    for (uint32_t i = 0; i < n && rows_n < max; i++)
        if (!mix || on_ipod(list[i]))
            rows_n++;
    if (!rows_n)
        return;
    if (!sec_begin(type, key, rows_n, rows_n * 20))
        return;
    uint32_t r = 0;
    for (uint32_t i = 0; i < n && r < rows_n; i++)
    {
        const uint32_t s = list[i];
        if (mix && !on_ipod(s))
            continue;
        uint8_t *p = sec_entries() + r++ * 20;
        if (own)
            put_song_row(p, s, l_sec[s], l_cnt[s] * 1000);
        else
            put_song_row(p, s, sec_of(s), milli_of(s));
    }
    sec_end();
}

static void put_artist_row(uint8_t *p, uint32_t a, uint32_t sec,
                           uint32_t milli, uint32_t cover)
{
    hb_put32(p, sec_str(song_str(as_name[a], HB_S_ARTIST)));
    hb_put32(p + 4, sec);
    hb_put16(p + 8, MIN(milli / 1000, 65535u));
    hb_put16(p + 10, art_top10[a]);
    hb_put32(p + 12, gs(cover));
}

static void put_album_row(uint8_t *p, uint32_t b, uint32_t sec,
                          uint32_t milli, uint32_t cover)
{
    hb_put32(p, sec_str(song_str(al_name[b], HB_S_ALBUM)));
    hb_put32(p + 4, sec_str(album_artist_str(al_name[b])));
    hb_put32(p + 8, sec);
    hb_put16(p + 12, MIN(milli / 1000, 65535u));
    hb_put16(p + 14, 0);
    hb_put32(p + 16, gs(cover));
}

static void write_artists(int type, int key, const uint32_t *list, uint32_t n,
                          uint32_t max)
{
    const uint32_t rows_n = MIN(n, max);
    if (!rows_n || !sec_begin(type, key, rows_n, rows_n * 16))
        return;
    for (uint32_t i = 0; i < rows_n; i++)
    {
        const uint32_t a = list[i];
        put_artist_row(sec_entries() + i * 16, a, as_sec[a], as_milli[a],
                       art_cover[a]);
    }
    sec_end();
}

/* a genre's songs (in the songs' order), artists and albums (by its share
   of their seconds) */
static uint32_t *tmp_sec, *tmp_milli, *tmp_cover;

static uint32_t genre_group(uint32_t g, bool albums, uint32_t *list)
{
    if (disk)
        return disk_genre_group(g, albums, list);
    const uint32_t p0 = pair_start[g], pn = pair_n[g];
    uint32_t n = 0;
    for (uint32_t i = 0; i < pn; i++)
    {
        const uint32_t s = pair_song[p0 + i];
        const uint32_t x = albums ? alb_of[s] : art_of[s];
        if (x == NO_INDEX)
            continue;
        if (tmp_cover[x] == NO_INDEX)
        {
            tmp_cover[x] = s;
            tmp_sec[x] = tmp_milli[x] = 0;
            list[n++] = x;
        }
        tmp_sec[x] += pair_share[p0 + i];
        tmp_milli[x] += milli_of(s);
    }
    share = tmp_sec;
    share_key64 = albums ? alb_key : NULL;
    share_key32 = albums ? NULL : art_key;
    qsort(list, n, sizeof(uint32_t), cmp_share);
    return n;
}

static void genre_albums(int key, uint32_t g, uint32_t max)
{
    const size_t top = hb_top_mark();
    uint32_t *list = hb_take_top((pair_n[g] + 1) * sizeof(uint32_t));
    if (!list)
    {
        out.fail = true;
        return;
    }
    const uint32_t n = genre_group(g, true, list);
    const uint32_t rows_n = MIN(n, max);
    if (rows_n && sec_begin(HISTORY_SEC_ALBUMS, key, rows_n, rows_n * 20))
    {
        for (uint32_t i = 0; i < rows_n; i++)
        {
            const uint32_t b = list[i];
            put_album_row(sec_entries() + i * 20, b, tmp_sec[b], tmp_milli[b],
                          tmp_cover[b]);
        }
        sec_end();
    }
    for (uint32_t i = 0; i < n; i++)
        tmp_cover[list[i]] = NO_INDEX;
    hb_top_release(top);
}

static void genre_artists(int key, uint32_t g, uint32_t max)
{
    const size_t top = hb_top_mark();
    uint32_t *list = hb_take_top((pair_n[g] + 1) * sizeof(uint32_t));
    if (!list)
    {
        out.fail = true;
        return;
    }
    const uint32_t n = genre_group(g, false, list);
    const uint32_t rows_n = MIN(n, max);
    if (rows_n && sec_begin(HISTORY_SEC_ARTIST_LIST, key, rows_n, rows_n * 16))
    {
        for (uint32_t i = 0; i < rows_n; i++)
        {
            const uint32_t a = list[i];
            put_artist_row(sec_entries() + i * 16, a, tmp_sec[a], tmp_milli[a],
                           tmp_cover[a]);
        }
        sec_end();
    }
    for (uint32_t i = 0; i < n; i++)
        tmp_cover[list[i]] = NO_INDEX;
    hb_top_release(top);
}

static void genre_songs(int key, uint32_t g, uint32_t max)
{
    write_songs(HISTORY_SEC_SONG_LIST, key, pair_song + pair_start[g],
                pair_n[g], max, false, false);
}

/* Section 7/0 and 8: the Genres rows */
static const char *genre_name(uint32_t g)
{
    const char *name = g < n_shown ? genre_shown_name(&gen->table, g) : NULL;
    return name ? name : "";
}

static uint32_t row_prev(int yi, const struct row *r)
{
    if (r->kind == 0)
        return prev_genre(yi, r->genre);
    uint32_t sum = 0;
    for (uint32_t i = 0; i < r->n; i++)
        sum += prev_genre(yi, small[r->first + i]);
    return sum;
}

static void put_genre_row(uint8_t *p, uint32_t g, int yi)
{
    hb_put32(p, sec_str(genre_name(g)));
    hb_put32(p + 4, gkey[g]);
    hb_put32(p + 8, g_sec[g]);
    hb_put32(p + 12, prev_genre(yi, g));
    p[16] = gfamily[g];
    p[17] = 0;
    hb_put16(p + 18, 0);
}

static void write_genre_rows(int yi)
{
    if (!n_rows)
        return;
    if (sec_begin(HISTORY_SEC_GENRES, 0, n_rows, n_rows * 20))
    {
        for (uint32_t i = 0; i < n_rows; i++)
        {
            const struct row *r = &rows[i];
            uint8_t *p = sec_entries() + i * 20;
            if (r->kind == 0)
            {
                put_genre_row(p, r->genre, yi);
                continue;
            }
            const uint32_t word = r->kind == 1
                                  ? gen->table.family_word[r->family]
                                  : GENRE_NO_SHOWN;
            hb_put32(p, word != GENRE_NO_SHOWN ? sec_str(genre_name(word)) : 0);
            hb_put32(p + 4, 0);
            hb_put32(p + 8, r->sec);
            hb_put32(p + 12, row_prev(yi, r));
            p[16] = r->family;
            p[17] = r->kind;
            hb_put16(p + 18, r->flags);
        }
        sec_end();
    }
    /* the families' totals */
    uint32_t fams[GENRE_FAMILIES], nf = 0;
    for (int f = 0; f < GENRE_FAMILIES; f++)
        if (fam_sec[f])
            fams[nf++] = f;
    /* by seconds, then family: few, so in place */
    for (uint32_t i = 1; i < nf; i++)
        for (uint32_t j = i; j > 0; j--)
        {
            const uint32_t a = fams[j - 1], b = fams[j];
            if (fam_sec[a] > fam_sec[b] || (fam_sec[a] == fam_sec[b] && a < b))
                break;
            fams[j - 1] = b;
            fams[j] = a;
        }
    if (nf && sec_begin(HISTORY_SEC_GENRES, 1, nf, nf * 12))
    {
        for (uint32_t i = 0; i < nf; i++)
        {
            uint8_t *p = sec_entries() + i * 12;
            const uint32_t f = fams[i];
            uint32_t prev = 0;
            for (uint32_t g = 0; g < n_shown; g++)
                if (gfamily[g] == f)
                    prev += prev_genre(yi, g);
            p[0] = f;
            p[1] = 0;
            hb_put16(p + 2, 0);
            hb_put32(p + 4, fam_sec[f]);
            hb_put32(p + 8, prev);
        }
        sec_end();
    }
}

static void write_small_rows(int yi)
{
    for (uint32_t ri = n_big; ri < n_rows; ri++)
    {
        const struct row *r = &rows[ri];
        if (!r->n || !sec_begin(HISTORY_SEC_GENRE_ROWS, ri, r->n, r->n * 20))
            continue;
        for (uint32_t i = 0; i < r->n; i++)
            put_genre_row(sec_entries() + i * 20, small[r->first + i], yi);
        sec_end();
    }
}

/* Highlights */
static struct
{
    uint8_t kind;
    uint32_t cover, value1, value2;
    const char *text1, *text2;
} hl[HISTORY_HIGHLIGHTS];
static int n_hl;

static void hl_add(int kind, uint32_t cover, uint32_t v1, uint32_t v2,
                   const char *t1, const char *t2)
{
    if (n_hl < HISTORY_HIGHLIGHTS)
        hl[n_hl++] = (typeof(hl[0])){ kind, cover, v1, v2, t1, t2 };
}

static uint32_t permille(uint32_t part)
{
    return total_sec ? (uint64_t)part * 1000 / total_sec : 0;
}

static void highlights(int yi, bool all_time)
{
    n_hl = 0;
    const uint32_t top = n_ranked ? ranked[0] : NO_INDEX;
    const struct year_sum sum = all_time ? (struct year_sum){ 0 } : ysum[yi];
    uint32_t minutes, plays;
    if (all_time)
    {
        uint64_t sec = 0, pl = 0, milli = 0;
        for (int y = 0; y < n_years; y++)
        {
            sec += ysum[y].sec + ysum[y].est;
            pl += ysum[y].plays;
            milli += ysum[y].est_milli;
        }
        minutes = sec / 60;
        plays = pl + milli / 1000;
    }
    else
    {
        minutes = (sum.sec + sum.est) / 60;
        plays = sum.plays + sum.est_milli / 1000;
    }
    if (total_sec)
        hl_add(HISTORY_HL_YEAR, top, minutes, plays, "", "");
    if (top != NO_INDEX)
        hl_add(HISTORY_HL_SONG, top, milli_of(top) / 1000, sec_of(top),
               song_str(top, HB_S_TITLE), song_str(top, HB_S_ARTIST));
    if (n_art_ranked)
    {
        const uint32_t a = art_ranked[0];
        hl_add(HISTORY_HL_ARTIST, art_cover[a], as_sec[a], as_milli[a] / 1000,
               song_str(as_name[a], HB_S_ARTIST), "");
    }
    if (n_alb_ranked)
    {
        const uint32_t b = alb_ranked[0];
        hl_add(HISTORY_HL_ALBUM, alb_cover[b], al_sec[b], al_milli[b] / 1000,
               song_str(al_name[b], HB_S_ALBUM), album_artist_str(al_name[b]));
    }
    if (n_big)
    {
        const uint32_t g = rows[0].genre, f = gfamily[g];
        const uint32_t word = f < GENRE_FAMILIES ? gen->table.family_word[f]
                                                 : GENRE_NO_SHOWN;
        hl_add(HISTORY_HL_GENRE, pair_n[g] ? pair_song[pair_start[g]] : NO_INDEX,
               permille(g_sec[g]),
               f < GENRE_FAMILIES ? permille(fam_sec[f]) : 0, genre_name(g),
               word != GENRE_NO_SHOWN ? genre_name(word) : "");
    }
    if (!all_time)
    {
        for (uint32_t i = 0; i < n_ranked; i++)
        {
            const uint32_t s = ranked[i];
            if (disc[s] && on_ipod(s))
            {
                hl_add(HISTORY_HL_DISCOVERY, s, milli_of(s) / 1000, sec_of(s),
                       song_str(s, HB_S_TITLE), song_str(s, HB_S_ARTIST));
                break;
            }
        }
    }
    bool dated = false;
    for (int h = 0; h < 24; h++)
        dated |= bar_sec[BAR_HOUR + h] || bar_cnt[BAR_HOUR + h];
    if (dated)
    {
        int ph = 0, pw = 0;
        for (int h = 1; h < 24; h++)
            if (bar_sec[BAR_HOUR + h] > bar_sec[BAR_HOUR + ph])
                ph = h;
        for (int w = 1; w < 7; w++)
            if (bar_sec[BAR_WDAY + w] > bar_sec[BAR_WDAY + pw])
                pw = w;
        hl_add(HISTORY_HL_WHEN, top, ph, pw, "", "");
    }
    if (!all_time)
    {
        for (uint32_t i = 0; i < MIN(10u, n_art_ranked) && yi >= 2; i++)
        {
            const uint32_t a = art_ranked[i];
            if (art_sec_y[(size_t)(yi - 1) * n_art + a])
                continue;
            int last = -1;
            for (int y = yi - 2; y >= 0 && last < 0; y--)
                if (art_sec_y[(size_t)y * n_art + a])
                    last = y;
            if (last >= 0)
            {
                /* eight pages: a comeback takes the milestone's place */
                hl_add(HISTORY_HL_COMEBACK, art_cover[a], as_sec[a],
                       in->first_year + last, song_str(as_name[a], HB_S_ARTIST),
                       "");
                return;
            }
        }
    }
    const int year = all_time ? 0 : in->first_year + yi;
    for (int i = n_ms; i-- > 0;)
    {
        if (!all_time && hb_year_of(ms[i].time) != year)
            continue;
        const uint32_t s = ms[i].song;
        hl_add(HISTORY_HL_MILESTONE, s, ms[i].kind, ms[i].value,
               s != HB_NO_SONG ? song_str(s, HB_S_TITLE) : "",
               s != HB_NO_SONG ? song_str(s, HB_S_ARTIST) : "");
        break;
    }
}

static void write_highlights(void)
{
    if (!n_hl || !sec_begin(HISTORY_SEC_HIGHLIGHTS, 0, n_hl, n_hl * 24))
        return;
    for (int i = 0; i < n_hl; i++)
    {
        uint8_t *p = sec_entries() + i * 24;
        p[0] = hl[i].kind;
        p[1] = 0;
        hb_put16(p + 2, 0);
        hb_put32(p + 4, gs(hl[i].cover));
        hb_put32(p + 8, hl[i].value1);
        hb_put32(p + 12, hl[i].value2);
        hb_put32(p + 16, sec_str(hl[i].text1));
        hb_put32(p + 20, sec_str(hl[i].text2));
    }
    sec_end();
}

/* the songs of the records of a month (what 0), an hour (1), or a time
   span (from, to], by leader, into l_cnt and l_sec: appended to list */
static uint8_t *l_mark;

static void time_collect(uint32_t *list, uint32_t *n, int what, int which,
                         uint32_t from, uint32_t to)
{
    for (uint32_t i = 0; i < n_rec; i++)
    {
        const uint32_t t = rec_t[i], s = rec_song[i];
        if (!t || s == HB_NO_SONG || (!rec_heard[i] && !rec_cnt[i]))
            continue;
        if (what >= 0)
        {
            struct hb_date d;
            hb_date(t, &d);
            if ((what == 0 ? d.month : d.hour) != which)
                continue;
        }
        else if (t <= from || t > to)
            continue;
        const uint32_t l = leader[s];
        if (!l_mark[l])
        {
            l_mark[l] = 1;
            list[(*n)++] = l;
        }
        l_cnt[l] += rec_cnt[i];
        l_sec[l] += rec_heard[i];
    }
}

static void time_done(const uint32_t *list, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
    {
        l_mark[list[i]] = 0;
        l_cnt[list[i]] = l_sec[list[i]] = 0;
    }
}

static void write_albums(const uint32_t *list, uint32_t n, uint32_t max)
{
    const uint32_t rows_n = MIN(n, max);
    if (!rows_n || !sec_begin(HISTORY_SEC_ALBUMS, 0, rows_n, rows_n * 20))
        return;
    for (uint32_t i = 0; i < rows_n; i++)
    {
        const uint32_t b = list[i];
        put_album_row(sec_entries() + i * 20, b, al_sec[b], al_milli[b],
                      alb_cover[b]);
    }
    sec_end();
}

static void write_bars(int key, const uint32_t *secs, const uint32_t *cnts,
                       const uint8_t *flags, uint32_t n)
{
    if (!n || !sec_begin(HISTORY_SEC_BARS, key, n, n * 8))
        return;
    for (uint32_t i = 0; i < n; i++)
    {
        uint8_t *p = sec_entries() + i * 8;
        hb_put32(p, secs[i]);
        hb_put16(p + 4, MIN(cnts[i], 65535u));
        hb_put16(p + 6, flags ? flags[i] : 0);
    }
    sec_end();
}

/* The file: its head, the directory and the head's pool before the
   sections written */
static uint8_t *file_data;
static size_t file_size;

static bool file_finish(uint32_t magic, const uint32_t *head_fields,
                        const char *top_genre, const char *top_artist)
{
    if (out.fail)
        return false;
    char pool[2 * 600];
    size_t pool_len = 1;
    pool[0] = 0;
    uint32_t genre_off = 0, artist_off = 0;
    if (*top_genre && strlen(top_genre) < 600)
    {
        genre_off = pool_len;
        strcpy(pool + pool_len, top_genre);
        pool_len += strlen(top_genre) + 1;
    }
    if (*top_artist && strlen(top_artist) < 590)
    {
        if (genre_off && !strcmp(top_genre, top_artist))
            artist_off = genre_off;
        else
        {
            artist_off = pool_len;
            strcpy(pool + pool_len, top_artist);
            pool_len += strlen(top_artist) + 1;
        }
    }
    while (pool_len & 3)
        pool[pool_len++] = 0;
    const size_t body = out.len;
    const size_t prefix = HISTORY_YEAR_HEAD + n_dir * 16 + pool_len;
    out_reserve(prefix);
    if (out.fail)
        return false;
    memmove(out.base + prefix, out.base, body);
    uint8_t *d = out.base;
    memset(d, 0, HISTORY_YEAR_HEAD);
    hb_put32(d + HISTORY_YH_STAMP, head_fields[0]);
    hb_put16(d + HISTORY_YH_YEAR, head_fields[1]);
    hb_put16(d + HISTORY_YH_FLAGS, head_fields[2]);
    for (int i = 0; i < 9; i++)
        hb_put32(d + HISTORY_YH_SECONDS + i * 4, head_fields[3 + i]);
    hb_put32(d + HISTORY_YH_TOP_GENRE, genre_off);
    hb_put32(d + HISTORY_YH_TOP_ARTIST, artist_off);
    hb_put32(d + HISTORY_YH_FIRST_DECADE, head_fields[12]);
    hb_put32(d + HISTORY_YH_EST_PLAYS, head_fields[13]);
    for (uint32_t i = 0; i < n_dir; i++)
    {
        uint8_t *p = d + HISTORY_YEAR_HEAD + i * 16;
        hb_put16(p, dir[i].type);
        hb_put16(p + 2, dir[i].key);
        hb_put32(p + 4, dir[i].entries);
        hb_put32(p + 8, dir[i].offset + prefix);
        hb_put32(p + 12, dir[i].size);
    }
    memcpy(d + HISTORY_YEAR_HEAD + n_dir * 16, pool, pool_len);
    hb_head(d, out.len, magic, HISTORY_YEAR_VERSION, HISTORY_YEAR_HEAD, n_dir);
    file_data = d;
    file_size = out.len;
    return true;
}

#ifdef ITUNESDB_HAVE_ART
/* A cell of the collage: the slide's middle square, each pixel the mean of
   those it covers */
static void draw_cell(uint16_t *dst, int side, int cx, int cy, int cell,
                      const uint16_t *src, int w, int h)
{
    const int m = MIN(w, h), ox = (w - m) / 2, oy = (h - m) / 2;
    for (int ty = 0; ty < cell; ty++)
    {
        int y0 = oy + ty * m / cell, y1 = oy + (ty + 1) * m / cell;
        if (y1 <= y0)
            y1 = y0 + 1;
        for (int tx = 0; tx < cell; tx++)
        {
            int x0 = ox + tx * m / cell, x1 = ox + (tx + 1) * m / cell;
            if (x1 <= x0)
                x1 = x0 + 1;
            uint32_t r = 0, g = 0, b = 0, n = 0;
            for (int x = x0; x < x1; x++)
                for (int y = y0; y < y1; y++)
                {
                    const uint16_t v = src[x * h + y];
                    r += v >> 11;
                    g += (v >> 5) & 63;
                    b += v & 31;
                    n++;
                }
            dst[(cy + ty) * side + cx + tx] = (r / n) << 11 | (g / n) << 5
                                              | (b / n);
        }
    }
}

static uint32_t art_size_of(void)
{
    const int big = ITUNESDB_SLIDE_SIZE, sm = HISTORY_ART_SMALL;
    return HISTORY_ART_HEAD + (big * big + sm * sm) * 2;
}

static const char *disk_cover_path(uint32_t b);

/* the path of an album's cover song, NULL if it isn't on the iPod */
static const char *album_cover_path(uint32_t b)
{
    const uint32_t s = alb_cover[b];
    if (s == NO_INDEX)
        return disk ? disk_cover_path(b) : NULL;
    return on_ipod(s) ? song_str(s, HB_S_PATH) : NULL;
}

static bool art_write(const char *path, uint32_t stamp)
{
    const int big = ITUNESDB_SLIDE_SIZE, sm = HISTORY_ART_SMALL;
    const size_t total = art_size_of();
    const size_t top = hb_top_mark();
    uint8_t *d = hb_take_top(total);
    uint16_t *pix = hb_take_top((big * big + sm * sm) * sizeof(uint16_t));
    uint16_t *slide = hb_take_top(ITUNESDB_SLIDE_SIZE * ITUNESDB_SLIDE_SIZE
                                  * sizeof(uint16_t) + ITUNESDB_SLIDE_ROOM);
    if (!d || !pix || !slide)
        return false;
    memset(d, 0, HISTORY_ART_HEAD);
    memset(pix, 0, (big * big + sm * sm) * sizeof(uint16_t));
    struct itunesdb_art art;
    int drawn = 0;
    for (uint32_t i = 0; i < n_alb_ranked && drawn < 4; i++)
    {
        /* asked at each album: on the disk its cover song's path is a read */
        if (in->stop && in->stop())
        {
            hb_top_release(top);
            return false;
        }
        const char *p = album_cover_path(alb_ranked[i]);
        int w, h;
        if (!p || !*p || !itunesdb_find_art(p, &art) || art.slide <= 0
            || itunesdb_load_slide(&art, slide, &w, &h) <= 0 || w <= 0
            || h <= 0)
            continue;
        draw_cell(pix, big, (drawn % 2) * big / 2, (drawn / 2) * big / 2,
                  big / 2, slide, w, h);
        draw_cell(pix + big * big, sm, (drawn % 2) * sm / 2,
                  (drawn / 2) * sm / 2, sm / 2, slide, w, h);
        drawn++;
    }
    hb_put16(d + 16, big);
    hb_put16(d + 18, sm);
    hb_put32(d + 20, drawn);
    hb_put32(d + 24, stamp);
    for (int i = 0; i < HISTORY_HIGHLIGHTS; i++)
    {
        uint32_t colour = COLOUR_UNKNOWN;
        const uint32_t s = i < n_hl ? hl[i].cover : NO_INDEX;
        if (s != NO_INDEX && s < n_songs && on_ipod(s)
            && itunesdb_find_art(song_str(s, HB_S_PATH), &art))
            colour = art.colour;
        hb_put32(d + 28 + i * 4, colour);
    }
    for (int i = 0; i < big * big + sm * sm; i++)
        hb_put16(d + HISTORY_ART_HEAD + i * 2, pix[i]);
    hb_head(d, total, HISTORY_MAGIC('R','W','A','R'), 1, HISTORY_ART_HEAD, 2);
    const bool ok = hb_write_file(path, d, total);
    hb_top_release(top);
    return ok;
}
#endif

/* the art's stamp: its year's, the slides' colours, which change as Cover
   Flow's slides are made again, and the slides' size, the only one
   history_art_get() takes: art of another size is made again, rather than
   taken away at its first read, also where no colours file changes */
static uint32_t art_stamp(uint32_t stamp)
{
    uint32_t crc = hb_crc32(hb_crc32(0xffffffff, stamp), in->colours_crc);
#ifdef ITUNESDB_HAVE_ART
    crc = hb_crc32(crc, ITUNESDB_SLIDE_SIZE);
#endif
    return crc | 1;
}

/* What a year is: its plays, estimates and lists, and its file if it is
   to be written */
static uint32_t *disc_list;

static uint32_t n_new;          /* of disc_list */

/* the year's artists, into what the years after and All Time take */
static void year_artists(int yi)
{
    const int year = in->first_year + yi;
    n_new = 0;
    for (uint32_t i = 0; i < n_art_ranked; i++)
    {
        const uint32_t a = art_ranked[i];
        if (!art_first[a])
            art_first[a] = year;
        if (art_first[a] == year)
            disc_list[n_new++] = a;
        art_sec_y[(size_t)yi * n_art + a] = as_sec[a];
        if (i < 10)
            art_top10[a]++;
        if (i < 100)
            art_top100[a] = 1;
    }
    if (n_art_ranked)
        ysum[yi].top_artist_song = as_name[art_ranked[0]];
}

static void year_genres(int yi)
{
    for (uint32_t g = 0; g < n_shown; g++)
        gen_sec_y[(size_t)yi * n_shown + g] = g_sec[g];
    for (uint32_t r = 0; r < n_big; r++)
        gen_big[rows[r].genre] = 1;
}
static bool all_est;            /* the scope's plays all estimates */
static bool year_finish(int yi, bool write, bool write_art, uint32_t stamp,
                        uint32_t *size_out, uint32_t *art_size_out);

static bool year_aggregate(int yi, bool write, bool write_art,
                           uint32_t stamp, uint32_t *size_out,
                           uint32_t *art_size_out)
{
    const int year = in->first_year + yi;
    struct year_sum *ys = &ysum[yi];
    memset(ys, 0, sizeof(*ys));
    ys->top_artist_song = NO_INDEX;
    *size_out = 0;
    *art_size_out = 0;
    scope_clear();
    const size_t mark = hb_mark();
    if (!year_records(year, true))
        return false;
    for (uint32_t i = 0; i < n_rec; i++)
    {
        const uint32_t s = rec_song[i], t = rec_t[i];
        ys->sec += rec_heard[i];
        ys->plays += rec_cnt[i];
        if (t)
        {
            struct hb_date d;
            hb_date(t, &d);
            ys->flags |= HISTORY_YF_DATED;
            if (!ys->first || t < ys->first)
                ys->first = t;
            if (t > ys->last)
                ys->last = t;
            const int bars[4] = { BAR_MONTH + d.month, BAR_HOUR + d.hour,
                                  BAR_WDAY + d.wday, BAR_DAY + d.yday };
            for (int b = 0; b < 4; b++)
            {
                bar_sec[bars[b]] += rec_heard[i];
                bar_cnt[bars[b]] += rec_cnt[i];
            }
        }
        if (s == HB_NO_SONG)
            continue;
        a_sec[s] += rec_heard[i];
        a_cnt[s] += rec_cnt[i];
        if (t && (!a_first[s] || t < a_first[s]))
            a_first[s] = t;
        if (t > a_last[s])
            a_last[s] = t;
    }
    /* the estimates */
    for (uint32_t i = 0; i < in->mac_rows; i++)
    {
        const uint8_t *row = in->mac + i * 24;
        if (mac_year(row) != year)
            continue;
        const uint32_t s = in->song_of_id(hb_le64(row));
        if (s != HB_NO_SONG && music[s])
            a_milli[s] += hb_le16(row + 16) * 1000u;
    }
    for (uint32_t i = 0; i < in->first_rows; i++)
    {
        const uint32_t s = first_song(i);
        if (s != HB_NO_SONG && music[s])
            a_milli[s] += first_milli(in->first + i * 24, year);
    }
    for (uint32_t s = 0; s < n_songs; s++)
    {
        if (!a_milli[s])
            continue;
        a_est[s] = est_seconds(s, a_milli[s]);
        ys->est += a_est[s];
        ys->est_milli += a_milli[s];
    }
    ys->data = n_rec > 0 || ys->est_milli > 0;
    if (ys->est_milli)
        ys->flags |= HISTORY_YF_ESTIMATED;
    if (year == in->current)
        ys->flags |= HISTORY_YF_CURRENT;
    all_est = !n_rec && ys->est_milli;
    if (all_est)
        ys->flags |= HISTORY_YF_ALL_ESTIMATED;
    /* into All Time, song by song */
    for (uint32_t s = 0; s < n_songs; s++)
    {
        t_sec[s] += a_sec[s];
        t_cnt[s] += a_cnt[s];
        t_milli[s] += a_milli[s];
        t_est[s] += a_est[s];
        if (a_last[s] > t_last[s])
            t_last[s] = a_last[s];
    }
    for (int b = 0; b < BAR_DAY; b++)
    {
        t_bar_sec[b] += bar_sec[b];
        t_bar_cnt[b] += bar_cnt[b];
    }
    if (ys->last > last_dated)
        last_dated = ys->last;
    total_sec = ys->sec + ys->est;
    if (!scope_finish())
        return false;
    /* discoveries: a leader none of whose songs was heard in a year before */
    for (uint32_t i = 0; i < n_touched; i++)
        disc[touched[i]] = 1;
    for (uint32_t i = 0; i < n_touched; i++)
    {
        const uint32_t s = touched[i];
        if (song_first[s] && song_first[s] < year)
            disc[leader[s]] = 0;
    }
    for (uint32_t i = 0; i < n_touched; i++)
        if (!song_first[touched[i]])
            song_first[touched[i]] = year;
    year_artists(yi);
    if (!scope_genres())
        return false;
    year_genres(yi);
    const bool ok = year_finish(yi, write, write_art, stamp, size_out,
                                art_size_out);
    hb_release(mark);
    return ok;
}

/* the songs of a month (what 0) or an hour (1) by their own plays, into
   list, l_cnt and l_sec; and those let go */

static void time_list(int what, int which, uint32_t *list, uint32_t *n)
{
    *n = 0;
    if (disk)
    {
        disk_time_list(what, which, list, n);
        return;
    }
    time_collect(list, n, what, which, 0, 0);
    qsort(list, *n, sizeof(uint32_t), cmp_list_song);
}

/* A year's highlights, art and file, of what its scope holds */
static bool year_finish(int yi, bool write, bool write_art, uint32_t stamp,
                        uint32_t *size_out, uint32_t *art_size_out)
{
    const int year = in->first_year + yi;
    struct year_sum *ys = &ysum[yi];
    n_hl = 0;
    if (!all_est)
        highlights(yi, false);
    char path[MAX_PATH];
#ifdef ITUNESDB_HAVE_ART
    if (write_art && ys->data)
    {
        snprintf(path, sizeof(path), HISTORY_DIR "/art-%04d.dat", year);
        if (!art_write(path, art_stamp(stamp)))
            return false;
        *art_size_out = art_size_of();
    }
#else
    (void)write_art;
#endif
    if (!write || !ys->data)
        return true;

    /* the file */
    const size_t top = hb_top_mark();
    uint32_t *list = hb_take_top(((disk ? n_songs : n_touched) + 1)
                                 * sizeof(uint32_t));
    dir = hb_take_top(SECTIONS_MAX * sizeof(*dir));
    if (!list || !dir)
        return false;
    n_dir = 0;
    out_open();
    const bool dated = (ys->flags & HISTORY_YF_DATED) && !all_est;
    write_songs(HISTORY_SEC_SONGS, 0, ranked, n_ranked, 100, false, false);
    write_artists(HISTORY_SEC_ARTISTS, 0, art_ranked, n_art_ranked, 100);
    if (!all_est)
        write_albums(alb_ranked, n_alb_ranked, 100);
    for (uint32_t r = 0; r < n_big; r++)
        genre_albums(300 + r, rows[r].genre, 10);
    if (dated)
    {
        const uint32_t days = hb_days_before_year(year + 1)
                              - hb_days_before_year(year);
        write_bars(1, bar_sec + BAR_MONTH, bar_cnt + BAR_MONTH, NULL, 12);
        write_bars(2, bar_sec + BAR_HOUR, bar_cnt + BAR_HOUR, NULL, 24);
        write_bars(3, bar_sec + BAR_WDAY, bar_cnt + BAR_WDAY, NULL, 7);
        write_bars(4, bar_sec + BAR_DAY, bar_cnt + BAR_DAY, NULL, days);
        for (int m = 0; m < 12; m++)
        {
            uint32_t n;
            time_list(0, m, list, &n);
            write_songs(HISTORY_SEC_SONG_LIST, 100 + m, list, n, 25, false,
                        true);
            time_done(list, n);
        }
        for (int h = 0; h < 24; h++)
        {
            uint32_t n;
            time_list(1, h, list, &n);
            write_songs(HISTORY_SEC_SONG_LIST, 200 + h, list, n, 10, false,
                        true);
            time_done(list, n);
        }
    }
    for (uint32_t r = 0; r < n_big; r++)
        genre_songs(300 + r, rows[r].genre, 25);
    if (!all_est)
    {
        write_songs(HISTORY_SEC_SONG_LIST, 500, ranked, n_ranked, 50, true,
                    false);
        uint32_t n = 0;
        for (uint32_t i = 0; i < n_ranked; i++)
            if (disc[ranked[i]])
                list[n++] = ranked[i];
        write_songs(HISTORY_SEC_SONG_LIST, 501, list, n, 100, true, false);
    }
    for (uint32_t m = 0; m < n_small; m++)
        genre_songs(1000 + m, small[m], 10);
    for (uint32_t r = 0; r < n_big; r++)
        genre_artists(300 + r, rows[r].genre, 25);
    if (!all_est)
        write_artists(HISTORY_SEC_ARTIST_LIST, 700, disc_list, n_new, 200);
    for (uint32_t m = 0; m < n_small; m++)
        genre_artists(1000 + m, small[m], 10);
    write_genre_rows(yi);
    write_small_rows(yi);
    write_highlights();
    const uint32_t prev = yi > 0 ? ysum[yi - 1].sec + ysum[yi - 1].est : 0;
    const uint32_t fields[14] = {
        stamp, year, ys->flags, ys->sec, ys->est, ys->plays, n_touched,
        n_art_ranked, n_new, prev, ys->first, ys->last, 0,
        ys->est_milli / 1000
    };
    snprintf(path, sizeof(path), HISTORY_DIR "/year-%04d.dat", year);
    bool ok = file_finish(HISTORY_MAGIC('R','W','Y','R'), fields,
                          n_big ? genre_name(rows[0].genre) : "",
                          n_art_ranked
                          ? song_str(as_name[art_ranked[0]], HB_S_ARTIST) : "")
              && hb_write_file(path, file_data, file_size);
    if (ok)
        *size_out = file_size;
    hb_top_release(top);
    return ok;
}

/* All Time: the years' sums */
#define DECADES_MAX 100
static uint32_t *dec_sec, *dec_milli;  /* DECADES_MAX each, by hb_years() */
static uint8_t *dec_flags;

/* the years' sums, for All Time */
static struct at_sum
{
    uint64_t sec, est, plays, milli;
    uint32_t first, last, years;
    uint16_t flags;
} at;

static void alltime_sums(void)
{
    memset(&at, 0, sizeof(at));
    for (int y = 0; y < n_years; y++)
    {
        const struct year_sum *ys = &ysum[y];
        at.sec += ys->sec;
        at.est += ys->est;
        at.plays += ys->plays;
        at.milli += ys->est_milli;
        if (ys->first && (!at.first || ys->first < at.first))
            at.first = ys->first;
        if (ys->last > at.last)
            at.last = ys->last;
        at.years += ys->data;
        at.flags |= ys->flags & (HISTORY_YF_DATED | HISTORY_YF_ESTIMATED);
    }
    if (!at.sec && !at.plays && at.milli)
        at.flags |= HISTORY_YF_ALL_ESTIMATED;
}

/* the decades of release, of the ranked songs: first, a song's year */
static int dec_first, n_dec;

static void decades_add(uint32_t s, int y)
{
    if (y < 1000 || y / 10 < dec_first)
        return;
    const int d = y / 10 - dec_first;
    dec_sec[d] += sec_of(s);
    dec_milli[d] += milli_of(s);
    if (a_milli[s])
        dec_flags[d] = 0x01;
}

static bool alltime_finish(bool write, bool write_art, uint32_t stamp,
                           uint32_t *size_out, uint32_t *art_size_out,
                           uint32_t *repeat, uint32_t n_repeat,
                           uint32_t *list);

static bool alltime_aggregate(bool write, bool write_art, uint32_t stamp,
                              uint32_t *size_out, uint32_t *art_size_out)
{
    *size_out = *art_size_out = 0;
    scope_clear();
    memcpy(a_sec, t_sec, n_songs * sizeof(uint32_t));
    memcpy(a_cnt, t_cnt, n_songs * sizeof(uint32_t));
    memcpy(a_milli, t_milli, n_songs * sizeof(uint32_t));
    memcpy(a_est, t_est, n_songs * sizeof(uint32_t));
    memcpy(a_last, t_last, n_songs * sizeof(uint32_t));
    memcpy(bar_sec, t_bar_sec, T_BARS * sizeof(uint32_t));
    memcpy(bar_cnt, t_bar_cnt, T_BARS * sizeof(uint32_t));
    alltime_sums();
    if (!at.years)
        return true;
    total_sec = MIN(at.sec + at.est, 0xffffffffull);
    if (!scope_finish() || !scope_genres())
        return false;
    const size_t mark = hb_mark();
    uint32_t *repeat = hb_take((n_songs + 1) * sizeof(uint32_t));
    uint32_t *list = hb_take((n_songs + 1) * sizeof(uint32_t));
    if (!repeat || !list)
        return false;
    /* On Repeat: the songs of the days before the last play */
    uint32_t n_repeat = 0;
    if (last_dated)
    {
        const uint32_t to = last_dated;
        const uint32_t from = to > ON_REPEAT_DAYS * 86400u
                              ? to - ON_REPEAT_DAYS * 86400u : 0;
        for (int y = hb_year_of(from + 1); y <= hb_year_of(to); y++)
        {
            const size_t m = hb_mark();
            if (!year_records(y, false))
                return false;
            time_collect(repeat, &n_repeat, -1, 0, from, to);
            hb_release(m);
        }
        qsort(repeat, n_repeat, sizeof(uint32_t), cmp_list_song);
    }
    /* the decades of release */
    memset(dec_sec, 0, DECADES_MAX * sizeof(uint32_t));
    memset(dec_milli, 0, DECADES_MAX * sizeof(uint32_t));
    memset(dec_flags, 0, DECADES_MAX);
    dec_first = 0;
    int dec_last = -1;
    for (uint32_t i = 0; i < n_ranked; i++)
    {
        const int y = hb_le16(hb_song(songs, ranked[i]) + HB_S_YEAR);
        if (y < 1000)
            continue;
        if (!dec_first || y / 10 < dec_first)
            dec_first = y / 10;
        if (y / 10 > dec_last)
            dec_last = y / 10;
    }
    if (dec_last - dec_first >= DECADES_MAX)
        dec_first = dec_last - DECADES_MAX + 1;
    for (uint32_t i = 0; i < n_ranked; i++)
        decades_add(ranked[i], hb_le16(hb_song(songs, ranked[i]) + HB_S_YEAR));
    n_dec = dec_first ? dec_last - dec_first + 1 : 0;
    const bool ok = alltime_finish(write, write_art, stamp, size_out,
                                   art_size_out, repeat, n_repeat, list);
    hb_release(mark);
    return ok;
}

/* All Time's highlights, art and file, of what its scope holds */
static bool alltime_finish(bool write, bool write_art, uint32_t stamp,
                           uint32_t *size_out, uint32_t *art_size_out,
                           uint32_t *repeat, uint32_t n_repeat,
                           uint32_t *list)
{
    n_hl = 0;
    highlights(0, true);
#ifdef ITUNESDB_HAVE_ART
    if (write_art)
    {
        if (!art_write(HISTORY_ART_ALL_FILE, art_stamp(stamp)))
            return false;
        *art_size_out = art_size_of();
    }
#else
    (void)write_art;
#endif
    if (!write)
    {
        time_done(repeat, n_repeat);
        return true;
    }
    const size_t top = hb_top_mark();
    dir = hb_take_top(SECTIONS_MAX * sizeof(*dir));
    if (!dir)
        return false;
    n_dir = 0;
    out_open();
    write_songs(HISTORY_SEC_SONGS, 0, ranked, n_ranked, 100, false, false);
    write_artists(HISTORY_SEC_ARTISTS, 0, art_ranked, n_art_ranked, 100);
    write_albums(alb_ranked, n_alb_ranked, 100);
    for (uint32_t r = 0; r < n_big; r++)
        genre_albums(300 + r, rows[r].genre, 10);
    if (at.flags & HISTORY_YF_DATED)
    {
        write_bars(1, bar_sec + BAR_MONTH, bar_cnt + BAR_MONTH, NULL, 12);
        write_bars(2, bar_sec + BAR_HOUR, bar_cnt + BAR_HOUR, NULL, 24);
        write_bars(3, bar_sec + BAR_WDAY, bar_cnt + BAR_WDAY, NULL, 7);
    }
    if (n_dec)
    {
        uint32_t cnt[DECADES_MAX];
        for (int d = 0; d < n_dec; d++)
            cnt[d] = dec_milli[d] / 1000;
        write_bars(5, dec_sec, cnt, dec_flags, n_dec);
    }
    for (uint32_t r = 0; r < n_big; r++)
        genre_songs(300 + r, rows[r].genre, 25);
    write_songs(HISTORY_SEC_SONG_LIST, 510, repeat, n_repeat, 50, true, true);
    time_done(repeat, n_repeat);
    if (last_dated)
    {
        uint32_t n = 0;
        const uint32_t quiet = last_dated > FORGOTTEN_DAYS * 86400u
                               ? last_dated - FORGOTTEN_DAYS * 86400u : 0;
        for (uint32_t i = 0; i < n_ranked; i++)
        {
            const uint32_t s = ranked[i];
            if (milli_of(s) >= FORGOTTEN_PLAYS * 1000u && a_last[s] <= quiet)
                list[n++] = s;
        }
        write_songs(HISTORY_SEC_SONG_LIST, 511, list, n, 50, true, false);
    }
    for (int d = 0; d < n_dec; d++)
    {
        uint32_t n = 0;
        for (uint32_t i = 0; i < n_ranked; i++)
        {
            const int y = hb_le16(hb_song(songs, ranked[i]) + HB_S_YEAR);
            if (y >= 1000 && y / 10 == dec_first + d)
                list[n++] = ranked[i];
        }
        write_songs(HISTORY_SEC_SONG_LIST, 600 + d, list, n, 50, true, false);
    }
    for (uint32_t m = 0; m < n_small; m++)
        genre_songs(1000 + m, small[m], 10);
    for (uint32_t r = 0; r < n_big; r++)
        genre_artists(300 + r, rows[r].genre, 25);
    for (uint32_t m = 0; m < n_small; m++)
        genre_artists(1000 + m, small[m], 10);
    write_genre_rows(0);
    write_small_rows(0);
    write_highlights();
    /* the years */
    uint32_t ny = 0;
    for (int y = 0; y < n_years; y++)
        ny += ysum[y].data;
    if (ny && sec_begin(HISTORY_SEC_YEARS, 0, ny, ny * 16))
    {
        uint32_t i = 0;
        for (int y = 0; y < n_years; y++)
        {
            const struct year_sum *ys = &ysum[y];
            if (!ys->data)
                continue;
            uint8_t *p = sec_entries() + i++ * 16;
            hb_put16(p, in->first_year + y);
            hb_put16(p + 2, ys->flags);
            hb_put32(p + 4, ys->sec + ys->est);
            hb_put32(p + 8, ys->plays + ys->est_milli / 1000);
            hb_put32(p + 12, ys->top_artist_song != NO_INDEX
                             ? sec_str(song_str(ys->top_artist_song,
                                                HB_S_ARTIST)) : 0);
        }
        sec_end();
    }
    /* the genres over the years */
    uint32_t n = 0;
    for (uint32_t g = 0; g < n_shown; g++)
        if (gen_big[g])
            list[n++] = g;
    qsort(list, n, sizeof(uint32_t), cmp_genre);
    const size_t row = 12 + 4 * n_years;
    if (n && sec_begin(HISTORY_SEC_GENRE_YEARS, 0, n, n * row))
    {
        for (uint32_t i = 0; i < n; i++)
        {
            const uint32_t g = list[i];
            uint8_t *p = sec_entries() + i * row;
            hb_put32(p, sec_str(genre_name(g)));
            hb_put32(p + 4, gkey[g]);
            hb_put16(p + 8, in->first_year);
            hb_put16(p + 10, n_years);
            for (int y = 0; y < n_years; y++)
                hb_put32(p + 12 + y * 4, gen_sec_y[(size_t)y * n_shown + g]);
        }
        sec_end();
    }
    /* the artists of the years' tops */
    n = 0;
    for (uint32_t a = 0; a < n_art; a++)
        if (art_top100[a] && as_name[a] != NO_INDEX)
            list[n++] = a;
    qsort(list, n, sizeof(uint32_t), cmp_artist);
    const size_t arow = 8 + 4 * n_years;
    if (n && sec_begin(HISTORY_SEC_ARTIST_YEARS, 0, n, n * arow))
    {
        for (uint32_t i = 0; i < n; i++)
        {
            const uint32_t a = list[i];
            uint8_t *p = sec_entries() + i * arow;
            hb_put32(p, sec_str(song_str(as_name[a], HB_S_ARTIST)));
            hb_put16(p + 4, in->first_year);
            hb_put16(p + 6, n_years);
            for (int y = 0; y < n_years; y++)
                hb_put32(p + 8 + y * 4, art_sec_y[(size_t)y * n_art + a]);
        }
        sec_end();
    }
    if (n_ms && sec_begin(HISTORY_SEC_MILESTONES, 0, n_ms, n_ms * 16))
    {
        for (int i = 0; i < n_ms; i++)
        {
            uint8_t *p = sec_entries() + i * 16;
            p[0] = ms[i].kind;
            p[1] = 0;
            hb_put16(p + 2, 0);
            hb_put32(p + 4, ms[i].time);
            hb_put32(p + 8, gs(ms[i].song));
            hb_put32(p + 12, ms[i].value);
        }
        sec_end();
    }
    const uint32_t fields[14] = {
        stamp, 0, at.flags, MIN(at.sec, 0xffffffffull),
        MIN(at.est, 0xffffffffull), MIN(at.plays, 0xffffffffull), n_touched,
        n_art_ranked, at.years, 0, at.first, at.last,
        n_dec ? dec_first * 10 : 0, MIN(at.milli / 1000, 0xffffffffull)
    };
    bool ok = file_finish(HISTORY_MAGIC('R','W','A','T'), fields,
                          n_big ? genre_name(rows[0].genre) : "",
                          n_art_ranked
                          ? song_str(as_name[art_ranked[0]], HB_S_ARTIST) : "")
              && hb_write_file(HISTORY_ALLTIME_FILE, file_data, file_size);
    if (ok)
        *size_out = file_size;
    hb_top_release(top);
    return ok;
}

/** The years made on the disk (hd_years()) **/

/* hb_years() for a build on the disk (history_disk.c): each scope's songs,
   leaders and lists through sorted records (history_sort.h) in the build's
   buffers, by the rules above; then only the songs its lists and
   highlights name, a few thousand at most, laid out as the scope's songs
   (n_songs, songs, gen, a_*), each with its number in songs.dat (gsong),
   for the writers above. Its memory past the buffers: the artists',
   albums' and genres' tables, as above, and a bit a song. */

#define HY_BUCKETS 36           /* the time lists: 12 months, 24 hours */

struct hy_disk
{
    uint32_t n_all;             /* songs.dat's songs */
    uint8_t *music;             /* a bit a song */
    uint8_t *first_use;         /* a bit a firstseen row: its id's first */
    uint32_t first_rows;
    /* by song: what the years take of each (YS), firstseen's first rows
       (FR), the Mac's plays by year (MR), All Time's sums so far (AT);
       each source row's song, by row (FI, MI); the scope's leaders in
       order (RK) and each song's leader (LM) */
    struct xs_seq ys, fr, fi, mr, mi, at, rk, lm;
    /* the scope as laid out, and its names */
    struct hb_songs songs;
    struct hb_genres genres;
    char *pool;
    size_t pool_len, pool_cap;
    bool pool_fail;
    uint32_t name_off, name_at;  /* the last name read, and where it went */
    /* the ranked songs the lists take, in order */
    uint32_t *sel, n_sel;
    /* each pair's rank (pair_* hold the genres' first songs) */
    uint32_t *pair_rank;
    /* by genre: none, a big row's (1) or a small one's (2); and the
       genres' albums' (kind 1) and artists' (0) firsts */
    uint8_t *gkind;
    uint32_t *gg_first, *gg_n;
    uint32_t *gg_x, *gg_sec, *gg_milli, *gg_cover;
    /* a genre's artists' while its albums' are in tmp_*, and the lists */
    uint32_t *t2_sec, *t2_milli, *t2_cover, *list_a, *list_r;
    /* the time lists and On Repeat: songs, own plays, seconds */
    uint32_t tl_start[HY_BUCKETS + 1];
    uint32_t *tl_song, *tl_cnt, *tl_sec, n_tl;
    /* each album's cover song's path and whether it is on the iPod, for
       the art past the songs laid out */
    uint32_t *alb_path;
    uint8_t *alb_on;
    char cover_path[MAX_PATH];
    /* the milestones' songs while laid out */
    uint32_t ms_song[MILESTONES_MAX];
    bool laid;
};
static struct hy_disk hyd;
static struct hd *dh;

/* what the years take of a song (YS), by its number */
struct hy_song
{
    uint32_t s, len, k_artist, k_title, k_album, art, alb, path;
    uint16_t flags, year, gfirst, ratio;
    uint8_t gn, gflags, named, pad;
};

#define YCMP(a, b) ((a) < (b) ? -1 : (a) > (b))

static void ysort(struct xs_sort *q, uint32_t rec, xs_cmp cmp, int i)
{
    xs_sort_open(q, rec, cmp, dh->buf[i], dh->bsize);
}

static void yseq(struct xs_seq *q, uint32_t rec, int i)
{
    xs_seq_open(q, rec, dh->buf[i], dh->bsize);
}

static bool yread(struct xs_seq *q, int i)
{
    return xs_seq_unpark(q, dh->buf[i], dh->bsize);
}

/* a sequence read, parked again: its buffer and descriptor let go */
static bool yrest(struct xs_seq *q)
{
    return xs_seq_park(q) && !xs_failed();
}

/* a sort's records into a parked sequence through buffer i */
static bool ysorted(struct xs_sort *s, struct xs_seq *q, int i)
{
    if (!xs_sort_end(s))
        return false;
    yseq(q, s->rec, i);
    const void *r;
    while ((r = xs_sort_get(s)))
        xs_seq_put(q, r);
    xs_sort_close(s);
    return !xs_failed() && xs_seq_park(q);
}

static bool bit_of(const uint8_t *bits, uint32_t i)
{
    return bits[i / 8] & (1 << (i % 8));
}

static int cmp_y_u32(const void *pa, const void *pb)
{
    const uint32_t a = *(const uint32_t *)pa, b = *(const uint32_t *)pb;
    return YCMP(a, b);
}

static int cmp_y_u64(const void *pa, const void *pb)
{
    const uint64_t a = *(const uint64_t *)pa, b = *(const uint64_t *)pb;
    return YCMP(a, b);
}

/* each value once, of a sorted stream of values, into a table of the
   build's memory */
static void *unique_table(struct xs_sort *s, uint32_t *n_out)
{
    struct xs_seq once;
    *n_out = 0;
    if (!xs_sort_end(s))
        return NULL;
    yseq(&once, s->rec, 4);
    const uint8_t *r;
    uint8_t last[8];
    bool any = false;
    while ((r = xs_sort_get(s)))
    {
        if (any && !memcmp(last, r, s->rec))
            continue;
        memcpy(last, r, s->rec);
        any = true;
        xs_seq_put(&once, r);
        (*n_out)++;
    }
    const uint32_t rec = s->rec;
    xs_sort_close(s);
    uint8_t *t = hb_take(((size_t)*n_out + 1) * rec);
    if (!t || !xs_seq_rewind(&once))
    {
        xs_seq_close(&once);
        return NULL;
    }
    for (uint32_t i = 0; i < *n_out; i++)
    {
        const void *v = xs_seq_get(&once);
        if (!v)
            break;
        memcpy(t + (size_t)i * rec, v, rec);
    }
    xs_seq_close(&once);
    return xs_failed() ? NULL : t;
}

/* YS from SR, the music's bits, and the artists' and albums' keys */
static bool songs_setup(void)
{
    struct xs_sort ak, bk;
    const uint32_t n = hyd.n_all;
    hyd.music = hb_take(n / 8 + 1);
    if (!hyd.music || !yread(&dh->sr, 0))
        return false;
    memset(hyd.music, 0, n / 8 + 1);
    ysort(&ak, sizeof(uint32_t), cmp_y_u32, 1);
    ysort(&bk, sizeof(uint64_t), cmp_y_u64, 2);
    const struct hd_song *x;
    while ((x = xs_seq_get(&dh->sr)))
    {
        if (!(x->flags & HISTORY_SONG_NOT_MUSIC)
            && !(x->gflags & HISTORY_GENRE_NOT_MUSIC) && x->s < n)
            hyd.music[x->s / 8] |= 1 << (x->s % 8);
        if (x->named & HD_NAMED_ARTIST)
            xs_sort_put(&ak, &x->k_artist);
        if (x->named & HD_NAMED_ALBUM)
        {
            const uint64_t k = (uint64_t)x->k_album << 32 | x->k_aa;
            xs_sort_put(&bk, &k);
        }
    }
    if (!yrest(&dh->sr))
        return false;
    art_key = unique_table(&ak, &n_art);
    alb_key = unique_table(&bk, &n_alb);
    if (!art_key || !alb_key || !yread(&dh->sr, 0))
        return false;
    yseq(&hyd.ys, sizeof(struct hy_song), 1);
    while ((x = xs_seq_get(&dh->sr)))
    {
        struct hy_song y;
        memset(&y, 0, sizeof(y));
        y.s = x->s;
        y.len = x->len;
        y.k_artist = x->k_artist;
        y.k_title = x->k_title;
        y.k_album = x->k_album;
        y.art = (x->named & HD_NAMED_ARTIST)
                ? find_u32(art_key, n_art, x->k_artist) : NO_INDEX;
        y.alb = (x->named & HD_NAMED_ALBUM)
                ? find_u64(alb_key, n_alb,
                           (uint64_t)x->k_album << 32 | x->k_aa)
                : NO_INDEX;
        y.path = x->off[5];
        y.flags = x->flags;
        y.year = x->year;
        y.gfirst = x->gfirst;
        y.ratio = x->ratio;
        y.gn = x->gn;
        y.gflags = x->gflags;
        y.named = x->named;
        xs_seq_put(&hyd.ys, &y);
    }
    return yrest(&dh->sr) && xs_seq_park(&hyd.ys);
}

/* a source's row on its way to its song, by id */
struct hy_row { uint64_t id; uint32_t i, s; uint8_t row[24]; };

static int cmp_hy_row_id(const void *pa, const void *pb)
{
    const struct hy_row *a = pa, *b = pb;
    if (a->id != b->id)
        return YCMP(a->id, b->id);
    return YCMP(a->i, b->i);
}

static int cmp_hy_row_s(const void *pa, const void *pb)
{
    const struct hy_row *a = pa, *b = pb;
    if (a->s != b->s)
        return YCMP(a->s, b->s);
    return YCMP(a->i, b->i);
}

/* a row's song, by row */
struct hy_rs { uint32_t i, s; };

static int cmp_hy_rs(const void *pa, const void *pb)
{
    const struct hy_rs *a = pa, *b = pb;
    return YCMP(a->i, b->i);
}

/* the Mac's plays of a year and song, by (year, song) */
struct hy_mac { uint32_t year, s, milli, i; };

static int cmp_hy_mac(const void *pa, const void *pb)
{
    const struct hy_mac *a = pa, *b = pb;
    if (a->year != b->year)
        return YCMP(a->year, b->year);
    if (a->s != b->s)
        return YCMP(a->s, b->s);
    return YCMP(a->i, b->i);
}

static void row_put(const uint8_t *r, uint32_t i, void *data)
{
    struct hy_row x;
    x.id = hb_le64(r);
    x.i = i;
    x.s = NO_INDEX;
    memcpy(x.row, r, 24);
    xs_sort_put(data, &x);
}

/* the rows of a source, each with its id's song (byid), to fn in the order
   of their ids: first, the first row of its id */
static bool rows_songs(const char *name, uint32_t magic,
                       void (*fn)(struct hy_row *x, bool first, void *data),
                       void *data)
{
    struct xs_sort by_id;
    ysort(&by_id, sizeof(struct hy_row), cmp_hy_row_id, 0);
    hd_rows_each(name, 16, magic, 24, row_put, &by_id);
    if (!xs_sort_end(&by_id) || !yread(&dh->byid, 1))
        return false;
    const struct hd_id *b = xs_seq_get(&dh->byid);
    const struct hy_row *r;
    uint64_t last = 0;
    bool any = false;
    while ((r = xs_sort_get(&by_id)))
    {
        struct hy_row x = *r;
        while (b && b->key < x.id)
            b = xs_seq_get(&dh->byid);
        x.s = b && b->key == x.id ? (uint32_t)b->val : NO_INDEX;
        const bool first = !any || x.id != last;
        any = true;
        last = x.id;
        fn(&x, first, data);
    }
    xs_sort_close(&by_id);
    return yrest(&dh->byid);
}

struct hy_two { struct xs_sort a, b; int first, last; };

#define RANGE_IN(r, y) do { const int y_ = (y); \
        if (y_ >= 2000 && y_ < 2000 + HB_YEARS_MAX) { \
            if (!(r)->first || y_ < (r)->first) (r)->first = y_; \
            if (y_ > (r)->last) (r)->last = y_; } } while (0)

static void first_row_got(struct hy_row *x, bool first, void *data)
{
    struct hy_two *t = data;
    if (!first || x->i >= hyd.first_rows)
        return;
    hyd.first_use[x->i / 8] |= 1 << (x->i % 8);
    uint32_t d0, d1;
    if (hb_le32(x->row + 12) && hb_first_days(x->row, &d0, &d1))
    {
        RANGE_IN(t, hb_year_of(d0 * 86400));
        RANGE_IN(t, hb_year_of(d1 * 86400));
    }
    if (x->s == NO_INDEX)
        return;
    xs_sort_put(&t->a, x);
    const struct hy_rs rs = { x->i, x->s };
    xs_sort_put(&t->b, &rs);
}

static void mac_row_got(struct hy_row *x, bool first, void *data)
{
    (void)first;
    struct hy_two *t = data;
    const int year = mac_year(x->row);
    RANGE_IN(t, year);
    if (x->s == NO_INDEX || x->s >= hyd.n_all)
        return;
    const struct hy_rs rs = { x->i, x->s };
    xs_sort_put(&t->b, &rs);
    if (!bit_of(hyd.music, x->s))
        return;
    const struct hy_mac m = { year, x->s, hb_le16(x->row + 16) * 1000u, x->i };
    xs_sort_put(&t->a, &m);
}

/* firstseen's first rows of each id with their songs (FR, FI), the Mac's
   (MR, MI), and the years they and the plays files have */
static bool sources_setup(int *first, int *last)
{
    struct hy_two t;
    memset(&t, 0, sizeof(t));
    const uint32_t rows = dh->first_rows;
    hyd.first_rows = rows;
    hyd.first_use = hb_take(rows / 8 + 1);
    if (!hyd.first_use)
        return false;
    memset(hyd.first_use, 0, rows / 8 + 1);
    ysort(&t.a, sizeof(struct hy_row), cmp_hy_row_s, 2);
    ysort(&t.b, sizeof(struct hy_rs), cmp_hy_rs, 3);
    if (!rows_songs(HISTORY_FIRST_FILE, HISTORY_MAGIC('R','W','F','S'),
                    first_row_got, &t)
        || !ysorted(&t.a, &hyd.fr, 4) || !ysorted(&t.b, &hyd.fi, 4))
        return false;
    ysort(&t.a, sizeof(struct hy_mac), cmp_hy_mac, 2);
    ysort(&t.b, sizeof(struct hy_rs), cmp_hy_rs, 3);
    if (!rows_songs(HISTORY_MACPLAYS_FILE, HISTORY_MAGIC('R','W','M','P'),
                    mac_row_got, &t)
        || !ysorted(&t.a, &hyd.mr, 4) || !ysorted(&t.b, &hyd.mi, 4))
        return false;
    for (int y = 0; y < HB_YEARS_MAX; y++)
        if (dh->plays_have[y])
            RANGE_IN(&t, 2000 + y);
    *first = t.first;
    *last = t.last;
    return true;
}

/* A plays file's record by its key, and a play as year_records() merges
   them, by record */
struct hy_rec { uint64_t key; uint32_t i, start, heard, flags; };
struct hy_play { uint32_t i, s, start, heard, flags; };

static int cmp_hy_rec(const void *pa, const void *pb)
{
    const struct hy_rec *a = pa, *b = pb;
    if (a->key != b->key)
        return YCMP(a->key, b->key);
    return YCMP(a->i, b->i);
}

static int cmp_hy_play(const void *pa, const void *pb)
{
    const struct hy_play *a = pa, *b = pb;
    return YCMP(a->i, b->i);
}

static uint32_t rec_i;

static void rec_put(const uint8_t *r, void *data)
{
    const struct hy_rec x = { hb_le64(r), rec_i++, hb_le32(r + 8),
                              hb_le16(r + 12), r[14] };
    xs_sort_put(data, &x);
}

/* a year's records, each its song (into raw, by record), and its plays
   with a CUT one's rest merged in (into plays, by record) */
static bool year_resolve(int year, struct xs_sort *raw, struct xs_sort *plays)
{
    const int yi = year - 2000;
    struct xs_sort by_key;
    ysort(&by_key, sizeof(struct hy_rec), cmp_hy_rec, 0);
    rec_i = 0;
    if (yi >= 0 && yi < HB_YEARS_MAX && dh->plays_have[yi]
        && dh->plays_size[yi] >= HB_PLAYS_HEAD)
        hd_plays_each(yi, rec_put, &by_key);
    if (!xs_sort_end(&by_key) || !yread(&dh->res, 1))
        return false;
    const struct hd_key *k = xs_seq_get(&dh->res);
    const struct hy_rec *r;
    struct hy_play cur;
    uint64_t cur_key = 0;
    bool open = false;
    while ((r = xs_sort_get(&by_key)))
    {
        while (k && k->key < r->key)
            k = xs_seq_get(&dh->res);
        const uint32_t s = k && k->key == r->key ? k->song : NO_INDEX;
        if (raw)
        {
            const struct hy_rs x = { r->i, s };
            xs_sort_put(raw, &x);
        }
        if (!plays)
            continue;
        if (open && cur_key == r->key && (cur.flags & HISTORY_CUT)
            && (r->flags & HISTORY_CONTINUED))
        {
            cur.heard += r->heard;
            cur.flags = ((cur.flags | r->flags) & ~HISTORY_CUT)
                        | (r->flags & HISTORY_CUT);
            if (!cur.start)
                cur.start = r->start;
            continue;
        }
        if (open)
            xs_sort_put(plays, &cur);
        cur = (struct hy_play){ r->i, s, r->start, r->heard, r->flags };
        cur_key = r->key;
        open = true;
    }
    if (open && plays)
        xs_sort_put(plays, &cur);
    xs_sort_close(&by_key);
    return yrest(&dh->res);
}

/* a play of the year as year_records() leaves it: dated, of the music */
struct hy_r { uint32_t t, s, heard, cnt; };

static bool year_plays(int year, struct xs_seq *out, uint32_t *n_out)
{
    struct xs_sort plays;
    struct xs_seq m;
    *n_out = 0;
    ysort(&plays, sizeof(struct hy_play), cmp_hy_play, 2);
    if (!year_resolve(year, NULL, &plays) || !ysorted(&plays, &m, 3)
        || !yread(&m, 3))
        return false;
    /* the first dated: the time of those before it */
    uint32_t t0 = 0;
    const struct hy_play *p;
    while ((p = xs_seq_get(&m)))
        if (p->start && hb_year_of(p->start) == year)
        {
            t0 = p->start;
            break;
        }
    if (!yread(&m, 3))
        return false;
    yseq(out, sizeof(struct hy_r), 4);
    uint32_t prev = 0, n = 0;
    while ((p = xs_seq_get(&m)))
    {
        const uint32_t start = p->start && hb_year_of(p->start) == year
                               ? p->start : 0;
        if (start)
            prev = start;
        const uint32_t t = start ? start : prev ? prev : t0;
        if (p->s != NO_INDEX
            && (p->s >= hyd.n_all || !bit_of(hyd.music, p->s)))
            continue;
        const struct hy_r r = { t, p->s, p->heard,
                                (p->flags & HISTORY_COUNTED) ? 1 : 0 };
        xs_seq_put(out, &r);
        n++;
    }
    xs_seq_close(&m);
    *n_out = n;
    return !xs_failed() && xs_seq_park(out);
}

/* year_stamp()'s terms of the sources' rows, in their order, each with
   its song from FI or MI */
struct hy_stamp
{
    int year;
    uint32_t crc;
    uint8_t *ref;
    struct xs_seq *songs;
    const struct hy_rs *at;
};

static uint32_t row_song(struct hy_stamp *st, uint32_t i)
{
    while (st->at && st->at->i < i)
        st->at = xs_seq_get(st->songs);
    return st->at && st->at->i == i ? st->at->s : NO_INDEX;
}

static void ref_set(uint8_t *ref, uint32_t s)
{
    if (s != NO_INDEX && s < hyd.n_all)
        ref[s / 8] |= 1 << (s % 8);
}

static void mac_stamp(const uint8_t *row, uint32_t i, void *data)
{
    struct hy_stamp *st = data;
    if (mac_year(row) != st->year)
        return;
    st->crc = crc_32(row, 24, st->crc);
    ref_set(st->ref, row_song(st, i));
}

static void first_stamp(const uint8_t *row, uint32_t i, void *data)
{
    struct hy_stamp *st = data;
    uint32_t d0, d1;
    if (i >= hyd.first_rows || !bit_of(hyd.first_use, i)
        || !hb_le32(row + 12) || !hb_first_days(row, &d0, &d1)
        || d1 < hb_days_before_year(st->year)
        || d0 >= hb_days_before_year(st->year + 1))
        return;
    st->crc = crc_32(row, 24, st->crc);
    ref_set(st->ref, row_song(st, i));
}

static bool rows_stamp(const char *name, uint32_t magic, struct xs_seq *songs,
                       void (*fn)(const uint8_t *row, uint32_t i, void *data),
                       struct hy_stamp *st)
{
    if (!yread(songs, 2))
        return false;
    st->crc = 0xffffffff;
    st->songs = songs;
    st->at = xs_seq_get(songs);
    hd_rows_each(name, 16, magic, 24, fn, st);
    return yrest(songs);
}

/* year_stamp() of the build on the disk: 0 if it couldn't be read */
static uint32_t disk_stamp(int year, uint32_t prev, uint32_t *terms,
                           uint8_t *ref)
{
    const int yi = year - 2000;
    memset(ref, 0, (hyd.n_all + 7) / 8);
    uint32_t t = 0xffffffff;
    t = hb_crc32(t, dh->plays_size[yi]);
    t = hb_crc32(t, dh->plays_crc[yi]);
    terms[0] = t;
    uint32_t rc = 0xffffffff;
    struct xs_sort raw;
    ysort(&raw, sizeof(struct hy_rs), cmp_hy_rs, 2);
    if (!year_resolve(year, &raw, NULL) || !xs_sort_end(&raw))
        return 0;
    const struct hy_rs *x;
    while ((x = xs_sort_get(&raw)))
    {
        rc = hb_crc32(rc, x->s);
        ref_set(ref, x->s);
    }
    xs_sort_close(&raw);
    struct hy_stamp st = { year, 0, ref, NULL, NULL };
    if (!rows_stamp(HISTORY_MACPLAYS_FILE, HISTORY_MAGIC('R','W','M','P'),
                    &hyd.mi, mac_stamp, &st))
        return 0;
    terms[1] = st.crc;
    if (!rows_stamp(HISTORY_FIRST_FILE, HISTORY_MAGIC('R','W','F','S'),
                    &hyd.fi, first_stamp, &st))
        return 0;
    terms[2] = st.crc;
    uint32_t sc = hb_crc32(0xffffffff, rc);
    if (!yread(&dh->sr, 0))
        return 0;
    const struct hd_song *h;
    while ((h = xs_seq_get(&dh->sr)))
    {
        if (h->s >= hyd.n_all || !bit_of(ref, h->s))
            continue;
        uint8_t e[HISTORY_SONG_SIZE];
        hb_put64(e + HB_S_ID, h->id);
        hb_put32(e + HB_S_LENGTH, h->len);
        hb_put16(e + HB_S_YEAR, h->year);
        hb_put16(e + HB_S_FLAGS, h->flags);
        for (int k = 0; k < 6; k++)
            hb_put32(e + HB_S_TITLE + k * 4, h->off[k]);
        sc = hb_crc32(sc, h->s);
        sc = crc_32(e, HISTORY_SONG_SIZE, sc);
        sc = hb_crc32(sc, h->gflags | h->gn << 8);
        for (int k = 0; k < h->gn; k++)
            sc = hb_crc32(sc, dh->genres.members[h->gfirst + k]);
        sc = hb_crc32(sc, h->ratio);
    }
    if (!yrest(&dh->sr))
        return 0;
    terms[3] = sc;
    /* Last.fm's: none, as a year without */
    uint32_t x4 = 0xffffffff;
    x4 = hb_crc32(x4, HB_VERSION);
    x4 = hb_crc32(x4, year);
    x4 = hb_crc32(x4, year == in->current);
    x4 = hb_crc32(x4, in->table_crc);
    x4 = hb_crc32(x4, in->created);
    x4 = hb_crc32(x4, 0);
    terms[4] = x4;
    uint32_t stamp = hb_crc32(0xffffffff, prev);
    for (int i = 0; i < TERMS; i++)
        stamp = hb_crc32(stamp, terms[i]);
    return stamp ? stamp : 1;
}

/* a record's part of a song's sums, by song */
struct hy_part { uint32_t s, i, heard, cnt, t; };

static int cmp_hy_part(const void *pa, const void *pb)
{
    const struct hy_part *a = pa, *b = pb;
    if (a->s != b->s)
        return YCMP(a->s, b->s);
    return YCMP(a->i, b->i);
}

/* the year's plays (R): its sums, bars and milestones, as year_records()
   and year_aggregate() count them, and each song's part into parts */
static bool plays_pass(int year, struct xs_seq *r, struct xs_sort *parts)
{
    struct year_sum *ys = &ysum[year - in->first_year];
    static const uint32_t plays_at[] = { 100, 250, 500, 1000 };
    static const uint32_t minutes_at[] = { 10000, 50000, 100000 };
    ysort(parts, sizeof(struct hy_part), cmp_hy_part, 5);
    if (!yread(r, 0))
        return false;
    uint32_t i = 0;
    const struct hy_r *p;
    while ((p = xs_seq_get(r)))
    {
        const uint32_t s = p->s, t = p->t;
        if (t && !first_play_seen)
        {
            first_play_seen = true;
            if (n_ms < MILESTONES_MAX)
                ms[n_ms++] = (struct milestone){ HISTORY_MS_FIRST, t, s, 0 };
        }
        const uint64_t was_plays = cum_plays, was_secs = cum_secs;
        cum_plays += p->cnt;
        cum_secs += p->heard;
        for (size_t k = 0; k < ARRAYLEN(plays_at); k++)
            if (was_plays < plays_at[k] && cum_plays >= plays_at[k] && t
                && n_ms < MILESTONES_MAX)
                ms[n_ms++] = (struct milestone){ HISTORY_MS_PLAYS + k, t, s,
                                                 plays_at[k] };
        for (size_t k = 0; k < ARRAYLEN(minutes_at); k++)
            if (was_secs < minutes_at[k] * 60ull
                && cum_secs >= minutes_at[k] * 60ull && t
                && n_ms < MILESTONES_MAX)
                ms[n_ms++] = (struct milestone){ HISTORY_MS_MINUTES + k, t, s,
                                                 minutes_at[k] };
        ys->sec += p->heard;
        ys->plays += p->cnt;
        if (t)
        {
            struct hb_date d;
            hb_date(t, &d);
            ys->flags |= HISTORY_YF_DATED;
            if (!ys->first || t < ys->first)
                ys->first = t;
            if (t > ys->last)
                ys->last = t;
            const int bars[4] = { BAR_MONTH + d.month, BAR_HOUR + d.hour,
                                  BAR_WDAY + d.wday, BAR_DAY + d.yday };
            for (int b = 0; b < 4; b++)
            {
                bar_sec[bars[b]] += p->heard;
                bar_cnt[bars[b]] += p->cnt;
            }
        }
        if (s != NO_INDEX)
        {
            const struct hy_part x = { s, i, p->heard, p->cnt, t };
            xs_sort_put(parts, &x);
        }
        i++;
    }
    return yrest(r);
}

/* All Time's sums of a song so far, by song */
struct hy_at { uint32_t s, sec, cnt, milli, est, last, first_year; };

/* a song of the scope (a_* and what the steps take of it); as a leader,
   with its group's sums, and whether it is a discovery of the year */
struct hy_sc
{
    uint32_t s, sec, cnt, milli, est, first, last;
    uint32_t k_artist, k_title, k_album, len, art, alb, path;
    uint16_t flags, year, gfirst, first_year;
    uint8_t gn, gflags, named, disc;
};

static uint32_t sc_milli(const struct hy_sc *x)
{
    return x->cnt * 1000 + x->milli;
}

static uint32_t sc_sec(const struct hy_sc *x)
{
    return x->sec + x->est;
}

static int cmp_hy_group(const void *pa, const void *pb)
{
    const struct hy_sc *a = pa, *b = pb;
    if (a->k_artist != b->k_artist)
        return YCMP(a->k_artist, b->k_artist);
    if (a->k_title != b->k_title)
        return YCMP(a->k_title, b->k_title);
    if (a->k_album != b->k_album)
        return YCMP(a->k_album, b->k_album);
    return YCMP(a->s, b->s);
}

/* cmp_song()'s order */
static int cmp_hy_rank(const void *pa, const void *pb)
{
    const struct hy_sc *a = pa, *b = pb;
    const uint32_t ma = sc_milli(a), mb = sc_milli(b);
    if (ma != mb)
        return ma > mb ? -1 : 1;
    const uint32_t sa = sc_sec(a), sb = sc_sec(b);
    if (sa != sb)
        return sa > sb ? -1 : 1;
    return YCMP(a->s, b->s);
}

/* The scope's songs with their sums: a year's from its plays' parts (by
   song), the Mac's (MR) and firstseen's (FR) estimates, or All Time's
   (year 0) from AT; into group, and All Time's sums with the year's into
   at_out; each artist's and album's first song into as_name, al_name */
static bool scope_songs(int year, struct xs_sort *parts, struct xs_sort *group,
                        struct xs_seq *at_out)
{
    const bool all_time = !year;
    for (uint32_t a = 0; a < n_art; a++)
        as_name[a] = NO_INDEX;
    for (uint32_t b = 0; b < n_alb; b++)
        al_name[b] = NO_INDEX;
    if (!yread(&hyd.ys, 0) || !yread(&hyd.at, 1)
        || (!all_time && (!yread(&hyd.mr, 2) || !yread(&hyd.fr, 3)))
        || (parts && !xs_sort_end(parts)))
        return false;
    if (at_out)
        yseq(at_out, sizeof(struct hy_at), 4);
    const struct hy_at *t = xs_seq_get(&hyd.at);
    const struct hy_mac *m = all_time ? NULL : xs_seq_get(&hyd.mr);
    const struct hy_row *f = all_time ? NULL : xs_seq_get(&hyd.fr);
    const struct hy_part *p = parts ? xs_sort_get(parts) : NULL;
    while (m && m->year < (uint32_t)year)
        m = xs_seq_get(&hyd.mr);
    struct year_sum *ys = all_time ? NULL : &ysum[year - in->first_year];
    n_touched = 0;
    const struct hy_song *y;
    while ((y = xs_seq_get(&hyd.ys)))
    {
        const uint32_t s = y->s;
        struct hy_sc x;
        memset(&x, 0, sizeof(x));
        x.s = s;
        while (t && t->s < s)
            t = xs_seq_get(&hyd.at);
        struct hy_at o = { s, 0, 0, 0, 0, 0, 0 };
        if (t && t->s == s)
            o = *t;
        while (p && p->s < s)
            p = xs_sort_get(parts);
        for (; p && p->s == s; p = xs_sort_get(parts))
        {
            x.sec += p->heard;
            x.cnt += p->cnt;
            if (p->t && (!x.first || p->t < x.first))
                x.first = p->t;
            if (p->t > x.last)
                x.last = p->t;
        }
        while (m && m->year == (uint32_t)year && m->s < s)
            m = xs_seq_get(&hyd.mr);
        for (; m && m->year == (uint32_t)year && m->s == s;
             m = xs_seq_get(&hyd.mr))
            x.milli += m->milli;
        while (f && f->s < s)
            f = xs_seq_get(&hyd.fr);
        const bool music = s < hyd.n_all && bit_of(hyd.music, s);
        for (; f && f->s == s; f = xs_seq_get(&hyd.fr))
            if (music)
                x.milli += first_milli(f->row, year);
        if (all_time)
        {
            x.sec = o.sec;
            x.cnt = o.cnt;
            x.milli = o.milli;
            x.est = o.est;
            x.last = o.last;
        }
        else if (x.milli)
        {
            const uint32_t len = y->len ? y->len : HB_UNKNOWN_LENGTH;
            x.est = (uint64_t)x.milli * len / 1000 * y->ratio / 32768000u;
            ys->est += x.est;
            ys->est_milli += x.milli;
        }
        const bool touch = x.sec || x.cnt || x.milli || x.est;
        if (at_out && (touch || x.last || o.sec || o.cnt || o.milli || o.est
                       || o.last || o.first_year))
        {
            struct hy_at n = { s, o.sec + x.sec, o.cnt + x.cnt,
                               o.milli + x.milli, o.est + x.est,
                               MAX(o.last, x.last), o.first_year };
            if (touch && !n.first_year)
                n.first_year = year;
            xs_seq_put(at_out, &n);
        }
        if (!touch)
            continue;
        n_touched++;
        x.k_artist = y->k_artist;
        x.k_title = y->k_title;
        x.k_album = y->k_album;
        x.len = y->len;
        x.art = y->art;
        x.alb = y->alb;
        x.path = y->path;
        x.flags = y->flags;
        x.year = y->year;
        x.gfirst = y->gfirst;
        x.gn = y->gn;
        x.gflags = y->gflags;
        x.named = y->named;
        x.first_year = o.first_year;
        if (x.art != NO_INDEX && as_name[x.art] == NO_INDEX)
            as_name[x.art] = s;
        if (x.alb != NO_INDEX && al_name[x.alb] == NO_INDEX)
            al_name[x.alb] = s;
        xs_sort_put(group, &x);
    }
    if (parts)
        xs_sort_close(parts);
    if (!yrest(&hyd.ys) || !yrest(&hyd.at)
        || (!all_time && (!yrest(&hyd.mr) || !yrest(&hyd.fr))))
        return false;
    return !at_out || xs_seq_park(at_out);
}

/* a song's leader, by song, and whether the leader is on the iPod */
struct hy_lm { uint32_t s, leader, on; };

static int cmp_hy_lm(const void *pa, const void *pb)
{
    const struct hy_lm *a = pa, *b = pb;
    return YCMP(a->s, b->s);
}

static bool sc_on(const struct hy_sc *x)
{
    return x->flags & HISTORY_SONG_ON_IPOD;
}

/* a leader with its group's sums: into the artists' and albums' sums and
   the ranked */
static void lead_out(const struct hy_sc *d, struct xs_sort *ranked)
{
    if (d->art != NO_INDEX)
    {
        as_sec[d->art] += sc_sec(d);
        as_milli[d->art] += sc_milli(d);
    }
    if (d->alb != NO_INDEX)
    {
        al_sec[d->alb] += sc_sec(d);
        al_milli[d->alb] += sc_milli(d);
    }
    xs_sort_put(ranked, d);
}

/* group()'s leaders, of the scope's songs (group, by names): in a run of
   the same names, each song taken by the first leader before it within
   SAME_SONG_MS, else a leader. The leaders ranked into RK by cmp_song()'s
   order, every song's leader into LM, the artists' and albums' sums
   ranked. A run's leaders are held in a buffer: short of memory past it,
   as they are of lengths SAME_SONG_MS apart. */
static bool scope_leaders(struct xs_sort *group, int year)
{
    memset(as_sec, 0, n_art * sizeof(uint32_t));
    memset(as_milli, 0, n_art * sizeof(uint32_t));
    memset(al_sec, 0, n_alb * sizeof(uint32_t));
    memset(al_milli, 0, n_alb * sizeof(uint32_t));
    if (!xs_sort_end(group))
        return false;
    struct xs_sort ranked, by_s;
    ysort(&ranked, sizeof(struct hy_sc), cmp_hy_rank, 7);
    ysort(&by_s, sizeof(struct hy_lm), cmp_hy_lm, 8);
    struct hy_sc *lead = (struct hy_sc *)dh->buf[3];
    const uint32_t cap = dh->bsize / sizeof(struct hy_sc);
    uint32_t n = 0, ka = 0, kt = 0, kb = 0;
    bool any = false, named = false, room = true;
    const struct hy_sc *p;
    while (room && (p = xs_sort_get(group)))
    {
        struct hy_sc x = *p;
        if (!any || x.k_artist != ka || x.k_title != kt || x.k_album != kb)
        {
            for (uint32_t j = 0; j < n; j++)
                lead_out(&lead[j], &ranked);
            n = 0;
            any = true;
            ka = x.k_artist;
            kt = x.k_title;
            kb = x.k_album;
            named = x.named & HD_NAMED_TITLE;
        }
        const bool old = year && x.first_year && x.first_year < year;
        uint32_t l = NO_INDEX;
        for (uint32_t j = 0; named && j < n && l == NO_INDEX; j++)
        {
            const uint32_t la = lead[j].len, lb = x.len;
            if ((la > lb ? la - lb : lb - la) <= SAME_SONG_MS)
                l = j;
        }
        struct hy_lm m = { x.s, x.s, sc_on(&x) };
        if (l == NO_INDEX)
        {
            x.disc = !old;
            if (!named)
                lead_out(&x, &ranked);
            else if (n < cap)
                lead[n++] = x;
            else
                room = false;
        }
        else
        {
            struct hy_sc *d = &lead[l];
            d->sec += x.sec;
            d->cnt += x.cnt;
            d->milli += x.milli;
            d->est += x.est;
            if (x.first && (!d->first || x.first < d->first))
                d->first = x.first;
            if (x.last > d->last)
                d->last = x.last;
            if (old)
                d->disc = 0;
            m.leader = d->s;
            m.on = sc_on(d);
        }
        xs_sort_put(&by_s, &m);
    }
    for (uint32_t j = 0; room && j < n; j++)
        lead_out(&lead[j], &ranked);
    xs_sort_close(group);
    xs_seq_close(&hyd.rk);
    xs_seq_close(&hyd.lm);
    if (!room)
    {
        hb_short = true;
        xs_sort_close(&ranked);
        xs_sort_close(&by_s);
        return false;
    }
    if (!ysorted(&ranked, &hyd.rk, 4) || !ysorted(&by_s, &hyd.lm, 5))
        return false;
    entities_rank();
    return true;
}

/* an artist's share of a genre in its songs */
struct hy_tri { uint32_t a, g, rank, j, share; };

static int cmp_hy_tri(const void *pa, const void *pb)
{
    const struct hy_tri *a = pa, *b = pb;
    if (a->a != b->a)
        return YCMP(a->a, b->a);
    if (a->g != b->g)
        return YCMP(a->g, b->g);
    if (a->rank != b->rank)
        return YCMP(a->rank, b->rank);
    return YCMP(a->j, b->j);
}

/* a leader's share of a genre, by genre and the leaders' order */
struct hy_gg { uint32_t g, rank, j, s, share, milli, art, alb; };

static int cmp_hy_gg(const void *pa, const void *pb)
{
    const struct hy_gg *a = pa, *b = pb;
    if (a->g != b->g)
        return YCMP(a->g, b->g);
    if (a->rank != b->rank)
        return YCMP(a->rank, b->rank);
    return YCMP(a->j, b->j);
}

/* The leaders in order, once: the artists' and albums' covers (and the
   albums' paths), the decades' span (All Time) and the artists' genres'
   shares (tri) */
static bool rk_first(bool decades, int *dec_last, struct xs_sort *tri)
{
    for (uint32_t a = 0; a < n_art; a++)
        art_cover[a] = NO_INDEX;
    for (uint32_t b = 0; b < n_alb; b++)
    {
        alb_cover[b] = NO_INDEX;
        hyd.alb_on[b] = 0;
    }
    dec_first = 0;
    *dec_last = -1;
    if (!yread(&hyd.rk, 0))
        return false;
    uint32_t rank = 0;
    const struct hy_sc *x;
    while ((x = xs_seq_get(&hyd.rk)))
    {
        if (x->art != NO_INDEX && art_cover[x->art] == NO_INDEX)
            art_cover[x->art] = x->s;
        if (x->alb != NO_INDEX && alb_cover[x->alb] == NO_INDEX)
        {
            alb_cover[x->alb] = x->s;
            hyd.alb_path[x->alb] = x->path;
            hyd.alb_on[x->alb] = sc_on(x);
        }
        const int y = x->year;
        if (decades && y >= 1000)
        {
            if (!dec_first || y / 10 < dec_first)
                dec_first = y / 10;
            if (y / 10 > *dec_last)
                *dec_last = y / 10;
        }
        if (tri && x->art != NO_INDEX)
        {
            const uint32_t sec = sc_sec(x);
            for (int j = 0; j < x->gn; j++)
            {
                const struct hy_tri r = {
                    x->art, gen->members[x->gfirst + j], rank, j,
                    share_of(sec, x->gn, j) };
                xs_sort_put(tri, &r);
            }
        }
        rank++;
    }
    if (decades && *dec_last - dec_first >= DECADES_MAX)
        dec_first = *dec_last - DECADES_MAX + 1;
    return yrest(&hyd.rk);
}

/* scope_genres()'s artists' top genres, of the shares */
static bool art_genres(struct xs_sort *tri)
{
    if (!xs_sort_end(tri))
        return false;
    const struct hy_tri *t = xs_sort_get(tri);
    while (t)
    {
        const uint32_t a = t->a;
        uint32_t best = NO_INDEX, best_sec = 0;
        while (t && t->a == a)
        {
            const uint32_t g = t->g;
            uint32_t sum = 0;
            while (t && t->a == a && t->g == g)
            {
                sum += t->share;
                t = xs_sort_get(tri);
            }
            if (best == NO_INDEX || sum > best_sec)
            {
                best = g;
                best_sec = sum;
            }
        }
        if (a < n_art)
            art_genre[a] = best;
    }
    xs_sort_close(tri);
    return !xs_failed();
}

/* The leaders in order again: each one's shares of its genres (song_genres())
   into gg and g_sec, and the decades' sums (decades_add()) */
static bool rk_second(bool decades, struct xs_sort *gg)
{
    if (decades)
    {
        memset(dec_sec, 0, DECADES_MAX * sizeof(uint32_t));
        memset(dec_milli, 0, DECADES_MAX * sizeof(uint32_t));
        memset(dec_flags, 0, DECADES_MAX);
    }
    if (!yread(&hyd.rk, 0))
        return false;
    uint32_t rank = 0;
    const struct hy_sc *x;
    while ((x = xs_seq_get(&hyd.rk)))
    {
        const int y = x->year;
        if (decades && y >= 1000 && y / 10 >= dec_first)
        {
            const int d = y / 10 - dec_first;
            dec_sec[d] += sc_sec(x);
            dec_milli[d] += sc_milli(x);
            if (x->milli)
                dec_flags[d] = 0x01;
        }
        if (gg)
        {
            uint32_t gl[GENRE_MAX_VALUES];
            int k = 0;
            if (x->gn)
            {
                for (k = 0; k < x->gn; k++)
                    gl[k] = gen->members[x->gfirst + k];
            }
            else if ((x->gflags & HISTORY_GENRE_NONE) && x->art != NO_INDEX
                     && art_genre[x->art] != NO_INDEX)
                gl[k++] = art_genre[x->art];
            const uint32_t sec = sc_sec(x);
            for (int j = 0; j < k; j++)
            {
                const uint32_t g = gl[j];
                if (g >= n_shown)
                    continue;
                const struct hy_gg r = { g, rank, j, x->s,
                                         share_of(sec, k, j), sc_milli(x),
                                         x->art, x->alb };
                g_sec[g] += r.share;
                xs_sort_put(gg, &r);
            }
        }
        rank++;
    }
    return yrest(&hyd.rk);
}

/* The scope's ranks: covers, genres (scope_genres()) and decades; gg the
   leaders' genres, open if the genre table is */
static bool scope_ranks(bool decades, struct xs_sort *gg, bool *have_gg)
{
    for (uint32_t a = 0; a < n_art; a++)
        art_genre[a] = NO_INDEX;
    memset(g_sec, 0, n_shown * sizeof(uint32_t));
    memset(fam_sec, 0, GENRE_FAMILIES * sizeof(uint32_t));
    n_rows = n_big = n_small = n_pairs = 0;
    *have_gg = gen->have_table;
    struct xs_sort tri;
    int dec_last;
    if (*have_gg)
        ysort(&tri, sizeof(struct hy_tri), cmp_hy_tri, 1);
    if (!rk_first(decades, &dec_last, *have_gg ? &tri : NULL)
        || (*have_gg && !art_genres(&tri)))
        return false;
    n_dec = decades && dec_first ? dec_last - dec_first + 1 : 0;
    if (*have_gg)
        ysort(gg, sizeof(struct hy_gg), cmp_hy_gg, 2);
    if (!rk_second(decades, *have_gg ? gg : NULL))
        return false;
    if (*have_gg)
        genre_rows();
    return true;
}

/* a genre's entity: its share of the genre's seconds, the plays of its
   songs there, and its first song there */
static void ent_add(uint32_t *list, uint32_t *n, uint32_t *sec,
                    uint32_t *milli, uint32_t *cover, uint32_t x,
                    const struct hy_gg *p)
{
    if (cover[x] == NO_INDEX)
    {
        cover[x] = p->s;
        sec[x] = milli[x] = 0;
        list[(*n)++] = x;
    }
    sec[x] += p->share;
    milli[x] += p->milli;
}

/* genre_group()'s first max of a genre's entities, into gg_* */
static uint32_t ent_take(uint32_t g, int kind, uint32_t *list, uint32_t n,
                         uint32_t *sec, uint32_t *milli, uint32_t *cover,
                         uint32_t max, uint32_t at)
{
    share = sec;
    share_key64 = kind ? alb_key : NULL;
    share_key32 = kind ? NULL : art_key;
    qsort(list, n, sizeof(uint32_t), cmp_share);
    const uint32_t k = MIN(n, max);
    hyd.gg_first[g * 2 + kind] = at;
    hyd.gg_n[g * 2 + kind] = k;
    for (uint32_t i = 0; i < k; i++)
    {
        const uint32_t x = list[i];
        hyd.gg_x[at + i] = x;
        hyd.gg_sec[at + i] = sec[x];
        hyd.gg_milli[at + i] = milli[x];
        hyd.gg_cover[at + i] = cover[x];
    }
    for (uint32_t i = 0; i < n; i++)
        cover[list[i]] = NO_INDEX;
    return at + k;
}

/* The genres' lists: the first songs of each row's genre (pair_*, as the
   writers take 25 of a big one and 10 of a small one), its first albums
   (10, big) and artists (25 big, 10 small) */
static bool gg_lists(struct xs_sort *gg)
{
    memset(hyd.gkind, 0, n_shown + 1);
    for (uint32_t r = 0; r < n_big; r++)
        hyd.gkind[rows[r].genre] = 1;
    for (uint32_t m = 0; m < n_small; m++)
        hyd.gkind[small[m]] = 2;
    const uint32_t np_max = n_big * 25 + n_small * 10 + 1;
    const uint32_t ng_max = n_big * 35 + n_small * 10 + 1;
    if (!(pair_song = hb_take(np_max * sizeof(uint32_t)))
        || !(pair_share = hb_take(np_max * sizeof(uint32_t)))
        || !(hyd.pair_rank = hb_take(np_max * sizeof(uint32_t)))
        || !(hyd.gg_x = hb_take(ng_max * sizeof(uint32_t)))
        || !(hyd.gg_sec = hb_take(ng_max * sizeof(uint32_t)))
        || !(hyd.gg_milli = hb_take(ng_max * sizeof(uint32_t)))
        || !(hyd.gg_cover = hb_take(ng_max * sizeof(uint32_t))))
        return false;
    memset(pair_n, 0, (n_shown + 1) * sizeof(uint32_t));
    memset(hyd.gg_n, 0, (n_shown + 1) * 2 * sizeof(uint32_t));
    if (!xs_sort_end(gg))
        return false;
    uint32_t np = 0, ng = 0;
    const struct hy_gg *p = xs_sort_get(gg);
    while (p)
    {
        const uint32_t g = p->g;
        const int kind = hyd.gkind[g];
        const uint32_t k = kind == 1 ? 25 : kind == 2 ? 10 : 0;
        uint32_t na = 0, nr = 0;
        pair_start[g] = np;
        for (; p && p->g == g; p = xs_sort_get(gg))
        {
            if (pair_n[g] < k && np < np_max)
            {
                pair_song[np] = p->s;
                pair_share[np] = p->share;
                hyd.pair_rank[np++] = p->rank;
                pair_n[g]++;
            }
            if (kind == 1 && p->alb != NO_INDEX)
                ent_add(hyd.list_a, &na, tmp_sec, tmp_milli, tmp_cover,
                        p->alb, p);
            if (kind && p->art != NO_INDEX)
                ent_add(hyd.list_r, &nr, hyd.t2_sec, hyd.t2_milli,
                        hyd.t2_cover, p->art, p);
        }
        if (kind == 1)
            ng = ent_take(g, 1, hyd.list_a, na, tmp_sec, tmp_milli, tmp_cover,
                          10, ng);
        if (kind)
            ng = ent_take(g, 0, hyd.list_r, nr, hyd.t2_sec, hyd.t2_milli,
                          hyd.t2_cover, kind == 1 ? 25 : 10, ng);
    }
    n_pairs = np;
    xs_sort_close(gg);
    return !xs_failed();
}

/* a record's song's leader, in a bucket of the time lists */
struct hy_tl { uint32_t bucket, leader, i, heard, cnt, on; };
/* a leader's own plays and seconds in a bucket, in cmp_list_song()'s
   order */
struct hy_ts { uint32_t bucket, cnt, sec, leader, on; };

static int cmp_hy_tl(const void *pa, const void *pb)
{
    const struct hy_tl *a = pa, *b = pb;
    if (a->bucket != b->bucket)
        return YCMP(a->bucket, b->bucket);
    if (a->leader != b->leader)
        return YCMP(a->leader, b->leader);
    return YCMP(a->i, b->i);
}

static int cmp_hy_ts(const void *pa, const void *pb)
{
    const struct hy_ts *a = pa, *b = pb;
    if (a->bucket != b->bucket)
        return YCMP(a->bucket, b->bucket);
    if (a->cnt != b->cnt)
        return a->cnt > b->cnt ? -1 : 1;
    if (a->sec != b->sec)
        return a->sec > b->sec ? -1 : 1;
    return YCMP(a->leader, b->leader);
}

/* time_collect()'s lists of the records (rs, hy_part by song): by month
   and hour (by_time), else one; each bucket's first 25 (months), 10
   (hours) or 50 of those on the iPod (On Repeat) into tl_* */
static bool own_lists(struct xs_sort *rs, bool by_time)
{
    const int buckets = by_time ? HY_BUCKETS : 1;
    const uint32_t most = by_time ? 12 * 25 + 24 * 10 : 50;
    hyd.n_tl = 0;
    if (!(hyd.tl_song = hb_take((most + 1) * sizeof(uint32_t)))
        || !(hyd.tl_cnt = hb_take((most + 1) * sizeof(uint32_t)))
        || !(hyd.tl_sec = hb_take((most + 1) * sizeof(uint32_t))))
        return false;
    if (!xs_sort_end(rs) || !yread(&hyd.lm, 0))
        return false;
    struct xs_sort raw, sums;
    ysort(&raw, sizeof(struct hy_tl), cmp_hy_tl, 1);
    const struct hy_lm *m = xs_seq_get(&hyd.lm);
    const struct hy_part *p;
    while ((p = xs_sort_get(rs)))
    {
        while (m && m->s < p->s)
            m = xs_seq_get(&hyd.lm);
        if (!m || m->s != p->s)
            continue;
        struct hy_tl x = { 0, m->leader, p->i, p->heard, p->cnt, m->on };
        if (by_time)
        {
            struct hb_date d;
            hb_date(p->t, &d);
            x.bucket = d.month;
            xs_sort_put(&raw, &x);
            x.bucket = 12 + d.hour;
        }
        xs_sort_put(&raw, &x);
    }
    xs_sort_close(rs);
    if (!yrest(&hyd.lm) || !xs_sort_end(&raw))
        return false;
    ysort(&sums, sizeof(struct hy_ts), cmp_hy_ts, 2);
    const struct hy_tl *r = xs_sort_get(&raw);
    while (r)
    {
        struct hy_ts t = { r->bucket, 0, 0, r->leader, r->on };
        for (; r && r->bucket == t.bucket && r->leader == t.leader;
             r = xs_sort_get(&raw))
        {
            t.cnt += r->cnt;
            t.sec += r->heard;
        }
        xs_sort_put(&sums, &t);
    }
    xs_sort_close(&raw);
    if (!xs_sort_end(&sums))
        return false;
    uint32_t b_at = 0, in_b = 0;
    hyd.tl_start[0] = 0;
    const struct hy_ts *t;
    while ((t = xs_sort_get(&sums)))
    {
        for (; b_at < t->bucket && b_at < (uint32_t)buckets; b_at++)
        {
            hyd.tl_start[b_at + 1] = hyd.n_tl;
            in_b = 0;
        }
        const uint32_t max = !by_time ? 50 : t->bucket < 12 ? 25 : 10;
        if (in_b >= max || (!by_time && !t->on) || hyd.n_tl >= most)
            continue;
        hyd.tl_song[hyd.n_tl] = t->leader;
        hyd.tl_cnt[hyd.n_tl] = t->cnt;
        hyd.tl_sec[hyd.n_tl++] = t->sec;
        in_b++;
    }
    for (; b_at < (uint32_t)buckets; b_at++)
        hyd.tl_start[b_at + 1] = hyd.n_tl;
    xs_sort_close(&sums);
    return !xs_failed();
}

/* the year's dated records of a song, by song, for its time lists */
static bool year_lists(struct xs_seq *r)
{
    struct xs_sort rs;
    ysort(&rs, sizeof(struct hy_part), cmp_hy_part, 5);
    if (!yread(r, 0))
        return false;
    uint32_t i = 0;
    const struct hy_r *p;
    for (; (p = xs_seq_get(r)); i++)
        if (p->t && p->s != NO_INDEX && (p->heard || p->cnt))
        {
            const struct hy_part x = { p->s, i, p->heard, p->cnt, p->t };
            xs_sort_put(&rs, &x);
        }
    return yrest(r) && own_lists(&rs, true);
}

/* On Repeat: the songs of the days before the last play, by All Time's
   leaders */
static bool repeat_list(void)
{
    hyd.n_tl = 0;
    if (!last_dated)
        return true;
    const uint32_t to = last_dated;
    const uint32_t from = to > ON_REPEAT_DAYS * 86400u
                          ? to - ON_REPEAT_DAYS * 86400u : 0;
    struct xs_sort rs;
    ysort(&rs, sizeof(struct hy_part), cmp_hy_part, 5);
    uint32_t i = 0;
    for (int y = hb_year_of(from + 1); y <= hb_year_of(to); y++)
    {
        struct xs_seq r;
        uint32_t n;
        if (!year_plays(y, &r, &n) || !yread(&r, 0))
            return false;
        const struct hy_r *p;
        for (; (p = xs_seq_get(&r)); i++)
            if (p->t && p->s != NO_INDEX && (p->heard || p->cnt)
                && p->t > from && p->t <= to)
            {
                const struct hy_part x = { p->s, i, p->heard, p->cnt, p->t };
                xs_sort_put(&rs, &x);
            }
        xs_seq_close(&r);
    }
    return own_lists(&rs, false);
}

/* a song the scope's lists name: with its sums (has), or for its names */
struct hy_cand { uint32_t s, has, sec, cnt, milli, est, last, disc; };

static int cmp_hy_cand(const void *pa, const void *pb)
{
    const struct hy_cand *a = pa, *b = pb;
    if (a->s != b->s)
        return YCMP(a->s, b->s);
    return a->has > b->has ? -1 : a->has < b->has;
}

static void cand_put(struct xs_sort *cs, uint32_t s)
{
    if (s == NO_INDEX)
        return;
    const struct hy_cand c = { s, 0, 0, 0, 0, 0, 0, 0 };
    xs_sort_put(cs, &c);
}

/* The leaders the lists take, in order (sel): the first 100, those of
   the writers' lists of songs on the iPod (500 and 501 of a year; 511
   and 600 on of All Time), and the genres' (pair_*): into cs with their
   sums */
static bool rk_select(bool all_time, struct xs_sort *cs)
{
    const uint32_t most = 100 + 150 + (all_time ? 50 * n_dec : 0);
    uint32_t *pr = hb_take((n_pairs + 1) * sizeof(uint32_t));
    uint8_t *dec_on = hb_take(DECADES_MAX);
    if (!(hyd.sel = hb_take((most + 1) * sizeof(uint32_t))) || !pr
        || !dec_on)
        return false;
    memcpy(pr, hyd.pair_rank, n_pairs * sizeof(uint32_t));
    qsort(pr, n_pairs, sizeof(uint32_t), cmp_u32);
    memset(dec_on, 0, DECADES_MAX);
    const uint32_t quiet = last_dated > FORGOTTEN_DAYS * 86400u
                           ? last_dated - FORGOTTEN_DAYS * 86400u : 0;
    hyd.n_sel = 0;
    if (!yread(&hyd.rk, 0))
        return false;
    uint32_t rank = 0, on = 0, found = 0, forgot = 0, pi = 0;
    const struct hy_sc *x;
    for (; (x = xs_seq_get(&hyd.rk)); rank++)
    {
        bool take = rank < 100;
        const bool ipod = sc_on(x);
        if (!all_time && ipod)
        {
            if (on < 50 && ++on)
                take = true;
            if (x->disc && found < 100 && ++found)
                take = true;
        }
        else if (all_time && ipod)
        {
            if (last_dated && forgot < 50
                && sc_milli(x) >= FORGOTTEN_PLAYS * 1000u && x->last <= quiet
                && ++forgot)
                take = true;
            const int y = x->year;
            if (y >= 1000 && y / 10 >= dec_first && y / 10 - dec_first < n_dec
                && dec_on[y / 10 - dec_first] < 50
                && ++dec_on[y / 10 - dec_first])
                take = true;
        }
        if (take && hyd.n_sel < most)
            hyd.sel[hyd.n_sel++] = x->s;
        while (pi < n_pairs && pr[pi] < rank)
            pi++;
        if (take || (pi < n_pairs && pr[pi] == rank))
        {
            const struct hy_cand c = { x->s, 1, x->sec, x->cnt, x->milli,
                                       x->est, x->last, x->disc };
            xs_sort_put(cs, &c);
        }
    }
    return yrest(&hyd.rk);
}

/* every other song the writers name: the artists' and albums' of their
   lists, the genres' covers, the time lists', the milestones' */
static void names_put(bool all_time, struct xs_sort *cs)
{
    for (uint32_t i = 0; i < MIN(100u, n_art_ranked); i++)
    {
        cand_put(cs, as_name[art_ranked[i]]);
        cand_put(cs, art_cover[art_ranked[i]]);
    }
    for (uint32_t i = 0; i < MIN(100u, n_alb_ranked); i++)
    {
        cand_put(cs, al_name[alb_ranked[i]]);
        cand_put(cs, alb_cover[alb_ranked[i]]);
    }
    if (!all_time)
        for (uint32_t i = 0; i < MIN(200u, n_new); i++)
        {
            cand_put(cs, as_name[disc_list[i]]);
            cand_put(cs, art_cover[disc_list[i]]);
        }
    for (uint32_t g = 0; g < n_shown; g++)
        for (int kind = 0; kind < 2; kind++)
            for (uint32_t i = 0; i < hyd.gg_n[g * 2 + kind]; i++)
            {
                const uint32_t at = hyd.gg_first[g * 2 + kind] + i;
                const uint32_t x = hyd.gg_x[at];
                cand_put(cs, kind ? al_name[x] : as_name[x]);
                cand_put(cs, hyd.gg_cover[at]);
            }
    for (uint32_t i = 0; i < hyd.n_tl; i++)
        cand_put(cs, hyd.tl_song[i]);
    for (int i = 0; i < n_ms; i++)
        cand_put(cs, ms[i].song);
    if (all_time)
    {
        for (int y = 0; y < n_years; y++)
            cand_put(cs, ysum[y].top_artist_song);
        for (uint32_t a = 0; a < n_art; a++)
            if (art_top100[a])
                cand_put(cs, as_name[a]);
    }
}

/* a name read into the scope's pool, at its song's field */
static void name_got(const struct hd_name *r, const char *str, size_t len,
                     void *data)
{
    (void)data;
    uint8_t *e = hyd.songs.entries + (size_t)r->s * HISTORY_SONG_SIZE;
    if (!len)
        return;
    if (r->off != hyd.name_off || !hyd.name_at)
    {
        if (hyd.pool_len + len + 1 > hyd.pool_cap)
        {
            const size_t more = MAX(16384, (hyd.pool_len + len + 1
                                            - hyd.pool_cap + 7) & ~7);
            char *p = hb_take(more);
            if (!p || p != hyd.pool + hyd.pool_cap)
            {
                hyd.pool_fail = true;
                return;
            }
            hyd.pool_cap += more;
        }
        hyd.name_off = r->off;
        hyd.name_at = hyd.pool_len;
        memcpy(hyd.pool + hyd.pool_len, str, len + 1);
        hyd.pool_len += len + 1;
    }
    hb_put32(e + HB_S_TITLE + r->f * 4, hyd.name_at);
}

/* The songs of cs laid out as the scope's: n_songs, songs and gen, their
   sums in a_*, disc; gsong their numbers in songs.dat */
static bool layout(struct xs_sort *cs)
{
    if (!xs_sort_end(cs))
        return false;
    const uint32_t most = cs->count + 1;
    uint32_t *g = hb_take(most * sizeof(uint32_t));
    uint8_t *e = hb_take((size_t)most * HISTORY_SONG_SIZE);
#define TAKE(p, n) ((p) = hb_take((size_t)(n) * sizeof(*(p))))
    if (!g || !e || !TAKE(a_sec, most) || !TAKE(a_cnt, most)
        || !TAKE(a_milli, most) || !TAKE(a_est, most) || !TAKE(a_first, most)
        || !TAKE(a_last, most) || !TAKE(disc, most) || !TAKE(l_cnt, most)
        || !TAKE(l_sec, most) || !TAKE(l_mark, most)
        || !TAKE(hyd.genres.first, most) || !TAKE(hyd.genres.n, most)
        || !TAKE(hyd.genres.flags, most))
        return false;
#undef TAKE
    memset(e, 0, (size_t)most * HISTORY_SONG_SIZE);
    memset(l_cnt, 0, most * sizeof(uint32_t));
    memset(l_sec, 0, most * sizeof(uint32_t));
    memset(l_mark, 0, most);
    hyd.songs.entries = e;
    struct xs_sort req;
    ysort(&req, sizeof(struct hd_name), hd_cmp_name, 2);
    if (!yread(&dh->sr, 0))
        return false;
    const struct hd_song *h = xs_seq_get(&dh->sr);
    uint32_t c = 0;
    const struct hy_cand *x;
    while ((x = xs_sort_get(cs)))
    {
        if (c && g[c - 1] == x->s)
            continue;
        while (h && h->s < x->s)
            h = xs_seq_get(&dh->sr);
        if (!h || h->s != x->s)
            continue;
        g[c] = x->s;
        uint8_t *p = e + (size_t)c * HISTORY_SONG_SIZE;
        hb_put64(p + HB_S_ID, h->id);
        hb_put32(p + HB_S_LENGTH, h->len);
        hb_put16(p + HB_S_YEAR, h->year);
        hb_put16(p + HB_S_FLAGS, h->flags);
        a_sec[c] = x->sec;
        a_cnt[c] = x->cnt;
        a_milli[c] = x->milli;
        a_est[c] = x->est;
        a_first[c] = 0;
        a_last[c] = x->last;
        disc[c] = x->disc;
        hyd.genres.first[c] = h->gfirst;
        hyd.genres.n[c] = h->gn;
        hyd.genres.flags[c] = h->gflags;
        static const uint8_t fields[] = { 0, 1, 2, 3, 5 };
        for (size_t k = 0; k < sizeof(fields); k++)
        {
            const struct hd_name r = { h->off[fields[k]], c, fields[k], 0 };
            xs_sort_put(&req, &r);
        }
        c++;
    }
    xs_sort_close(cs);
    if (!yrest(&dh->sr) || !xs_sort_end(&req))
        return false;
    hyd.pool = hb_take(8);
    if (!hyd.pool)
        return false;
    hyd.pool[0] = 0;
    hyd.pool_len = 1;
    hyd.pool_cap = 8;
    hyd.pool_fail = false;
    hyd.name_off = hyd.name_at = 0;
    const bool walked = hd_pool_walk(&req, name_got, NULL);
    xs_sort_close(&req);
    if (!walked || hyd.pool_fail)
        return false;
    hyd.songs.count = c;
    hyd.songs.pool = hyd.pool;
    hyd.songs.pool_used = hyd.pool_len;
    n_songs = c;
    gsong = g;
    return true;
}

/* a song of songs.dat as laid out, NO_INDEX if it isn't */
static uint32_t cix(uint32_t s)
{
    return s == NO_INDEX ? NO_INDEX : find_u32(gsong, n_songs, s);
}

/* The scope's lists, as laid out: what the writers take; ms and the
   years' artists' songs saved in keep, as they are again after */
static bool lists_laid(bool all_time, uint32_t *keep)
{
    if (!(ranked = hb_take((hyd.n_sel + 1) * sizeof(uint32_t))))
        return false;
    for (uint32_t i = 0; i < hyd.n_sel; i++)
        ranked[i] = cix(hyd.sel[i]);
    n_ranked = hyd.n_sel;
    for (uint32_t a = 0; a < n_art; a++)
    {
        as_name[a] = cix(as_name[a]);
        art_cover[a] = cix(art_cover[a]);
    }
    for (uint32_t b = 0; b < n_alb; b++)
    {
        al_name[b] = cix(al_name[b]);
        alb_cover[b] = cix(alb_cover[b]);
    }
    for (uint32_t p = 0; p < n_pairs; p++)
        pair_song[p] = cix(pair_song[p]);
    for (uint32_t g = 0; g < n_shown; g++)
        for (int kind = 0; kind < 2; kind++)
            for (uint32_t i = 0; i < hyd.gg_n[g * 2 + kind]; i++)
            {
                const uint32_t at = hyd.gg_first[g * 2 + kind] + i;
                hyd.gg_cover[at] = cix(hyd.gg_cover[at]);
            }
    for (uint32_t i = 0; i < hyd.n_tl; i++)
        hyd.tl_song[i] = cix(hyd.tl_song[i]);
    for (int i = 0; i < n_ms; i++)
    {
        hyd.ms_song[i] = ms[i].song;
        ms[i].song = cix(ms[i].song);
    }
    hyd.laid = true;
    if (all_time)
        for (int y = 0; y < n_years; y++)
        {
            keep[y] = ysum[y].top_artist_song;
            ysum[y].top_artist_song = cix(keep[y]);
        }
    return true;
}

static void lists_back(bool all_time, const uint32_t *keep)
{
    for (int i = 0; hyd.laid && i < n_ms; i++)
        ms[i].song = hyd.ms_song[i];
    if (all_time && keep && hyd.laid)
        for (int y = 0; y < n_years; y++)
            ysum[y].top_artist_song = keep[y];
    hyd.laid = false;
    gsong = NULL;
    n_songs = hyd.n_all;
    hyd.songs.count = 0;
}

/* the lists of a scope ranked (gg its genres', if have_gg): laid out as
   the writers take them; keep for lists_back() */
static bool scope_lists(bool all_time, bool tl, struct xs_seq *r,
                        struct xs_sort *gg, bool have_gg, uint32_t **keep)
{
    *keep = NULL;
    hyd.n_tl = 0;
    if (have_gg && !gg_lists(gg))
        return false;
    if (!have_gg)
    {
        hyd.pair_rank = NULL;
        memset(hyd.gg_n, 0, (n_shown + 1) * 2 * sizeof(uint32_t));
    }
    if (all_time ? !repeat_list() : tl && !year_lists(r))
        return false;
    struct xs_sort cs;
    ysort(&cs, sizeof(struct hy_cand), cmp_hy_cand, 1);
    if (!rk_select(all_time, &cs))
        return false;
    names_put(all_time, &cs);
    if (all_time && !(*keep = hb_take((n_years + 1) * sizeof(uint32_t))))
        return false;
    return layout(&cs) && lists_laid(all_time, *keep);
}

static void disk_time_list(int what, int which, uint32_t *list, uint32_t *n)
{
    const int b = what == 0 ? which : 12 + which;
    for (uint32_t i = hyd.tl_start[b]; i < hyd.tl_start[b + 1]; i++)
    {
        const uint32_t c = hyd.tl_song[i];
        if (c == NO_INDEX)
            continue;
        list[(*n)++] = c;
        l_cnt[c] = hyd.tl_cnt[i];
        l_sec[c] = hyd.tl_sec[i];
    }
}

static uint32_t disk_genre_group(uint32_t g, bool albums, uint32_t *list)
{
    const int kind = albums ? 1 : 0;
    const uint32_t at = hyd.gg_first[g * 2 + kind], n = hyd.gg_n[g * 2 + kind];
    for (uint32_t i = 0; i < n; i++)
    {
        const uint32_t x = hyd.gg_x[at + i];
        list[i] = x;
        tmp_sec[x] = hyd.gg_sec[at + i];
        tmp_milli[x] = hyd.gg_milli[at + i];
        tmp_cover[x] = hyd.gg_cover[at + i];
    }
    return n;
}

#ifdef ITUNESDB_HAVE_ART
static void cover_got(const struct hd_name *r, const char *str, size_t len,
                      void *data)
{
    (void)r;
    (void)data;
    if (len < sizeof(hyd.cover_path))
        memcpy(hyd.cover_path, str, len + 1);
}

/* the path of a ranked album's cover song past those laid out */
static const char *disk_cover_path(uint32_t b)
{
    if (b >= n_alb || !hyd.alb_on[b])
        return NULL;
    struct xs_sort req;
    ysort(&req, sizeof(struct hd_name), hd_cmp_name, 0);
    const struct hd_name r = { hyd.alb_path[b], 0, 5, 0 };
    hyd.cover_path[0] = 0;
    xs_sort_put(&req, &r);
    if (xs_sort_end(&req))
        hd_pool_walk(&req, cover_got, NULL);
    xs_sort_close(&req);
    return hyd.cover_path;
}
#endif

/* year_aggregate() on the disk */
static bool ydisk_year(int yi, bool write, bool write_art, uint32_t stamp,
                       uint32_t *size_out, uint32_t *art_size_out)
{
    const int year = in->first_year + yi;
    struct year_sum *ys = &ysum[yi];
    memset(ys, 0, sizeof(*ys));
    ys->top_artist_song = NO_INDEX;
    *size_out = 0;
    *art_size_out = 0;
    memset(bar_sec, 0, BARS * sizeof(uint32_t));
    memset(bar_cnt, 0, BARS * sizeof(uint32_t));
    const size_t mark = hb_mark();
    struct xs_seq r, at_new;
    struct xs_sort parts, group, gg;
    uint32_t n_rec_y;
    if (!year_plays(year, &r, &n_rec_y) || !plays_pass(year, &r, &parts))
        return false;
    ysort(&group, sizeof(struct hy_sc), cmp_hy_group, 6);
    if (!scope_songs(year, &parts, &group, &at_new))
        return false;
    xs_seq_close(&hyd.at);
    hyd.at = at_new;
    ys->data = n_rec_y > 0 || ys->est_milli > 0;
    if (ys->est_milli)
        ys->flags |= HISTORY_YF_ESTIMATED;
    if (year == in->current)
        ys->flags |= HISTORY_YF_CURRENT;
    all_est = !n_rec_y && ys->est_milli;
    if (all_est)
        ys->flags |= HISTORY_YF_ALL_ESTIMATED;
    for (int b = 0; b < BAR_DAY; b++)
    {
        t_bar_sec[b] += bar_sec[b];
        t_bar_cnt[b] += bar_cnt[b];
    }
    if (ys->last > last_dated)
        last_dated = ys->last;
    total_sec = ys->sec + ys->est;
    bool have_gg;
    if (!scope_leaders(&group, year) || !scope_ranks(false, &gg, &have_gg))
        return false;
    year_artists(yi);
    year_genres(yi);
    bool ok = true;
    if ((write || write_art) && ys->data)
    {
        const bool tl = write && (ys->flags & HISTORY_YF_DATED) && !all_est;
        uint32_t *keep;
        ok = scope_lists(false, tl, &r, &gg, have_gg, &keep)
             && year_finish(yi, write, write_art, stamp, size_out,
                            art_size_out);
        lists_back(false, keep);
    }
    else if (have_gg)
        xs_sort_close(&gg);
    xs_seq_close(&r);
    hb_release(mark);
    return ok && !xs_failed();
}

/* alltime_aggregate() on the disk */
static bool ydisk_alltime(bool write, bool write_art, uint32_t stamp,
                          uint32_t *size_out, uint32_t *art_size_out)
{
    *size_out = *art_size_out = 0;
    memset(bar_sec, 0, BARS * sizeof(uint32_t));
    memset(bar_cnt, 0, BARS * sizeof(uint32_t));
    memcpy(bar_sec, t_bar_sec, T_BARS * sizeof(uint32_t));
    memcpy(bar_cnt, t_bar_cnt, T_BARS * sizeof(uint32_t));
    alltime_sums();
    if (!at.years)
        return true;
    total_sec = MIN(at.sec + at.est, 0xffffffffull);
    const size_t mark = hb_mark();
    struct xs_sort group, gg;
    bool have_gg;
    ysort(&group, sizeof(struct hy_sc), cmp_hy_group, 6);
    if (!scope_songs(0, NULL, &group, NULL) || !scope_leaders(&group, 0)
        || !scope_ranks(true, &gg, &have_gg))
        return false;
    uint32_t *keep;
    bool ok = scope_lists(true, false, NULL, &gg, have_gg, &keep);
    if (ok)
    {
        const uint32_t nl = MAX(MAX(n_songs, n_shown), MAX(n_art, n_alb)) + 1;
        uint32_t *list = hb_take(nl * sizeof(uint32_t));
        uint32_t *repeat = hb_take((hyd.n_tl + 1) * sizeof(uint32_t));
        ok = list && repeat;
        uint32_t n_repeat = 0;
        for (uint32_t i = 0; ok && i < hyd.n_tl; i++)
        {
            const uint32_t c = hyd.tl_song[i];
            if (c == NO_INDEX)
                continue;
            repeat[n_repeat++] = c;
            l_cnt[c] = hyd.tl_cnt[i];
            l_sec[c] = hyd.tl_sec[i];
        }
        ok = ok && alltime_finish(write, write_art, stamp, size_out,
                                  art_size_out, repeat, n_repeat, list);
    }
    lists_back(true, keep);
    hb_release(mark);
    return ok && !xs_failed();
}

bool hd_years(struct hd *h, struct hb_input *in_)
{
    dh = h;
    memset(&hyd, 0, sizeof(hyd));
    hyd.n_all = h->songs;
    hyd.genres.members = h->genres.members;
    hyd.genres.table = h->genres.table;
    hyd.genres.have_table = h->genres.have_table;
    struct xs_seq *const qs[] = { &hyd.ys, &hyd.fr, &hyd.fi, &hyd.mr,
                                  &hyd.mi, &hyd.at, &hyd.rk, &hyd.lm };
    for (size_t i = 0; i < ARRAYLEN(qs); i++)
        xs_seq_open(qs[i], 1, NULL, 0);
    hyd.at.rec = sizeof(struct hy_at);
    disk = &hyd;
    const bool ok = hb_years(in_);
    for (size_t i = 0; i < ARRAYLEN(qs); i++)
        xs_seq_close(qs[i]);
    disk = NULL;
    gsong = NULL;
    return ok && !xs_failed();
}

/* the disk's tables of the whole phase, past those of both */
static bool disk_tables(uint32_t nx)
{
#define TAKE(p, n) ((p) = hb_take((size_t)(n) * sizeof(*(p))))
    if (!TAKE(hyd.gkind, n_shown + 1) || !TAKE(hyd.gg_first, (n_shown + 1) * 2)
        || !TAKE(hyd.gg_n, (n_shown + 1) * 2) || !TAKE(hyd.t2_sec, nx)
        || !TAKE(hyd.t2_milli, nx) || !TAKE(hyd.t2_cover, nx)
        || !TAKE(hyd.list_a, nx) || !TAKE(hyd.list_r, nx)
        || !TAKE(hyd.alb_path, nx) || !TAKE(hyd.alb_on, nx))
        return false;
#undef TAKE
    for (uint32_t x = 0; x < nx; x++)
        hyd.t2_cover[x] = NO_INDEX;
    memset(hyd.alb_on, 0, nx);
    return true;
}

/* A cache as written before: whole, of this stamp and size; without the
   memory to tell, made again */
static bool cache_ok(const char *path, uint32_t magic, uint16_t head,
                     uint32_t stamp, int stamp_at, uint32_t size)
{
    if (!size)
        return false;
    const size_t top = hb_top_mark();
    uint8_t *d = hb_take_top(size + 8);
    if (!d)
        hb_short = false;
    bool ok = false;
    int fd = d ? open(path, O_RDONLY) : -1;
    if (fd >= 0)
    {
        ok = ffilesize(fd) == (off_t)size && read(fd, d, size) == (ssize_t)size
             && size >= head && hb_le32(d) == magic && hb_le16(d + 6) == head
             && hb_le32(d + 12) == crc_32(d + 16, size - 16, 0xffffffff)
             && hb_le32(d + stamp_at) == stamp;
        close(fd);
    }
    hb_top_release(top);
    return ok;
}

static const uint8_t *old_row(int year)
{
    if (!in->state)
        return NULL;
    const uint32_t n = hb_le32(in->state + 8);
    for (uint32_t i = 0; i < n; i++)
    {
        const uint8_t *r = in->state + HISTORY_STATE_HEAD + i * HISTORY_STATE_ROW;
        if ((size_t)(r - in->state) + HISTORY_STATE_ROW > in->state_size)
            break;
        if (hb_le16(r) == year)
            return r;
    }
    return NULL;
}

static void note_rebuilt(const char *fmt, int year, const char *why)
{
    const size_t len = strlen(in->rebuilt);
    if (len + 16 < sizeof(in->rebuilt))
        snprintf(in->rebuilt + len, sizeof(in->rebuilt) - len, fmt, year, why);
}

static void remove_year(int year)
{
    char path[MAX_PATH];
    snprintf(path, sizeof(path), HISTORY_DIR "/year-%04d.dat", year);
    remove(path);
    snprintf(path, sizeof(path), HISTORY_DIR "/art-%04d.dat", year);
    remove(path);
}

static int cmp_first(const void *pa, const void *pb)
{
    const uint64_t *a = pa, *b = pb;
    if (a[0] != b[0])
        return a[0] < b[0] ? -1 : 1;
    return a[1] < b[1] ? -1 : a[1] > b[1];
}

/* the sources' years, and firstseen's first row of each id (first_use) */
static bool memory_sources(int *first_out, int *last_out)
{
    int first = 0, last = 0;
    /* firstseen's first row of each id */
    first_use = hb_take(in->first_rows + 1);
    if (!first_use)
        return false;
    {
        const size_t top = hb_top_mark();
        uint64_t *pairs = hb_take_top((in->first_rows + 1) * 16);
        if (!pairs)
            return false;
        for (uint32_t i = 0; i < in->first_rows; i++)
        {
            pairs[i * 2] = hb_le64(in->first + i * 24);
            pairs[i * 2 + 1] = i;
        }
        qsort(pairs, in->first_rows, 16, cmp_first);
        memset(first_use, 0, in->first_rows + 1);
        for (uint32_t i = 0; i < in->first_rows; i++)
            if (!i || pairs[i * 2] != pairs[(i - 1) * 2])
                first_use[pairs[i * 2 + 1]] = 1;
        hb_top_release(top);
    }

    /* the years */
#define RANGE(y) do { const int y_ = (y); \
        if (y_ >= 2000 && y_ < 2000 + HB_YEARS_MAX) { \
            if (!first || y_ < first) first = y_; \
            if (y_ > last) last = y_; } } while (0)
    for (int y = 0; y < HB_YEARS_MAX; y++)
        if (in->plays[y] || (in->lastfm_plays && in->lastfm_plays[y]))
            RANGE(2000 + y);
    for (uint32_t i = 0; i < in->mac_rows; i++)
        RANGE(mac_year(in->mac + i * 24));
    for (uint32_t i = 0; i < in->first_rows; i++)
    {
        uint32_t d0, d1;
        const uint8_t *row = in->first + i * 24;
        if (first_use[i] && hb_le32(row + 12)
            && hb_first_days(row, &d0, &d1))
        {
            RANGE(hb_year_of(d0 * 86400));
            RANGE(hb_year_of(d1 * 86400));
        }
    }
#undef RANGE
    *first_out = first;
    *last_out = last;
    return true;
}

/* each song's names' keys, artist, album and whether it is music */
static bool songs_tables(void)
{
    music = hb_take(n_songs + 1);
    art_of = hb_take((n_songs + 1) * sizeof(uint32_t));
    alb_of = hb_take((n_songs + 1) * sizeof(uint32_t));
    k_artist = hb_take((n_songs + 1) * sizeof(uint32_t));
    k_title = hb_take((n_songs + 1) * sizeof(uint32_t));
    k_album = hb_take((n_songs + 1) * sizeof(uint32_t));
    art_key = hb_take((n_songs + 1) * sizeof(uint32_t));
    alb_key = hb_take((n_songs + 1) * sizeof(uint64_t));
    if (!music || !art_of || !alb_of || !k_artist || !k_title || !k_album
        || !art_key || !alb_key)
        return false;
    n_art = n_alb = 0;
    for (uint32_t s = 0; s < n_songs; s++)
    {
        const uint16_t flags = hb_le16(hb_song(songs, s) + HB_S_FLAGS);
        music[s] = !(flags & HISTORY_SONG_NOT_MUSIC)
                   && !(gen->flags[s] & HISTORY_GENRE_NOT_MUSIC);
        k_artist[s] = hb_key(song_str(s, HB_S_ARTIST));
        k_title[s] = hb_key(song_str(s, HB_S_TITLE));
        k_album[s] = hb_key(song_str(s, HB_S_ALBUM));
        if (*song_str(s, HB_S_ARTIST))
            art_key[n_art++] = k_artist[s];
        if (*song_str(s, HB_S_ALBUM))
            alb_key[n_alb++] = (uint64_t)k_album[s] << 32
                               | hb_key(album_artist_str(s));
    }
    qsort(art_key, n_art, sizeof(uint32_t), cmp_u32);
    qsort(alb_key, n_alb, sizeof(uint64_t), cmp_u64);
    uint32_t u = 0;
    for (uint32_t i = 0; i < n_art; i++)
        if (!u || art_key[u - 1] != art_key[i])
            art_key[u++] = art_key[i];
    n_art = u;
    u = 0;
    for (uint32_t i = 0; i < n_alb; i++)
        if (!u || alb_key[u - 1] != alb_key[i])
            alb_key[u++] = alb_key[i];
    n_alb = u;
    for (uint32_t s = 0; s < n_songs; s++)
    {
        art_of[s] = *song_str(s, HB_S_ARTIST)
                    ? find_u32(art_key, n_art, k_artist[s]) : NO_INDEX;
        alb_of[s] = *song_str(s, HB_S_ALBUM)
                    ? find_u64(alb_key, n_alb, (uint64_t)k_album[s] << 32
                                               | hb_key(album_artist_str(s)))
                    : NO_INDEX;
    }
    return true;
}

bool hb_years(struct hb_input *in_)
{
    in = in_;
    songs = disk ? &hyd.songs : in->songs;
    gen = disk ? &hyd.genres : in->genres;
    n_songs = disk ? hyd.n_all : songs->count;
    in->rebuilt[0] = 0;
    in->first_year = in->last_year = 0;
    in->rows = NULL;
    in->alltime_stamp = in->alltime_size = 0;
    in->art_all_stamp = in->art_all_size = 0;
    n_ms = 0;
    cum_plays = cum_secs = 0;
    first_play_seen = false;
    last_dated = 0;
    /* the fixed arrays, for the whole phase */
    t_bar_sec = hb_take(T_BARS * sizeof(uint32_t));
    t_bar_cnt = hb_take(T_BARS * sizeof(uint32_t));
    bar_sec = hb_take(BARS * sizeof(uint32_t));
    bar_cnt = hb_take(BARS * sizeof(uint32_t));
    ms = hb_take(MILESTONES_MAX * sizeof(*ms));
    fam_sec = hb_take(GENRE_FAMILIES * sizeof(uint32_t));
    dec_sec = hb_take(DECADES_MAX * sizeof(uint32_t));
    dec_milli = hb_take(DECADES_MAX * sizeof(uint32_t));
    dec_flags = hb_take(DECADES_MAX);
    if (!t_bar_sec || !t_bar_cnt || !bar_sec || !bar_cnt || !ms || !fam_sec
        || !dec_sec || !dec_milli || !dec_flags)
        return false;
    memset(t_bar_sec, 0, T_BARS * sizeof(uint32_t));
    memset(t_bar_cnt, 0, T_BARS * sizeof(uint32_t));

    int first = 0, last = 0;
    if (disk)
    {
        if (!songs_setup() || !sources_setup(&first, &last))
            return false;
    }
    else if (!memory_sources(&first, &last))
        return false;
    /* caches of years no longer in the range, and of none */
    if (in->state)
    {
        const uint32_t n = hb_le32(in->state + 8);
        for (uint32_t i = 0; i < n; i++)
        {
            const uint8_t *r = in->state + HISTORY_STATE_HEAD
                               + i * HISTORY_STATE_ROW;
            if ((size_t)(r - in->state) + HISTORY_STATE_ROW > in->state_size)
                break;
            const int y = hb_le16(r);
            if (!first || y < first || y > last)
                remove_year(y);
        }
    }
    if (!first)
    {
        remove(HISTORY_ALLTIME_FILE);
        remove(HISTORY_ART_ALL_FILE);
        return true;
    }
    in->first_year = first;
    in->last_year = last;
    n_years = last - first + 1;
    in->rows = hb_take((size_t)n_years * HISTORY_STATE_ROW);
    uint8_t *ref = hb_take((n_songs + 8) / 8);
    uint8_t *want = hb_take(n_years * 2);
    uint32_t *stamps = hb_take(n_years * sizeof(uint32_t));
    if (!in->rows || !ref || !want || !stamps)
        return false;
    memset(in->rows, 0, (size_t)n_years * HISTORY_STATE_ROW);

    /* each year's stamp, and whether its caches are as it says */
    uint32_t prev = 0, all = hb_crc32(0xffffffff, HB_VERSION);
    all = hb_crc32(hb_crc32(all, first), last);
    bool any = false;
    for (int yi = 0; yi < n_years; yi++)
    {
        const int year = first + yi;
        uint32_t terms[TERMS];
        const uint32_t stamp = disk ? disk_stamp(year, prev, terms, ref)
                                    : year_stamp(year, prev, terms, ref);
        if (!stamp)
            return false;
        stamps[yi] = stamp;
        all = hb_crc32(all, stamp);
        uint8_t *row = in->rows + yi * HISTORY_STATE_ROW;
        hb_put16(row, year);
        hb_put32(row + HISTORY_SR_PLAYS_SIZE, in->plays_size[year - 2000]);
        hb_put32(row + HISTORY_SR_PLAYS_CRC, in->plays_crc[year - 2000]);
        hb_put32(row + HISTORY_SR_STAMP, stamp);
        for (int t = 0; t < TERMS; t++)
            hb_put32(row + HISTORY_SR_TERMS + t * 4, terms[t]);
        const uint8_t *o = old_row(year);
        char path[MAX_PATH];
        snprintf(path, sizeof(path), HISTORY_DIR "/year-%04d.dat", year);
        const bool data = o && (hb_le16(o + 2) & HISTORY_SR_FLAG_DATA);
        const bool same = o && hb_le32(o + HISTORY_SR_STAMP) == stamp;
        const bool year_ok = same
            && (!data || cache_ok(path, HISTORY_MAGIC('R','W','Y','R'),
                                  HISTORY_YEAR_HEAD, stamp, HISTORY_YH_STAMP,
                                  hb_le32(o + HISTORY_SR_SIZE)));
        bool art_ok = same;
#ifdef ITUNESDB_HAVE_ART
        snprintf(path, sizeof(path), HISTORY_DIR "/art-%04d.dat", year);
        art_ok = same
            && (!data || cache_ok(path, HISTORY_MAGIC('R','W','A','R'),
                                  HISTORY_ART_HEAD, art_stamp(stamp), 24,
                                  hb_le32(o + HISTORY_SR_ART_SIZE)));
#endif
        want[yi * 2] = !year_ok;
        want[yi * 2 + 1] = !art_ok;
        any |= !year_ok || !art_ok;
        if (year_ok)
        {
            hb_put16(row + 2, data ? HISTORY_SR_FLAG_DATA : 0);
            hb_put32(row + HISTORY_SR_SIZE, hb_le32(o + HISTORY_SR_SIZE));
        }
        if (art_ok && data)
        {
            hb_put32(row + HISTORY_SR_ART, art_stamp(stamp));
            hb_put32(row + HISTORY_SR_ART_SIZE,
                     hb_le32(o + HISTORY_SR_ART_SIZE));
        }
        prev = stamp;
    }
    all |= 1;
    in->alltime_stamp = all;
    const uint8_t *st = in->state;
    const bool all_ok = st && hb_le32(st + HISTORY_ST_ALLTIME) == all
        && cache_ok(HISTORY_ALLTIME_FILE, HISTORY_MAGIC('R','W','A','T'),
                    HISTORY_YEAR_HEAD, all, HISTORY_YH_STAMP,
                    hb_le32(st + HISTORY_ST_ALLTIME_SIZE));
    bool art_all_ok = all_ok;
#ifdef ITUNESDB_HAVE_ART
    art_all_ok = st && hb_le32(st + HISTORY_ST_ART_ALL) == art_stamp(all)
        && cache_ok(HISTORY_ART_ALL_FILE, HISTORY_MAGIC('R','W','A','R'),
                    HISTORY_ART_HEAD, art_stamp(all), 24,
                    hb_le32(st + HISTORY_ST_ART_ALL_SIZE));
#endif
    if (!any && all_ok && art_all_ok)
    {
        in->alltime_size = hb_le32(st + HISTORY_ST_ALLTIME_SIZE);
        in->art_all_stamp = hb_le32(st + HISTORY_ST_ART_ALL);
        in->art_all_size = hb_le32(st + HISTORY_ST_ART_ALL_SIZE);
        return true;
    }

    /* every year made, in order, for what each takes of those before */
    if (!disk && !songs_tables())
        return false;
    n_shown = gen->have_table ? gen->table.shown_count : 0;
    const uint32_t nx = MAX(MAX(n_art, n_alb), 1) + 1;
    /* a song's genres, or its artist's one */
    size_t n_pair_max = 1;
    for (uint32_t s = 0; !disk && s < n_songs; s++)
        n_pair_max += MAX(gen->n[s], 1);
#define TAKE(p, n) ((p) = hb_take((size_t)(n) * sizeof(*(p))))
    if (!disk && (!TAKE(a_sec, n_songs + 1) || !TAKE(a_cnt, n_songs + 1)
        || !TAKE(a_milli, n_songs + 1) || !TAKE(a_est, n_songs + 1)
        || !TAKE(a_first, n_songs + 1) || !TAKE(a_last, n_songs + 1)
        || !TAKE(leader, n_songs + 1) || !TAKE(touched, n_songs + 1)
        || !TAKE(ranked, n_songs + 1) || !TAKE(disc, n_songs + 1)
        || !TAKE(l_cnt, n_songs + 1) || !TAKE(l_sec, n_songs + 1)
        || !TAKE(l_mark, n_songs + 1)
        || !TAKE(t_sec, n_songs + 1) || !TAKE(t_cnt, n_songs + 1)
        || !TAKE(t_milli, n_songs + 1) || !TAKE(t_est, n_songs + 1)
        || !TAKE(t_last, n_songs + 1) || !TAKE(song_first, n_songs + 1)
        || !TAKE(pair_song, n_pair_max) || !TAKE(pair_share, n_pair_max)))
        return false;
    if (!TAKE(as_sec, nx) || !TAKE(as_milli, nx) || !TAKE(as_name, nx)
        || !TAKE(al_sec, nx) || !TAKE(al_milli, nx) || !TAKE(al_name, nx)
        || !TAKE(art_ranked, nx) || !TAKE(alb_ranked, nx)
        || !TAKE(art_cover, nx) || !TAKE(alb_cover, nx)
        || !TAKE(art_genre, nx) || !TAKE(art_first, nx)
        || !TAKE(art_top10, nx) || !TAKE(art_top100, nx)
        || !TAKE(disc_list, nx) || !TAKE(tmp_sec, nx) || !TAKE(tmp_milli, nx)
        || !TAKE(tmp_cover, nx)
        || !TAKE(g_sec, n_shown + 1) || !TAKE(gkey, n_shown + 1)
        || !TAKE(gfamily, n_shown + 1) || !TAKE(gen_big, n_shown + 1)
        || !TAKE(g_order, n_shown + 1) || !TAKE(small, n_shown + 1)
        || !TAKE(pair_start, n_shown + 1) || !TAKE(pair_n, n_shown + 1)
        || !TAKE(rows, ROWS_MAX)
        || !TAKE(art_sec_y, (size_t)n_years * nx)
        || !TAKE(gen_sec_y, (size_t)n_years * (n_shown + 1))
        || !TAKE(ysum, n_years))
        return false;
#undef TAKE
    if (disk && !disk_tables(nx))
        return false;
    if (!disk)
    {
        memset(t_sec, 0, n_songs * sizeof(uint32_t));
        memset(t_cnt, 0, n_songs * sizeof(uint32_t));
        memset(t_milli, 0, n_songs * sizeof(uint32_t));
        memset(t_est, 0, n_songs * sizeof(uint32_t));
        memset(t_last, 0, n_songs * sizeof(uint32_t));
        memset(song_first, 0, n_songs * sizeof(uint16_t));
        memset(l_cnt, 0, n_songs * sizeof(uint32_t));
        memset(l_sec, 0, n_songs * sizeof(uint32_t));
        memset(l_mark, 0, n_songs);
    }
    memset(art_first, 0, nx * sizeof(uint16_t));
    memset(art_top10, 0, nx * sizeof(uint16_t));
    memset(art_top100, 0, nx);
    memset(gen_big, 0, n_shown + 1);
    memset(art_sec_y, 0, (size_t)n_years * nx * sizeof(uint32_t));
    memset(gen_sec_y, 0, (size_t)n_years * (n_shown + 1) * sizeof(uint32_t));
    for (uint32_t x = 0; x < nx; x++)
        tmp_cover[x] = NO_INDEX;
    /* the genres' keys and families */
    if (n_shown)
    {
        const size_t top = hb_top_mark();
        struct genre_work *w = hb_take_top(sizeof(struct genre_work));
        char *key = hb_take_top(1024);
        if (!w || !key)
            return false;
        for (uint32_t g = 0; g < n_shown; g++)
        {
            const char *name = genre_name(g);
            const int len = genre_key(w, name, strlen(name), key, 1024);
            gkey[g] = len >= 0 ? genre_hash(key, len) : 0;
            gfamily[g] = gen->table.shown[g * 8 + 4];
        }
        hb_top_release(top);
    }
    if (in->total)
        *in->total += n_years + 1;
    for (int yi = 0; yi < n_years; yi++)
    {
        const int year = first + yi;
        uint32_t size, art_size;
        if (!(disk ? ydisk_year : year_aggregate)(yi, want[yi * 2],
                                                  want[yi * 2 + 1], stamps[yi],
                                                  &size, &art_size))
            return false;
        uint8_t *row = in->rows + yi * HISTORY_STATE_ROW;
        const struct year_sum *ys = &ysum[yi];
        if (want[yi * 2] || want[yi * 2 + 1])
        {
            const uint8_t *o = old_row(year);
            char why[8];
            int n = 0;
            if (!o)
                why[n++] = 'n';
            else
            {
                static const char letters[TERMS] = { 'p', 'm', 'f', 's', 'x' };
                for (int t = 0; t < TERMS; t++)
                    if (hb_le32(o + HISTORY_SR_TERMS + t * 4)
                        != hb_le32(row + HISTORY_SR_TERMS + t * 4))
                        why[n++] = letters[t];
                if (!n && hb_le32(o + HISTORY_SR_STAMP)
                          != hb_le32(row + HISTORY_SR_STAMP))
                    why[n++] = 'y';
                if (!n)
                    why[n++] = want[yi * 2] ? 'c' : 'a';
            }
            why[n] = 0;
            if (ys->data || o)
                note_rebuilt(" %d:%s", year, why);
        }
        if (want[yi * 2])
        {
            hb_put16(row + 2, ys->data ? HISTORY_SR_FLAG_DATA : 0);
            hb_put32(row + HISTORY_SR_SIZE, size);
            if (!ys->data)
                remove_year(year);
        }
        if (want[yi * 2 + 1] && ys->data)
        {
            hb_put32(row + HISTORY_SR_ART, art_stamp(stamps[yi]));
            hb_put32(row + HISTORY_SR_ART_SIZE, art_size);
        }
        if (in->done)
            (*in->done)++;
        if (in->stop && in->stop())
            return false;
    }
    uint32_t size = 0, art_size = 0;
    if (!all_ok || !art_all_ok)
    {
        if (!(disk ? ydisk_alltime : alltime_aggregate)(!all_ok, !art_all_ok,
                                                        all, &size, &art_size))
            return false;
        if (!all_ok)
            note_rebuilt(" all%.0d%s", 0, "");
    }
    in->alltime_size = all_ok ? hb_le32(st + HISTORY_ST_ALLTIME_SIZE) : size;
#ifdef ITUNESDB_HAVE_ART
    in->art_all_stamp = art_stamp(all);
    in->art_all_size = art_all_ok ? hb_le32(st + HISTORY_ST_ART_ALL_SIZE)
                                  : art_size;
    itunesdb_slides_done();
#endif
    if (in->done)
        (*in->done)++;
    return true;
}

#endif /* HAVE_LISTENING_HISTORY */
