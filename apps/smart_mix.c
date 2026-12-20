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

#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "string-extra.h"
#include "system.h"
#include "general.h"
#include "kernel.h"
#include "file.h"
#include "mv.h"
#include "action.h"
#include "audio.h"
#include "lang.h"
#include "language.h"
#include "list.h"
#include "menu.h"
#include "misc.h"
#include "font.h"
#include "lcd.h"
#include "screens.h"
#include "splash.h"
#include "viewport.h"
#include "playlist.h"
#include "plugin.h"
#include "settings.h"
#include "tagcache.h"
#include "tagtree.h"
#include "transition.h"
#include "rbpaths.h"
#include "crc32.h"
#include "timefuncs.h"
#include "version.h"
#include "file_write.h"
#include "itunesdb.h"
#include "album_years.h"
#include "history_cache.h"
#include "smart_playlists.h"
#include "library_playlists.h"
#include "list_covers.h"
#include "album_header.h"
#include "filetree.h"
#include "smart_editor.h"
#include "root_menu.h"
#include "health_log.h"
#include "gui/line.h"
#include "gui/ui_theme.h"
#include "gui/classic5g_power.h"
#include "gui/wps.h"
#include "gui/statusbar-skinned.h"
#include "smart_mix.h"
#include "song_mix.h"

/* The mixes: the library's SM_AUTOS largest genres, genre families and
   decades, of SM_LEAST_AUTO songs or more, as stock's Genius Mixes are made
   for the library; smart playlists stay in Playlists (the owner's decision,
   2026-12-06), the iPod's own marked Show in Smart Mixes with a page here
   too (the last of this). Before the library's, and not of their count, the
   SM_KINDS of plays that have as many songs: Forgotten Favourites and Never
   Played (the owner's decision, 2026-12-06, smart-mix-s4b). What each row
   shows is kept in memory: from the table made at Updating Library with the
   songs of each (below, the owner's decision, 2026-12-06), else made as the
   screen opens, again only when the library changed. A mix's songs as it
   starts, from the table if it's of the library as it is, else chosen
   again; those of a kind of plays always chosen again, by the plays as they
   are then. Before all of them the pages of the iPod's own smart playlists
   marked to have one (the owner's decisions, 2026-12-08), SM_OWNS at most,
   which are rows of their own (below), the first of the screen's rows'
   numbers. */
#define SM_AUTOS       8
#define SM_KINDS       2
#define SM_ROWS        (SM_KINDS + SM_AUTOS)
#define SM_OWNS        SMART_OWN_SHOWN_MAX
#define SM_ALL_ROWS    (SM_OWNS + SM_ROWS)
#define SM_LEAST_AUTO  50
#define SM_ARTIST_ROOM 48
#define SM_NAME_ROOM   64
/* an own one's conditions as smart_own_read() reads them: the line, and a
   block after it that its file's head is read through, a few reads of it */
#define SM_LINE_ROOM   (SMART_OWN_LINE_MAX + 512)
#define SM_NONE        0xffff
/* the artists' runs looked at for the collage, the largest first, and the
   albums of each tried for one with a cover */
#define SM_TOP         8
#define SM_ALBUM_TRIES 4

/* The plugin buffer as a making lays it out: a mix's songs as their
   entries (4 bytes a song); the artists' and albums' keys (8 bytes a song);
   and the rest for the database's numbers (smart_playlists.c), which the
   playlist's file is written through after. A mix has SM_SONGS_MAX songs at
   most, more than a playlist holds. Nothing is taken from the heap, the core
   or buflib. */
#define SM_SONGS_ROOM  (256 * 1024)
#define SM_KEYS_ROOM   (512 * 1024)
#define SM_ENGINE_AT   (SM_SONGS_ROOM + SM_KEYS_ROOM)
#define SM_SONGS_MAX   32768

/* A record's kinds, as smart_mix.dat keeps them: a smart playlist's mix
   (MIX_OWN, MIX_FINDER) only in a record of before the lists left Smart
   Mixes; a song's (song_mix.c), of no row, its record's source its
   conditions; the kinds of plays, of no value nor name; and an own one's
   page (MIX_MARKED), its source its file's path and its value OWN_DATED if
   it goes by the clock. An older firmware takes the last for a genre of
   that name, which has no songs: it plays on as it was loaded */
enum { MIX_OWN, MIX_FINDER, MIX_FAMILY, MIX_GENRE, MIX_DECADE, MIX_SONG,
       MIX_FORGOTTEN, MIX_UNPLAYED, MIX_MARKED };
#define OWN_DATED 1
/* the kinds of plays, in the rows' order: songs played SM_FORGOTTEN_PLAYS
   times or more, the last time more than SM_FORGOTTEN_DAYS days ago; and
   those never played, on the iPod or in Finder, whose plays the database
   has together */
static const uint8_t play_kinds[SM_KINDS] = { MIX_FORGOTTEN, MIX_UNPLAYED };
#define SM_FORGOTTEN_PLAYS 3
#define SM_FORGOTTEN_DAYS  90

struct mix {
    uint8_t kind;
    uint8_t artists;        /* its artists, 3 for more than two */
    uint8_t albums;         /* of its collage */
    uint8_t bit;            /* its songs' in the table's bytes, SM_NO_BIT */
    uint16_t value;         /* a family, a shown genre, a decade's first year */
    uint16_t source;        /* in the pool: a genre's or a family's name */
    uint16_t artist[2];     /* in the pool: its two with the most songs */
    int songs;
    int album[LP_COLLAGE];  /* by their numbers in the table of years */
};

struct rows {
    struct mix mix[SM_ROWS];
    int count;
    size_t used;
    char pool[(SM_NAME_ROOM + 2 * SM_ARTIST_ROOM) * SM_ROWS];
};
static struct rows autos;

/* The own ones' pages, rows before the autos': each one's path, and its
   artists' names in a room of its own, which its mix's artist[] are
   places in; the paths' hashes (itunesdb_path_hash()) of all those
   marked, with a page or not, and their lines' crc_32(), while they're
   SM_OWNS at most, for whether a Done or a Rename touches one; and of all
   of them the sum of each one's path and line (own_mark()), whatever
   their order, which they're of: the same as songs change, which change
   their files' sizes and times. Kept as it is in smart_mixes_own.dat */
#define SM_OWN_ROOM    (2 * SM_ARTIST_ROOM)
struct own_pages {
    struct mix mix[SM_OWNS];
    int32_t count;
    int32_t marked;
    uint64_t marks;
    uint64_t seen[SM_OWNS];
    uint32_t lines[SM_OWNS];
    char path[SM_OWNS][MAX_PATH];
    char artists[SM_OWNS][SM_OWN_ROOM];
};
static struct own_pages owns;
/* where they're kept (own_save()) */
#define OWN_PAGES_FILE ROCKBOX_DIR "/smart_mixes_own.dat"

/* the rows, by the library alone: of the table, whose key table_of is, or
   made as the screen opened */
static struct {
    bool made;
    bool table;
    int commitid;
} autos_state;

/** The table: the rows and their songs, made at Updating Library **/

/* Smart Mixes' table, smart_mixes.dat: the rows as make_autos() makes them,
   and each song of music's of them, a bit in a byte of its entry's
   (smart_rows_masks()); made in one pass over the library at Updating
   Library, the artists and collages of all the rows from one sort of their
   songs by artist, as describe() has each. Taken into memory there, or as
   the boot's Updating Library reads it back, and a mix's songs read from
   its bytes as it starts, a song deleted since passed over. What it's of is
   its key: of another library, or none made, the rows are made as the
   screen opens and a mix's songs chosen as it starts, as before. A collage's
   albums are those with a cover in the lists' covers (list_covers_which()),
   which the list draws collages of, not those the iTunes database has art
   for (the owner's decision, 2026-12-06): an album the lists have no cover
   of leaves its place to the next. Without the lists' covers, as when they
   can't be made, those the iTunes database has art for, as the screen's
   own (describe()), for Classic's page, which draws that art. A kind
   of plays' row has no bit: its songs change with each play, and are
   chosen as it starts. The file: the head, its rows, then the bytes of the
   entries. */
#define TABLE_FILE    ROCKBOX_DIR "/smart_mixes.dat"
#define TABLE_MAGIC   0x534d5442 /* "SMTB" */
/* raised with any change of what the file holds or means, of the key or of
   how the rows and their songs are made; the key's firmware is crc_32() of
   rbversion, which two builds of one revision on one day share. 2: the
   collages by the iTunes database's art without the lists' covers; 3: the
   kinds of plays' rows first; 4: each row's bit on all its songs, not its
   first LP_MAX */
#define TABLE_VERSION 4
/* rows of a head made for a library the table can't be made of, which its
   screen makes them for as it opens, not made again at each boot */
#define TABLE_NONE    0xffffffffu
#define SM_NO_BIT     0xff

struct table_key {
    uint32_t firmware;      /* crc_32() of rbversion: the table's maker */
    int32_t commitid;
    uint32_t entries;       /* tagcache_entry_count(): the bytes' */
    uint32_t live;          /* of them, songs of music not deleted */
    uint32_t albums, years; /* album_years_count(), album_years_hash() */
    uint32_t genres;        /* genre-table.dat's crc, as its head has it */
    uint32_t pad;
    uint64_t genre_names, artist_names; /* tagcache_tag_file_hash() */
};

struct table_row {
    uint8_t kind, bit, artists, albums;
    uint16_t value, pad;
    int32_t songs;
    int32_t album[LP_COLLAGE];
    char source[SM_NAME_ROOM];
    char artist[2][SM_ARTIST_ROOM];
};

struct table_head {
    uint32_t magic, version;
    struct table_key key;
    uint32_t rows;          /* or TABLE_NONE */
    uint32_t rows_crc;      /* crc_32() of the rows */
    uint32_t masks_crc;     /* of the entries' bytes */
    uint32_t pad;
};

/* the key of the table the rows in memory are of, with autos_state.table */
static struct table_key table_of;

/* the own ones' pages in memory: made or read back, of the library whose
   key is key, and of the file of the iPod's own as it was at its change
   gen (smart_own_generation()), or found the same since */
static struct {
    bool made;
    unsigned gen;
    struct table_key key;
} owns_state;

/* They're of the library as it is, by what is cheap to tell, as the
   table's rows are (table_current()); and of the file of them, changed
   gen times since the boot */
static bool owns_library_current(void)
{
    return owns_state.made
           && owns_state.key.commitid == tagcache_get_commitid()
           && owns_state.key.entries == (uint32_t)tagcache_entry_count()
           && owns_state.key.albums == (uint32_t)album_years_count()
           && owns_state.key.years == album_years_hash();
}

static bool owns_current(void)
{
    return owns_library_current()
           && owns_state.gen == smart_own_generation();
}

/* the changes of the file of them since the pages were made of it: 1
   after a Done, a Rename, a Move or a Delete, each of whose changes is
   made to them alone; -1 if they aren't of the library as it is */
static int own_changes(void)
{
    return owns_library_current()
           ? (int)(smart_own_generation() - owns_state.gen) : -1;
}

/* The rows in memory are the table's and of the library as it is, by what
   is cheap to tell, as the screen opens and a mix starts: its genres and
   the rest are told at Updating Library (smart_mixes_stale()), which makes
   it again or forgets it (smart_mixes_forget()) */
static bool table_current(void)
{
    return autos_state.made && autos_state.table
           && table_of.commitid == tagcache_get_commitid()
           && table_of.entries == (uint32_t)tagcache_entry_count()
           && table_of.albums == (uint32_t)album_years_count()
           && table_of.years == album_years_hash();
}

/* the rows in memory are of the library as it is: the table's, or made as
   the screen opened */
static bool rows_current(void)
{
    return autos_state.made && autos_state.commitid == tagcache_get_commitid()
           && (!autos_state.table || table_current());
}

static const char *pool_str(const char *pool, uint16_t at)
{
    return at == SM_NONE ? "" : pool + at;
}

static uint16_t pool_put(char *pool, size_t room, size_t *used,
                         const char *s)
{
    const size_t len = strlen(s) + 1;
    if (*used + len > room || *used >= SM_NONE)
        return SM_NONE;
    memcpy(pool + *used, s, len);
    const uint16_t at = *used;
    *used += len;
    return at;
}

/** Rows **/

static int mix_count(void)
{
    return owns.count + autos.count;
}

/* the own ones' first */
static bool row_own(int row)
{
    return row < owns.count;
}

static const struct mix *mix_at(int row)
{
    return row_own(row) ? &owns.mix[row] : &autos.mix[row - owns.count];
}

/* where its artists' names are */
static const char *row_pool(int row)
{
    return row_own(row) ? owns.artists[row] : autos.pool;
}

/* a genre's or a family's name, an own one's path */
static const char *mix_source(int row)
{
    return row_own(row) ? owns.path[row]
                        : pool_str(autos.pool, mix_at(row)->source);
}

/* an own one's name, as Playlists shows it: its file's, without the
   extension */
static const char *own_name(const char *path, char *buf, size_t size)
{
    const char *slash = strrchr(path, '/');
    strmemccpy(buf, slash ? slash + 1 : path, size);
    char *ext = strrchr(buf, '.');
    if (ext && ext != buf)
        *ext = '\0';
    return buf;
}

/* its name: an own one's, a genre's, a family's, a decade's or a kind of
   plays' */
static const char *mix_name(int row, char *buf, size_t size)
{
    const struct mix *m = mix_at(row);
    if (m->kind == MIX_MARKED)
        own_name(mix_source(row), buf, size);
    else if (m->kind == MIX_FORGOTTEN || m->kind == MIX_UNPLAYED)
        strmemccpy(buf, str(m->kind == MIX_FORGOTTEN ? LANG_MIX_FORGOTTEN
                                                     : LANG_MIX_UNPLAYED), size);
    else if (m->kind == MIX_DECADE)
        snprintf(buf, size, str(LANG_MIX_OF_DECADE), (int)m->value);
    else
        snprintf(buf, size, str(LANG_MIX_OF_GENRE), mix_source(row));
    return buf;
}

/* "Artist & Artist", "Artist, Artist & others", or the one */
static const char *mix_artists(int row, char *buf, size_t size)
{
    const struct mix *m = mix_at(row);
    const char *a = pool_str(row_pool(row), m->artist[0]);
    const char *b = pool_str(row_pool(row), m->artist[1]);
    if (m->artists == 0 || !a[0])
        return "";
    if (m->artists == 1 || !b[0])
        return a;
    snprintf(buf, size, str(m->artists == 2 ? LANG_MIX_TWO_ARTISTS
                                            : LANG_MIX_ARTISTS_MORE), a, b);
    return buf;
}

/** The mix playing: the record of the one last started **/

#define RECORD_FILE  ROCKBOX_DIR "/smart_mix.dat"
#define RECORD_MAGIC 0x534d5831 /* "SMX1" */

struct mix_record {
    uint32_t magic;
    int32_t commitid;       /* of the library it was made of */
    uint32_t amount;        /* its songs as it started */
    uint8_t kind;
    uint8_t pad;
    uint16_t value;
    char slot[MAX_PATH];    /* the playlist's file it plays from */
    char source[MAX_PATH];  /* a genre's name, a song's mix's conditions,
                               an own one's path; an older record's list's
                               path */
};

static struct {
    bool read, ok;
    struct mix_record r;
} record;

static bool record_load(void)
{
    if (!record.read)
    {
        record.read = true;
        const int fd = open(RECORD_FILE, O_RDONLY);
        record.ok = fd >= 0
                    && read(fd, &record.r, sizeof(record.r)) == sizeof(record.r)
                    && record.r.magic == RECORD_MAGIC;
        if (fd >= 0)
            close(fd);
        record.r.slot[sizeof(record.r.slot) - 1] = '\0';
        record.r.source[sizeof(record.r.source) - 1] = '\0';
    }
    return record.ok;
}

/* none, before a new list replaces the one playing: no record is ever of
   another list than the one it names */
static void record_drop(void)
{
    remove(RECORD_FILE);
    record.read = true;
    record.ok = false;
}

/* the same before a mix's file is written into the free slot, which may be
   the one an old record names; the record of the mix playing names the
   other, and stays until the new one replaces it (record_write()) */
static void record_drop_unless_playing(void)
{
    if (!smart_mix_playing())
        record_drop();
}

static void record_put(void)
{
    const struct mix_record *r = &record.r;
    const int fd = open(RECORD_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    record.ok = fd >= 0 && write(fd, r, sizeof(*r)) == sizeof(*r);
    if (fd >= 0)
        close(fd);
    if (!record.ok)
        remove(RECORD_FILE);
}

static void record_write(const struct mix *m, const char *source)
{
    struct mix_record *r = &record.r;
    memset(r, 0, sizeof(*r));
    r->magic = RECORD_MAGIC;
    r->commitid = tagcache_get_commitid();
    r->amount = playlist_amount();
    r->kind = m->kind;
    r->value = m->value;
    strmemccpy(r->source, source, sizeof(r->source));
    record.read = true;
    record.ok = playlist_get_name(NULL, r->slot, sizeof(r->slot)) != NULL;
    if (record.ok)
        record_put();
}

bool smart_mix_playing(void)
{
    char name[MAX_PATH];
    return playlist_is_mix() && record_load()
           && playlist_get_name(NULL, name, sizeof(name))
           && !strcmp(name, record.r.slot);
}

/* of the kinds the screen lists */
static bool kind_listed(int kind)
{
    return kind == MIX_FAMILY || kind == MIX_GENRE || kind == MIX_DECADE
           || kind == MIX_FORGOTTEN || kind == MIX_UNPLAYED;
}

/* the clock set: Forgotten Favourites' songs are chosen by their last plays'
   times, a page's in smart_playlists.c (mix_songs(), smart_choose_songs()),
   After an Album's in song_mix.c; none without it. Made only with it, its row
   stays in a table whose key has no clock; its page and draw wait for it */
static bool clock_set(void)
{
#if CONFIG_RTC
    return valid_time(get_time());
#else
    return false;
#endif
}

static bool hidden_is(int kind, unsigned value, const char *name);
static int playing_row(void);
static bool row_open(int row);

/* and with a page: one hidden plays on, no page shows it, nor one of
   Forgotten Favourites without the clock; nor an own one's without its
   page, as after a Delete, nor without the clock for one by it */
bool smart_mix_playing_listed(void)
{
    if (!smart_mix_playing())
        return false;
    if (record.r.kind == MIX_MARKED)
    {
        const int row = playing_row();
        return row >= 0 && row_open(row);
    }
    return kind_listed(record.r.kind)
           && !hidden_is(record.r.kind, record.r.value, record.r.source)
           && (record.r.kind != MIX_FORGOTTEN || clock_set());
}

void smart_mix_song_writing(void)
{
    record_drop_unless_playing();
}

void smart_mix_song_made(const char *conditions)
{
    struct mix m;
    memset(&m, 0, sizeof(m));
    m.kind = MIX_SONG;
    record_write(&m, conditions);
}

/** The mixes hidden **/

/* A mix's page's Hide (the owner's decisions, 2026-12-06 and 2026-12-07):
   its kind and what it's of, in a file of SM_HIDDEN_MAX at most, which no
   Updating Library touches, so that it stays hidden across library
   changes, a genre or a family by its name, which a new genre table may
   number otherwise, and a decade by its first year. Its row stays among
   the rows, which the next largest doesn't take the place of; the pages
   and a Random Mix leave it out. Restore Hidden Mixes empties it. Read
   into a static at Updating Library's end and as a page or a Random Mix
   first needs it, written by those two on the UI's thread. The file keeps
   the name it had when the item was Delete, which iPods already have */
#define HIDDEN_FILE   ROCKBOX_DIR "/smart_mixes_deleted.dat"
#define HIDDEN_MAGIC  0x534d4431 /* "SMD1" */
#define SM_HIDDEN_MAX 32

struct hidden_mix {
    uint8_t kind, pad;
    uint16_t value;
    char name[SM_NAME_ROOM];
};

static struct {
    bool read;
    uint32_t count;
    struct hidden_mix mix[SM_HIDDEN_MAX];
} hidden;

static void hidden_load(bool again)
{
    if (hidden.read && !again)
        return;
    hidden.read = true;
    hidden.count = 0;
    uint32_t head[2];
    /* what a cut left of its last writing put right first */
    fw_recover(HIDDEN_FILE);
    const int fd = open(HIDDEN_FILE, O_RDONLY);
    if (fd < 0)
        return;
    const ssize_t bytes = read(fd, head, sizeof(head)) == sizeof(head)
                          && head[0] == HIDDEN_MAGIC && head[1] <= SM_HIDDEN_MAX
                          ? (ssize_t)(head[1] * sizeof(hidden.mix[0])) : -1;
    if (bytes >= 0 && read(fd, hidden.mix, bytes) == bytes)
        hidden.count = head[1];
    close(fd);
    for (uint32_t i = 0; i < hidden.count; i++)
        hidden.mix[i].name[SM_NAME_ROOM - 1] = '\0';
}

/* the list as it is now in its file, none at all as none; false if it
   couldn't be written, the file before then as it was. The owner's choices,
   which nothing makes again: FW_KEEP */
static bool hidden_write(void)
{
    if (hidden.count == 0)
    {
        /* nothing a failed writing left beside it to take the name after */
        fw_recover(HIDDEN_FILE);
        return remove(HIDDEN_FILE) == 0 || !file_exists(HIDDEN_FILE);
    }
    const uint32_t head[2] = { HIDDEN_MAGIC, hidden.count };
    struct fw w;
    const bool ok = fw_open(&w, HIDDEN_FILE, FW_KEEP, NULL, 0)
                    && fw_put(&w, head, sizeof(head))
                    && fw_put(&w, hidden.mix,
                              hidden.count * sizeof(hidden.mix[0]));
    return fw_close(&w, ok);
}

static bool hidden_is(int kind, unsigned value, const char *name)
{
    hidden_load(false);
    for (uint32_t i = 0; i < hidden.count; i++)
    {
        const struct hidden_mix *h = &hidden.mix[i];
        if (h->kind != kind)
            continue;
        if (kind == MIX_GENRE || kind == MIX_FAMILY ? !strcmp(h->name, name)
            : kind == MIX_DECADE ? h->value == value : true)
            return true;
    }
    return false;
}

/* one more hidden, the first hidden forgotten for it if they're as many
   as the file holds: false if it couldn't be written, the list then as it
   was */
static bool hidden_add(int kind, unsigned value, const char *name)
{
    hidden_load(false);
    if (hidden_is(kind, value, name))
        return true;
    struct hidden_mix h;
    memset(&h, 0, sizeof(h));
    h.kind = kind;
    h.value = value;
    strmemccpy(h.name, name, sizeof(h.name));
    const bool full = hidden.count == SM_HIDDEN_MAX;
    struct hidden_mix first = hidden.mix[0];
    if (full)
        memmove(&hidden.mix[0], &hidden.mix[1],
                (SM_HIDDEN_MAX - 1) * sizeof(hidden.mix[0]));
    hidden.mix[full ? SM_HIDDEN_MAX - 1 : hidden.count++] = h;
    if (hidden_write())
        return true;
    if (full)
    {
        memmove(&hidden.mix[1], &hidden.mix[0],
                (SM_HIDDEN_MAX - 1) * sizeof(hidden.mix[0]));
        hidden.mix[0] = first;
    }
    else
        hidden.count--;
    return false;
}

/* an own one's never: Edit Conditions takes it out */
static bool row_hidden(int row)
{
    const struct mix *m = mix_at(row);
    return !row_own(row) && hidden_is(m->kind, m->value, mix_source(row));
}

/* a row with a page, and drawn for After an Album: not hidden, and
   Forgotten Favourites and an own one by the clock only with it set
   (clock_set()) */
static bool row_open(int row)
{
    const struct mix *m = mix_at(row);
    return !row_hidden(row)
           && ((m->kind != MIX_FORGOTTEN
                && !(m->kind == MIX_MARKED && (m->value & OWN_DATED)))
               || clock_set());
}

/* some row hidden, which Restore Hidden Mixes brings back */
static bool any_row_hidden(void)
{
    for (int row = 0; row < mix_count(); row++)
    {
        if (row_hidden(row))
            return true;
    }
    return false;
}

/* whether row is the mix of kind and value, and of source's name for a
   genre or a family: a genre's value is its place in the genre table,
   another genre's in another table; an own one's by its path alone, its
   value its conditions' as it started */
static bool row_is(int row, int kind, unsigned value, const char *source)
{
    const struct mix *m = mix_at(row);
    if (kind == MIX_MARKED)
        return m->kind == MIX_MARKED && lp_same_file(mix_source(row), source);
    return m->kind == kind && m->value == value
           && ((kind != MIX_GENRE && kind != MIX_FAMILY)
               || !strcmp(mix_source(row), source));
}

/* the row of the mix playing, -1 for none */
static int playing_row(void)
{
    if (!smart_mix_playing())
        return -1;
    for (int row = 0; row < mix_count(); row++)
    {
        if (row_is(row, record.r.kind, record.r.value, record.r.source))
            return row;
    }
    return -1;
}

/** Making **/

static void making_progress(int done, int total)
{
    if (total > 0)
        smart_making_at(done * 100 / total);
}

static int cmp_u64(const void *a, const void *b)
{
    const uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static int cmp_u32(const void *a, const void *b)
{
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

static bool has_cover(const uint8_t *covers, int count, uint32_t no)
{
    return no < (uint32_t)count && (covers[no >> 3] & (1 << (no & 7)));
}

/* Of a mix's songs: its artists, the two with the most songs named, and its
   collage, an album of each of the artists with the most songs, their
   largest with a cover, as many as LP_COLLAGE: in the lists' covers, a bit
   an album of count (the table's, describe_row()), or without them (NULL)
   that the iTunes database has art for. Through keys, of max */
static void describe(struct mix *m, char *pool, size_t room, size_t *used,
                     const uint32_t *songs, int n, uint64_t *keys, int max,
                     const uint8_t *covers, int count)
{
    int k = 0;
    for (int i = 0; i < n && k < max; i++)
    {
        const long key = tagcache_sort_key(songs[i], tag_artist);
        if (key >= 0)
            keys[k++] = (uint64_t)(uint32_t)key << 32 | songs[i];
    }
    qsort(keys, k, sizeof(*keys), cmp_u64);
    int top_at[SM_TOP], top_len[SM_TOP];
    int tops = 0, distinct = 0;
    for (int i = 0, end; i < k; i = end)
    {
        end = i + 1;
        while (end < k && keys[end] >> 32 == keys[i] >> 32)
            end++;
        distinct++;
        const int len = end - i;
        int at = tops;
        while (at > 0 && top_len[at - 1] < len)
            at--;
        if (at >= SM_TOP)
            continue;
        if (tops < SM_TOP)
            tops++;
        memmove(&top_at[at + 1], &top_at[at], (tops - 1 - at) * sizeof(int));
        memmove(&top_len[at + 1], &top_len[at], (tops - 1 - at) * sizeof(int));
        top_at[at] = i;
        top_len[at] = len;
    }
    m->artists = MIN(distinct, 3);
    m->artist[0] = m->artist[1] = SM_NONE;
    for (int a = 0; a < 2 && a < tops; a++)
    {
        char name[SM_ARTIST_ROOM];
        if (tagcache_get_string((uint32_t)keys[top_at[a]], tag_artist, name,
                                sizeof(name)))
            m->artist[a] = pool_put(pool, room, used, name);
    }
    m->albums = 0;
    for (int a = 0; a < tops && m->albums < LP_COLLAGE; a++)
    {
        /* this artist's songs by their albums */
        uint64_t *run = keys + top_at[a];
        const int len = top_len[a];
        for (int j = 0; j < len; j++)
        {
            const uint32_t idx = (uint32_t)run[j];
            const int no = tagtree_song_album(idx);
            run[j] = (uint64_t)(no < 0 ? 0xffffffffu : (uint32_t)no) << 32 | idx;
        }
        qsort(run, len, sizeof(*run), cmp_u64);
        int tried[SM_ALBUM_TRIES];
        for (int t = 0; t < SM_ALBUM_TRIES; t++)
        {
            int best = -1, best_len = 0;
            for (int i = 0, end; i < len; i = end)
            {
                end = i + 1;
                while (end < len && run[end] >> 32 == run[i] >> 32)
                    end++;
                const uint32_t no = run[i] >> 32;
                bool skip = no == 0xffffffffu;
                for (int s = 0; !skip && s < t; s++)
                    skip = (uint32_t)tried[s] == no;
                for (int s = 0; !skip && s < m->albums; s++)
                    skip = (uint32_t)m->album[s] == no;
                if (!skip && end - i > best_len)
                {
                    best = i;
                    best_len = end - i;
                }
            }
            if (best < 0)
                break;
            tried[t] = run[best] >> 32;
            if (covers ? has_cover(covers, count, tried[t])
                       : album_header_song_cover((uint32_t)run[best]) == 1)
            {
                m->album[m->albums++] = tried[t];
                break;
            }
        }
    }
}

/* the automatic ones' candidates, the largest SM_AUTOS kept in order */
struct auto_pick {
    int by;
    unsigned value;
    int songs;
    char name[SM_NAME_ROOM];
};
struct auto_picks {
    struct auto_pick pick[SM_AUTOS];
    int count;
};
static struct auto_picks picks;

/* into the picks at data */
static void auto_each(int by, unsigned value, const char *name, int songs,
                      void *data)
{
    struct auto_picks *to = data;
    if (name && strlen(name) >= SM_NAME_ROOM)
        return;
    int at = to->count;
    while (at > 0 && to->pick[at - 1].songs < songs)
        at--;
    if (at >= SM_AUTOS)
        return;
    if (to->count < SM_AUTOS)
        to->count++;
    memmove(&to->pick[at + 1], &to->pick[at],
            (to->count - 1 - at) * sizeof(to->pick[0]));
    struct auto_pick *p = &to->pick[at];
    p->by = by;
    p->value = value;
    p->songs = songs;
    strmemccpy(p->name, name ? name : "", sizeof(p->name));
}

/* the conditions that choose an automatic one's songs (smart_playlists.c),
   its name's , ; % escaped */
static void auto_line(int kind, unsigned value, const char *name, char *line,
                      size_t size)
{
    if (kind == MIX_FORGOTTEN)
    {
        snprintf(line, size, "plays=%d-;idle=%d", SM_FORGOTTEN_PLAYS,
                 SM_FORGOTTEN_DAYS);
        return;
    }
    if (kind == MIX_UNPLAYED)
    {
        strlcpy(line, "plays=0", size);
        return;
    }
    if (kind == MIX_DECADE)
    {
        snprintf(line, size, "years=%u-%u", value, value + 9);
        return;
    }
    size_t at = strlcpy(line, kind == MIX_FAMILY ? "family=" : "genre=", size);
    for (const char *p = name; *p && at + 4 < size; p++)
    {
        if (*p == ',' || *p == ';' || *p == '%')
            at += snprintf(line + at, size - at, "%%%02X", (unsigned char)*p);
        else
            line[at++] = *p;
    }
    line[MIN(at, size - 1)] = '\0';
}

static int cmp_pick(const void *a, const void *b)
{
    const struct auto_pick *x = a, *y = b;
    const bool dx = x->by == SMART_BY_DECADE, dy = y->by == SMART_BY_DECADE;
    if (dx != dy)
        return dx - dy;
    if (dx)
        return (int)x->value - (int)y->value;
    return y->songs - x->songs;
}

/* a stable order: the picks' own, by size, kept for those alike */
static void picks_sort(struct auto_picks *to)
{
    for (int i = 1; i < to->count; i++)
    {
        for (int j = i; j > 0 && cmp_pick(&to->pick[j - 1], &to->pick[j]) > 0; j--)
        {
            struct auto_pick t = to->pick[j];
            to->pick[j] = to->pick[j - 1];
            to->pick[j - 1] = t;
        }
    }
}

static int kind_of_pick(int by)
{
    return by == SMART_BY_FAMILY ? MIX_FAMILY
           : by == SMART_BY_GENRE ? MIX_GENRE : MIX_DECADE;
}

/* Whether a mix the library's counts found is one of Smart Mixes': the
   screen's rows (make_autos(), smart_mixes_make()) take only those it
   passes, and leave out one of fewer than SM_LEAST_AUTO songs as they're
   chosen or placed, or one their pool has no room for. After an Album's
   draw (smart_mix_random()) takes the rows when they're of the library as
   it is; else it counts in the playlist's room, takes those it passes, and
   leaves out the genres and families when that is short. A mix the user
   hid isn't left out here but where the rows are shown and drawn
   (hidden_is()): the rows keep it, so that the next largest doesn't take
   its place (the owner's decision, 2026-12-06) */
static bool auto_listed(const struct auto_pick *p)
{
    return p->songs >= SM_LEAST_AUTO;
}

/* A kind of plays' row at the end of rows, of the songs it has now, if they
   are SM_LEAST_AUTO or more: their entries into songs, of max, through the
   database's numbers in engine, and its artists and collage through keys,
   of keys_max, as describe() makes them, by covers of count */
static void play_row(struct rows *rows, int kind, char *engine,
                     size_t engine_size, uint32_t *songs, int max,
                     uint64_t *keys, int keys_max, const uint8_t *covers,
                     int count)
{
    char line[2 * SM_NAME_ROOM + 16];
    auto_line(kind, 0, "", line, sizeof(line));
    int all;
    const int n = smart_choose_songs(line, engine, engine_size, songs, max,
                                     &all);
    if (n < 0 || all < SM_LEAST_AUTO || rows->count >= SM_ROWS)
        return;
    struct mix m;
    memset(&m, 0, sizeof(m));
    m.kind = kind;
    m.bit = SM_NO_BIT;
    m.source = pool_put(rows->pool, sizeof(rows->pool), &rows->used, "");
    if (m.source == SM_NONE)
        return;
    m.songs = all;
    describe(&m, rows->pool, sizeof(rows->pool), &rows->used, songs, n, keys,
             keys_max, covers, count);
    rows->mix[rows->count++] = m;
}

/* how long the rows' last making took in each of its parts, in ticks, for
   its line in health.log (make_rows()): counts with the library's read in
   them */
static struct {
    long counts, songs, covers;
} autos_took;

/* The rows, by the library alone: the kinds of plays, then the largest
   genres, genre families and decades, genres and families first, the
   largest first, then decades, the earliest first. True if they were made
   now, not kept nor failed */
static bool make_autos(char *buf, size_t size)
{
    const int commitid = tagcache_get_commitid();
    if (rows_current())
        return false;
    memset(&autos_took, 0, sizeof(autos_took));
    /* none of another library's, if they can't be counted now */
    autos.count = 0;
    autos.used = 0;
    autos_state.made = false;
    autos_state.table = false;
    picks.count = 0;
    char *engine = buf + SM_ENGINE_AT;
    const size_t engine_size = size - SM_ENGINE_AT;
    long at = current_tick;
    const bool counted = smart_library_counts(engine, engine_size,
                                              SM_LEAST_AUTO, auto_each, &picks);
    autos_took.counts = current_tick - at;
    if (!counted)
        return false;
    autos_state.made = true;
    autos_state.commitid = commitid;
    picks_sort(&picks);
    uint32_t *songs = (uint32_t *)buf;
    uint64_t *keys = (uint64_t *)(buf + SM_SONGS_ROOM);
    at = current_tick;
    for (int i = 0; i < SM_KINDS; i++)
        play_row(&autos, play_kinds[i], engine, engine_size, songs,
                 SM_SONGS_ROOM / sizeof(*songs), keys,
                 SM_KEYS_ROOM / sizeof(*keys), NULL, 0);
    autos_took.songs += current_tick - at;
    for (int i = 0; i < picks.count; i++)
    {
        const struct auto_pick *p = &picks.pick[i];
        if (!auto_listed(p))
            continue;
        struct mix m;
        memset(&m, 0, sizeof(m));
        m.kind = kind_of_pick(p->by);
        m.value = p->value;
        m.bit = SM_NO_BIT;
        m.source = pool_put(autos.pool, sizeof(autos.pool), &autos.used,
                            p->name);
        if (m.source == SM_NONE)
            continue;
        char line[2 * SM_NAME_ROOM + 16];
        auto_line(m.kind, m.value, p->name, line, sizeof(line));
        at = current_tick;
        int all;
        const int n = smart_choose_songs(line, engine, engine_size, songs,
                                         SM_SONGS_ROOM / sizeof(*songs), &all);
        autos_took.songs += current_tick - at;
        if (n < 0 || all < SM_LEAST_AUTO)
            continue;
        m.songs = all;
        at = current_tick;
        describe(&m, autos.pool, sizeof(autos.pool), &autos.used, songs, n,
                 keys, SM_KEYS_ROOM / sizeof(*keys), NULL, 0);
        autos_took.covers += current_tick - at;
        autos.mix[autos.count++] = m;
        smart_making_at((i + 1) * 100 / picks.count);
    }
    return true;
}

static void owns_fallback(char *buf, size_t size);

/* the rows as the library is now, Making Mix shown if that takes long: true
   if it was. Nothing at all while those in memory are of it: the table's,
   or made before; and the own ones' pages, as Updating Library or a Done
   would have made them but couldn't, a line in health.log telling it */
static bool make_rows(void)
{
    const bool autos_due = !rows_current();
    const bool owns_due = !owns_current();
    if (!autos_due && !owns_due)
        return false;
    size_t size;
    char *buf = plugin_get_buffer(&size);
    if (!buf || size <= SM_ENGINE_AT)
        return false;
    smart_making_begin();
    bool made = false;
    if (autos_due)
    {
        smart_making_span(0, owns_due ? 80 : 100);
        made = make_autos(buf, size);
    }
    if (owns_due)
    {
        smart_making_span(autos_due ? 80 : 0, 100);
        owns_fallback(buf, size);
    }
    const bool shown = smart_making_end("smart mixes' rows");
    /* and where its time went, for its owner to send: of rows made */
    if (shown && made)
        health_note("smart mixes' rows: the library counted in %ld ms, the "
                    "rows' songs chosen in %ld ms, their artists and covers "
                    "in %ld ms", autos_took.counts * 1000 / HZ,
                    autos_took.songs * 1000 / HZ,
                    autos_took.covers * 1000 / HZ);
    return shown;
}

#ifdef HAVE_TC_RAMCACHE
/* a song of music not deleted, as the passes take them (smart_playlists.c) */
static void count_live(int idx_id, const int32_t *tag_seek, void *data)
{
    (void)tag_seek;
    const int kind = tagcache_track_kind(idx_id);
    if (kind != 1 && kind != 2)
        (*(uint32_t *)data)++;
}

/* genre-table.dat's crc, as its head has it (genres.h): 0 without it */
static uint32_t genres_crc(void)
{
    uint8_t head[16];
    const int fd = open(HISTORY_GENRE_TABLE, O_RDONLY);
    if (fd < 0)
        return 0;
    const bool ok = read(fd, head, sizeof(head)) == sizeof(head);
    close(fd);
    return ok ? head[12] | (uint32_t)head[13] << 8 | (uint32_t)head[14] << 16
                | (uint32_t)head[15] << 24
              : 0;
}

/* the songs counted, as of the entries' generation */
static uint32_t live_now(void)
{
    static struct {
        unsigned long generation;
        uint32_t live;
    } kept;
    const unsigned long generation = tagcache_entries_generation();
    if (generation && kept.generation == generation)
        return kept.live;
    uint32_t live = 0;
    tagcache_for_each_track(count_live, &live);
    if (generation)
    {
        kept.generation = generation;
        kept.live = live;
    }
    return live;
}

/* the library as it is now, as the table goes by it: a pass over the
   entries in memory, a few milliseconds, made again only as they change,
   and the genre table's head */
static void key_now(struct table_key *k)
{
    memset(k, 0, sizeof(*k));
    k->firmware = crc_32(rbversion, strlen(rbversion), 0xffffffff);
    k->commitid = tagcache_get_commitid();
    k->entries = tagcache_entry_count();
    k->live = live_now();
    k->albums = album_years_count();
    k->years = album_years_hash();
    k->genres = genres_crc();
    k->genre_names = tagcache_tag_file_hash(tag_genre);
    k->artist_names = tagcache_tag_file_hash(tag_artist);
}

/* the file's head, if it's of the library as now is */
static bool head_current(struct table_head *h, int fd, const struct table_key *now)
{
    return read(fd, h, sizeof(*h)) == sizeof(*h) && h->magic == TABLE_MAGIC
           && h->version == TABLE_VERSION
           && !memcmp(&h->key, now, sizeof(*now))
           && (h->rows <= SM_ROWS || h->rows == TABLE_NONE);
}

bool smart_mixes_stale(void)
{
    /* none without the database in memory and its table of years, which
       it's made of: told again once they are */
    const struct tagcache_stat *tc = tagcache_get_stat();
    if (!tc->ready || !tc->ramcache || !album_years_ready()
        || !tagcache_finds_entries())
        return false;
    struct table_key now;
    key_now(&now);
    struct table_head h;
    const int fd = open(TABLE_FILE, O_RDONLY);
    const bool made = fd >= 0 && head_current(&h, fd, &now);
    if (fd >= 0)
        close(fd);
    return !made;
}

void smart_mixes_forget(void)
{
    remove(TABLE_FILE);
    /* the rows stay, of the same library, a mix's songs chosen again */
    autos_state.table = false;
    /* and the own ones' pages, whose collages are of the lists' covers too:
       made again after the playlists' pass */
    remove(OWN_PAGES_FILE);
    owns_state.made = false;
}

static bool in_field(const char *s, size_t size)
{
    return memchr(s, '\0', size) != NULL;
}

bool smart_mixes_load(void)
{
    /* and the mixes hidden, as the file has them now */
    hidden_load(true);
    if (table_current())
        return true;
    if (!tagcache_finds_entries() || !album_years_ready())
        return false;
    size_t size;
    char *buf = plugin_get_buffer(&size);
    if (!buf || size < sizeof(struct rows) + SM_ROWS * sizeof(struct table_row) + 16)
        return false;
    /* read whole and checked in the plugin buffer, free at Updating Library,
       before the rows in memory are its */
    struct rows *rows = (struct rows *)ALIGN_UP((uintptr_t)buf, 8);
    struct table_row *row = (struct table_row *)(rows + 1);
    struct table_key now;
    key_now(&now);
    struct table_head h;
    const int fd = open(TABLE_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    const bool head = head_current(&h, fd, &now) && h.rows != TABLE_NONE;
    bool ok = head;
    const ssize_t bytes = ok ? h.rows * sizeof(*row) : 0;
    ok = ok && read(fd, row, bytes) == bytes
         && crc_32(row, bytes, 0xffffffff) == h.rows_crc;
    close(fd);
    memset(rows, 0, sizeof(*rows));
    uint8_t bits = 0;
    for (uint32_t i = 0; ok && i < h.rows; i++)
    {
        const struct table_row *r = &row[i];
        const bool plays = r->kind == MIX_FORGOTTEN || r->kind == MIX_UNPLAYED;
        ok = kind_listed(r->kind)
             && (plays ? r->bit == SM_NO_BIT
                       : r->bit < SM_AUTOS && !(bits & 1u << r->bit))
             && r->artists <= 3 && r->albums <= LP_COLLAGE && r->songs >= 0
             && in_field(r->source, sizeof(r->source))
             && in_field(r->artist[0], sizeof(r->artist[0]))
             && in_field(r->artist[1], sizeof(r->artist[1]));
        for (int a = 0; ok && a < r->albums; a++)
            ok = r->album[a] >= 0 && r->album[a] < (int32_t)now.albums;
        if (!ok)
            break;
        if (!plays)
            bits |= 1u << r->bit;
        struct mix *m = &rows->mix[rows->count++];
        m->kind = r->kind;
        m->bit = r->bit;
        m->artists = r->artists;
        m->albums = r->albums;
        m->value = r->value;
        m->songs = r->songs;
        memcpy(m->album, r->album, sizeof(m->album));
        m->source = pool_put(rows->pool, sizeof(rows->pool), &rows->used,
                             r->source);
        for (int a = 0; a < 2; a++)
            m->artist[a] = r->artist[a][0]
                           ? pool_put(rows->pool, sizeof(rows->pool),
                                      &rows->used, r->artist[a])
                           : SM_NONE;
        ok = m->source != SM_NONE;
    }
    if (!ok)
    {
        /* rows damaged under a head of the library as it is: the file gone,
           for the next Updating Library to make it again, not read and
           failed at each. A table's rows in memory aren't of the library as
           it is, or this wouldn't be read: made as the screen opens */
        if (head)
        {
            remove(TABLE_FILE);
            if (autos_state.table)
                autos_state.made = false;
            autos_state.table = false;
        }
        return false;
    }
    autos = *rows;
    autos_state.made = true;
    autos_state.commitid = now.commitid;
    autos_state.table = true;
    table_of = now;
    return true;
}

/* The table's bytes of the library's entries into to, of size bytes, for
   the row of kind, value and source (row_is()): its bit in them, 0 if it
   can't be told so */
static int table_masks(int kind, unsigned value, const char *source,
                       uint8_t *to, size_t size)
{
    if (!table_current())
        return 0;
    int bit = -1;
    for (int row = 0; row < mix_count(); row++)
    {
        if (row_is(row, kind, value, source) && mix_at(row)->bit < SM_AUTOS)
            bit = mix_at(row)->bit;
    }
    const uint32_t entries = table_of.entries;
    if (bit < 0 || size < entries)
        return 0;
    struct table_head h;
    const int fd = open(TABLE_FILE, O_RDONLY);
    const off_t at = sizeof(h) + (off_t)autos.count * sizeof(struct table_row);
    const bool head = fd >= 0 && read(fd, &h, sizeof(h)) == sizeof(h)
                      && h.magic == TABLE_MAGIC && h.version == TABLE_VERSION
                      && !memcmp(&h.key, &table_of, sizeof(h.key))
                      && h.rows == (uint32_t)autos.count;
    const bool ok = head && lseek(fd, at, SEEK_SET) == at
                    && read(fd, to, entries) == (ssize_t)entries
                    && crc_32(to, entries, 0xffffffff) == h.masks_crc;
    if (fd >= 0)
        close(fd);
    /* not the table in memory, or its bytes damaged: a mix's songs chosen
       from then on, and a damaged file gone, for the next Updating Library
       to make it again, not read and failed at each start */
    if (!ok && head)
        smart_mixes_forget();
    else if (!ok)
        autos_state.table = false;
    return ok ? 1 << bit : 0;
}

/* A row's songs from the table: those of bit in the bytes at mask, of the
   entries not deleted since, in their order, as a choice takes them; into
   songs, as many as max, of more chosen at random from them all, each as
   likely: how many */
static int table_songs(const uint8_t *mask, int bit, uint32_t *songs, int max)
{
    const int entries = table_of.entries;
    int n = 0, seen = 0;
    for (int idx = 0; idx < entries && max > 0; idx++)
    {
        if ((mask[idx] & bit) && !tagcache_entry_deleted(idx))
        {
            if (n < max)
                songs[n++] = idx;
            else
            {
                const int j = rand() % (seen + 1);
                if (j < max)
                    songs[j] = idx;
            }
            seen++;
        }
        if ((idx & 255) == 255)
            smart_making_at(100 * idx / entries);
    }
    if (seen > n)
        qsort(songs, n, sizeof(*songs), cmp_u32);
    return n;
}

/** Making it **/

/* The plugin buffer as the table's making lays it out: the entries' bytes,
   then the masks' scratch (smart_rows_masks()), the covers' bits and this;
   the database's numbers at its end, as smart_count_room() needs them; and
   between, the artists' room: the rows' songs by artist, 8 bytes each,
   in windows of whole artists if they're more than it holds, then the
   kinds of plays' songs and keys as make_autos() has them */
#define TABLE_OUT 4096
#define TABLE_ARTISTS_LEAST (64 * 1024)
/* the albums of an artist's songs in a row describe() may try for a
   collage, the most songs first, the lower number first of those alike: its
   own tries, and as many as the collage's albums before may take */
#define SM_ALBUM_CANDIDATES (SM_ALBUM_TRIES + LP_COLLAGE - 1)
struct table_artist {
    uint32_t first;                         /* its first song, of a name */
    int len;                                /* of its songs, the row's */
    int albums;
    uint32_t album[SM_ALBUM_CANDIDATES];    /* numbers in the table of years */
    uint32_t song[SM_ALBUM_CANDIDATES];     /* each one's first, the row's */
};
struct table_top {
    struct table_artist a[SM_TOP];
    int count, distinct;
};
struct table_work {
    char line[SM_AUTOS][2 * SM_NAME_ROOM + 16];
    const char *lines[SM_AUTOS];
    int counts[SM_AUTOS];
    struct table_top top[SM_AUTOS];
    struct rows made;
    struct table_row row[SM_ROWS];
    char out[TABLE_OUT];
};

/* a song of the rows in the artists' room: its artist's place in the
   artists' file, then its album's number, as it's sorted by each */
struct artist_song {
    uint32_t key;
    uint32_t idx;
};

static int cmp_artist_song(const void *a, const void *b)
{
    const struct artist_song *x = a, *y = b;
    if (x->key != y->key)
        return x->key < y->key ? -1 : 1;
    return (x->idx > y->idx) - (x->idx < y->idx);
}

/* an artist's place among the top ones of a row by len songs, SM_TOP if
   none: after those alike, a stable order kept */
static int top_place(const struct table_top *t, int len)
{
    int i = t->count;
    while (i > 0 && t->a[i - 1].len < len)
        i--;
    return i;
}

static void top_put(struct table_top *t, int i, const struct table_artist *a)
{
    if (i >= SM_TOP)
        return;
    if (t->count < SM_TOP)
        t->count++;
    memmove(&t->a[i + 1], &t->a[i], (t->count - 1 - i) * sizeof(*a));
    t->a[i] = *a;
}

/* Of an artist's songs in run, sorted by album: the albums of the row's
   bit, as describe() takes them */
static void artist_albums(struct table_artist *a, const struct artist_song *run,
                          int len, const uint8_t *mask, unsigned bit)
{
    int songs[SM_ALBUM_CANDIDATES];
    a->albums = 0;
    for (int i = 0, end; i < len; i = end)
    {
        const uint32_t no = run[i].key;
        int n = 0;
        uint32_t first = 0;
        for (end = i; end < len && run[end].key == no; end++)
        {
            if ((mask[run[end].idx] & bit) && n++ == 0)
                first = run[end].idx;
        }
        if (n == 0 || no == 0xffffffffu)
            continue;
        int at = a->albums;
        while (at > 0 && songs[at - 1] < n)
            at--;
        if (at >= SM_ALBUM_CANDIDATES)
            continue;
        if (a->albums < SM_ALBUM_CANDIDATES)
            a->albums++;
        const size_t move = (a->albums - 1 - at) * sizeof(uint32_t);
        memmove(&songs[at + 1], &songs[at], move);
        memmove(&a->album[at + 1], &a->album[at], move);
        memmove(&a->song[at + 1], &a->song[at], move);
        songs[at] = n;
        a->album[at] = no;
        a->song[at] = first;
    }
}

/* One artist's songs of the rows, in run by entry: counted in each row,
   and among a row's top ones, kept with its albums, the run sorted by them
   then */
static void artist_run(struct table_work *w, int rows, struct artist_song *run,
                       int len, const uint8_t *mask)
{
    int count[SM_AUTOS] = { 0 };
    for (int j = 0; j < len; j++)
    {
        const unsigned bits = mask[run[j].idx];
        for (int r = 0; r < rows; r++)
            count[r] += (bits >> r) & 1;
    }
    int place[SM_AUTOS];
    bool any = false;
    for (int r = 0; r < rows; r++)
    {
        place[r] = SM_TOP;
        if (count[r] == 0)
            continue;
        w->top[r].distinct++;
        place[r] = top_place(&w->top[r], count[r]);
        any = any || place[r] < SM_TOP;
    }
    if (!any)
        return;
    const uint32_t first = run[0].idx;
    for (int j = 0; j < len; j++)
    {
        const int no = tagtree_song_album(run[j].idx);
        run[j].key = no < 0 ? 0xffffffffu : (uint32_t)no;
    }
    qsort(run, len, sizeof(*run), cmp_artist_song);
    for (int r = 0; r < rows; r++)
    {
        if (place[r] >= SM_TOP)
            continue;
        struct table_artist a;
        a.first = first;
        a.len = count[r];
        artist_albums(&a, run, len, mask, 1u << r);
        top_put(&w->top[r], place[r], &a);
    }
}

/* The rows' songs by artist into the room's items, a window of whole
   artists each pass, each artist counted and its albums kept as it's
   reached, the artists in their order: false if one has more songs than
   the room holds, or stopped as go_on() says */
static bool table_artists(struct table_work *w, int rows, const uint8_t *mask,
                          int entries, struct artist_song *items, int most,
                          bool (*go_on)(void), bool *stopped)
{
    struct key_runs r = { .items = items, .size = sizeof(*items),
                          .most = most, .cmp = cmp_artist_song };
    key_runs_begin(&r, 0);
    for (int runs = 0;;)
    {
        for (int idx = 0; idx < entries; idx++)
        {
            if ((idx & 1023) == 1023)
                yield();
            if (!mask[idx])
                continue;
            const long artist = tagcache_sort_key(idx, tag_artist);
            const struct artist_song song = { (uint32_t)artist, idx };
            if (artist >= 0 && !key_runs_add(&r, &song))
                return false;
        }
        key_runs_sort(&r);
        for (int i = 0, end; i < r.n; i = end, runs++)
        {
            end = i + 1;
            while (end < r.n && items[end].key == items[i].key)
                end++;
            artist_run(w, rows, items + i, end - i, mask);
            if ((runs & 63) == 63)
            {
                smart_making_at(100 * end / r.n);
                *stopped = !go_on();
                if (*stopped)
                    return false;
            }
        }
        if (!r.cut)
            return true;
        key_runs_begin(&r, r.below);
    }
}

/* Of a row's songs: what describe() makes of them, its two artists with the
   most songs named, their count, and its collage, by the lists' covers, or
   without them (covers NULL) by the iTunes database's art as describe()
   tells it, of the album's first song of the row */
static void describe_row(struct mix *m, struct rows *rows,
                         const struct table_top *t, const uint8_t *covers,
                         int albums)
{
    m->artists = MIN(t->distinct, 3);
    m->artist[0] = m->artist[1] = SM_NONE;
    for (int a = 0; a < 2 && a < t->count; a++)
    {
        char name[SM_ARTIST_ROOM];
        if (tagcache_get_string(t->a[a].first, tag_artist, name, sizeof(name)))
            m->artist[a] = pool_put(rows->pool, sizeof(rows->pool), &rows->used,
                                    name);
    }
    m->albums = 0;
    for (int a = 0; a < t->count && m->albums < LP_COLLAGE; a++)
    {
        /* its largest albums among the row's songs, the collage's passed
           over, as many as SM_ALBUM_TRIES for one with a cover */
        const struct table_artist *x = &t->a[a];
        for (int c = 0, tries = 0; c < x->albums && tries < SM_ALBUM_TRIES;
             c++)
        {
            const uint32_t no = x->album[c];
            bool skip = false;
            for (int s = 0; !skip && s < m->albums; s++)
                skip = (uint32_t)m->album[s] == no;
            if (skip)
                continue;
            tries++;
            if (covers ? has_cover(covers, albums, no)
                       : album_header_song_cover((int32_t)x->song[c]) == 1)
            {
                m->album[m->albums++] = no;
                break;
            }
        }
    }
}

/* the file of a library the table can't be made of: its head alone, so
   that it isn't tried again at each boot; the screen makes its rows */
static void table_none(const struct table_key *key, char *out)
{
    struct table_head h;
    memset(&h, 0, sizeof(h));
    h.magic = TABLE_MAGIC;
    h.version = TABLE_VERSION;
    h.key = *key;
    h.rows = TABLE_NONE;
    struct fw f;
    if (fw_open(&f, TABLE_FILE, FW_OPTIONAL, out, TABLE_OUT))
        fw_close(&f, fw_put(&f, &h, sizeof(h)));
}

void smart_mixes_make(void (*progress)(int done, int total), bool (*go_on)(void))
{
    if (!tagcache_finds_entries() || !album_years_ready())
        return;
    size_t size;
    char *buf = plugin_get_buffer(&size);
    if (!buf || size <= TABLE_OUT)
        return;
    /* the songs' names and their places held still as they're read, with
       commits held off, and the CPU boosted: a making unseen, its steps
       telling the hang catcher the UI goes on */
    if (!tagcache_hold())
        return;
    smart_making_begin_unseen();
    const long start = current_tick;
    struct table_key key;
    key_now(&key);
    const int entries = key.entries;
    const int albums = key.albums;
    uint8_t *mask = (uint8_t *)buf;
    char *scratch = buf + ALIGN_UP((size_t)entries, 16);
    const size_t scratch_size = ALIGN_UP(smart_rows_room(), 16);
    uint8_t *covers = (uint8_t *)scratch + scratch_size;
    struct table_work *w = (struct table_work *)ALIGN_UP(
        (uintptr_t)(covers + albums / 8 + 1), 8);
    char *room = (char *)ALIGN_UP((uintptr_t)(w + 1), 16);
    const size_t engine_need = ALIGN_UP(smart_count_room(), 16);
    char *engine = size > engine_need
                   ? ALIGN_DOWN(buf + size - engine_need, 16) : buf;
    const size_t engine_size = buf + size - engine;
    const size_t room_size = engine > room ? (size_t)(engine - room) : 0;
    long took_counts = 0, took_masks = 0, took_artists = 0, took_write = 0;
    bool stopped = false, made = false, written = false;
    /* a library too large for it: its entries' bytes, the work and the
       database's numbers leaving the artists too little */
    if (room_size < TABLE_ARTISTS_LEAST)
    {
        table_none(&key, buf);
        goto end;
    }
    memset(w, 0, sizeof(*w));
    progress(0, 4);

    /* the rows, by the same counts as the screen's */
    long at = current_tick;
    picks.count = 0;
    const bool counted = smart_library_counts(engine, engine_size,
                                              SM_LEAST_AUTO, auto_each, &picks);
    took_counts = current_tick - at;
    if (!counted)
        goto end;
    picks_sort(&picks);
    progress(1, 4);
    stopped = !go_on();
    if (stopped)
        goto end;

    /* each song's of them, as each row's line would choose them */
    at = current_tick;
    for (int i = 0; i < picks.count; i++)
    {
        const struct auto_pick *p = &picks.pick[i];
        auto_line(kind_of_pick(p->by), p->value, p->name, w->line[i],
                  sizeof(w->line[i]));
        w->lines[i] = w->line[i];
    }
    if (!smart_rows_masks(engine, engine_size, w->lines, picks.count, scratch,
                          scratch_size, mask, entries, w->counts))
        goto end;
    took_masks = current_tick - at;
    progress(2, 4);
    stopped = !go_on();
    if (stopped)
        goto end;

    /* the songs of the rows by artist, once, as describe() sorts a row's;
       an artist of more than the room holds: none */
    at = current_tick;
    progress(3, 4);
    if (!table_artists(w, picks.count, mask, entries,
                       (struct artist_song *)room,
                       room_size / sizeof(struct artist_song), go_on, &stopped))
    {
        if (!stopped)
            table_none(&key, w->out);
        goto end;
    }
    /* which albums have a cover in the lists' covers; if their file isn't
       of the table of years as it is, or can't be made, by the iTunes
       database's art, as the screen's own rows, for Classic's page.
       When they're made again, so is this (list_covers_make()) */
    const bool listed = list_covers_which(covers, albums);
    /* the rows, in make_autos()' order and by its rules */
    struct rows *rows = &w->made;
    for (int i = 0; i < picks.count; i++)
    {
        const struct auto_pick *p = &picks.pick[i];
        if (!auto_listed(p))
            continue;
        struct mix m;
        memset(&m, 0, sizeof(m));
        m.kind = kind_of_pick(p->by);
        m.value = p->value;
        m.bit = i;
        m.source = pool_put(rows->pool, sizeof(rows->pool), &rows->used,
                            p->name);
        if (m.source == SM_NONE || w->counts[i] < SM_LEAST_AUTO)
            continue;
        m.songs = w->counts[i];
        describe_row(&m, rows, &w->top[i], listed ? covers : NULL, albums);
        rows->mix[rows->count++] = m;
        smart_making_at((i + 1) * 100 / picks.count);
    }
    /* the kinds of plays, of the plays as they are now, before the others:
       their songs and their artists' keys in the artists' room, free now, a
       half each */
    stopped = !go_on();
    if (stopped)
        goto end;
    const int others = rows->count;
    const size_t half = ALIGN_DOWN(room_size / 2, 8);
    for (int i = 0; i < SM_KINDS; i++)
        play_row(rows, play_kinds[i], engine, engine_size, (uint32_t *)room,
                 MIN(SM_SONGS_MAX, (int)(half / sizeof(uint32_t))),
                 (uint64_t *)(room + half), half / sizeof(uint64_t),
                 listed ? covers : NULL, albums);
    for (int k = 0; k < rows->count - others; k++)
    {
        const struct mix first = rows->mix[others + k];
        memmove(&rows->mix[k + 1], &rows->mix[k], others * sizeof(first));
        rows->mix[k] = first;
    }
    took_artists = current_tick - at;

    /* the file, of the library the key is of, which commits held off kept */
    at = current_tick;
    for (int i = 0; i < rows->count; i++)
    {
        const struct mix *m = &rows->mix[i];
        struct table_row *r = &w->row[i];
        r->kind = m->kind;
        r->bit = m->bit;
        r->artists = m->artists;
        r->albums = m->albums;
        r->value = m->value;
        r->songs = m->songs;
        for (int a = 0; a < LP_COLLAGE; a++)
            r->album[a] = a < m->albums ? m->album[a] : -1;
        strmemccpy(r->source, pool_str(rows->pool, m->source),
                   sizeof(r->source));
        for (int a = 0; a < 2; a++)
            strmemccpy(r->artist[a], pool_str(rows->pool, m->artist[a]),
                       sizeof(r->artist[a]));
    }
    struct table_head h;
    memset(&h, 0, sizeof(h));
    h.magic = TABLE_MAGIC;
    h.version = TABLE_VERSION;
    h.key = key;
    h.rows = rows->count;
    h.rows_crc = crc_32(w->row, rows->count * sizeof(w->row[0]), 0xffffffff);
    h.masks_crc = crc_32(mask, entries, 0xffffffff);
    struct fw f;
    if (tagcache_get_commitid() == key.commitid
        && fw_open(&f, TABLE_FILE, FW_OPTIONAL, w->out, TABLE_OUT))
    {
        const bool ok = fw_put(&f, &h, sizeof(h))
                        && fw_put(&f, w->row, rows->count * sizeof(w->row[0]))
                        && fw_put(&f, mask, entries);
        written = fw_close(&f, ok);
    }
    took_write = current_tick - at;
    /* the rows in memory now, their songs read from the file if it was
       written, else chosen as a mix starts */
    autos = *rows;
    autos_state.made = true;
    autos_state.commitid = key.commitid;
    autos_state.table = written;
    table_of = key;
    made = true;

end:
    smart_making_end("smart mixes' table");
    tagcache_release();
    /* for its owner to send: where Updating Library's time went */
    if (stopped)
        health_note("smart mixes' table cut short after %ld ms",
                    (current_tick - start) * 1000 / HZ);
    else if (!made)
        health_note("smart mixes' table not made: the rows made as Smart "
                    "Mixes opens");
    else
        health_note("smart mixes' table made in %ld ms: the library read and "
                    "counted in %ld ms, the songs placed in %ld ms, the rows' "
                    "artists and covers in %ld ms, %s %ld ms",
                    (current_tick - start) * 1000 / HZ,
                    took_counts * 1000 / HZ, took_masks * 1000 / HZ,
                    took_artists * 1000 / HZ,
                    written ? "written in" : "its write failed after",
                    took_write * 1000 / HZ);
}

/** The own ones' pages **/

/* smart_mixes_own.dat: the pages as owns has them, of the library whose key
   its head has, as the table's (key_now()), and of those marked whose sum
   (own_mark()) it has. Written whole as they change, at Updating Library, a
   Done, a Rename, a Move or a Delete, and as the screen opens if it makes
   them (owns_fallback()); read back at Updating Library if it's of both, as
   at a boot with nothing changed, and as the screen opens with those in
   memory not of both. Of another firmware, as the key tells, or damaged,
   made again. A file of its own, not the table's: these change with each of
   those, the table only with the library, and are made after the playlists'
   pass, which writes the file of them */
#define OWN_PAGES_MAGIC   0x534d4f50 /* "SMOP" */
#define OWN_PAGES_VERSION 1

struct own_pages_head {
    uint32_t magic, version;
    struct table_key key;
    uint64_t marks;         /* owns.marks */
    uint32_t size;          /* sizeof(struct own_pages) */
    uint32_t crc;           /* crc_32() of the pages */
};

/* a marked one's share of the sum: its path's hash and its line's crc,
   mixed, so that two swapping their lines change it */
static uint64_t own_mark(uint64_t path, uint32_t line)
{
    uint64_t x = path ^ (line * 0x9e3779b97f4a7c15ull);
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

static uint32_t own_line_crc(const char *line)
{
    return crc_32(line, strlen(line), 0xffffffff);
}

/* the sum of those marked as the file of them has them now, their lines
   read through buf, of SMART_OWN_LINE_MAX bytes at least */
static void own_add(const char *path, const char *line, void *data)
{
    *(uint64_t *)data += own_mark(itunesdb_path_hash(path),
                                  own_line_crc(line));
}

static uint64_t own_marks(char *buf, size_t size)
{
    uint64_t marks = 0;
    smart_own_shown(buf, size, own_add, &marks);
    return marks;
}

/* the pages in memory to their file */
static void own_save(void)
{
    struct own_pages_head h;
    memset(&h, 0, sizeof(h));
    h.magic = OWN_PAGES_MAGIC;
    h.version = OWN_PAGES_VERSION;
    h.key = owns_state.key;
    h.marks = owns.marks;
    h.size = sizeof(owns);
    h.crc = crc_32(&owns, sizeof(owns), 0xffffffff);
    struct fw f;
    if (fw_open(&f, OWN_PAGES_FILE, FW_OPTIONAL, NULL, 0))
        fw_close(&f, fw_put(&f, &h, sizeof(h))
                     && fw_put(&f, &owns, sizeof(owns)));
}

/* pages as their file may have them, damaged or not: each a page of
   albums' collage */
static bool own_valid(const struct own_pages *p, uint32_t albums)
{
    if (p->count < 0 || p->count > SM_OWNS || p->marked < p->count)
        return false;
    for (int i = 0; i < p->count; i++)
    {
        const struct mix *m = &p->mix[i];
        if (m->kind != MIX_MARKED || m->bit != SM_NO_BIT
            || m->value > OWN_DATED || m->artists > 3
            || m->albums > LP_COLLAGE || m->songs < SMART_OWN_SHOWN_LEAST
            || !in_field(p->path[i], sizeof(p->path[i]))
            || p->path[i][0] != '/')
            return false;
        for (int a = 0; a < 2; a++)
        {
            const unsigned at = m->artist[a];
            if (at != SM_NONE && (at >= SM_OWN_ROOM
                                  || !in_field(p->artists[i] + at,
                                               SM_OWN_ROOM - at)))
                return false;
        }
        for (int a = 0; a < m->albums; a++)
        {
            if (m->album[a] < 0 || m->album[a] >= (int32_t)albums)
                return false;
        }
    }
    return true;
}

/* the file's pages into memory, if it's of the library as key has it and
   of those marked whose sum is marks */
static bool own_load(const struct table_key *key, uint64_t marks)
{
    struct own_pages_head h;
    const int fd = open(OWN_PAGES_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    const bool head = read(fd, &h, sizeof(h)) == sizeof(h)
                      && h.magic == OWN_PAGES_MAGIC
                      && h.version == OWN_PAGES_VERSION
                      && !memcmp(&h.key, key, sizeof(*key))
                      && h.marks == marks && h.size == sizeof(owns);
    /* those in memory aren't of them, or this wouldn't be read */
    const bool ok = head && read(fd, &owns, sizeof(owns)) == sizeof(owns)
                    && crc_32(&owns, sizeof(owns), 0xffffffff) == h.crc
                    && owns.marks == marks && own_valid(&owns, key->albums);
    close(fd);
    if (head && !ok)
    {
        memset(&owns, 0, sizeof(owns));
        owns_state.made = false;
    }
    if (!ok)
        return false;
    owns_state.made = true;
    owns_state.gen = smart_own_generation();
    owns_state.key = *key;
    return true;
}

/* by name, as Playlists has them from A to Z, whichever way it's set to
   sort (ft_catalogue_compare()), the first marked by name having the
   pages, which a list's setting doesn't move; one name in two folders by
   their paths */
static int own_cmp(const char *a, const char *b)
{
    const char *na = strrchr(a, '/'), *nb = strrchr(b, '/');
    int d = ft_catalogue_compare(na ? na + 1 : a, nb ? nb + 1 : b, true);
    if (global_settings.playlists_sort)
        d = -d;
    return d ? d : strcmp(a, b);
}

/* a page's room in p made at i, or taken away, the others in their order;
   none's bytes left over, as the file's crc goes by all of them */
static void own_insert(struct own_pages *p, int i)
{
    const int after = p->count - i;
    memmove(&p->mix[i + 1], &p->mix[i], after * sizeof(p->mix[0]));
    memmove(p->path[i + 1], p->path[i], after * sizeof(p->path[0]));
    memmove(p->artists[i + 1], p->artists[i], after * sizeof(p->artists[0]));
    memset(&p->mix[i], 0, sizeof(p->mix[i]));
    memset(p->path[i], 0, sizeof(p->path[i]));
    memset(p->artists[i], 0, sizeof(p->artists[i]));
    p->count++;
}

static void own_remove(struct own_pages *p, int i)
{
    const int after = p->count - i - 1;
    memmove(&p->mix[i], &p->mix[i + 1], after * sizeof(p->mix[0]));
    memmove(p->path[i], p->path[i + 1], after * sizeof(p->path[0]));
    memmove(p->artists[i], p->artists[i + 1], after * sizeof(p->artists[0]));
    p->count--;
    memset(&p->mix[p->count], 0, sizeof(p->mix[0]));
    memset(p->path[p->count], 0, sizeof(p->path[0]));
    memset(p->artists[p->count], 0, sizeof(p->artists[0]));
}

/* path no more one of those marked, nor its page, of p's SM_OWNS marked at
   most */
static void own_forget(struct own_pages *p, const char *path)
{
    const uint64_t hash = itunesdb_path_hash(path);
    for (int i = 0; i < p->marked; i++)
    {
        if (p->seen[i] == hash)
        {
            p->marks -= own_mark(hash, p->lines[i]);
            p->marked--;
            p->seen[i] = p->seen[p->marked];
            p->lines[i] = p->lines[p->marked];
            p->seen[p->marked] = 0;
            p->lines[p->marked] = 0;
            break;
        }
    }
    for (int i = 0; i < p->count; i++)
    {
        if (lp_same_file(p->path[i], path))
        {
            own_remove(p, i);
            break;
        }
    }
}

/* The plugin buffer as their making lays it out, as make_autos()' does, so
   that one read of the database's numbers serves the two: a page's songs
   in the songs' room but its end, which keeps this, and the covers' bits
   after it; the keys' room; the numbers after it */
#define OWN_WORK_ROOM  (32 * 1024)
#define OWN_SONGS_MAX  ((SM_SONGS_ROOM - OWN_WORK_ROOM) / sizeof(uint32_t))
struct own_work {
    char line[SM_LINE_ROOM];                /* a file's conditions, read */
    struct own_pages made;
    int tops;                               /* the first marked by name */
    char top[SM_OWNS][MAX_PATH];
};

static struct own_work *own_work_of(char *buf)
{
    struct own_work *w = (struct own_work *)ALIGN_UP(
        (uintptr_t)(buf + SM_SONGS_ROOM - OWN_WORK_ROOM), 8);
    memset(w, 0, sizeof(*w));
    return w;
}

/* the covers' bits of albums after w, if they're of the table of years as
   it is (list_covers_which()): NULL for the iTunes database's art, as the
   table's rows have without them */
static const uint8_t *own_covers(char *buf, struct own_work *w, int albums)
{
    uint8_t *covers = (uint8_t *)(w + 1);
    return (char *)covers + albums / 8 + 1 <= buf + SM_SONGS_ROOM
           && list_covers_which(covers, albums) ? covers : NULL;
}

/* how long the pages' last making took in its parts, in ticks, for its
   line in health.log */
static struct {
    long songs, covers;
} own_took;

/* each marked one as the file of them has it: in the sum, among the
   first SM_OWNS by name, and known, while they're as many at most */
static void own_each(const char *path, const char *line, void *data)
{
    struct own_work *w = data;
    struct own_pages *p = &w->made;
    const uint64_t hash = itunesdb_path_hash(path);
    const uint32_t crc = own_line_crc(line);
    p->marks += own_mark(hash, crc);
    if (p->marked < SM_OWNS)
    {
        p->seen[p->marked] = hash;
        p->lines[p->marked] = crc;
    }
    p->marked++;
    int at = w->tops;
    while (at > 0 && own_cmp(path, w->top[at - 1]) < 0)
        at--;
    if (at >= SM_OWNS)
        return;
    if (w->tops < SM_OWNS)
        w->tops++;
    memmove(w->top[at + 1], w->top[at],
            (w->tops - 1 - at) * sizeof(w->top[0]));
    strmemccpy(w->top[at], path, sizeof(w->top[at]));
}

/* path's page into p, in its place by name, if its file is still marked
   and its conditions choose SMART_OWN_SHOWN_LEAST songs or more now,
   through w and buf as own_work_of() lays them out: its artists and
   collage as describe() makes an automatic one's, by covers of albums */
static void own_row(struct own_pages *p, const char *path, struct own_work *w,
                    char *buf, size_t size, const uint8_t *covers, int albums)
{
    if (p->count >= SM_OWNS
        || !smart_own_read(path, w->line, sizeof(w->line))
        || !smart_line_shown(w->line))
        return;
    uint32_t *songs = (uint32_t *)buf;
    long at = current_tick;
    int all;
    const int n = smart_choose_songs(w->line, buf + SM_ENGINE_AT,
                                     size - SM_ENGINE_AT, songs,
                                     OWN_SONGS_MAX, &all);
    own_took.songs += current_tick - at;
    if (n < 0 || all < SMART_OWN_SHOWN_LEAST)
        return;
    struct mix m;
    memset(&m, 0, sizeof(m));
    m.kind = MIX_MARKED;
    m.bit = SM_NO_BIT;
    m.value = smart_line_dated(w->line) ? OWN_DATED : 0;
    m.source = SM_NONE;
    m.songs = all;
    char pool[SM_OWN_ROOM];
    memset(pool, 0, sizeof(pool));
    size_t used = 0;
    at = current_tick;
    describe(&m, pool, sizeof(pool), &used, songs, n,
             (uint64_t *)(buf + SM_SONGS_ROOM),
             SM_KEYS_ROOM / sizeof(uint64_t), covers, albums);
    own_took.covers += current_tick - at;
    int i = p->count;
    while (i > 0 && own_cmp(path, p->path[i - 1]) < 0)
        i--;
    own_insert(p, i);
    p->mix[i] = m;
    strmemccpy(p->path[i], path, sizeof(p->path[i]));
    memcpy(p->artists[i], pool, sizeof(pool));
}

/* The pages made again of the file of the iPod's own as it is now
   (smart_own_shown()), into owns, of the library as key has it, through
   buf of size, the making's bar going over them: false, those in memory
   left as they were, if go_on(), if given, said to stop. Its line in
   health.log with when, if not NULL */
static bool own_make(char *buf, size_t size, const struct table_key *key,
                     bool (*go_on)(void), const char *when)
{
    const long start = current_tick;
    memset(&own_took, 0, sizeof(own_took));
    struct own_work *w = own_work_of(buf);
    const unsigned gen = smart_own_generation();
    smart_own_shown(w->line, sizeof(w->line), own_each, w);
    const uint8_t *covers = own_covers(buf, w, key->albums);
    bool stopped = false;
    for (int i = 0; i < w->tops && !stopped; i++)
    {
        smart_making_at(100 * i / w->tops);
        stopped = go_on && !go_on();
        if (!stopped)
            own_row(&w->made, w->top[i], w, buf, size, covers, key->albums);
    }
    if (when && stopped)
        health_note("smart mixes' own pages cut short %s after %ld ms", when,
                    (current_tick - start) * 1000 / HZ);
    else if (when)
        health_note("smart mixes' own pages made %s in %ld ms: %d of %d "
                    "marked, their songs chosen in %ld ms, their artists and "
                    "covers in %ld ms",
                    when, (current_tick - start) * 1000 / HZ,
                    (int)w->made.count, (int)w->made.marked,
                    own_took.songs * 1000 / HZ, own_took.covers * 1000 / HZ);
    if (stopped)
        return false;
    owns = w->made;
    owns_state.made = true;
    owns_state.gen = gen;
    owns_state.key = *key;
    smart_making_at(100);
    return true;
}

/* all of them made again at a Done, of the library as it is */
static bool own_again(char *buf, size_t size)
{
    struct table_key key;
    key_now(&key);
    return own_make(buf, size, &key, NULL, NULL);
}

/* At a Done, the one change of the file of them since the pages were made,
   SM_OWNS marked at most: file's page alone made again, the rest kept as
   they are; all of them if it's one more marked than that */
static bool own_one(char *buf, size_t size, const char *file)
{
    struct own_work *w = own_work_of(buf);
    w->made = owns;
    struct own_pages *p = &w->made;
    own_forget(p, file);
    if (smart_own_read(file, w->line, sizeof(w->line))
        && smart_line_shown(w->line))
    {
        if (p->marked >= SM_OWNS)
            return own_again(buf, size);
        const uint64_t hash = itunesdb_path_hash(file);
        const uint32_t crc = own_line_crc(w->line);
        p->marks += own_mark(hash, crc);
        p->seen[p->marked] = hash;
        p->lines[p->marked++] = crc;
        const int albums = owns_state.key.albums;
        own_row(p, file, w, buf, size, own_covers(buf, w, albums), albums);
    }
    owns = *p;
    owns_state.gen = smart_own_generation();
    return true;
}

bool smart_mixes_own_update(bool (*go_on)(void))
{
    if (!tagcache_finds_entries() || !album_years_ready())
        return false;
    struct table_key key;
    key_now(&key);
    const unsigned gen = smart_own_generation();
    const bool of_library = owns_state.made
                            && !memcmp(&owns_state.key, &key, sizeof(key));
    if (of_library && owns_state.gen == gen)
        return false;
    size_t size;
    char *buf = plugin_get_buffer(&size);
    if (!buf || size <= SM_ENGINE_AT)
        return false;
    /* the file of them written again, as its pass does once a playlist's
       songs changed its size or time: kept if those marked are as they
       were */
    const uint64_t marks = own_marks(buf, size);
    if (of_library && owns.marks == marks)
    {
        owns_state.gen = gen;
        return false;
    }
    if (own_load(&key, marks))
        return false;
    /* the songs' names and places held still as they're read, as for the
       table: a making unseen, its steps turning the screen's arrows */
    if (!tagcache_hold())
        return false;
    smart_making_begin_unseen();
    const bool made = own_make(buf, size, &key, go_on, "at Updating Library");
    smart_making_end(NULL);
    tagcache_release();
    if (made)
        own_save();
    return made;
}

bool smart_mix_own_due(const char *file, const char *line)
{
    if (smart_line_shown(line))
        return true;
    /* were they made, it was marked if they know it was, or may have been
       if they're more than they know of */
    if (!owns_state.made)
        return false;
    if (owns.marked > SM_OWNS)
        return true;
    const uint64_t hash = itunesdb_path_hash(file);
    for (int i = 0; i < owns.marked; i++)
    {
        if (owns.seen[i] == hash)
            return true;
    }
    return false;
}

void smart_mix_own_made(const char *file, bool due)
{
    const int changes = own_changes();
    if (!due)
    {
        /* none of the pages changed, nor those marked: they're of the file
           of them now */
        if (changes == 1)
            owns_state.gen = smart_own_generation();
        return;
    }
    size_t size;
    char *buf = plugin_get_buffer(&size);
    if (!buf || size <= SM_ENGINE_AT || !tagcache_finds_entries()
        || !album_years_ready())
        return;
    const bool made = changes == 1 && owns.marked <= SM_OWNS
                      ? own_one(buf, size, file) : own_again(buf, size);
    if (made)
        own_save();
}

/* smart_mix_own_moved()'s, for the pages: the one change of the file of
   them since they were made, else nothing, as for a playlist not of them,
   or pages to be made again anyway */
static void own_moved(const char *from, const char *to)
{
    if (own_changes() != 1)
        return;
    if (owns.marked > SM_OWNS)
    {
        /* which come first by name may be others now: made again at the
           next Updating Library, or as the screen opens */
        owns_state.made = false;
        remove(OWN_PAGES_FILE);
        return;
    }
    const uint64_t hash = itunesdb_path_hash(from);
    int seen = -1;
    for (int i = 0; i < owns.marked; i++)
    {
        if (owns.seen[i] == hash)
            seen = i;
    }
    owns_state.gen = smart_own_generation();
    /* not marked: none of them changed */
    if (seen < 0)
        return;
    if (!to)
        own_forget(&owns, from);
    else
    {
        const uint64_t now = itunesdb_path_hash(to);
        owns.marks += own_mark(now, owns.lines[seen])
                      - own_mark(hash, owns.lines[seen]);
        owns.seen[seen] = now;
        for (int row = 0; row < owns.count; row++)
        {
            if (!lp_same_file(owns.path[row], from))
                continue;
            /* by its new name, in its place */
            const struct mix m = owns.mix[row];
            char artists[SM_OWN_ROOM];
            memcpy(artists, owns.artists[row], sizeof(artists));
            own_remove(&owns, row);
            int i = owns.count;
            while (i > 0 && own_cmp(to, owns.path[i - 1]) < 0)
                i--;
            own_insert(&owns, i);
            owns.mix[i] = m;
            strmemccpy(owns.path[i], to, sizeof(owns.path[i]));
            memcpy(owns.artists[i], artists, sizeof(artists));
            break;
        }
    }
    own_save();
}

/* make_rows()' for the own ones' pages, as Updating Library or a Done
   would have made them and couldn't */
static void owns_fallback(char *buf, size_t size)
{
    if (!tagcache_finds_entries() || !album_years_ready())
        return;
    struct table_key key;
    key_now(&key);
    const unsigned gen = smart_own_generation();
    const uint64_t marks = own_marks(buf, size);
    if (owns_state.made && !memcmp(&owns_state.key, &key, sizeof(key))
        && owns.marks == marks)
    {
        owns_state.gen = gen;
        health_note("smart mixes' own pages found current as Smart Mixes "
                    "opened");
    }
    else if (own_load(&key, marks))
        health_note("smart mixes' own pages read back as Smart Mixes opened");
    else if (own_make(buf, size, &key, NULL, "as Smart Mixes opened"))
        own_save();
}

#else /* !HAVE_TC_RAMCACHE */
bool smart_mixes_stale(void) { return false; }
void smart_mixes_make(void (*progress)(int done, int total), bool (*go_on)(void))
{
    (void)progress; (void)go_on;
}
bool smart_mixes_load(void) { return false; }
void smart_mixes_forget(void) {}
bool smart_mixes_own_update(bool (*go_on)(void))
{
    (void)go_on;
    return false;
}
bool smart_mix_own_due(const char *file, const char *line)
{
    (void)file; (void)line;
    return false;
}
void smart_mix_own_made(const char *file, bool due)
{
    (void)file; (void)due;
}
static void own_moved(const char *from, const char *to)
{
    (void)from; (void)to;
}
/* none without the database's memory: as of each library, none */
static void owns_fallback(char *buf, size_t size)
{
    (void)buf; (void)size;
    owns_state.made = true;
    owns_state.gen = smart_own_generation();
    owns_state.key.commitid = tagcache_get_commitid();
    owns_state.key.entries = tagcache_entry_count();
    owns_state.key.albums = album_years_count();
    owns_state.key.years = album_years_hash();
}
static int table_masks(int kind, unsigned value, const char *source,
                       uint8_t *to, size_t size)
{
    (void)kind; (void)value; (void)source; (void)to; (void)size;
    return 0;
}
static int table_songs(const uint8_t *mask, int bit, uint32_t *songs, int max)
{
    (void)mask; (void)bit; (void)songs; (void)max;
    return 0;
}
#endif /* HAVE_TC_RAMCACHE */

void smart_mix_own_moved(const char *from, const char *to)
{
    /* the record of its mix playing by its new path, for a resume after a
       library change to find its conditions; after a Delete it plays on
       as it was made */
    if (to && record_load() && record.r.kind == MIX_MARKED
        && lp_same_file(record.r.source, from))
    {
        strmemccpy(record.r.source, to, sizeof(record.r.source));
        record_put();
    }
    own_moved(from, to);
}

/* a mix's songs, as it is now, into the buffer's first part, as many as the
   playlist holds, of more chosen at random from them all: how many. From
   the table if it's of the library as it is, its bytes read into the keys'
   room (*table then), else chosen from the database's numbers; an own
   one's by its file's conditions as they are, read into the keys' room,
   none if it's gone */
static int mix_songs(int kind, unsigned value, const char *source, char *buf,
                     size_t size, bool *table)
{
    const int max = MIN(SM_SONGS_MAX,
                        playlist_get_current()->max_playlist_size);
    if (kind == MIX_MARKED)
    {
        *table = false;
        char *line = buf + SM_SONGS_ROOM;
        return smart_own_read(source, line, SM_LINE_ROOM)
               ? smart_choose_songs(line, buf + SM_ENGINE_AT,
                                    size - SM_ENGINE_AT, (uint32_t *)buf, max,
                                    NULL)
               : 0;
    }
    uint8_t *mask = (uint8_t *)buf + SM_SONGS_ROOM;
    const int bit = table_masks(kind, value, source, mask,
                                size - SM_SONGS_ROOM);
    *table = bit != 0;
    if (bit)
        return table_songs(mask, bit, (uint32_t *)buf, max);
    char line[2 * SM_NAME_ROOM + 16];
    auto_line(kind, value, source, line, sizeof(line));
    return smart_choose_songs(line, buf + SM_ENGINE_AT, size - SM_ENGINE_AT,
                              (uint32_t *)buf, max, NULL);
}

/* The mix of row played, shuffled, from a song of any: false if it
   couldn't be. Its songs as they are now, Making Mix shown if that takes
   long */
static bool start_mix(int row)
{
    size_t size;
    char *buf = plugin_get_buffer(&size);
    if (!buf || size <= SM_ENGINE_AT || !tagcache_finds_entries())
        return false;
    const struct mix m = *mix_at(row);
    char source[MAX_PATH];
    strmemccpy(source, mix_source(row), sizeof(source));
    smart_making_begin();
    smart_making_span(0, 50);
    /* each part's time, for its line in health.log */
    long took[4] = { current_tick };
    bool table;
    const int n = mix_songs(m.kind, m.value, source, buf, size, &table);
    took[1] = current_tick;
    smart_making_span(50, 100);
    int played = PLAY_MIX_NO_SONGS;
    if (n > 0)
    {
        record_drop_unless_playing();
        played = tagtree_play_mix((const uint32_t *)buf, n, SM_SONGS_ROOM,
                                  making_progress);
    }
    took[2] = took[3] = current_tick;
    if (played == PLAY_MIX_OK)
    {
        playlist_mark_mix(true);
        playlist_shuffle_mix(current_tick, -1);
        took[3] = current_tick;
        smart_making_at(100); /* the arrows' turn after the shuffle */
        record_write(&m, source);
        playlist_start(0, 0, 0);
    }
    const bool shown = smart_making_end("smart mix");
    /* and where its time went, for its owner to send */
    if (shown && played == PLAY_MIX_OK)
        health_note("smart mix's parts: its %d songs %s in %ld ms, written in "
                    "%ld ms, shuffled in %ld ms, started in %ld ms", n,
                    table ? "taken from the table" : "chosen from the library",
                    (took[1] - took[0]) * 1000 / HZ,
                    (took[2] - took[1]) * 1000 / HZ,
                    (took[3] - took[2]) * 1000 / HZ,
                    (current_tick - took[3]) * 1000 / HZ);
    /* none of its songs to play, as when Finder skips each when shuffling,
       or its file not written, the music then playing on; or the list not
       made after the stop: said */
    if (played != PLAY_MIX_OK)
        splash(HZ * 2, played == PLAY_MIX_NO_SONGS
                       ? ID2P(LANG_NO_SONGS) : ID2P(LANG_PLAYLIST_ACCESS_ERROR));
    return played == PLAY_MIX_OK;
}

/* a song's mix made again: resumed at index, the song it was at if it's
   kept there, else from the start of index's */
static void resume_at(int index, bool kept)
{
    kept = kept && playlist_get_filename_crc32(NULL, index)
                   == global_status.resume_crc32;
    global_status.resume_index = index;
    if (!kept)
    {
        global_status.resume_crc32 = playlist_get_filename_crc32(NULL, index);
        global_status.resume_elapsed = 0;
        global_status.resume_offset = 0;
    }
    status_save(false);
}

void smart_mix_resume(void)
{
    if (audio_status() || !smart_mix_playing()
        || record.r.commitid == tagcache_get_commitid()
        || !tagcache_finds_entries())
        return;
    if (record.r.kind == MIX_OWN || record.r.kind == MIX_FINDER)
    {
        /* a smart playlist's, made before the lists left Smart Mixes: it
           plays on from its place, as it was loaded, never made again */
        record_drop();
        return;
    }
    size_t size;
    char *buf = record.r.kind == MIX_SONG ? NULL : plugin_get_buffer(&size);
    if (record.r.kind != MIX_SONG && (!buf || size <= SM_ENGINE_AT))
        return;
    /* the song to go on with, if it's the one the resume is at */
    char path[MAX_PATH];
    path[0] = '\0';
    const int at = global_status.resume_index;
    struct playlist_track_info info;
    if (at >= 0 && playlist_get_track_info(NULL, at, &info) == 0
        && playlist_get_filename_crc32(NULL, at) == global_status.resume_crc32)
        strmemccpy(path, info.filename, sizeof(path));
    struct mix m;
    memset(&m, 0, sizeof(m));
    m.kind = record.r.kind;
    m.value = record.r.value;
    char source[MAX_PATH];
    strmemccpy(source, record.r.source, sizeof(source));
    if (m.kind == MIX_SONG)
    {
        /* in the playlist's own room, by its conditions; its record as of
           this library either way */
        bool kept;
        const int index = song_mix_remake(source, path, &kept);
        if (index >= 0)
            resume_at(index, kept);
        record_write(&m, source);
        return;
    }
    smart_making_begin();
    smart_making_span(0, 50);
    bool table;
    const int n = mix_songs(m.kind, m.value, source, buf, size, &table);
    uint32_t *songs = (uint32_t *)buf;
    /* that song first, for its place in the list made */
    const long keep = path[0] ? tagcache_find_entry(path) : -1;
    int found = -1;
    for (int i = 0; keep >= 0 && i < n && found < 0; i++)
    {
        if (songs[i] == (uint32_t)keep)
            found = i;
    }
    if (found > 0)
    {
        songs[found] = songs[0];
        songs[0] = keep;
    }
    smart_making_span(50, 100);
    /* the record names the list loaded, which a mix not made keeps (none of
       its songs to play, its file not written): it is then of this library,
       for its saved order to be replayed from now on, not made again at
       each resume */
    const int played = n > 0 ? tagtree_play_mix(songs, n, SM_SONGS_ROOM,
                                                making_progress)
                             : PLAY_MIX_NO_SONGS;
    if (played == PLAY_MIX_NO_SONGS || played == PLAY_MIX_NOT_WRITTEN)
        record_write(&m, source);
    else if (played == PLAY_MIX_NOT_MADE)
        record_drop();
    else
    {
        playlist_mark_mix(true);
        const bool kept = found >= 0
            && playlist_get_filename_crc32(NULL, 0)
               == global_status.resume_crc32;
        const int index = playlist_shuffle_mix(current_tick, kept ? 0 : -1);
        global_status.resume_index = index;
        if (!kept)
        {
            global_status.resume_crc32 = playlist_get_filename_crc32(NULL,
                                                                     index);
            global_status.resume_elapsed = 0;
            global_status.resume_offset = 0;
        }
        status_save(false);
        record_write(&m, source);
    }
    smart_making_end("smart mix");
}

/** After an Album's mix **/

/* the library's automatic ones, as song_mix_counts() finds them, for the
   library they were counted for: without the rows in memory alone */
static struct {
    bool made;
    int commitid;
    struct auto_picks p;
} drawn_autos;

/* one drawn from those seen, each as likely: the last that replaced it, at
   its place among the rows or the counts */
struct draw {
    int seen;
    int at;
    int kind;
    unsigned value;
    char source[MAX_PATH];  /* a genre's or a family's name, an own one's
                               path */
};

static void draw_take(struct draw *d, int at, int kind, unsigned value,
                      const char *source)
{
    if (rand() % ++d->seen == 0)
    {
        d->at = at;
        d->kind = kind;
        d->value = value;
        strmemccpy(d->source, source, sizeof(d->source));
    }
}

/* at is one of the n drawn before, which made no mix */
static bool draw_tried(const int *tried, int n, int at)
{
    for (int i = 0; i < n; i++)
    {
        if (tried[i] == at)
            return true;
    }
    return false;
}

/* the drawn row's songs, for song_mix.c to read into its room: from the
   table if it's of the library as it is; an own one's chosen by its file's
   conditions in the room's part before them, of size, the line at its
   start, the choice after it (smart_choose_masks()), which holds as many
   songs met as smart_mix_random() tells; of more, none */
static struct draw drawn;

static int drawn_masks(uint8_t *to, int entries, char *room, size_t size)
{
    if (entries <= 0)
        return 0;
    if (drawn.kind != MIX_MARKED)
        return table_masks(drawn.kind, drawn.value, drawn.source, to, entries);
    if (size < SM_LINE_ROOM + 8
        || !smart_own_read(drawn.source, room, SM_LINE_ROOM))
        return 0;
    char *after = (char *)ALIGN_UP((uintptr_t)(room + SM_LINE_ROOM), 8);
    if (after >= room + size)
        return 0;
    return smart_choose_masks(room, after, room + size - after, to,
                              entries) > 0 ? 1 : 0;
}

bool smart_mix_random(void)
{
    if (!tagcache_finds_entries())
        return false;
    srand(prng_newseed());
    /* the screen's rows, if they're of the library as it is: the table's,
       read at the boot or made at Updating Library, or made as it opened */
    const bool rows = rows_current();
    if (!rows)
    {
        const int commitid = tagcache_get_commitid();
        if (!drawn_autos.made || drawn_autos.commitid != commitid)
        {
            drawn_autos.p.count = 0;
            drawn_autos.commitid = commitid;
            drawn_autos.made = song_mix_counts(SM_LEAST_AUTO, auto_each,
                                               &drawn_autos.p);
        }
    }
    /* the own ones' pages, if they're of the library and of the file of
       them as they are, each as likely as another */
    const int own = owns_current() ? owns.count : 0;
    /* one that makes no mix, as a kind of plays' whose songs are chosen by
       the plays as they are now, none of them left, passed over for another
       of the rest; none at all if every one is hidden */
    int tried[SM_ALL_ROWS];
    for (int n = 0; n < SM_ALL_ROWS; n++)
    {
        drawn.seen = 0;
        for (int row = 0; row < own; row++)
        {
            if (row_open(row) && !draw_tried(tried, n, row))
                draw_take(&drawn, row, MIX_MARKED, mix_at(row)->value,
                          mix_source(row));
        }
        if (rows)
        {
            /* the rows with a page */
            for (int row = owns.count; row < mix_count(); row++)
            {
                if (row_open(row) && !draw_tried(tried, n, row))
                    draw_take(&drawn, row, mix_at(row)->kind,
                              mix_at(row)->value, mix_source(row));
            }
        }
        else
        {
            /* without the kinds of plays, which only the rows count */
            for (int i = 0; drawn_autos.made && i < drawn_autos.p.count; i++)
            {
                const struct auto_pick *p = &drawn_autos.p.pick[i];
                if (auto_listed(p)
                    && !hidden_is(kind_of_pick(p->by), p->value, p->name)
                    && !draw_tried(tried, n, SM_OWNS + i))
                    draw_take(&drawn, SM_OWNS + i, kind_of_pick(p->by),
                              p->value, p->name);
            }
        }
        if (drawn.seen == 0)
            return false;
        /* an own one's songs by its masks alone, none if they can't be
           chosen, never the library's */
        char line[2 * SM_NAME_ROOM + 16];
        if (drawn.kind != MIX_MARKED)
            auto_line(drawn.kind, drawn.value, drawn.source, line,
                      sizeof(line));
        const int first = song_mix_of(drawn.kind == MIX_MARKED ? NULL : line,
                                      drawn_masks);
        if (first >= 0)
        {
            struct mix m;
            memset(&m, 0, sizeof(m));
            m.kind = drawn.kind;
            m.value = drawn.value;
            record_write(&m, drawn.source);
            playlist_start(first, 0, 0);
            return true;
        }
        tried[n] = drawn.at;
    }
    return false;
}

/** The pages, as an iPod classic's Genius Mixes: a mix a page, the wheel
    turning them, Select or Play starting the one shown, Select held its
    menu. Classic's drawn as the 7G's own screen; the other themes'
    under their title bar, Classic (5G)'s with the mix's name in it
    (smart-mix-s4b, the owner's decisions, 2026-12-06) **/

/* the screen opens next at the mix playing */
static bool open_at_playing;
/* the row left, for the next time it opens */
static int last_row;

void smart_mix_open_at_playing(void)
{
    open_at_playing = true;
}

/* a screen's loop's "none yet", and its pages to be made again after a
   Hide or a Restore: some GO_TO_ values are negative */
#define SM_STAY  (GO_TO_PREVIOUS_MUSIC - 100)
#define SM_AGAIN (GO_TO_PREVIOUS_MUSIC - 101)

/* the row's mix: to Now Playing if it's the one playing, or paused, or
   stopped where it can resume, which goes on with the list made; else
   started, as one played to its end is, made anew of the library as it is
   (the owner's decisions, 2026-12-06). At a list's end the resume's index
   is none (playlist_update_resume_info()), and Now Playing would play the
   same order again from its first song */
static int choose(int row)
{
    if (row == playing_row()
        && (audio_status() || global_status.resume_index != -1))
        return GO_TO_WPS;
    return start_mix(row) ? GO_TO_WPS : SM_STAY;
}

/* the rows not hidden, in their order, Forgotten Favourites' only with
   the clock set (row_open()): a page each */
static struct {
    int count;
    uint8_t row[SM_ALL_ROWS];
} pages;

static void pages_make(void)
{
    pages.count = 0;
    for (int row = 0; row < mix_count(); row++)
    {
        if (row_open(row))
            pages.row[pages.count++] = row;
    }
}

/* the page of row, or of the first one after it, else the last */
static int page_at(int row)
{
    for (int page = 0; page < pages.count; page++)
    {
        if (pages.row[page] >= row)
            return page;
    }
    return MAX(pages.count - 1, 0);
}

static bool page_playing(int page)
{
    return audio_status() && pages.row[page] == playing_row();
}

/* The menu of Select held: on a page Hide, with no question, as Restore
   Hidden Mixes undoes it; and Restore Hidden Mixes while one of the rows
   is hidden, on the page with none left too, which brings all of them back
   at once. Not in Settings (the owner's decisions, 2026-12-06 and
   2026-12-07). On an own one's page Edit Conditions instead of Hide, the
   editor of Playlists' (the owner's decision, 2026-12-08), as Playlists
   has it: not while the music plays from the playlist itself */
static char menu_title[MAX_PATH];
/* the row of the page it was opened on, -1 for none */
static int menu_row;
/* SM_STAY, SM_AGAIN or GO_TO_ROOT */
static int menu_result;

static int mix_hide(void)
{
    const struct mix *m = mix_at(menu_row);
    if (!hidden_add(m->kind, m->value, mix_source(menu_row)))
        splash(HZ * 2, ID2P(LANG_FAILED));
    menu_result = SM_AGAIN;
    return 1;
}

/* the path the editor has, the page's rows made again meanwhile */
static char edit_path[MAX_PATH];

/* whether the own one of row can be edited now */
static bool own_editable(int row)
{
    return row_own(row) && smart_own_copy_head(mix_source(row), NULL)
           && !smart_own_playing(mix_source(row));
}

static int mix_edit(void)
{
    strmemccpy(edit_path, mix_source(menu_row), sizeof(edit_path));
    /* the editor's lists with the theme's bar, as Classic's page has
       none of its own */
    FOR_NB_SCREENS(i)
        viewportmanager_theme_enable(i, true, NULL);
    const int r = smart_editor_edit(edit_path);
    FOR_NB_SCREENS(i)
        viewportmanager_theme_undo(i, false);
    menu_result = r < 0 ? GO_TO_ROOT : SM_AGAIN;
    return 1;
}

static int mixes_restore(void)
{
    hidden.count = 0;
    if (!hidden_write())
    {
        /* the file as it is still: the list read from it again */
        hidden_load(true);
        splash(HZ * 2, ID2P(LANG_FAILED));
    }
    menu_result = SM_AGAIN;
    return 1;
}

static int menu_item_shown(int action, const struct menu_item_ex *this_item,
                           struct gui_synclist *this_list);
/* each done at once, and the menu with it */
MENUITEM_FUNCTION(smart_mix_edit_item,
                  MENU_EXITAFTERTHISMENU | MENU_FUNC_CHECK_RETVAL,
                  ID2P(LANG_SMART_EDIT_CONDITIONS), mix_edit, menu_item_shown,
                  Icon_NOICON);
MENUITEM_FUNCTION(smart_mix_hide_item,
                  MENU_EXITAFTERTHISMENU | MENU_FUNC_CHECK_RETVAL,
                  ID2P(LANG_HIDE), mix_hide, menu_item_shown, Icon_NOICON);
MENUITEM_FUNCTION(smart_mix_restore_item,
                  MENU_EXITAFTERTHISMENU | MENU_FUNC_CHECK_RETVAL,
                  ID2P(LANG_RESTORE_HIDDEN_MIXES),
                  mixes_restore, menu_item_shown, Icon_NOICON);
static int menu_item_shown(int action, const struct menu_item_ex *this_item,
                           struct gui_synclist *this_list)
{
    (void)this_list;
    if (action != ACTION_REQUEST_MENUITEM)
        return action;
    const bool shown =
        this_item == &smart_mix_edit_item ? menu_row >= 0
                                            && own_editable(menu_row)
        : this_item == &smart_mix_hide_item ? menu_row >= 0
                                              && !row_own(menu_row)
        : any_row_hidden();
    return shown ? action : ACTION_EXIT_MENUITEM;
}
static const struct menu_item_ex *smart_mix_menu_items[] = {
    &smart_mix_edit_item, &smart_mix_hide_item, &smart_mix_restore_item,
};
static const struct menu_callback_with_desc smart_mix_menu_desc = {
    NULL, (unsigned char *)menu_title, Icon_NOICON,
};
static const struct menu_item_ex smart_mix_menu = {
    MT_MENU | MENU_HAS_DESC | MENU_EXITAFTERTHISMENU
    | MENU_ITEM_COUNT(ARRAYLEN(smart_mix_menu_items)),
    { (void *)smart_mix_menu_items }, { .callback_and_desc = &smart_mix_menu_desc },
};

/* the menu for row's page, or the page of none for -1, sliding in over it
   as the rows' menus do: what's to be done next */
static int page_menu(int row)
{
    menu_row = row;
    menu_result = SM_STAY;
    /* none at all on an own one's page that can't be edited now, with none
       hidden: Select held does nothing */
    if (row >= 0 && row_own(row) && !own_editable(row) && !any_row_hidden())
        return SM_STAY;
    if (row >= 0)
        mix_name(row, menu_title, sizeof(menu_title));
    else
        strmemccpy(menu_title, str(LANG_SMART_MIXES), sizeof(menu_title));
    transition_begin(TRANSITION_FORWARD);
    push_activity_without_refresh(ACTIVITY_CONTEXTMENU);
    if (do_menu(&smart_mix_menu, NULL, NULL, false) == MENU_ATTACHED_USB)
        menu_result = GO_TO_ROOT;
    pop_current_activity_without_refresh();
    return menu_result;
}

/* The mosaic's cells, by those of a collage (album_header.c): 4 a quarter,
   3 a half and two quarters, 2 two halves, 1 the whole; as wide on every
   page, the 7G's on the Video, 100 px on the iPod photo's smaller screen
   (smart-mix-s4b's mockups) */
#ifdef UI_220X176
#define MOSAIC_SIDE      100
#else
#define MOSAIC_SIDE      140
#endif
#define MOSAIC_FRAME     2
#define MOSAIC_INSIDE    (MOSAIC_SIDE - 2 * MOSAIC_FRAME)
#define MOSAIC_TILE      ((MOSAIC_INSIDE - MOSAIC_FRAME) / 2)

struct cell { int x, y, w, h; };

static void cells_of(int n, struct cell *c)
{
    const int t = MOSAIC_TILE, g = MOSAIC_TILE + MOSAIC_FRAME;
    const int whole = MOSAIC_INSIDE;
    static const signed char at[LP_COLLAGE + 1][LP_COLLAGE][4] = {
        { { 0 } },
        { { 0, 0, 2, 2 } },
        { { 0, 0, 1, 2 }, { 1, 0, 1, 2 } },
        { { 0, 0, 1, 2 }, { 1, 0, 1, 1 }, { 1, 1, 1, 1 } },
        { { 0, 0, 1, 1 }, { 1, 0, 1, 1 }, { 0, 1, 1, 1 }, { 1, 1, 1, 1 } },
    };
    for (int k = 0; k < n; k++)
    {
        c[k].x = at[n][k][0] ? g : 0;
        c[k].y = at[n][k][1] ? g : 0;
        c[k].w = at[n][k][2] == 2 ? whole : t;
        c[k].h = at[n][k][3] == 2 ? whole : t;
    }
}

/* A mix's covers in the plugin buffer, by its row, read as its page or one
   near it shows: its mosaic's cells one after another from the start of its
   slot, of whole sectors, as their file has it (below) */
#define CELL_ROOM  (MOSAIC_INSIDE * MOSAIC_INSIDE)
#define ART_SLOT   ((CELL_ROOM * sizeof(fb_data) + 511) / 512 * 512)
#define ART_STRIDE (ART_SLOT / sizeof(fb_data))
/* where the disk puts what's read at once, as list_covers.c's READ_ALIGN */
#define ART_ALIGN  64
enum { CELL_UNREAD, CELL_READ, CELL_NONE };

/** The pages' mosaics, made at Updating Library **/

/* smart_mixes_covers.dat (the owner's request, 2026-12-09: a page's covers
   at once as Smart Mixes opens, not one by one): each mix's mosaic, its
   cells' pixels as a page reads its covers one at a time, made at Updating
   Library (smart_mixes_mosaics_update()) and never as the pages are
   browsed. A page reads its own in one read before it's first drawn, then
   those of the pages near it, each whole and drawn once. Its head tells
   what the pixels are made by, the firmware, the mosaic's size and the
   LCD's pixels; and the library and its table of years as table_current()
   does, which the entries' albums are numbered by. Each mosaic is of its
   mix's albums, which a row of the same albums draws, whichever row that
   is, and has each cell's album and cover as the lists' covers keep theirs
   (list_covers_album_key(), list_covers_source()): one of the same albums
   with the same covers is kept as the library changes, and only those of
   others made again (the owner's choice, 2026-12-10, playlists-update).
   Of another firmware or size, damaged, of another library or with the
   covers changed since (smart_mixes_mosaics_forget()), until Updating
   Library has gone through it again, or without a row's albums, the page
   reads that mix's covers one at a time, as before. Written whole as one
   is made or without one of use before, else its head alone over its own
   (mosaics_head_write()). Its head and entries in its first MOSAICS_DATA
   bytes, then a slot of ART_SLOT bytes a mosaic, SM_ALL_ROWS of them at
   most: 674,304 bytes on the Video and the classic, 333,312 on the iPod
   photo */
#define MOSAICS_FILE    ROCKBOX_DIR "/smart_mixes_covers.dat"
#define MOSAICS_MAGIC   0x534d4d43 /* "SMMC" */
/* 2: the covers' keys, the library out of the key */
#define MOSAICS_VERSION 2
#define MOSAICS_DATA    1536
#define MOSAICS_FORMAT  ((uint32_t)LCD_PIXELFORMAT << 16 | LCD_DEPTH << 8 \
                         | sizeof(fb_data))
/* the head's changed: the covers changed since it was written */
#define MOSAICS_CHANGED 1

/* what the pixels are made by */
struct mosaics_key {
    uint32_t firmware;          /* crc_32() of rbversion */
    uint32_t side, tile;        /* MOSAIC_INSIDE, MOSAIC_TILE */
    uint32_t format;            /* MOSAICS_FORMAT */
};

/* the library the entries' albums are numbered by */
struct mosaics_numbers {
    int32_t commitid;
    uint32_t entries;           /* tagcache_entry_count() */
    uint32_t albums, years;     /* album_years_count(), album_years_hash() */
};

struct mosaics_head {
    uint32_t magic, version;
    struct mosaics_key key;
    struct mosaics_numbers numbers;
    uint32_t count;             /* of mosaics, SM_ALL_ROWS at most */
    uint32_t crc;               /* crc_32() of their entries */
    uint32_t changed;           /* 0 or MOSAICS_CHANGED, outside the crc */
    uint32_t pad;
};

struct mosaic_entry {
    int32_t album[LP_COLLAGE];  /* its mix's, by the head's numbers, -1 past
                                   them */
    uint64_t key[LP_COLLAGE];   /* each one's list_covers_album_key() */
    uint32_t source[LP_COLLAGE]; /* and its cover's list_covers_source() */
    uint8_t albums;             /* 1 to LP_COLLAGE */
    uint8_t covers;             /* a bit a cell: its cover's, else a tile */
    uint8_t slot;               /* where its pixels are, below SM_ALL_ROWS */
    uint8_t pad;
    uint32_t sum;               /* mosaic_sum() of its slot */
};
_Static_assert(sizeof(struct mosaics_head)
               + SM_ALL_ROWS * sizeof(struct mosaic_entry) <= MOSAICS_DATA,
               "the mosaics' entries past the file's head");
_Static_assert(MOSAICS_DATA % 512 == 0, "the slots off the sectors");

/* the file as a page found it: none, of another firmware or size, or of
   another library or covers, damaged, or of the library as it is */
enum { MOSAICS_NONE, MOSAICS_STALE, MOSAICS_DAMAGED, MOSAICS_FOUND };
/* a page found the file damaged, its head or a slot: written again at the
   next Updating Library, which reads a slot only to keep it */
static bool mosaics_damaged;

static void mosaics_key_now(struct mosaics_key *k)
{
    memset(k, 0, sizeof(*k));
    k->firmware = crc_32(rbversion, strlen(rbversion), 0xffffffff);
    k->side = MOSAIC_INSIDE;
    k->tile = MOSAIC_TILE;
    k->format = MOSAICS_FORMAT;
}

static void mosaics_numbers_now(struct mosaics_numbers *n)
{
    memset(n, 0, sizeof(*n));
    n->commitid = tagcache_get_commitid();
    n->entries = tagcache_entry_count();
    n->albums = album_years_count();
    n->years = album_years_hash();
}

/* the file's head, read into h, by what the pixels are made by now */
static int mosaics_state(const struct mosaics_head *h,
                         const struct mosaics_key *now)
{
    if (h->magic != MOSAICS_MAGIC || h->version != MOSAICS_VERSION
        || memcmp(&h->key, now, sizeof(*now)))
        return MOSAICS_STALE;
    const struct mosaic_entry *e = (const struct mosaic_entry *)(h + 1);
    if (h->count > SM_ALL_ROWS
        || crc_32(e, h->count * sizeof(*e), 0xffffffff) != h->crc)
        return MOSAICS_DAMAGED;
    for (uint32_t i = 0; i < h->count; i++)
    {
        if (e[i].albums < 1 || e[i].albums > LP_COLLAGE
            || e[i].slot >= SM_ALL_ROWS)
            return MOSAICS_DAMAGED;
    }
    return MOSAICS_FOUND;
}

/* its entries' albums are numbered as the library's are now: of the same
   library and table of years, the covers not changed since */
static bool mosaics_numbered(const struct mosaics_head *h)
{
    struct mosaics_numbers now;
    mosaics_numbers_now(&now);
    return h->changed == 0 && !memcmp(&h->numbers, &now, sizeof(now));
}

/* a slot's sum, about as cheap as its read: Fletcher's of its 32-bit
   words, for a damaged one not to be drawn */
static uint32_t mosaic_sum(const void *slot)
{
    const uint32_t *w = slot;
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < ART_SLOT / sizeof(*w); i++)
    {
        a += w[i];
        b += a;
    }
    return a ^ (b << 16 | b >> 16);
}

static bool mosaic_is(const struct mosaic_entry *e, const struct mix *m)
{
    if (e->albums != m->albums)
        return false;
    for (int k = 0; k < m->albums; k++)
    {
        if (e->album[k] != m->album[k])
            return false;
    }
    return true;
}

/* of n entries, the one of m's albums: -1 for none */
static int mosaic_of(const struct mosaic_entry *e, int n, const struct mix *m)
{
    for (int i = 0; i < n; i++)
    {
        if (mosaic_is(&e[i], m))
            return i;
    }
    return -1;
}

/* the same albums in the same cells, and with covers also the same
   covers: the same pixels */
static bool mosaic_same(const struct mosaic_entry *a,
                        const struct mosaic_entry *b, bool covers)
{
    if (a->albums != b->albums)
        return false;
    for (int k = 0; k < a->albums; k++)
    {
        if (a->key[k] != b->key[k]
            || (covers && a->source[k] != b->source[k]))
            return false;
    }
    return true;
}

/* of n entries, the one of the same pixels as e: -1 for none */
static int mosaic_like(const struct mosaic_entry *e,
                       const struct mosaic_entry *of, int n, bool covers)
{
    for (int i = 0; i < n; i++)
    {
        if (mosaic_same(e, &of[i], covers))
            return i;
    }
    return -1;
}

/* the row's albums are of the table of years as it is, as the file's are */
static bool row_current(int row)
{
    return row_own(row) ? owns_library_current() : rows_current();
}

#ifdef ITUNESDB_HAVE_ART
/* album no's cover, as its page shows it: 1 found, 0 none, -1 not known,
   as with the database busy */
static int cell_find(int no, struct itunesdb_art *a)
{
    const int32_t song = album_header_cover_song(no);
    return song >= 0 ? album_header_find_art(song, a) : 0;
}

/* cell k of e, of its album e->album[k] whose cover is a: what it is, its
   album's key and its cover's, into e */
static void cell_note(struct mosaic_entry *e, int k,
                      const struct itunesdb_art *a)
{
    e->key[k] = list_covers_album_key(e->album[k]);
    e->source[k] = list_covers_source(a);
}
#endif

/* cell k of e as it is now (cell_note()), no picture read: as cell_find() */
static int cell_now(struct mosaic_entry *e, int k)
{
#ifndef ITUNESDB_HAVE_ART
    /* no covers on this screen, as in cell_read() */
    (void)e; (void)k;
    return 0;
#else
    struct itunesdb_art a;
    const int found = cell_find(e->album[k], &a);
    if (found > 0)
        cell_note(e, k, &a);
    return found;
#endif
}

/* album no's cover into the cell c at px, as its page shows it: 1 read, 0
   none, -1 not known, as with the database busy; and, with e, what it is
   as cell k of e (cell_note()) */
static int cell_read(int no, const struct cell *c, fb_data *px,
                     struct mosaic_entry *e, int k)
{
#ifndef ITUNESDB_HAVE_ART
    /* no covers on this screen (itunesdb.h): each cell the tile of an
       album without one */
    (void)no; (void)c; (void)px; (void)e; (void)k;
    return 0;
#else
    struct itunesdb_art a;
    const int found = cell_find(no, &a);
    if (found <= 0)
        return found;
    if (e)
        cell_note(e, k, &a);
    struct bitmap bm;
    memset(&bm, 0, sizeof(bm));
    bm.width = c->w;
    bm.height = c->h;
    bm.data = (unsigned char *)px;
    const int bytes = bm.width * bm.height * sizeof(fb_data);
    return itunesdb_load_small_art_filled(&a, &bm, sizeof(bm) + bytes) >= 0
           && bm.width == c->w && bm.height == c->h ? 1 : 0;
#endif
}

/* a row's mosaic among the file's (art.kept): one to read, or none; read
   from it; or found damaged as it was read */
#define KEPT_NONE  -1
#define KEPT_READ  -2
#define KEPT_BAD   -3
static struct {
    fb_data *pixels;        /* ART_SLOT bytes a mix */
    uint8_t (*state)[LP_COLLAGE];
    int8_t *kept;           /* the row's mosaic in the file, or KEPT_* */
    struct mosaics_head *head; /* the file's first sector */
    int file;               /* the file as it was taken: MOSAICS_* */
    unsigned gen;
    bool ok;
} art;

/* Smart Mixes' first opening after each Updating Library, at the boot or
   after USB, for its line in health.log, which an iPod's owner can send:
   from the screen's start to the first draw of a page with each of its
   covers there, or to the screen's end before one (smart_mix_screen()) */
static struct {
    bool done;
    bool waited;            /* its rows made first, Making Mix shown */
    long start;
    int draws, turns;
} opening;

/* the file's head and entries into art's, each row's mosaic among them if
   it's of the library as it is, as the row's albums are: none of a file
   whose albums are numbered by another library, or whose covers changed
   since, until Updating Library has gone through it */
static int mosaics_find(int n)
{
    struct mosaics_head *h = art.head;
    const int fd = open(MOSAICS_FILE, O_RDONLY);
    if (fd < 0)
        return MOSAICS_NONE;
    const bool whole = read(fd, h, MOSAICS_DATA) == MOSAICS_DATA;
    close(fd);
    struct mosaics_key now;
    mosaics_key_now(&now);
    const int state = whole ? mosaics_state(h, &now) : MOSAICS_DAMAGED;
    if (state == MOSAICS_DAMAGED)
        mosaics_damaged = true;
    if (state != MOSAICS_FOUND)
        return state;
    if (!mosaics_numbered(h))
        return MOSAICS_STALE;
    const struct mosaic_entry *e = (const struct mosaic_entry *)(h + 1);
    for (int row = 0; row < n; row++)
    {
        const struct mix *m = mix_at(row);
        if (m->albums > 0 && row_current(row))
        {
            const int i = mosaic_of(e, h->count, m);
            art.kept[row] = i >= 0 ? i : KEPT_NONE;
        }
    }
    return MOSAICS_FOUND;
}

static bool art_take(void)
{
    size_t size;
    char *buf = plugin_get_buffer(&size);
    const int n = mix_count();
    const size_t need = ART_ALIGN + n * (ART_SLOT + LP_COLLAGE + 1) + 8
                        + MOSAICS_DATA;
    art.ok = buf && size >= need;
    if (!art.ok)
        return false;
    art.pixels = (fb_data *)ALIGN_UP((uintptr_t)buf, ART_ALIGN);
    art.state = (uint8_t (*)[LP_COLLAGE])((char *)art.pixels + n * ART_SLOT);
    art.kept = (int8_t *)(art.state + n);
    art.head = (struct mosaics_head *)ALIGN_UP((uintptr_t)(art.kept + n), 8);
    memset(art.state, CELL_UNREAD, n * LP_COLLAGE);
    memset(art.kept, KEPT_NONE, n);
    art.gen = plugin_buffer_gen();
    art.file = mosaics_find(n);
    return true;
}

/* the row's mosaic from the file in one read, its cells' states with it:
   false if it couldn't be read or isn't as its sum, its covers then read one
   at a time */
static bool mosaic_read(int row)
{
    const int i = art.kept[row];
    const struct mosaic_entry *e = (const struct mosaic_entry *)(art.head + 1)
                                   + i;
    fb_data *px = art.pixels + row * ART_STRIDE;
    const off_t at = MOSAICS_DATA + (off_t)e->slot * ART_SLOT;
    const int fd = open(MOSAICS_FILE, O_RDONLY);
    const bool ok = fd >= 0 && lseek(fd, at, SEEK_SET) == at
                    && read(fd, px, ART_SLOT) == (ssize_t)ART_SLOT
                    && mosaic_sum(px) == e->sum;
    if (fd >= 0)
        close(fd);
    if (!ok)
    {
        if (fd >= 0)
            mosaics_damaged = true;
        art.kept[row] = fd >= 0 ? KEPT_BAD : KEPT_NONE;
        return false;
    }
    art.kept[row] = KEPT_READ;
    for (int k = 0; k < e->albums; k++)
        art.state[row][k] = e->covers & (1 << k) ? CELL_READ : CELL_NONE;
    return true;
}

/* the art's room taken again, and the page's mosaic read from the file
   before the page is drawn, if it's there */
static void art_take_at(int page)
{
    const int row = pages.row[page];
    if (art_take() && art.kept[row] >= 0)
        mosaic_read(row);
}

/* the covers of the page's mix or of one near it read, the page's first:
   a mosaic whole from the file if it's there, else a cell. The row read,
   -1 if none is left to read */
static int art_read_one(int page)
{
    if (plugin_buffer_gen() != art.gen && !art_take())
        return -1;
    const int n = pages.count;
    for (int d = 0; d < 2 * n; d++)
    {
        const int near = page + (d & 1 ? -(d + 1) / 2 : d / 2);
        if (near < 0 || near >= n)
            continue;
        const int row = pages.row[near];
        if (art.kept[row] >= 0 && mosaic_read(row))
            return row;
        const struct mix *m = mix_at(row);
        struct cell c[LP_COLLAGE];
        cells_of(m->albums, c);
        fb_data *px = art.pixels + row * ART_STRIDE;
        for (int k = 0; k < m->albums; k++)
        {
            if (art.state[row][k] == CELL_UNREAD)
            {
                art.state[row][k] = cell_read(m->album[k], &c[k], px,
                                              NULL, 0) > 0
                                    ? CELL_READ : CELL_NONE;
                return row;
            }
            px += c[k].w * c[k].h;
        }
    }
    return -1;
}

/* A mosaic's cells as a page reads them one at a time, into its slot at px,
   the rest of it zeros: false unless each cover was read (cell_read() 1).
   One not looked up (-1), as with the database busy, or read as none (0):
   a collage's albums are chosen for their covers as the rows are made, so
   none is usually of a failure that passes, a short read of the artwork or
   its indexes or the table of cover songs not in memory. Its page then
   reads its covers as it opens, rather than keep a tile in the file for as
   long as its key holds */
static bool mosaic_make(struct mosaic_entry *e, fb_data *px)
{
    memset(px, 0, ART_SLOT);
    struct cell c[LP_COLLAGE];
    cells_of(e->albums, c);
    e->covers = 0;
    for (int k = 0; k < e->albums; k++)
    {
        if (cell_read(e->album[k], &c[k], px, e, k) <= 0)
            return false;
        e->covers |= 1 << k;
        px += c[k].w * c[k].h;
    }
    return true;
}

/* the head in the file's place, over its own: its mosaics' slots, where
   they are, written as they were. A cut leaves the head before, the new
   one, or a mix of their sectors, either of the same entries, which is as
   good as one of them, or one whose sum of its entries isn't theirs, which
   is damaged */
static bool mosaics_head_write(const struct mosaics_head *h)
{
    const int fd = open(MOSAICS_FILE, O_WRONLY);
    if (fd < 0)
        return false;
    const bool ok = write(fd, h, MOSAICS_DATA) == MOSAICS_DATA;
    return close(fd) == 0 && ok;
}

/* why a mosaic was made, for the health line: no mosaic of its albums in
   the file; one of them with another cover; a cover of it not found, or
   not looked up, as its mosaic was looked for (cell_now()); or its slot
   read as damaged */
enum { MADE_ALBUMS, MADE_COVERS, MADE_UNKNOWN, MADE_SLOT, MADE_WHYS };

bool smart_mixes_mosaics_update(void (*progress)(int done, int total),
                                bool (*go_on)(void))
{
    /* the next opening timed again, as of the file as it is then */
    opening.done = false;
    if (!tagcache_finds_entries() || !album_years_ready())
        return false;
    /* in the plugin buffer, free at Updating Library: the file's head as it
       was and as it's made, then the slots, one for each set of albums in
       their order */
    size_t size;
    char *buf = plugin_get_buffer(&size);
    if (!buf || size < ART_ALIGN + 2 * MOSAICS_DATA + SM_ALL_ROWS * ART_SLOT)
        return false;
    char *first = (char *)ALIGN_UP((uintptr_t)buf, ART_ALIGN);
    struct mosaics_head *was = (struct mosaics_head *)first;
    struct mosaics_head *h = (struct mosaics_head *)(first + MOSAICS_DATA);
    fb_data *slots = (fb_data *)(first + 2 * MOSAICS_DATA);
    const struct mosaic_entry *old = (const struct mosaic_entry *)(was + 1);
    struct mosaic_entry *e = (struct mosaic_entry *)(h + 1);
    memset(h, 0, MOSAICS_DATA);
    h->magic = MOSAICS_MAGIC;
    h->version = MOSAICS_VERSION;
    mosaics_key_now(&h->key);
    mosaics_numbers_now(&h->numbers);
    /* those of the rows with a collage, of the table of years as it is, one
       for each set of albums, hidden or not: their rows into of */
    int of[SM_ALL_ROWS], count = 0;
    for (int row = 0; row < mix_count() && count < SM_ALL_ROWS; row++)
    {
        const struct mix *m = mix_at(row);
        if (m->albums == 0 || !row_current(row) || mosaic_of(e, count, m) >= 0)
            continue;
        for (int k = 0; k < LP_COLLAGE; k++)
            e[count].album[k] = k < m->albums ? m->album[k] : -1;
        e[count].albums = m->albums;
        of[count++] = row;
    }
    /* the file as it is: its mosaics found by their albums' numbers if
       they're numbered as the library is now, the covers the same since */
    const int fd = open(MOSAICS_FILE, O_RDONLY);
    const int state = fd < 0 ? MOSAICS_NONE
        : read(fd, was, MOSAICS_DATA) != MOSAICS_DATA ? MOSAICS_DAMAGED
        : mosaics_state(was, &h->key);
    const bool had = state == MOSAICS_FOUND;
    const bool renumbered = had && memcmp(&was->numbers, &h->numbers,
                                          sizeof(h->numbers));
    const bool numbered = had && !renumbered && was->changed == 0;
    int from[SM_ALL_ROWS], carried = 0;
    for (int i = 0; i < count; i++)
    {
        from[i] = numbered ? mosaic_of(old, was->count, mix_at(of[i])) : -1;
        carried += from[i] >= 0;
    }
    /* nothing to make if it has each of them, as at a boot with nothing
       changed, unless a page found it damaged */
    if (count == 0 || (numbered && carried == count && !mosaics_damaged))
    {
        if (fd >= 0)
            close(fd);
        /* none of use: none kept */
        const bool gone = count == 0 && fd >= 0 && !had;
        if (gone)
            remove(MOSAICS_FILE);
        health_note("smart mixes' covers: %d mosaics of %d kept, none made, "
                    "%s", carried, count,
                    count > 0 ? "the file as it was"
                    : gone ? "no page with covers, their file removed"
                    : "no page with covers");
        return false;
    }
    /* else each one's cells as they are now, by what their covers are,
       nothing read of their pictures: the file's of the same albums with
       the same covers kept, whatever their numbers now; one of a cover not
       found or not looked up made, as below */
    const long start = current_tick;
    int8_t why[SM_ALL_ROWS];
    int to_make = 0;
    for (int i = 0; i < count; i++)
    {
        why[i] = -1;
        if (from[i] >= 0)
            continue;
        bool known = true;
        for (int k = 0; k < e[i].albums && known; k++)
            known = cell_now(&e[i], k) > 0;
        if (known && had)
            from[i] = mosaic_like(&e[i], old, was->count, true);
        if (from[i] < 0)
        {
            why[i] = !known ? MADE_UNKNOWN
                     : had && mosaic_like(&e[i], old, was->count, false) >= 0
                     ? MADE_COVERS : MADE_ALBUMS;
            to_make++;
        }
    }
    /* the next import's room kept, as the lists' covers keep it, for the
       file written whole: with one made, without the file before, or with
       a slot a page found damaged, which may be made again below. Else
       none made, the pages reading their covers one at a time. Its head
       alone, written over its own, takes no room */
    if (to_make > 0 || !had || mosaics_damaged)
    {
        sector_t free_kb = 0;
        volume_size(IF_MV(0,) NULL, &free_kb);
        if (free_kb < (MOSAICS_DATA + count * ART_SLOT) / 1024 + 1
                      + tagcache_caches_floor_kb())
        {
            if (fd >= 0)
                close(fd);
            health_note("smart mixes' covers not made: the next import's "
                        "room kept");
            return false;
        }
    }
    /* the CPU boosted for the covers' scaling, the steps telling the hang
       catcher the UI goes on: those to make first, each into its slot in
       the buffer, progress after each; one with a cover not read left out
       (mosaic_make()) */
    smart_making_begin_unseen();
    bool in[SM_ALL_ROWS] = { false };
    int made = 0, kept = 0, done = 0, whys[MADE_WHYS] = { 0 };
    bool stopped = false;
    for (int i = 0; i < count && !stopped; i++)
    {
        if (from[i] >= 0)
            continue;
        fb_data *px = slots + i * ART_STRIDE;
        in[i] = mosaic_make(&e[i], px);
        if (in[i])
        {
            e[i].sum = mosaic_sum(px);
            made++;
            whys[why[i]]++;
        }
        done++;
        smart_making_at(100 * done / count);
        if (progress)
            progress(done, to_make);
        stopped = go_on && !go_on();
    }
    /* then those kept, as the file has them: read from it, if it's written
       whole with those made or a page found it damaged, and kept if they
       read as their sums, else made; else left where they are, unread, the
       head alone written. Read or not, a page checks each slot's sum */
    const bool copy = made > 0 || mosaics_damaged;
    bool read_whole = true;
    for (int i = 0; i < count && !stopped; i++)
    {
        if (from[i] < 0)
            continue;
        const struct mosaic_entry *o = &old[from[i]];
        memcpy(e[i].key, o->key, sizeof(e[i].key));
        memcpy(e[i].source, o->source, sizeof(e[i].source));
        e[i].covers = o->covers;
        e[i].slot = o->slot;
        e[i].sum = o->sum;
        fb_data *px = slots + i * ART_STRIDE;
        const off_t at = MOSAICS_DATA + (off_t)o->slot * ART_SLOT;
        in[i] = !copy || (lseek(fd, at, SEEK_SET) == at
                          && read(fd, px, ART_SLOT) == (ssize_t)ART_SLOT
                          && mosaic_sum(px) == o->sum);
        kept += in[i];
        if (!in[i])
        {
            read_whole = false;
            in[i] = mosaic_make(&e[i], px);
            if (in[i])
            {
                e[i].sum = mosaic_sum(px);
                made++;
                whys[MADE_SLOT]++;
            }
        }
        done++;
        smart_making_at(100 * done / count);
        stopped = go_on && !go_on();
    }
    if (fd >= 0)
        close(fd);
    /* the entries of those there, in their order; written whole, the slots
       one after another, with any made or without the file before; else
       the head alone over its own, and nothing if it's the same, as when
       one left out is left out again. None of them if they were cut
       short: the file there left as it was */
    const bool whole = made > 0 || !had;
    int out = 0;
    for (int i = 0; i < count && !stopped; i++)
    {
        if (!in[i])
            continue;
        if (whole)
            e[i].slot = out;
        e[out++] = e[i];
    }
    memset(e + out, 0, (count - out) * sizeof(*e));
    h->count = out;
    h->crc = crc_32(e, out * sizeof(*e), 0xffffffff);
    const bool same = !stopped && !whole
                      && !memcmp(h, was, MOSAICS_DATA);
    bool written = false;
    if (!stopped && whole)
    {
        struct fw f;
        bool ok = fw_open(&f, MOSAICS_FILE, FW_OPTIONAL, NULL, 0)
                  && fw_put(&f, h, MOSAICS_DATA);
        for (int i = 0; i < count && ok; i++)
        {
            if (in[i])
                ok = fw_put(&f, slots + i * ART_STRIDE, ART_SLOT);
        }
        written = fw_close(&f, ok);
    }
    else if (!stopped && !same)
        written = mosaics_head_write(h);
    if (written || (same && read_whole))
        mosaics_damaged = false;
    smart_making_end(NULL);
    /* for its owner to send: where Updating Library's time went, and why
       any was made */
    static const char *const made_why[MADE_WHYS] = {
        [MADE_ALBUMS] = "of albums new to the file",
        [MADE_COVERS] = "of covers changed",
        [MADE_UNKNOWN] = "of covers not found or not looked up",
        [MADE_SLOT] = "of a slot not read",
    };
    char whys_text[128] = "";
    size_t at = 0;
    for (int w = 0; w < MADE_WHYS && had; w++)
    {
        if (whys[w] > 0 && at < sizeof(whys_text))
            at += snprintf(whys_text + at, sizeof(whys_text) - at, "%s%d %s",
                           at ? ", " : " (", whys[w], made_why[w]);
    }
    if (at > 0 && at < sizeof(whys_text))
        snprintf(whys_text + at, sizeof(whys_text) - at, ")");
    static const char *const file_was[] = {
        [MOSAICS_NONE] = "no file",
        [MOSAICS_STALE] = "their file of another firmware or size",
        [MOSAICS_DAMAGED] = "their file damaged",
    };
    health_note("smart mixes' covers: %d mosaics of %d, %d kept and %d made%s "
                "in %ld ms, %s, %s", out, count, kept, made, whys_text,
                (current_tick - start) * 1000 / HZ,
                !had ? file_was[state]
                : was->changed && renumbered ? "the library and the covers "
                                               "changed"
                : was->changed ? "the covers changed"
                : renumbered ? "the library changed"
                : carried < count ? "other rows' albums"
                : "a slot found damaged",
                stopped ? "cut short" : same ? "the file as it was"
                : !written ? "not written"
                : whole ? "written" : "its head written");
    return written;
}

void smart_mixes_mosaics_forget(void)
{
    /* the file kept, its mosaics not shown until Updating Library has
       looked at each one's covers, which keeps those of the same covers:
       the head marked, its sum of its entries left as it is. Gone if it's
       of another version or can't be marked */
    uint32_t head[2];
    int fd = open(MOSAICS_FILE, O_RDONLY);
    if (fd < 0)
        return;
    const bool ours = read(fd, head, sizeof(head)) == sizeof(head)
                      && head[0] == MOSAICS_MAGIC
                      && head[1] == MOSAICS_VERSION;
    close(fd);
    bool marked = false;
    fd = ours ? open(MOSAICS_FILE, O_WRONLY) : -1;
    if (fd >= 0)
    {
        const uint32_t changed = MOSAICS_CHANGED;
        const off_t at = offsetof(struct mosaics_head, changed);
        marked = lseek(fd, at, SEEK_SET) == at
                 && write(fd, &changed, sizeof(changed)) == sizeof(changed);
        marked = close(fd) == 0 && marked;
    }
    if (!marked)
        remove(MOSAICS_FILE);
}

/* the mosaic's cells inside its frame at x, y: each cover read, a tile for
   one not read yet or without one */
static void mosaic_cells(int page, int x, int y, unsigned tile)
{
    const int row = pages.row[page];
    const struct mix *m = mix_at(row);
    struct cell cell[LP_COLLAGE];
    cells_of(m->albums, cell);
    /* none from a buffer another user has had since (art_read_one() takes
       it again) */
    const fb_data *px = art.ok && art.gen == plugin_buffer_gen()
                        ? art.pixels + row * ART_STRIDE : NULL;
    lcd_set_foreground(tile);
    if (m->albums == 0)
        lcd_fillrect(x, y, MOSAIC_INSIDE, MOSAIC_INSIDE);
    for (int k = 0; k < m->albums; k++)
    {
        const struct cell *ck = &cell[k];
        if (px && art.state[row][k] == CELL_READ)
            lcd_bitmap(px, x + ck->x, y + ck->y, ck->w, ck->h);
        else
            lcd_fillrect(x + ck->x, y + ck->y, ck->w, ck->h);
        if (px)
            px += ck->w * ck->h;
    }
}

/* from one colour to another by part of 255 */
static unsigned blend(unsigned from, unsigned to, int part)
{
#ifdef HAVE_LCD_COLOR
    const int r = RGB_UNPACK_RED(from), g = RGB_UNPACK_GREEN(from),
              b = RGB_UNPACK_BLUE(from);
    return LCD_RGBPACK(r + ((int)RGB_UNPACK_RED(to) - r) * part / 255,
                       g + ((int)RGB_UNPACK_GREEN(to) - g) * part / 255,
                       b + ((int)RGB_UNPACK_BLUE(to) - b) * part / 255);
#else
    /* a greyscale screen's values are its levels */
    return (int)from + ((int)to - (int)from) * part / 255;
#endif
}

/* the dots, 6 px, 12.5 apart, centred on the screen: a window of them
   round this one's if they're many. Each blended on the ground under it */
#define PAGE_DOT         6
#define PAGE_DOT_PITCH10 125
#define PAGE_DOTS_MAX    24
static const unsigned char page_dot[PAGE_DOT][PAGE_DOT] = {
    {   6, 146, 241, 241, 146,   6 },
    { 146, 255, 255, 255, 255, 146 },
    { 241, 255, 255, 255, 255, 241 },
    { 241, 255, 255, 255, 255, 241 },
    { 146, 255, 255, 255, 255, 146 },
    {   6, 146, 241, 241, 146,   6 },
};

static void dots_draw(int page, int top, unsigned ground, unsigned on,
                      unsigned off)
{
    const int n = pages.count;
    const int shown = MIN(n, PAGE_DOTS_MAX);
    const int first = MAX(0, MIN(page - shown / 2, n - shown));
    for (int i = 0; i < shown; i++)
    {
        const int cx10 = LCD_WIDTH * 10 / 2
                         + (2 * i - (shown - 1)) * PAGE_DOT_PITCH10 / 2;
        const int left = (cx10 - 10 * PAGE_DOT / 2 + 5) / 10;
        const unsigned ink = first + i == page ? on : off;
        for (int y = 0; y < PAGE_DOT; y++)
        {
            for (int x = 0; x < PAGE_DOT; x++)
            {
                if (!page_dot[y][x])
                    continue;
                lcd_set_foreground(blend(ground, ink, page_dot[y][x]));
                lcd_drawpixel(left + x, top + y);
            }
        }
    }
}

/* s in the middle of the screen, as wide as room at most, the foot of its
   capitals on row foot */
static void text_centred(const char *s, int font, int foot, int room,
                         unsigned ink)
{
    char buf[128];
    const char *fitted = line_fit(s, font, room, buf, sizeof(buf));
    if (!fitted)
        return;
    int w, h;
    font_getstringsize((const unsigned char *)fitted, &w, &h, font);
    lcd_setfont(font);
    lcd_set_drawmode(DRMODE_FG);
    lcd_set_foreground(ink);
    lcd_putsxy((LCD_WIDTH - w) / 2, foot + 1 - font_get(font)->ascent,
               (const unsigned char *)fitted);
    lcd_set_drawmode(DRMODE_SOLID);
}

static int font_of(enum ui_font role)
{
    const int font = font_find(ui_font_file(role));
    return font >= 0 ? font : screens[SCREEN_MAIN].getuifont();
}

/* Classic's page, as the 7G's Genius Mixes */
#if defined(UI_CLASSIC_7G) && defined(USB_IPOD_IDENTITY) \
    && defined(UI_CLASSIC_5G_POWER) && LCD_WIDTH == 320 && LCD_HEIGHT == 240
#define SM_PAGE_7G

/* Stock's layout, measured on Apple's picture of it (smart-mix/tools/
   sm7g.py): the ground's grey at every second row from the top, black from
   row 54; the name in white, its capitals' foot on row 16, as wide as 208;
   the artists in grey 182, theirs on row 32, as wide as 300; the mosaic of
   140 px at (90, 57), a white frame and gap of 2 px round 67 px covers; 6 px
   dots on rows 215-220, 12.5 px apart; the speaker at (10, 4) */
static const unsigned char page_ground[] = {
    83, 82, 80, 77, 74, 73, 68, 65, 62, 59, 56, 52, 49, 44, 41, 37, 34, 29,
    26, 22, 19, 16, 13, 10, 7, 5, 2, 1,
};
#define PAGE_GROUND_ROWS 54
#define PAGE_NAME_FOOT   16
#define PAGE_NAME_ROOM   208
#define PAGE_ARTISTS_FOOT 32
#define PAGE_ARTISTS_ROOM 300
#define PAGE_ARTISTS_GREY 182
#define MOSAIC_X         90
#define MOSAIC_Y         57
#define PAGE_DOT_Y       215
#define PAGE_SPEAKER_X   10
#define PAGE_SPEAKER_Y   4

static unsigned grey(int v)
{
#ifdef HAVE_LCD_COLOR
    return LCD_RGBPACK(v, v, v);
#else
    return LCD_BRIGHTNESS(v);
#endif
}

static void page_draw_7g(int page)
{
    /* the ground */
    for (int y = 0; y < LCD_HEIGHT; y++)
    {
        int v = 0;
        if (y < PAGE_GROUND_ROWS)
        {
            const int i = y / 2;
            const int a = page_ground[i];
            const int b = i + 1 < (int)ARRAYLEN(page_ground) ? page_ground[i + 1] : 0;
            v = y & 1 ? (a + b + 1) / 2 : a;
        }
        lcd_set_foreground(grey(v));
        lcd_hline(0, LCD_WIDTH - 1, y);
    }
    classic7g_bar_glyphs();
    const int row = pages.row[page];
    if (page_playing(page))
    {
        lcd_set_foreground(LCD_WHITE);
        line_draw_speaker_at(PAGE_SPEAKER_X, PAGE_SPEAKER_Y);
    }
    char name[MAX_PATH], artists[2 * SM_ARTIST_ROOM + 32];
    text_centred(mix_name(row, name, sizeof(name)),
                 font_of(UI_FONT_HEADER_ARTIST), PAGE_NAME_FOOT,
                 PAGE_NAME_ROOM, LCD_WHITE);
    text_centred(mix_artists(row, artists, sizeof(artists)),
                 font_of(UI_FONT_HEADER_COUNTS), PAGE_ARTISTS_FOOT,
                 PAGE_ARTISTS_ROOM, grey(PAGE_ARTISTS_GREY));
    /* the mosaic: its white frame, and the cells, a dark tile for one
       without a cover */
    lcd_set_foreground(LCD_WHITE);
    lcd_fillrect(MOSAIC_X, MOSAIC_Y, MOSAIC_SIDE, MOSAIC_SIDE);
    mosaic_cells(page, MOSAIC_X + MOSAIC_FRAME, MOSAIC_Y + MOSAIC_FRAME,
                 grey(51));
    dots_draw(page, PAGE_DOT_Y, LCD_BLACK, LCD_WHITE, grey(89));
}
#endif /* SM_PAGE_7G */

/* The other themes' page, under the theme's title bar, from the mockups'
   (smart-mix-s4b, Classic (5G)'s variant A, Modern's, the iPod photo's):
   the name in the list's font, the foot of its capitals PAGE_NAME_DROP
   rows under the bar, in Classic (5G) in the title bar instead; the
   artists in the second lines' font under it; the mosaic, in a hairline
   in Classic's, Classic (5G)'s and Dieter's, whose lists have lines; the
   dots under it, in the theme's accent, up to the screen's foot */
#ifdef UI_220X176
#define PAGE_NAME_DROP        16
#define PAGE_ARTISTS_DROP     15
/* under the bar, the name in it, Classic (5G)'s of 16 rows: the artists,
   the mosaic and the dots in the middle of the rows under it */
#define PAGE_ARTISTS_TITLED   22
#define PAGE_MOSAIC_DROP      9
#define PAGE_MOSAIC_TITLED    9
#define PAGE_DOTS_DROP        10
#define PAGE_DOTS_FOOT        13
#define PAGE_NAME_MARGIN      14
#define PAGE_ARTISTS_MARGIN   5
#else
#define PAGE_NAME_DROP        22
#define PAGE_ARTISTS_DROP     18
#define PAGE_ARTISTS_TITLED   18
#define PAGE_MOSAIC_DROP      12
#define PAGE_MOSAIC_TITLED    14
#define PAGE_DOTS_DROP        20
#define PAGE_DOTS_FOOT        11
#define PAGE_NAME_MARGIN      30
#define PAGE_ARTISTS_MARGIN   15
#endif
/* the hairline's part of the way from the ground to the text, and an off
   dot's, by look: (173, 170, 173) and (206, 210, 214) on white */
#define PAGE_OUTLINE_PART     85
#define PAGE_DOT_OFF_PART     46

static bool name_in_title(void)
{
#ifdef UI_THEME_HAS_CLASSIC_5G
    return global_settings.ui_theme == UI_THEME_CLASSIC_5G;
#else
    return false;
#endif
}

/* the speaker's and the page's dot's: Classic's and Classic (5G)'s the
   lists' blue, the others' their accent */
static unsigned page_accent(void)
{
    return ui_theme_classic_family() ? line_speaker_colour()
                                     : ui_colour(UI_COLOUR_ACCENT);
}

static bool page_outline(void)
{
    return ui_theme_classic_family()
           || global_settings.ui_theme == UI_THEME_DIETER;
}

/* the title bar's: in Classic (5G) the mix's name, the speaker after it on
   the mix playing, which the theme draws with it (line.c); else Smart
   Mixes, the screen's name */
static void page_title(int page)
{
    char name[MAX_PATH];
    if (pages.count > 0 && name_in_title())
    {
        sb_set_persistent_title(mix_name(pages.row[page], name, sizeof(name)),
                                Icon_NOICON, SCREEN_MAIN);
        sb_set_title_speaker(SCREEN_MAIN, page_playing(page));
    }
    else
        sb_set_persistent_title(str(LANG_SMART_MIXES), Icon_NOICON,
                                SCREEN_MAIN);
}

/* the name in the middle, the speaker after it on the mix playing: the
   name keeps its place unless the speaker would leave the room, then goes
   left, then is shortened. None after a name right to left */
static void name_centred(const char *s, int font, int foot, bool speaker,
                         unsigned ink, unsigned accent)
{
    const int room = LCD_WIDTH - 2 * PAGE_NAME_MARGIN;
    const int after = speaker && !lang_is_rtl() ? line_speaker_after_room(font) : 0;
    char buf[128];
    const char *fitted = line_fit(s, font, room, buf, sizeof(buf));
    if (!fitted)
        return;
    int w, h;
    font_getstringsize((const unsigned char *)fitted, &w, &h, font);
    if (w + after > room)
    {
        fitted = line_fit(s, font, room - after, buf, sizeof(buf));
        if (!fitted)
            return;
        font_getstringsize((const unsigned char *)fitted, &w, &h, font);
    }
    const int x = PAGE_NAME_MARGIN + MIN((room - w) / 2, room - w - after);
    const int y = foot + 1 - font_get(font)->ascent;
    lcd_setfont(font);
    lcd_set_drawmode(DRMODE_FG);
    lcd_set_foreground(ink);
    lcd_putsxy(x, y, (const unsigned char *)fitted);
    lcd_set_drawmode(DRMODE_SOLID);
    if (after)
    {
        lcd_set_foreground(accent);
        line_draw_speaker_after(font, fitted, x, y);
    }
}

static void page_draw(int page, struct viewport *ui)
{
    struct screen *display = &screens[SCREEN_MAIN];
    display->set_viewport(ui);
    display->clear_viewport();
    /* the rest on the screen's rows and columns */
    struct viewport whole;
    memset(&whole, 0, sizeof(whole));
    viewport_set_fullscreen(&whole, SCREEN_MAIN);
    display->set_viewport(&whole);
    const int row = pages.row[page];
    const unsigned ground = ui_colour(UI_COLOUR_GROUND);
    const unsigned ink = ui_colour(UI_COLOUR_TEXT);
    const unsigned accent = page_accent();
    const bool titled = name_in_title();
    char name[MAX_PATH], artists[2 * SM_ARTIST_ROOM + 32];
    int foot = ui->y;
    if (titled)
        foot += PAGE_ARTISTS_TITLED;
    else
    {
        foot += PAGE_NAME_DROP;
        name_centred(mix_name(row, name, sizeof(name)), ui->font, foot,
                     page_playing(page), ink, accent);
        foot += PAGE_ARTISTS_DROP;
    }
    text_centred(mix_artists(row, artists, sizeof(artists)),
                 font_of(UI_FONT_SUBLINE), foot,
                 LCD_WIDTH - 2 * PAGE_ARTISTS_MARGIN, ui_colour(UI_COLOUR_VALUE));
    const int x = (LCD_WIDTH - MOSAIC_SIDE) / 2;
    const int y = foot + (titled ? PAGE_MOSAIC_TITLED : PAGE_MOSAIC_DROP);
    if (page_outline())
    {
        lcd_set_foreground(blend(ground, ink, PAGE_OUTLINE_PART));
        lcd_drawrect(x, y, MOSAIC_SIDE, MOSAIC_SIDE);
    }
    mosaic_cells(page, x + MOSAIC_FRAME, y + MOSAIC_FRAME,
                 ui_colour(UI_COLOUR_COVER_TILE));
    dots_draw(page, MIN(y + MOSAIC_SIDE + PAGE_DOTS_DROP,
                        LCD_HEIGHT - PAGE_DOTS_FOOT),
              ground, accent, blend(ground, ink, PAGE_DOT_OFF_PART));
    display->set_viewport(ui);
}

/* the page whole: Classic's screen, or the theme's drawn again, unshown,
   with the page over it, the two on the display at once */
static void page_show(int page, struct viewport *vp, bool own)
{
#ifdef SM_PAGE_7G
    if (own)
    {
        screens[SCREEN_MAIN].set_viewport(vp);
        page_draw_7g(page);
        lcd_update();
        return;
    }
#else
    (void)own;
#endif
    page_title(page);
    viewportmanager_redraw_unshown();
    page_draw(page, vp);
    lcd_update();
}

/* the battery's and the play icon's state on Classic's own screen,
   which draws its bar itself: -1 for a theme's, which draws its own */
static int bar_state(bool own)
{
#ifdef SM_PAGE_7G
    if (own)
        return classic5g_title_bar_state();
#else
    (void)own;
#endif
    return -1;
}

/* the wheel's click only as it turns a page */
static bool page_click(int action, void *data)
{
    const int *page = data;
    switch (action)
    {
        case ACTION_STD_NEXT:
        case ACTION_STD_NEXTREPEAT:
            return *page < pages.count - 1;
        case ACTION_STD_PREV:
        case ACTION_STD_PREVREPEAT:
            return *page > 0;
        default:
            return true;
    }
}

/* the page drawn: the time its covers took, once they're all there */
static void opening_drawn(int page)
{
    if (opening.done)
        return;
    opening.draws++;
    const int row = pages.row[page];
    const struct mix *m = mix_at(row);
    int covers = 0;
    for (int k = 0; k < m->albums; k++)
    {
        if (!art.ok || art.state[row][k] == CELL_UNREAD)
            return;
        covers += art.state[row][k] == CELL_READ;
    }
    opening.done = true;
    static const char *const file_was[] = {
        [MOSAICS_NONE] = "no file",
        [MOSAICS_STALE] = "their file of another library, covers or "
                          "firmware",
        [MOSAICS_DAMAGED] = "their file damaged",
        [MOSAICS_FOUND] = "its mosaic not in their file",
    };
    const char *how = "none to read", *why = "";
    if (m->albums > 0 && art.kept[row] == KEPT_READ)
        how = "from their file";
    else if (m->albums > 0)
    {
        how = "read one at a time, ";
        why = art.kept[row] == KEPT_BAD ? "its mosaic damaged"
                                        : file_was[art.file];
    }
    health_note("smart mixes opened: the page's %d covers of %d cells drawn "
                "after %ld ms, at its draw %d%s%s, %s%s", covers, m->albums,
                (current_tick - opening.start) * 1000 / HZ, opening.draws,
                opening.turns ? ", pages turned first" : "",
                opening.waited ? ", its rows made first" : "", how, why);
}

/* the pages from *at, there as it ends */
static int page_screen(int *at)
{
    int page = *at;
    bool own = false;
#ifdef SM_PAGE_7G
    own = global_settings.ui_theme == UI_THEME_CLASSIC;
#endif
    struct viewport vp;
    viewportmanager_theme_enable(SCREEN_MAIN, !own, &vp);
    struct viewport *last = screens[SCREEN_MAIN].set_viewport(&vp);
    /* its covers read here, not by the reader's thread, as a plugin's: the
       page's mosaic from their file first, if it's there, for its first
       draw to show it */
    album_header_reader_wait();
    album_header_reader_hold();
    art_take_at(page);
    int ret = SM_STAY;
    bool redraw = true;
    int bar = bar_state(own);
    while (ret == SM_STAY)
    {
        if (redraw || bar_state(own) != bar)
        {
            bar = bar_state(own);
            page_show(page, &vp, own);
            opening_drawn(page);
        }
        redraw = false;
        /* a mosaic or a cover at a time between the buttons, the page's
           first: the page drawn again for its own alone */
        const int read = art.ok ? art_read_one(page) : -1;
        keyclick_set_callback(page_click, &page);
        int action = get_action(CONTEXT_TREE | ALLOW_SOFTLOCK,
                                read >= 0 ? 0 : HZ / 2);
        if (read >= 0 && read == pages.row[page])
            redraw = true;
        if ((get_action_statuscode(NULL) & ACTION_REMOTE)
            && gui_list_skip_track(action))
            continue;
        switch (action)
        {
            case ACTION_STD_NEXT:
            case ACTION_STD_NEXTREPEAT:
                if (page < pages.count - 1)
                {
                    page++;
                    opening.turns++;
                    redraw = true;
                }
                break;
            case ACTION_STD_PREV:
            case ACTION_STD_PREVREPEAT:
                if (page > 0)
                {
                    page--;
                    opening.turns++;
                    redraw = true;
                }
                break;
            case ACTION_STD_OK:
            case ACTION_LIST_PLAYPAUSE:
                if ((get_action_statuscode(NULL) & ACTION_REMOTE)
                    && action == ACTION_LIST_PLAYPAUSE)
                {
                    if (audio_status() & AUDIO_STATUS_PLAY)
                        wps_do_playpause(false);
                    break;
                }
                transition_begin(TRANSITION_FORWARD);
                ret = choose(pages.row[page]);
                if (ret == SM_STAY)
                {
                    transition_cancel();
                    /* the art's room taken by the making: read again, the
                       page's mosaic first */
                    art_take_at(page);
                }
                redraw = true;
                break;
            case ACTION_STD_CONTEXT:
                ret = page_menu(pages.row[page]);
                redraw = true;
                break;
            case ACTION_STD_CANCEL:
                transition_begin(TRANSITION_BACK);
                ret = GO_TO_PREVIOUS;
                break;
            case ACTION_TREE_WPS:
                if (audio_status())
                    ret = GO_TO_WPS;
                break;
            case ACTION_TREE_STOP:
                if (now_playing_available())
                    ret = GO_TO_WPS;
                break;
            case ACTION_STD_MENU:
                ret = GO_TO_ROOT;
                break;
            case ACTION_REDRAW:
                redraw = true;
                break;
            default:
                if (default_event_handler(action) == SYS_USB_CONNECTED)
                    ret = GO_TO_ROOT;
                break;
        }
    }
    album_header_reader_release();
    sb_set_title_speaker(SCREEN_MAIN, false);
    screens[SCREEN_MAIN].set_viewport(last);
    viewportmanager_theme_undo(SCREEN_MAIN, false);
    *at = page;
    return ret;
}

static const char *no_name(int row, void *data, char *buf, size_t size)
{
    (void)row; (void)data; (void)size;
    buf[0] = '\0';
    return buf;
}

/* No page: how to get one, as stock's Genius Mixes says, or, those there
   are hidden, how to get them back, in every theme as a list's own words.
   Forgotten Favourites without the clock is neither, its page waiting for
   it (row_open()) */
static int empty_screen(void)
{
    struct gui_synclist list;
    gui_synclist_init(&list, no_name, NULL, false, 1, NULL);
    gui_synclist_set_title(&list, str(LANG_SMART_MIXES), Icon_NOICON);
    gui_synclist_set_icon_callback(&list, NULL);
    const bool hidden_some = any_row_hidden();
    gui_synclist_set_empty_text(&list, hidden_some ? ID2P(LANG_MIXES_ALL_HIDDEN)
                                                   : ID2P(LANG_MIXES_HOW));
    gui_synclist_set_nb_items(&list, 0);
    int ret = SM_STAY;
    bool redraw = true;
    while (ret == SM_STAY)
    {
        if (redraw)
            gui_synclist_draw(&list);
        redraw = false;
        int action = get_action(CONTEXT_TREE | ALLOW_SOFTLOCK,
                                list_do_action_timeout(&list, HZ / 2));
        const bool remote = get_action_statuscode(NULL) & ACTION_REMOTE;
        if (gui_synclist_do_button(&list, &action))
            continue;
        switch (action)
        {
            case ACTION_STD_CONTEXT:
                if (hidden_some)
                {
                    ret = page_menu(-1);
                    redraw = true;
                }
                break;
            case ACTION_STD_CANCEL:
                transition_begin(TRANSITION_BACK);
                ret = GO_TO_PREVIOUS;
                break;
            case ACTION_TREE_WPS:
                if (audio_status() || remote)
                    ret = GO_TO_WPS;
                break;
            case ACTION_TREE_STOP:
                if (now_playing_available())
                    ret = GO_TO_WPS;
                break;
            case ACTION_STD_MENU:
                ret = GO_TO_ROOT;
                break;
            default:
                if (default_event_handler(action) == SYS_USB_CONNECTED)
                    ret = GO_TO_ROOT;
                break;
        }
    }
    return ret;
}

int smart_mix_screen(void)
{
    if (!tagcache_is_usable() || !tagtree_ready())
        return GO_TO_PREVIOUS;
    const bool was_wide = menu_wide();
    if (!was_wide)
        menu_set_wide(true);
    push_current_activity(ACTIVITY_DATABASEBROWSER);
    if (!opening.done)
    {
        opening.start = current_tick;
        opening.draws = opening.turns = 0;
    }
    const bool waited = make_rows();
    opening.waited = waited;
    /* the mixes hidden as the file has them now */
    hidden_load(true);
    int row = MIN(last_row, mix_count() - 1);
    if (open_at_playing)
    {
        const int playing = playing_row();
        if (playing >= 0)
            row = playing;
    }
    open_at_playing = false;
    row = MAX(row, 0);
    if (!waited && !transition_pending())
        transition_begin(TRANSITION_FORWARD);
    int ret = SM_AGAIN;
    while (ret == SM_AGAIN)
    {
        /* after a Hide the next takes its place, or the one before it;
           after a Restore the one shown stays */
        pages_make();
        if (pages.count > 0)
        {
            int page = page_at(row);
            ret = page_screen(&page);
            row = pages.row[page];
        }
        else
            ret = empty_screen();
    }
    last_row = row;
    if (!opening.done && opening.draws > 0)
    {
        opening.done = true;
        health_note("smart mixes opened: left after %ld ms and %d draws, "
                    "before the page's covers were all there",
                    (current_tick - opening.start) * 1000 / HZ, opening.draws);
    }
    pop_current_activity_without_refresh();
    if (!was_wide)
        menu_set_wide(false);
    return ret;
}
