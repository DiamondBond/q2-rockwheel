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

#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "system.h"
#include "core_alloc.h"
#include "file.h"
#include "rbpaths.h"
#include "crc32.h"
#include "version.h"
#include "file_write.h"
#include "plugin.h"
#include "audio.h"
#include "tagcache.h"
#include "album_years.h"
#include "root_menu.h"

int32_t album_date_order(int32_t date)
{
    if (date <= 0)
        return 0;
    if (date < ALBUM_DATE_MIN)
        return date * 10000 + 1332;
    const int month = date / 100 % 100, day = date % 100;
    return date - month * 100 - day + (month ? month : 13) * 100 + (day ? day : 32);
}

#ifdef HAVE_TC_RAMCACHE

/* An album: the seeks of its name and album artist in their tags' files,
   which are the same in memory and on disk, its date, and one of its songs,
   whose cover is the album's */
struct album {
    int32_t album, albumartist;
    int32_t date;       /* date_of()'s value, 0 for none */
    int32_t first;      /* the song's number in the database, FIRST_SONG's
                           bits, FIRST_COMPILATION and FIRST_ALBUMARTIST */
};
/* a song of music of the album is marked part of a compilation
   (tagcache_song_compilation()): the album is one, all its songs; and one
   of those has its album artist given (tagcache_song_albumartist()): the
   album is of its name and album artist, else merged, one of its name's */
#define FIRST_SONG        0x00ffffff
#define FIRST_COMPILATION 0x40000000
#define FIRST_ALBUMARTIST 0x20000000
#define FIRST_MARKS       (FIRST_COMPILATION | FIRST_ALBUMARTIST)

static bool merged(const struct album *a)
{
    return (a->first & FIRST_MARKS) == FIRST_COMPILATION;
}

static int handle;          /* the albums, sorted by name and album artist,
                               after them the rows' dates, then each album's
                               place by artist */
static int count;

/* A list's rows: their albums' names and dates, by the names' seeks, in as
   many places as a list of an artist's albums has rows, and more; and the
   first album of the name found among the songs, of its album artist */
struct row {
    int32_t album, date, no;
};
#define ROW_PLACES 512
#define ROWS_MOST  (ROW_PLACES / 4 * 3)
static int rows_used;
/* the places by artist made, which a table of more albums than they count
   hasn't */
static bool by_artist;
/* The albums added last, by their numbers, the newest first: picked while
   they're counted, as an album's latest tag_dateadded isn't kept after */
#define RECENT_MOST 50
struct recent {
    int32_t added, albumartist, order, album;
};
static int32_t recent_no[RECENT_MOST];
static int recent_count;
static int made_commitid = -1;
/* of the songs' compilation marks it went by */
static uint32_t made_compilations;
/* of the albums it has as compilations, by their numbers: 0 for none */
static uint32_t compilations_hash;
static unsigned generation;
/* of the albums' seeks as numbered, for what's kept by their numbers to
   know it's of this table */
static uint32_t table_hash;

/* What the table is made of, kept with it on disk (YEARS_FILE): read back
   at boot only if the library gives the same now, whatever changed it
   meanwhile (an import, a check, Finder, another firmware). make() takes
   it from the songs as it counts them, with commits held off; load()
   counts them again so (key_count()) before it reads the table. */
struct years_key {
    uint32_t firmware;      /* crc_32() of rbversion: the table's maker */
    int32_t commitid;
    int32_t entries;        /* tagcache_entry_count() */
    uint32_t compilations;  /* tagcache_compilation_songs_hash() */
    uint64_t songs;         /* key_song() of each song counted, in order */
    /* the albums' and album artists' files (tagcache_tag_file_hash()): the
       names at the seeks, which recent_pick() and place_by_artist() ask
       about and the lists show */
    uint64_t albums, artists;
};
static struct years_key made_key;   /* of the table made, if made_keyed */
static bool made_keyed;

static uint64_t key_add(uint64_t h, uint32_t w)
{
    return (h ^ w) * 0x100000001b3ull;
}

#define KEY_START 0xcbf29ce484222325ull

/* All of a song that make() reads: its number, its album's and album
   artist's seeks, its date and year, when it was added, and its marks
   (song_marks()) */
static uint64_t key_song(uint64_t h, int idx_id, const int32_t *tag_seek,
                         unsigned marks)
{
    h = key_add(h, idx_id);
    h = key_add(h, tag_seek[tag_album]);
    h = key_add(h, tag_seek[tag_albumartist]);
    h = key_add(h, tag_seek[tag_date]);
    h = key_add(h, tag_seek[tag_year]);
    h = key_add(h, tag_seek[tag_dateadded]);
    return key_add(h, marks);
}

static void key_begin(struct years_key *k)
{
    memset(k, 0, sizeof(*k));
    k->firmware = crc_32(rbversion, strlen(rbversion), 0xffffffff);
    k->commitid = tagcache_get_commitid();
    k->entries = tagcache_entry_count();
    k->compilations = tagcache_compilation_songs_hash();
    k->songs = KEY_START;
}

/* once the songs are counted, with no yield since */
static void key_end(struct years_key *k)
{
    k->albums = tagcache_tag_file_hash(tag_album);
    k->artists = tagcache_tag_file_hash(tag_albumartist);
}

/* those with no year, or with a year that can't be one, as 0 */
static int year_of(int32_t year)
{
    return year >= 1000 && year <= 2999 ? year : 0;
}

/* A date as the table has it: of a year it counts, its month and its day
   only if they can be, else the year alone; 0 for none */
static int32_t date_of(int32_t value)
{
    const int year = year_of(album_date_year(value));
    if (!year || value < ALBUM_DATE_MIN)
        return year;
    const int month = value / 100 % 100, day = value % 100;
    if (month < 1 || month > 12 || day > 31)
        return year;
    return year * 10000 + month * 100 + day;
}

/* how much of a date there is: 2 with its day, 1 with its month alone, 0 for
   a year alone */
static int date_detail(int32_t date)
{
    return date < ALBUM_DATE_MIN ? 0 : date % 100 ? 2 : 1;
}

/* An album's date from one of its songs' after another's, those it had so
   far, as a name's and a row's from their albums': its year the latest of
   theirs, as Music has it, and of those of that year the latest date with a
   day, or else with a month, so that a song added without its day, as a
   bonus track, leaves the album its day */
static bool date_after(int32_t date, int32_t had)
{
    const int year = album_date_year(date), year_had = album_date_year(had);
    if (year != year_had)
        return year > year_had;
    if (date_detail(date) != date_detail(had))
        return date_detail(date) > date_detail(had);
    return date > had;
}

bool album_years_date_after(int32_t date, int32_t had)
{
    return date_after(date, had);
}

/* While they're counted: a table of them by their seeks, of a power of two
   of places, an album in each place used */
struct counting {
    struct album *table;
    int32_t *added;     /* of each place's album, the latest; 0 for none */
    unsigned mask;
    int used, most;
    bool full;
    uint64_t key;       /* key_song() of the songs so far */
};

static unsigned place_of(int32_t album, int32_t albumartist, unsigned mask)
{
    uint32_t h = (uint32_t)album * 2654435761u ^ (uint32_t)albumartist * 40503u;
    return (h ^ (h >> 15)) & mask;
}

/* not a podcast's episode nor a book's part, by the kind Podcasts and
   Audiobooks list by; music without the kinds in memory */
static bool is_music(int idx_id)
{
    return tagcache_track_kind(idx_id) == 0;
}

/* a song's marks, as the table goes by them: SONG_MUSIC, and of music
   SONG_COMPILATION, and of that SONG_ALBUMARTIST */
#define SONG_MUSIC       1
#define SONG_COMPILATION 2
#define SONG_ALBUMARTIST 4

static unsigned song_marks(int idx_id)
{
    if (!is_music(idx_id))
        return 0;
    if (!tagcache_song_compilation(idx_id))
        return SONG_MUSIC;
    return SONG_MUSIC | SONG_COMPILATION
           | (tagcache_song_albumartist(idx_id) ? SONG_ALBUMARTIST : 0);
}

/* and the album's marks it gives */
static int32_t first_marks(unsigned marks)
{
    return ((marks & SONG_COMPILATION) ? FIRST_COMPILATION : 0)
           | ((marks & SONG_ALBUMARTIST) ? FIRST_ALBUMARTIST : 0);
}

/* a song: its album's date, as date_after() has it so far, and when it was
   added, if after the album's songs so far. With the database's memory held
   still, as it goes through its songs: nothing waits here */
static void count_song(int idx_id, const int32_t *tag_seek, void *data)
{
    struct counting *c = data;
    if (c->full)
        return;
    const unsigned marks = song_marks(idx_id);
    const bool music = marks & SONG_MUSIC;
    c->key = key_song(c->key, idx_id, tag_seek, marks);
    const int32_t album = tag_seek[tag_album];
    const int32_t albumartist = tag_seek[tag_albumartist];
    const int32_t date = date_of(tag_seek[tag_date] ? tag_seek[tag_date]
                                                     : year_of(tag_seek[tag_year]));
    unsigned i = place_of(album, albumartist, c->mask);
    while (c->table[i].album != -1)
    {
        struct album *a = &c->table[i];
        if (a->album == album && a->albumartist == albumartist)
        {
            if (date_after(date, a->date))
                a->date = date;
            if (tag_seek[tag_dateadded] > c->added[i] && music)
                c->added[i] = tag_seek[tag_dateadded];
            a->first |= first_marks(marks);
            return;
        }
        i = (i + 1) & c->mask;
    }
    /* three quarters full: counted again in a larger one */
    if (c->used >= c->most)
    {
        c->full = true;
        return;
    }
    c->table[i] = (struct album){ album, albumartist, date,
                                  idx_id | first_marks(marks) };
    c->added[i] = tag_seek[tag_dateadded] > 0 && music
                  ? tag_seek[tag_dateadded] : 0;
    c->used++;
}

/* newest first; of one second by the album artists' places, then the albums'
   dates, the oldest first and those without one last, then the names' places */
static bool recent_before(const struct recent *a, const struct recent *b)
{
    if (a->added != b->added)
        return a->added > b->added;
    if (a->albumartist != b->albumartist)
        return a->albumartist < b->albumartist;
    if (a->order != b->order)
        return a->order < b->order;
    return a->album < b->album;
}

/* the albums counted into list, the RECENT_MOST newest in their order: those
   with a date added and a name; how many */
static int recent_pick(const struct counting *c, struct recent *list)
{
    int n = 0;
    for (unsigned i = 0; i <= c->mask; i++)
    {
        const struct album *a = &c->table[i];
        char probe[2];
        if (a->album == -1 || c->added[i] <= 0)
            continue;
        const int32_t order = album_date_order(a->date);
        const struct recent r = { c->added[i], a->albumartist,
                                  order ? order : INT32_MAX, a->album };
        if (n == RECENT_MOST && !recent_before(&r, &list[n - 1]))
            continue;
        if (!tagcache_tag_string(tag_album, a->album, probe, sizeof(probe)))
            continue;
        int k = n < RECENT_MOST ? n++ : n - 1;
        for (; k > 0 && recent_before(&r, &list[k - 1]); k--)
            list[k] = list[k - 1];
        list[k] = r;
    }
    return n;
}

_Static_assert(RECENT_MOST * sizeof(struct recent)
               <= ROW_PLACES * sizeof(struct row), "picked in the rows' room");

static int album_in(const struct album *albums, int32_t album,
                    int32_t albumartist);

static int cmp_album(const void *a, const void *b)
{
    const struct album *x = a, *y = b;
    if (x->album != y->album)
        return x->album < y->album ? -1 : 1;
    if (x->albumartist != y->albumartist)
        return x->albumartist < y->albumartist ? -1 : 1;
    return 0;
}

/* Albums by Artist's order while it's made: each album's artist's seek, or
   past all of them for one without a name, then its date and number */
static const struct album *order_albums;
static const int32_t *order_artists;

static int cmp_by_artist(const void *a, const void *b)
{
    const int x = *(const uint16_t *)a, y = *(const uint16_t *)b;
    if (order_artists[x] != order_artists[y])
        return order_artists[x] < order_artists[y] ? -1 : 1;
    /* those without a date after the artist's others */
    const uint32_t dx = album_date_order(order_albums[x].date) - 1;
    const uint32_t dy = album_date_order(order_albums[y].date) - 1;
    if (dx != dy)
        return dx < dy ? -1 : 1;
    return x - y;
}

static struct row *rows_of(const struct album *albums)
{
    return (struct row *)(albums + count);
}

static uint16_t *places_of(const struct album *albums)
{
    return (uint16_t *)(rows_of(albums) + ROW_PLACES);
}

/* Each album's place by artist, after the rows' room, the sort's room after
   them: the order of their numbers, then the artists' seeks */
static void place_by_artist(struct album *albums, int n)
{
    uint16_t *places = places_of(albums);
    uint16_t *order = places + n;
    int32_t *artists = (int32_t *)ALIGN_UP((uintptr_t)(order + n),
                                           sizeof(int32_t));
    for (int i = 0; i < n; i++)
    {
        char probe[2];
        order[i] = i;
        artists[i] = tagcache_tag_string(tag_albumartist, albums[i].albumartist,
                                         probe, sizeof(probe))
                     ? albums[i].albumartist : INT32_MAX;
    }
    order_albums = albums;
    order_artists = artists;
    qsort(order, n, sizeof(*order), cmp_by_artist);
    for (int k = 0; k < n; k++)
        places[order[k]] = k;
}

/* each song of an album marked, for Music to list it by its album's mark */
static void mark_song(int idx_id, const int32_t *tag_seek, void *data)
{
    const struct album *albums = data;
    const int i = album_in(albums, tag_seek[tag_album], tag_seek[tag_albumartist]);
    if (i >= 0 && (albums[i].first & FIRST_COMPILATION))
        tagcache_compilation_album_song(idx_id, merged(&albums[i]));
}

/* As the table is made, between its parts: Updating Library's screen
   turned, if it is up (library_update_poll(), which draws nothing
   otherwise), and the other threads let run: the step took 0.3 to 0.4 s on
   an iPod of 13,000 songs, without a yield. They run only with commits
   held off (tagcache_hold(), album_years_make()), which would change the
   places the table is of; the table isn't ready meanwhile (made_commitid),
   and only this thread writes it. */
static bool years_held;

static void make_yield(void)
{
    library_update_poll();
    if (years_held)
        yield();
}

/* The albums' marks of the songs (tagcache_compilation_albums_begin()), of
   the table just made: a pass over the songs if an album is a compilation */
static void mark_compilations(void)
{
    tagcache_compilation_albums_begin();
    const struct album *albums = count > 0 ? core_get_data_pinned(handle) : NULL;
    bool any = false;
    for (int i = 0; i < count && !any; i++)
        any = albums[i].first & FIRST_COMPILATION;
    /* the marks aren't ready until done: nothing goes by them meanwhile */
    if (any)
        tagcache_for_each_track_yielding(mark_song, (void *)albums);
    if (albums)
        core_put_data_pinned((void *)albums);
    tagcache_compilation_albums_done();
}

/* A name's merged compilations are one album in Music's lists, Search and
   Cover Flow (album_years_compilation_first()): each takes the latest date
   of them, so that the album has one year wherever it is shown or sorted.
   And the hash of which albums are compilations and which merged, 0 for
   none */
static uint32_t compilation_dates(struct album *albums, int n)
{
    uint32_t hash = 0;
    for (int i = 0; i < n; )
    {
        int end = i + 1, many = 0;
        int32_t date = 0;
        while (end < n && albums[end].album == albums[i].album)
            end++;
        for (int k = i; k < end; k++)
        {
            if (!(albums[k].first & FIRST_COMPILATION))
                continue;
            hash = ((hash ? hash : 2166136261u)
                    ^ ((uint32_t)k * 2 + merged(&albums[k]))) * 16777619u;
            if (!merged(&albums[k]))
                continue;
            many++;
            if (date_after(albums[k].date, date))
                date = albums[k].date;
        }
        for (int k = i; many > 1 && k < end; k++)
        {
            if (merged(&albums[k]))
                albums[k].date = date;
        }
        i = end;
    }
    return hash;
}

/* the counting's room for places: each place's album and latest date
   added, then the rows' room, where the newest are picked */
static size_t counting_size(unsigned places)
{
    return places * (sizeof(struct album) + sizeof(int32_t))
           + ROW_PLACES * sizeof(struct row);
}

/* make()'s callers start it only while no music plays, but its passes yield:
   core memory is taken only if none has begun meanwhile */
static bool music_plays(void)
{
    return audio_status() & AUDIO_STATUS_PLAY;
}

static bool make(void)
{
    if (handle > 0)
        handle = core_free(handle);
    count = 0;
    recent_count = 0;
    by_artist = false;
    made_commitid = -1;
    made_keyed = false;
    if (!tagcache_finds_entries())
        return false;
    /* the songs' compilation marks the table goes by, as they are before the
       pass reads them: changed meanwhile, the table isn't ready */
    struct years_key key;
    key_begin(&key);
    const uint32_t compilations = key.compilations;
    /* Counted in the plugin buffer, free at Updating Library and in the
       menu, where this runs, and copied out into core memory of the
       table's own size: the counting's places are 20 bytes each, of which
       the albums use a half to three quarters. Past its room, or with a
       plugin running, in core memory, shrunk to the table */
    size_t room = 0;
    unsigned char *buf = plugin_is_running() ? NULL : plugin_get_buffer(&room);
    unsigned char *base = buf ? (unsigned char *)ALIGN_UP((uintptr_t)buf, 8)
                              : NULL;
    room = base ? room - MIN(room, (size_t)(base - buf)) : 0;
    /* about one album for each eight songs: room for twice that many to
       begin with, four times the places, or what the buffer holds */
    unsigned places = 64;
    while (places < (unsigned)tagcache_entry_count() / 2)
        places *= 2;
    while (base && places > 64 && counting_size(places) > room)
        places /= 2;
    for (;;)
    {
        const bool in_buffer = counting_size(places) <= room;
        struct album *table = (struct album *)base;
        if (!in_buffer)
        {
            handle = music_plays() ? 0 : core_alloc(counting_size(places));
            if (handle <= 0)
            {
                handle = 0;
                return false;
            }
            table = core_get_data_pinned(handle);
        }
        for (unsigned i = 0; i < places; i++)
            table[i].album = -1;
        struct counting c = { table, (int32_t *)(table + places), places - 1,
                              0, places / 4 * 3, false, KEY_START };
        const bool ok = tagcache_for_each_track_yielding(count_song, &c);
        if (ok && !c.full)
        {
            key.songs = c.key;
            key_end(&key);
            struct recent *newest = (struct recent *)(c.added + places);
            const int picked = recent_pick(&c, newest);
            make_yield();
            /* together at the start, sorted, and the room after them let go */
            int n = 0;
            for (unsigned i = 0; i < places; i++)
            {
                if (table[i].album != -1)
                    table[n++] = table[i];
            }
            qsort(table, n, sizeof(*table), cmp_album);
            compilations_hash = compilation_dates(table, n);
            table_hash = 2166136261u;
            for (int i = 0; i < n; i++)
                table_hash = ((table_hash ^ (uint32_t)table[i].album) * 16777619u
                              ^ (uint32_t)table[i].albumartist) * 16777619u;
            count = n;
            make_yield();
            for (int i = 0; i < picked; i++)
                recent_no[i] = album_in(table, newest[i].album,
                                        newest[i].albumartist);
            recent_count = picked;
            /* by artist, in the room the counting had, now that the newest
               are picked: 20 bytes a place, of which the albums, three
               quarters at most, take 16 bytes each and this 8 */
            by_artist = n > 0 && n <= INT16_MAX; /* as the lists number them */
            if (by_artist)
            {
                place_by_artist(table, n);
                make_yield();
            }
            const size_t made = n * sizeof(*table)
                                + ROW_PLACES * sizeof(struct row)
                                + (by_artist ? n * sizeof(uint16_t) : 0);
            if (in_buffer && n > 0)
            {
                handle = music_plays() ? 0 : core_alloc(made);
                if (handle <= 0)
                {
                    handle = 0;
                    count = 0;
                    recent_count = 0;
                    by_artist = false;
                    return false;
                }
                memcpy(core_get_data(handle), table, made);
            }
            else if (!in_buffer)
            {
                core_put_data_pinned(table);
                if (n > 0)
                    core_shrink(handle, core_get_data(handle), made);
                else
                    handle = core_free(handle);
            }
            rows_used = ROWS_MOST; /* none begun */
            made_commitid = tagcache_get_commitid();
            made_compilations = compilations;
            made_key = key;
            made_keyed = made_commitid == key.commitid;
            generation++;
            mark_compilations();
            return true;
        }
        if (!in_buffer)
        {
            core_put_data_pinned(table);
            handle = core_free(handle);
        }
        if (!ok)
            return false;
        places *= 2;
    }
}

/* at full speed: 142 ms for 1688 albums of 13180 songs on an iPod at boot
   without it, before Recently Added's part of the pass */
bool album_years_make(void)
{
    cpu_boost(true);
    years_held = tagcache_hold();
    const bool made = make();
    if (years_held)
        tagcache_release();
    years_held = false;
    cpu_boost(false);
    return made;
}

/** Kept on disk: made at Updating Library, read at the next boot **/

#define YEARS_FILE    ROCKBOX_DIR "/album_years.dat"
#define YEARS_MAGIC   0x52594c41 /* "ALYR" */
/* Raised with any change of what the file holds or means, of the key, the
   table or how make() orders and dates the albums: the key's firmware is
   crc_32() of rbversion, which two builds of one revision on one day share */
#define YEARS_VERSION 2

/* The file: this, then the albums (count of struct album), then their
   places by artist (count of uint16_t) if by_artist, then a 64-bit sum of
   all before it (sum_add()). Of this firmware's layout alone, which the
   key's firmware says. */
struct years_head {
    uint32_t magic, version;
    struct years_key key;
    uint32_t count, by_artist, recent_count;
    uint32_t compilations_hash, table_hash;
    int32_t recent_no[RECENT_MOST];
};

static uint64_t sum_add(uint64_t h, const void *data, size_t bytes)
{
    const uint8_t *p = data;
    for (; bytes >= 4; p += 4, bytes -= 4)
    {
        uint32_t w;
        memcpy(&w, p, 4);
        h = key_add(h, w);
    }
    for (; bytes > 0; p++, bytes--)
        h = key_add(h, *p);
    return h;
}

/* a song, as count_song() keys it */
static void key_count(int idx_id, const int32_t *tag_seek, void *data)
{
    *(uint64_t *)data = key_song(*(uint64_t *)data, idx_id, tag_seek,
                                 song_marks(idx_id));
}

/* the table as the file has it, if it's of the library as it is: else
   nothing, and it's made. With commits held off, as make() is. */
static bool load(void)
{
    if (handle > 0)
        handle = core_free(handle);
    count = 0;
    recent_count = 0;
    by_artist = false;
    made_commitid = -1;
    made_keyed = false;
    if (!tagcache_finds_entries())
        return false;
    const int fd = open(YEARS_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    struct years_key now;
    key_begin(&now);
    struct years_head h;
    /* what's cheap to tell first: no pass over the songs for a file of
       another firmware or of a database committed since */
    bool ok = read(fd, &h, sizeof(h)) == sizeof(h)
              && h.magic == YEARS_MAGIC && h.version == YEARS_VERSION
              && h.key.firmware == now.firmware
              && h.key.commitid == now.commitid
              && h.key.entries == now.entries
              && h.key.compilations == now.compilations
              && h.count <= (uint32_t)now.entries
              && h.by_artist == (h.count > 0 && h.count <= INT16_MAX)
              && h.recent_count <= RECENT_MOST;
    for (uint32_t i = 0; ok && i < h.recent_count; i++)
        ok = h.recent_no[i] >= -1 && h.recent_no[i] < (int32_t)h.count;
    /* then the songs, as make() would count them, and the names */
    ok = ok && tagcache_for_each_track_yielding(key_count, &now.songs);
    key_end(&now);
    ok = ok && now.songs == h.key.songs && now.albums == h.key.albums
         && now.artists == h.key.artists;
    uint64_t sum = sum_add(KEY_START, &h, sizeof(h));
    const size_t albums_bytes = h.count * sizeof(struct album);
    const size_t places_bytes = h.by_artist ? h.count * sizeof(uint16_t) : 0;
    if (ok && h.count > 0)
    {
        /* as make() leaves it: the albums, the rows' room, the places */
        handle = core_alloc(albums_bytes + ROW_PLACES * sizeof(struct row)
                            + places_bytes);
        ok = handle > 0;
        if (!ok)
            handle = 0;
    }
    if (ok && h.count > 0)
    {
        count = h.count;
        struct album *albums = core_get_data_pinned(handle);
        uint16_t *places = places_of(albums);
        ok = read(fd, albums, albums_bytes) == (ssize_t)albums_bytes
             && read(fd, places, places_bytes) == (ssize_t)places_bytes;
        sum = sum_add(sum_add(sum, albums, albums_bytes), places, places_bytes);
        /* and whole: the albums in their order, numbers in range, their
           hash as kept, which what's kept by their numbers goes by */
        uint32_t hash = 2166136261u;
        for (uint32_t i = 0; ok && i < h.count; i++)
        {
            ok = !(albums[i].first & ~(FIRST_SONG | FIRST_MARKS))
                 && (albums[i].first & FIRST_SONG) < (uint32_t)now.entries
                 && (i == 0 || cmp_album(&albums[i - 1], &albums[i]) < 0)
                 && (!places_bytes || places[i] < h.count);
            hash = ((hash ^ (uint32_t)albums[i].album) * 16777619u
                    ^ (uint32_t)albums[i].albumartist) * 16777619u;
        }
        ok = ok && hash == h.table_hash;
        core_put_data_pinned(albums);
    }
    uint64_t kept;
    ok = ok && read(fd, &kept, sizeof(kept)) == sizeof(kept) && kept == sum
         && tagcache_get_commitid() == now.commitid;
    close(fd);
    if (!ok)
    {
        if (handle > 0)
            handle = core_free(handle);
        count = 0;
        return false;
    }
    by_artist = h.by_artist;
    compilations_hash = h.compilations_hash;
    table_hash = h.table_hash;
    memcpy(recent_no, h.recent_no, sizeof(recent_no));
    recent_count = h.recent_count;
    rows_used = ROWS_MOST; /* none begun */
    made_commitid = now.commitid;
    made_compilations = now.compilations;
    made_key = now;
    made_keyed = true;
    generation++;
    /* the albums' marks of the songs, which aren't kept */
    mark_compilations();
    return true;
}

int album_years_saved_count(int32_t *entries)
{
    const int fd = open(YEARS_FILE, O_RDONLY);
    if (fd < 0)
        return -1;
    struct years_head h;
    const bool ok = read(fd, &h, sizeof(h)) == sizeof(h)
                    && h.magic == YEARS_MAGIC && h.version == YEARS_VERSION
                    && h.key.entries > 0
                    && h.count <= (uint32_t)h.key.entries;
    close(fd);
    if (!ok)
        return -1;
    *entries = h.key.entries;
    return h.count;
}

size_t album_years_bytes(void)
{
    return handle > 0 ? count * sizeof(struct album)
                        + ROW_PLACES * sizeof(struct row)
                        + (by_artist ? count * sizeof(uint16_t) : 0) : 0;
}

bool album_years_load(void)
{
    cpu_boost(true);
    years_held = tagcache_hold();
    const bool loaded = load();
    if (years_held)
        tagcache_release();
    years_held = false;
    cpu_boost(false);
    return loaded;
}

bool album_years_save(void)
{
    if (!made_keyed || !album_years_ready()
        || made_key.commitid != tagcache_get_commitid())
        return false;
    struct years_head h;
    memset(&h, 0, sizeof(h));
    h.magic = YEARS_MAGIC;
    h.version = YEARS_VERSION;
    h.key = made_key;
    h.count = count;
    h.by_artist = by_artist;
    h.recent_count = recent_count;
    h.compilations_hash = compilations_hash;
    h.table_hash = table_hash;
    memcpy(h.recent_no, recent_no, sizeof(h.recent_no));
    struct fw w;
    /* a full disk only leaves it to be made again at the next boot */
    bool ok = fw_open(&w, YEARS_FILE, FW_OPTIONAL, NULL, 0)
              && fw_put(&w, &h, sizeof(h));
    uint64_t sum = sum_add(KEY_START, &h, sizeof(h));
    if (ok && count > 0)
    {
        /* held still as the disk is written from it */
        const struct album *albums = core_get_data_pinned(handle);
        const size_t albums_bytes = count * sizeof(struct album);
        const size_t places_bytes = by_artist ? count * sizeof(uint16_t) : 0;
        const uint16_t *places = places_of(albums);
        ok = fw_put(&w, albums, albums_bytes)
             && fw_put(&w, places, places_bytes);
        sum = sum_add(sum_add(sum, albums, albums_bytes), places, places_bytes);
        core_put_data_pinned((void *)albums);
    }
    ok = ok && fw_put(&w, &sum, sizeof(sum));
    return fw_close(&w, ok);
}

bool album_years_ready(void)
{
    return made_commitid >= 0 && made_commitid == tagcache_get_commitid()
           && made_compilations == tagcache_compilation_songs_hash()
           && tagcache_compilation_albums_ready()
           && tagcache_finds_entries();
}

/* the first of the albums of this name, or -1 */
static int first_of(const struct album *albums, int32_t album)
{
    int lo = 0, hi = count;
    while (lo < hi)
    {
        const int mid = (lo + hi) / 2;
        if (albums[mid].album < album)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < count && albums[lo].album == album ? lo : -1;
}

/* the album of this name and album artist, or -1 */
static int album_in(const struct album *albums, int32_t album,
                    int32_t albumartist)
{
    int i = first_of(albums, album);
    if (i < 0)
        return -1;
    for (; i < count && albums[i].album == album; i++)
    {
        if (albums[i].albumartist == albumartist)
            return i;
    }
    return -1;
}

/* the date of the albums of a name (date_after()), from the first of them */
static int32_t name_date(const struct album *albums, int first)
{
    int32_t date = 0;
    for (int i = first; i < count && albums[i].album == albums[first].album; i++)
    {
        if (date_after(albums[i].date, date))
            date = albums[i].date;
    }
    return date;
}

int32_t album_date(int32_t album, int32_t albumartist)
{
    if (!album_years_ready() || count == 0)
        return 0;
    const struct album *albums = core_get_data(handle);
    const int i = album_in(albums, album, albumartist);
    return i < 0 ? 0 : albums[i].date;
}

int album_year(int32_t album, int32_t albumartist)
{
    return album_date_year(album_date(album, albumartist));
}

int album_years_find(int32_t album, int *n)
{
    *n = 0;
    if (!album_years_ready() || count == 0)
        return -1;
    const struct album *albums = core_get_data(handle);
    const int first = first_of(albums, album);
    if (first < 0)
        return -1;
    int end = first;
    while (end < count && albums[end].album == album)
        end++;
    *n = end - first;
    return first;
}

int album_years_number(int32_t album, int32_t albumartist)
{
    if (!album_years_ready() || count == 0)
        return -1;
    return album_in(core_get_data(handle), album, albumartist);
}

/* an album by its number, NULL if there's none of it in the table as it is */
static const struct album *album_no(int no)
{
    if (no < 0 || no >= count || !album_years_ready())
        return NULL;
    return (const struct album *)core_get_data(handle) + no;
}

int32_t album_years_album(int no)
{
    const struct album *a = album_no(no);
    return a ? a->album : -1;
}

int32_t album_years_artist(int no)
{
    const struct album *a = album_no(no);
    return a ? a->albumartist : -1;
}

int32_t album_years_date(int no)
{
    const struct album *a = album_no(no);
    return a ? a->date : 0;
}

int album_years_year(int no)
{
    return album_date_year(album_years_date(no));
}

int32_t album_years_name_date_of(int no)
{
    const struct album *a = album_no(no);
    if (!a)
        return 0;
    const struct album *albums = core_get_data(handle);
    while (no > 0 && albums[no - 1].album == a->album)
        no--;
    return name_date(albums, no);
}

int album_years_name_year_of(int no)
{
    return album_date_year(album_years_name_date_of(no));
}

bool album_years_compilation(int no)
{
    const struct album *a = album_no(no);
    return a && (a->first & FIRST_COMPILATION);
}

bool album_years_compilation_merged(int no)
{
    const struct album *a = album_no(no);
    return a && merged(a);
}

int album_years_compilation_first(int no)
{
    const struct album *a = album_no(no);
    if (!a || !merged(a))
        return -1;
    const struct album *albums = core_get_data(handle);
    int i = first_of(albums, a->album);
    while (!merged(&albums[i]))
        i++;
    return i;
}

bool album_years_compilation_shared(int no)
{
    const int first = album_years_compilation_first(no);
    if (first < 0)
        return false;
    const struct album *albums = core_get_data(handle);
    for (int i = first + 1; i < count && albums[i].album == albums[first].album;
         i++)
    {
        if (merged(&albums[i]))
            return true;
    }
    return false;
}

uint32_t album_years_compilations_hash(void)
{
    return album_years_ready() ? compilations_hash : 0;
}

int32_t album_years_first_track(int no)
{
    const struct album *a = album_no(no);
    return a ? a->first & FIRST_SONG : -1;
}

int album_years_count(void)
{
    return album_years_ready() ? count : 0;
}

uint32_t album_years_hash(void)
{
    return album_years_ready() ? table_hash : 0;
}

int album_years_artist_place(int no)
{
    if (!by_artist || !album_no(no))
        return -1;
    return places_of(core_get_data(handle))[no];
}

bool album_years_artist_places(void)
{
    return album_years_ready() && by_artist;
}

int album_years_recent_count(void)
{
    return album_years_ready() ? recent_count : 0;
}

int album_years_recent(int i)
{
    return i >= 0 && i < album_years_recent_count() ? recent_no[i] : -1;
}

void album_years_rows_begin(void)
{
    if (!album_years_ready() || count == 0)
    {
        rows_used = ROWS_MOST;
        return;
    }
    struct row *rows = rows_of(core_get_data(handle));
    for (int i = 0; i < ROW_PLACES; i++)
        rows[i].album = -1;
    rows_used = 0;
}

/* with the database's memory held still, as the search goes through its
   songs: nothing waits here */
void album_years_match(const int32_t *tag_seek, void *data)
{
    (void)data;
    if (rows_used >= ROWS_MOST) /* none begun, or the places full */
        return;
    struct album *albums = core_get_data(handle);
    const int32_t album = tag_seek[tag_album];
    const int no = album_in(albums, album, tag_seek[tag_albumartist]);
    const int32_t date = no < 0 ? 0 : albums[no].date;
    struct row *rows = rows_of(albums);
    unsigned i = place_of(album, 0, ROW_PLACES - 1);
    while (rows[i].album != -1 && rows[i].album != album)
        i = (i + 1) & (ROW_PLACES - 1);
    if (rows[i].album == -1)
    {
        rows[i] = (struct row){ album, 0, no };
        rows_used++;
    }
    if (date_after(date, rows[i].date))
        rows[i].date = date;
}

/* the row of this name the search was told of, or NULL */
static const struct row *row_of(const struct album *albums, int32_t album)
{
    if (rows_used >= ROWS_MOST)
        return NULL;
    const struct row *rows = rows_of(albums);
    unsigned i = place_of(album, 0, ROW_PLACES - 1);
    while (rows[i].album != -1)
    {
        if (rows[i].album == album)
            return &rows[i];
        i = (i + 1) & (ROW_PLACES - 1);
    }
    return NULL;
}

int32_t album_years_row_date(int32_t album)
{
    if (!album_years_ready() || count == 0)
        return 0;
    const struct album *albums = core_get_data(handle);
    const struct row *row = row_of(albums, album);
    if (row)
        return row->date;
    const int first = first_of(albums, album);
    return first < 0 ? 0 : name_date(albums, first);
}

int album_years_row(int32_t album)
{
    return album_date_year(album_years_row_date(album));
}

int album_years_row_album(int32_t album)
{
    if (!album_years_ready() || count == 0)
        return -1;
    const struct album *albums = core_get_data(handle);
    const struct row *row = row_of(albums, album);
    return row ? row->no : first_of(albums, album);
}

int album_name_year(int32_t album)
{
    if (!album_years_ready() || count == 0)
        return 0;
    const struct album *albums = core_get_data(handle);
    const int i = first_of(albums, album);
    return i < 0 ? 0 : album_date_year(name_date(albums, i));
}

unsigned album_years_generation(void)
{
    return generation;
}

#else /* !HAVE_TC_RAMCACHE */

bool album_years_make(void) { return false; }
bool album_years_load(void) { return false; }
bool album_years_save(void) { return false; }
bool album_years_ready(void) { return false; }
bool album_years_date_after(int32_t date, int32_t had)
{
    return date > had;
}
int32_t album_date(int32_t album, int32_t albumartist)
{
    (void)album; (void)albumartist;
    return 0;
}
int album_year(int32_t album, int32_t albumartist)
{
    (void)album; (void)albumartist;
    return 0;
}
int album_name_year(int32_t album) { (void)album; return 0; }
unsigned album_years_generation(void) { return 0; }
void album_years_rows_begin(void) {}
void album_years_match(const int32_t *tag_seek, void *data)
{
    (void)tag_seek; (void)data;
}
int album_years_row(int32_t album) { (void)album; return 0; }
int32_t album_years_row_date(int32_t album) { (void)album; return 0; }
int album_years_row_album(int32_t album) { (void)album; return -1; }
int album_years_find(int32_t album, int *n)
{
    (void)album;
    *n = 0;
    return -1;
}
int album_years_number(int32_t album, int32_t albumartist)
{
    (void)album; (void)albumartist;
    return -1;
}
int32_t album_years_album(int no) { (void)no; return -1; }
int32_t album_years_artist(int no) { (void)no; return -1; }
int32_t album_years_date(int no) { (void)no; return 0; }
int album_years_year(int no) { (void)no; return 0; }
int32_t album_years_name_date_of(int no) { (void)no; return 0; }
int album_years_name_year_of(int no) { (void)no; return 0; }
int32_t album_years_first_track(int no) { (void)no; return -1; }
bool album_years_compilation(int no) { (void)no; return false; }
bool album_years_compilation_merged(int no) { (void)no; return false; }
int album_years_compilation_first(int no) { (void)no; return -1; }
bool album_years_compilation_shared(int no) { (void)no; return false; }
uint32_t album_years_compilations_hash(void) { return 0; }
int album_years_count(void) { return 0; }
int album_years_saved_count(int32_t *entries)
{
    (void)entries;
    return -1;
}
size_t album_years_bytes(void)
{
    return 0;
}
uint32_t album_years_hash(void) { return 0; }
int album_years_artist_place(int no) { (void)no; return -1; }
bool album_years_artist_places(void) { return false; }
int album_years_recent_count(void) { return 0; }
int album_years_recent(int i) { (void)i; return -1; }

#endif /* HAVE_TC_RAMCACHE */
