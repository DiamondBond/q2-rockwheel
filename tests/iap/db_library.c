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
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "string-extra.h"
#include "tagcache.h"
#include "db_library.h"

/* add_uniqbuf() and the names' bits, from the tree's apps/tagcache.c */
#include UNIQ_SRC

struct lib_counts lib_counts;
bool lib_ram = true;
bool lib_kinds_ram_only;
int  lib_spread;
int  lib_commit_in;
bool lib_usable = true;
bool lib_busy;
int  lib_commitid = 1;
static long states;

#define SONGS_MAX  12000
#define POOL_BYTES (2 * 1024 * 1024)
#define HEADER     24 /* a tag file's header: its first name's seek */

/* the tags the car's lists read */
static const int string_tags[] = { tag_artist, tag_album, tag_genre, tag_title,
                                   tag_filename, tag_composer };
/* those whose names memory marks with music, as music_tags in tagcache.c */
static bool marked_tag(int tag)
{
    return tag == tag_artist || tag == tag_album || tag == tag_genre
           || tag == tag_composer;
}

struct song {
    const char *name[TAG_COUNT];
    long num[TAG_COUNT];
    int32_t seek[TAG_COUNT];
    int kind;
    bool deleted;
};

/* a tag file's entry: its place, its name, the song it is of (a title's,
   a file's), the first of them for the others', and its music mark */
struct entry {
    int32_t seek;
    int32_t idx_id;
    const char *name;
    bool music;
};

static struct song songs[SONGS_MAX];
static int nsongs;
static char pool[POOL_BYTES];
static size_t pool_used;
static struct entry room[ARRAYLEN(string_tags)][SONGS_MAX];
static struct entry *files[TAG_COUNT];
static int nfile[TAG_COUNT];

static uint32_t rnd_state;
static uint32_t rnd(void)
{
    rnd_state = rnd_state * 1103515245u + 12345u;
    return rnd_state >> 8;
}

static const char *str(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *p = pool + pool_used;
    const int n = vsnprintf(p, POOL_BYTES - pool_used, fmt, ap);
    va_end(ap);
    if (n < 0 || pool_used + n + 1 > POOL_BYTES)
        abort();
    pool_used += n + 1;
    return p;
}

static struct song *add(const char *artist, const char *album,
                        const char *genre, const char *composer,
                        const char *title, int disc, int track, int kind)
{
    if (nsongs == SONGS_MAX)
        abort();
    struct song *s = &songs[nsongs++];
    memset(s, 0, sizeof(*s));
    s->name[tag_artist] = artist;
    s->name[tag_album] = album;
    s->name[tag_genre] = genre;
    s->name[tag_composer] = composer;
    s->name[tag_title] = title;
    s->name[tag_filename] = str("/Music/%s/%02d-%02d %s.mp3", album, disc,
                                track, title);
    s->num[tag_discnumber] = disc;
    s->num[tag_tracknumber] = track;
    s->kind = kind;
    return s;
}

static int sort_tag;
static int cmp_song_name(const void *a, const void *b)
{
    const int x = *(const int *)a, y = *(const int *)b;
    const int c = strcmp(songs[x].name[sort_tag], songs[y].name[sort_tag]);
    return c ? c : (x > y) - (x < y);
}

/* the tag files made from the songs, and the songs' seeks into them; the
   music marks as memory has them, made at a load */
static void build_files(void)
{
    static int order[SONGS_MAX];
    for (size_t t = 0; t < ARRAYLEN(string_tags); t++)
    {
        const int tag = string_tags[t];
        const bool unique = TAGCACHE_IS_UNIQUE(tag);
        files[tag] = room[t];
        nfile[tag] = 0;
        for (int i = 0; i < nsongs; i++)
            order[i] = i;
        sort_tag = tag;
        qsort(order, nsongs, sizeof(order[0]), cmp_song_name);
        int32_t seek = HEADER;
        for (int k = 0; k < nsongs; k++)
        {
            struct song *s = &songs[order[k]];
            struct entry *e = nfile[tag] ? &files[tag][nfile[tag] - 1] : NULL;
            if (!unique || !e || strcmp(e->name, s->name[tag]))
            {
                e = &files[tag][nfile[tag]++];
                e->seek = seek;
                e->idx_id = order[k];
                e->name = s->name[tag];
                e->music = false;
                const int32_t size = 8 + ((strlen(e->name) + 1 + 3) & ~3u);
                seek += size > lib_spread ? size : lib_spread;
            }
            s->seek[tag] = e->seek;
            if (!s->deleted && s->kind == 0)
                e->music = true;
        }
    }
    for (int i = 0; i < nsongs; i++)
    {
        songs[i].seek[tag_discnumber] = songs[i].num[tag_discnumber];
        songs[i].seek[tag_tracknumber] = songs[i].num[tag_tracknumber];
    }
}

void lib_make(unsigned seed, int huge_artists)
{
    rnd_state = seed;
    nsongs = 0;
    pool_used = 0;
    static const char *const shared[] = { "Greatest Hits", "Live", "Greatest Hits" };
    for (int a = 0; a < 420; a++)
    {
        const char *album = a < (int)ARRAYLEN(shared) * 7 && a % 7 == 0
                            ? shared[a / 7] : str("Album %03d", a);
        const char *artist = str("Artist %03u", rnd() % 240);
        const char *genre = str("Genre %02u", rnd() % 30);
        const bool mixed = rnd() % 10 == 0;
        const int discs = rnd() % 100 < 15 ? 2 : 1;
        for (int d = 1; d <= discs; d++)
        {
            const int tracks = 4 + rnd() % 13;
            for (int t = 1; t <= tracks; t++)
            {
                const unsigned r = rnd() % 100;
                const int number = r < 5 ? 0 : r < 8 ? 1 : t;
                const char *composer = rnd() % 5 == 0 ? UNTAGGED
                                       : str("Composer %03u", rnd() % 120);
                const char *song_artist = rnd() % 100 == 0 ? UNTAGGED : artist;
                add(song_artist, album, mixed ? str("Genre %02u", rnd() % 30) : genre,
                    composer, str("Song %d-%d-%d", a, d, t), d, number, 0);
            }
        }
    }
    /* more songs than an album's region holds */
    for (int i = 0; i < 1100; i++)
        add(str("Artist %03u", rnd() % 240), "Big Compilation", "Genre 05",
            str("Composer %03u", rnd() % 120), str("Big %04d", i),
            1 + i / 400, 1 + i % 400, 0);
    /* a genre of huge_artists artists, each of two songs */
    for (int i = 0; i < huge_artists; i++)
        for (int k = 0; k < 2; k++)
            add(str("Solo %04d", i), str("Solo Album %03d", i / 10), "Huge",
                UNTAGGED, str("Solo Song %04d-%d", i, k), 1 + k, 1 + i % 10, 0);
    for (int p = 0; p < 4; p++)
        for (int e = 0; e < 12; e++)
            add(str("Host %d", p), str("Show %d", p), "Podcast", UNTAGGED,
                str("Episode %d-%02d", p, e), 1, e + 1, 1);
    for (int b = 0; b < 5; b++)
        for (int part = 0; part < 3 + b; part++)
            add(str("Author %d", b), str("Book %d", b), "Audiobook", UNTAGGED,
                str("Book %d part %d", b, part + 1), 1, part + 1, 2);
    /* the database's order, the files' as they were found */
    for (int i = nsongs - 1; i > 0; i--)
    {
        const int j = rnd() % (i + 1);
        const struct song t = songs[i];
        songs[i] = songs[j];
        songs[j] = t;
    }
    for (int i = 0; i < nsongs; i++)
        songs[i].deleted = rnd() % 100 == 0;
    build_files();
    lib_commitid++;
}

int lib_songs(void)
{
    return nsongs;
}

const char *lib_name(int idx, int tag)
{
    return idx >= 0 && idx < nsongs ? songs[idx].name[tag] : NULL;
}

long lib_number(int idx, int tag)
{
    return idx >= 0 && idx < nsongs ? songs[idx].num[tag] : -1;
}

int lib_kind(int idx)
{
    return songs[idx].kind;
}

bool lib_deleted(int idx)
{
    return songs[idx].deleted;
}

void lib_delete(int idx)
{
    songs[idx].deleted = true;
    states++;
}

void lib_retitle(int idx, const char *title)
{
    songs[idx].name[tag_title] = str("%s", title);
    build_files();
    lib_commitid++;
}

/* the entry at a seek of the tag's file */
static const struct entry *entry_at(int tag, int32_t seek)
{
    int lo = 0, hi = nfile[tag];
    while (lo < hi)
    {
        const int mid = (lo + hi) / 2;
        if (files[tag][mid].seek < seek)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < nfile[tag] && files[tag][lo].seek == seek ? &files[tag][lo] : NULL;
}

/** tagcache.c's searches, as it has them **/

bool tagcache_is_usable(void)
{
    return lib_usable;
}

bool tagcache_search_would_wait(void)
{
    return lib_busy;
}

int tagcache_get_commitid(void)
{
    return lib_commitid;
}

long tagcache_states_generation(void)
{
    return states;
}

bool tagcache_commit_holds_memory(void)
{
    return false;
}

bool tagcache_search(struct tagcache_search *tcs, int tag)
{
    memset(tcs, 0, sizeof(*tcs));
    if (lib_commit_in > 0 && --lib_commit_in == 0)
        lib_commitid++;
    if (lib_busy || !lib_usable)
        return false;
    tcs->type = tag;
    tcs->masterfd = -1;
    tcs->ramsearch = lib_ram;
    tcs->entry_count = TAGCACHE_IS_NUMERIC(tag) ? nsongs : nfile[tag];
    tcs->valid = true;
    tcs->initialized = true;
    lib_counts.searches++;
    lib_counts.holds++;
    return true;
}

void tagcache_search_finish(struct tagcache_search *tcs)
{
    if (!tcs->initialized)
        return;
    tcs->initialized = false;
    tcs->valid = false;
    lib_counts.holds--;
}

bool tagcache_search_add_filter(struct tagcache_search *tcs, int tag, int seek)
{
    if (tcs->filter_count == TAGCACHE_MAX_FILTERS)
        return false;
    tcs->filter_tag[tcs->filter_count] = tag;
    tcs->filter_seek[tcs->filter_count] = seek;
    tcs->filter_count++;
    return true;
}

bool tagcache_search_add_clause(struct tagcache_search *tcs,
                                struct tagcache_search_clause *clause)
{
    if (tcs->clause_count >= TAGCACHE_MAX_CLAUSES)
        return false;
    tcs->clause[tcs->clause_count++] = clause;
    return true;
}

/* the clauses the car's lists add: a kind */
static bool check_clauses(const struct tagcache_search *tcs, const struct song *s)
{
    for (int i = 0; i < tcs->clause_count; i++)
    {
        const struct tagcache_search_clause *c = tcs->clause[i];
        if (c->tag != tag_virt_kind || c->type != clause_is || !c->numeric)
            abort();
        if ((lib_kinds_ram_only && !lib_ram ? 0 : s->kind) != c->numeric_data)
            return false;
    }
    return true;
}

static bool build_lookup_list(struct tagcache_search *tcs)
{
    tcs->seek_list_count = 0;
    int i;
    for (i = tcs->seek_pos; i < nsongs; i++)
    {
        if (tcs->seek_list_count == SEEK_LIST_SIZE)
            break;
        const struct song *s = &songs[i];
        lib_counts.scanned++;
        if (s->deleted)
            continue;
        int j;
        for (j = 0; j < tcs->filter_count; j++)
        {
            if (s->seek[tcs->filter_tag[j]] != tcs->filter_seek[j])
                break;
        }
        if (j < tcs->filter_count || !check_clauses(tcs, s))
            continue;
        if (tcs->match)
            tcs->match(s->seek, tcs->match_data);
        if (!add_uniqbuf(tcs, s->seek[tcs->type]))
            continue;
        struct tagcache_seeklist_entry *e = &tcs->seeklist[tcs->seek_list_count++];
        e->seek = s->seek[tcs->type];
        e->flag = 0;
        e->idx_id = i;
    }
    tcs->seek_pos = i;
    return tcs->seek_list_count > 0;
}

static bool get_next(struct tagcache_search *tcs, char *buf, long size)
{
    if (tcs->filter_count > 0 || tcs->clause_count > 0)
    {
        if (tcs->list_position == tcs->seek_list_count)
        {
            tcs->list_position = 0;
            if (!build_lookup_list(tcs))
            {
                tcs->valid = false;
                return false;
            }
        }
        const struct tagcache_seeklist_entry *e = &tcs->seeklist[tcs->list_position++];
        tcs->position = e->seek;
        tcs->idx_id = e->idx_id;
    }
    else
    {
        if (tcs->entry_count == 0)
        {
            tcs->valid = false;
            return false;
        }
        tcs->entry_count--;
        tcs->position = files[tcs->type][tcs->seek_pos++].seek;
    }
    tcs->result_seek = tcs->position;
    const struct entry *e = entry_at(tcs->type, tcs->position);
    if (!e)
        abort();
    tcs->result_len = strlcpy(buf, e->name, size) + 1;
    tcs->result = buf;
    tcs->idx_id = e->idx_id;
    return true;
}

bool tagcache_get_next(struct tagcache_search *tcs, char *buf, long size)
{
    if (tcs->valid && lib_usable)
    {
        while (get_next(tcs, buf, size))
        {
            if (tcs->result_len > 1)
            {
                lib_counts.nexts++;
                return true;
            }
        }
    }
    return false;
}

bool tagcache_retrieve(struct tagcache_search *tcs, int idxid, int tag,
                       char *buf, long size)
{
    (void)tcs;
    *buf = '\0';
    if (idxid < 0 || idxid >= nsongs || songs[idxid].deleted
        || TAGCACHE_IS_NUMERIC(tag) || !songs[idxid].name[tag])
        return false;
    strmemccpy(buf, songs[idxid].name[tag], size);
    return true;
}

long tagcache_get_numeric(const struct tagcache_search *tcs, int tag)
{
    if (!TAGCACHE_IS_NUMERIC(tag))
        return -1;
    if (tcs->idx_id < 0 || tcs->idx_id >= nsongs || songs[tcs->idx_id].deleted)
        return -2;
    return songs[tcs->idx_id].num[tag];
}

bool tagcache_get_numbers(int idx_id, struct tagcache_numbers *n)
{
    if (!lib_ram || !lib_usable || idx_id < 0 || idx_id >= nsongs
        || songs[idx_id].deleted)
        return false;
    memset(n, 0, sizeof(*n));
    n->kind = songs[idx_id].kind;
    return true;
}

bool tagcache_get_string(int idx_id, int tag, char *buf, size_t size)
{
    if (!lib_ram || idx_id < 0 || idx_id >= nsongs || songs[idx_id].deleted
        || !songs[idx_id].name[tag])
        return false;
    strmemccpy(buf, songs[idx_id].name[tag], size);
    return true;
}

bool tagcache_is_in_ram(void)
{
    return lib_ram;
}

bool tagcache_names_marked(int tag, bool solo)
{
    return !solo && lib_ram && lib_usable && marked_tag(tag);
}

bool tagcache_name_has_music(int tag, int32_t seek, bool solo)
{
    if (!tagcache_names_marked(tag, solo) || seek < 0)
        return true;
    const struct entry *e = entry_at(tag, seek);
    return e && e->music;
}
