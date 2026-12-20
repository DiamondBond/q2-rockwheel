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
#ifndef _HISTORY_CACHE_H_
#define _HISTORY_CACHE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include "listening_history.h"

/* The files of HISTORY_DIR beside the plays (plan: ipod-data research/
   year-stats/report.md, section 5). Little-endian; times are local seconds
   since 2000-01-01 (0: unknown); a string is a byte offset into its pool,
   whose first byte is a 0, so 0 is "". Every file but the plays starts
   with: u32 magic, u16 version, u16 head size, u32 count, u32 crc_32()
   from 0xffffffff of every byte after the head (0 in the append-only
   ones).

   Sources, never rebuilt (Clear Listening History removes them). A later
   format of songs, songs-names, counts, macplays, firstseen or a plays
   file takes a new name. Met with a higher version, or a longer head (a
   rollback), this firmware leaves the file alone, neither interpreted nor
   written, with a note in health.log, and makes no report or snapshot
   (the screen: LANG_HISTORY_NOT_NOW); or, for a plays file, logs nothing
   for its year and leaves it out of the report, with no snapshot.
   Nothing writes lastfm.dat: the RockWheel app imports no Last.fm
   history, and the file is read only if it is there. A later format of it
   would take a new name too (one of a higher version: Last.fm left out).
   cut.dat, without a version (listening_history.c), is of a later format
   if longer, or if its last u32 is set: left alone the same way.
   - songs.dat "RWSG", head 32: count songs, crc; u32 bytes of
     songs-names.dat's pool used, u32 changes (raised as a song's tags
     change), u32 aliases, u32 created (the time songs.dat was begun).
     Then the songs, 40 bytes each, in order of first sight, so a song's
     index never changes:
       u64 id (Finder's dbid, else the path's itunesdb_path_hash()),
       u32 length ms (0 unknown), u16 year, u16 flags (HISTORY_SONG_*),
       u32 title, artist, album, album artist, genre, path (0: not on
       the iPod), in songs-names.dat's pool;
     then the aliases, 16 bytes each, sorted: u64 a path hash the song had
     (moved or removed), u32 index, u32 0; then a u32 a song: the crc of
     the database's genre string its genre was read by (0: Finder's).
     Written whole, under ".new", as it changes.
   - songs-names.dat "RWSN", head 16, then the pool: appended to only,
     each string once; past songs.dat's bytes used is a cut-short append.
   - macplays.dat "RWMP", head 16, rows of 24: u64 dbid, u32 from (the
     sync before), u32 to (this sync), u16 plays the Mac made between
     them, u16 0, u32 the snapshot's number. Appended at each snapshot;
     rows of the number after counts.dat's are of one cut short, made
     again.
   - firstseen.dat "RWFS", head 16, rows of 24: u64 id, u32 seen, u32
     plays (the database's count then, less the iPod's counted plays
     logged: plays made before the history knew the song), u32 added,
     u32 last played. Once a song, as it is first seen.
   - counts.dat "RWCN", head 32: count, crc; u32 snapshot time, u32 its
     number (1 the first). Rows of 16, sorted: u64 dbid, u32 the
     database's count, u32 the counted plays logged then. Written whole at
     each snapshot, after macplays.dat.
   - lastfm.dat "RWLF", head 32: count scrobbles, crc; u32 tracks, u32 the
     pool's bytes, u32 the account (FNV-1a-32 of its name in lower case),
     u32 0. Then a u32 crc_32() of each block: every 256 scrobbles, then
     every 256 tracks, then every 4096 bytes of the pool; the scrobbles, 8
     bytes, by time: u32 local start, u32 track; the tracks, 16 bytes: u32
     artist, title, album (0 none), u32 0, into the pool; the pool, where
     a name is written again rather than pointed to more than 16 KB back
     (so the tracks' names, read in order, read each block once). Nothing
     writes it (above); read, if it is there, as untrusted: a block whose
     crc is wrong is left out, with what names it.

   Caches, made again whenever their stamp (state.dat) says their sources
   changed, and if missing or damaged:
   - songs-index.dat "RWSI", head 32: count ids, crc; u32 hashes, u32
     songs.dat's crc. Ids, 16 bytes each, sorted: u64 id, u32 index, u32 0;
     then the path hashes (each song's path now and its aliases), the same.
   - genres.dat "RWGE", head 32: count strings, crc; u32 values, u32
     members, u32 songs.dat's crc, u32 genre-table.dat's crc. Strings, 12
     bytes, sorted: u32 the raw genre's offset in songs-names.dat, u16
     first member, u8 members, u8 flags (HISTORY_GENRE_*); values, 4 bytes:
     u16 shown genre, u8 how (enum genre_how), u8 0; members: u16 value.
   - ratios.dat "RWRA", version 2, head 48: count songs, crc; u32 artists,
     u32 the whole's ratio x 65536, u32 the logged plays learned from, u32
     the year learned, u32 Last.fm's ratio x 65536, u32 the iPod's own
     scrobbles it was learned from, u32 0, u32 0. Songs, 8 bytes: u32
     index, u16 ratio x 32768, u16 0; artists, 8 bytes, sorted: u32 artist
     key, u16 ratio x 32768, u16 0. The ratio is of the time heard to the
     songs' length, for the plays the history didn't log (report.md 4.3);
     Last.fm's, of its scrobbles, which count at half a song or 4 minutes:
     learned from the logged plays it has too.
   - state.dat "RWST", head HISTORY_STATE_HEAD: count years, crc; then the
     u32s at HISTORY_ST_*; then HISTORY_STATE_ROW bytes a year (u16 year,
     u16 flags, then u32s at HISTORY_SR_*). Written last by a build.
   - year-YYYY.dat "RWYR" and alltime.dat "RWAT": HISTORY_YEAR_HEAD bytes
     of head (HISTORY_YH_*), a directory of 16 bytes a section (u16 type,
     u16 key, u32 entries, u32 offset, u32 size), the head's own pool, then
     the sections: entries, then their strings (offsets from the first
     byte after the entries, a 0 first). The sections' rows and keys are
     below.
   - art-YYYY.dat "RWAR" and art-all.dat: head 64, count 2, crc; u16 big
     side, u16 small side, u32 albums drawn, u32 the stamp, then
     HISTORY_HIGHLIGHTS u32s: the colour of each Highlights page's cover
     (cover_palette.h); then the pictures, rows of RGB565: big x big, the
     year's four top albums' Cover Flow slides two by two, and small x
     small the same. */

#define HISTORY_SONGS_FILE    HISTORY_DIR "/songs.dat"
#define HISTORY_NAMES_FILE    HISTORY_DIR "/songs-names.dat"
#define HISTORY_INDEX_FILE    HISTORY_DIR "/songs-index.dat"
#define HISTORY_MACPLAYS_FILE HISTORY_DIR "/macplays.dat"
#define HISTORY_FIRST_FILE    HISTORY_DIR "/firstseen.dat"
#define HISTORY_COUNTS_FILE   HISTORY_DIR "/counts.dat"
#define HISTORY_GENRES_FILE   HISTORY_DIR "/genres.dat"
#define HISTORY_RATIOS_FILE   HISTORY_DIR "/ratios.dat"
#define HISTORY_STATE_FILE    HISTORY_DIR "/state.dat"
#define HISTORY_ALLTIME_FILE  HISTORY_DIR "/alltime.dat"
#define HISTORY_ART_ALL_FILE  HISTORY_DIR "/art-all.dat"
#define HISTORY_LASTFM_FILE   HISTORY_DIR "/lastfm.dat"
#define HISTORY_GENRE_TABLE   ROCKBOX_DIR "/genre-table.dat"

#define HISTORY_MAGIC(a, b, c, d) \
    ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 \
     | (uint32_t)(d) << 24)

#define HISTORY_SONG_SIZE     40
#define HISTORY_SONG_FINDER   0x0001
#define HISTORY_SONG_ON_IPOD  0x0002
#define HISTORY_SONG_LASTFM   0x0004 /* known by Last.fm alone: its id is
                                        FNV-1a-64 of its names' keys */
#define HISTORY_SONG_ALL_GENRES 0x0008 /* genre holds every value */
#define HISTORY_SONG_NOT_MUSIC 0x0010 /* a podcast or an audiobook */

#define HISTORY_GENRE_NOT_MUSIC 0x01
#define HISTORY_GENRE_NONE      0x02 /* takes the artist's top genre */

/* state.dat */
#define HISTORY_STATE_HEAD    112
#define HISTORY_ST_BUILT      16  /* the time the report was made */
#define HISTORY_ST_CURRENT    20  /* the current year it was made for */
#define HISTORY_ST_SONGS_CRC  24  /* songs.dat's crc and count */
#define HISTORY_ST_SONGS_COUNT 28
#define HISTORY_ST_NAMES_SIZE 32  /* songs-names.dat's */
#define HISTORY_ST_MAC_SIZE   36  /* macplays.dat's size and crc */
#define HISTORY_ST_MAC_CRC    40
#define HISTORY_ST_FIRST_SIZE 44  /* firstseen.dat's */
#define HISTORY_ST_FIRST_CRC  48
#define HISTORY_ST_TABLE_CRC  52  /* genre-table.dat's */
#define HISTORY_ST_DB_ID      56  /* the database's: a crc of its commit id and
                                     strings' sizes, then its entries */
#define HISTORY_ST_DB_ENTRIES 60
#define HISTORY_ST_IDS_SIZE   64  /* itunesdb_ids.dat's */
#define HISTORY_ST_IDS_CRC    68
#define HISTORY_ST_COLOURS    72  /* the covers' colours file's crc */
#define HISTORY_ST_ALLTIME    76  /* alltime.dat's stamp and size */
#define HISTORY_ST_ALLTIME_SIZE 80
#define HISTORY_ST_ART_ALL    84  /* art-all.dat's stamp and size */
#define HISTORY_ST_ART_ALL_SIZE 88
#define HISTORY_ST_RATIOS     92  /* ratios.dat's crc */
#define HISTORY_ST_LASTFM_SIZE 96 /* lastfm.dat's size and head crc */
#define HISTORY_ST_LASTFM_CRC 100
#define HISTORY_ST_LASTFM_OUT 104 /* 1: that lastfm.dat left out, short of
                                     memory: not tried again until it
                                     changes, or the database has lost a
                                     tenth of the entries it had then */
#define HISTORY_ST_LASTFM_OUT_ENTRIES 108
#define HISTORY_STATE_ROW     48
#define HISTORY_SR_PLAYS_SIZE 4   /* plays-YYYY.dat's size and crc */
#define HISTORY_SR_PLAYS_CRC  8
#define HISTORY_SR_STAMP      12  /* the year's stamp: 0, no cache */
#define HISTORY_SR_SIZE       16  /* year-YYYY.dat's size */
#define HISTORY_SR_ART        20  /* art-YYYY.dat's stamp and size */
#define HISTORY_SR_ART_SIZE   24
#define HISTORY_SR_TERMS      28  /* 5 of the stamp's terms, for health.log */
#define HISTORY_SR_FLAG_DATA  0x0001 /* the year has a cache */

/* year-YYYY.dat, alltime.dat */
#define HISTORY_YEAR_VERSION  1
#define HISTORY_YEAR_HEAD     80
#define HISTORY_YH_STAMP      16
#define HISTORY_YH_YEAR       20  /* u16, 0 for All Time */
#define HISTORY_YH_FLAGS      22  /* u16, HISTORY_YF_* */
#define HISTORY_YH_SECONDS    24  /* heard, as logged; Last.fm's plays by
                                     their length and ratio */
#define HISTORY_YH_EST_SECONDS 28 /* the plays not logged: estimated */
#define HISTORY_YH_PLAYS      32  /* counted, as logged, and Last.fm's */
#define HISTORY_YH_SONGS      36
#define HISTORY_YH_ARTISTS    40
#define HISTORY_YH_NEW_ARTISTS 44 /* All Time: the years */
#define HISTORY_YH_PREV_SECONDS 48 /* the year before's, both kinds */
#define HISTORY_YH_FIRST      52  /* the first play's time, dated */
#define HISTORY_YH_LAST       56  /* and the last's */
#define HISTORY_YH_TOP_GENRE  60  /* in the head's pool */
#define HISTORY_YH_TOP_ARTIST 64
#define HISTORY_YH_FIRST_DECADE 68 /* All Time: section 4/5's first */
#define HISTORY_YH_EST_PLAYS  72  /* plays not logged, estimated */
#define HISTORY_YF_DATED      0x01
#define HISTORY_YF_ESTIMATED  0x02 /* partly */
#define HISTORY_YF_CURRENT    0x04
#define HISTORY_YF_ALL_ESTIMATED 0x08

/* Sections: type, key, row (bytes), at most. Rows:
   S song (20): u32 songs.dat index, u32 seconds, u16 plays, u16 flags
     (0x01 not on the iPod), u32 title, u32 artist
   A artist (16): u32 name, u32 seconds, u16 plays, u16 years in a year's
     top 10 (so far), u32 cover (a songs.dat index)
   B album (20): u32 name, u32 album artist, u32 seconds, u16 plays, u16 0,
     u32 cover
   C bar (8): u32 seconds, u16 plays, u16 flags (0x01 estimated)
   F family (12): u8 family, u8 0, u16 0, u32 seconds, u32 the year before's
   G genre row (20): u32 name, u32 key (genre_hash() of the shown genre's
     genre_key(), 0 for a family's row and Other), u32 seconds, u32 the
     year before's, u8 family (0xff: Other), u8 kind (0 a genre, 1 a
     family's small genres, 2 Other), u16 flags (0x01: a family row
     whose family's own word is a row of its own: "Other Rock")
   H highlight (24): u8 kind (HISTORY_HL_*), u8 0, u16 0, u32 cover, u32
     value1, u32 value2, u32 text1, u32 text2
   Y year (16): u16 year, u16 flags, u32 seconds (both kinds), u32 plays
     (both), u32 top artist
   M milestone (16): u8 kind (HISTORY_MS_*), u8 0, u16 0, u32 time, u32
     song, u32 value
   Seconds and plays are of both kinds, logged and estimated, but in bars,
   where only plays dated by the log count. */
#define HISTORY_SEC_SONGS     1   /* 0: Top Songs, S, 100 */
#define HISTORY_SEC_ARTISTS   2   /* 0: Top Artists, A, 100 */
#define HISTORY_SEC_ALBUMS    3   /* 0: Top Albums, B, 100; 300+r: row r's 10 */
#define HISTORY_SEC_BARS      4   /* C: 1 months, 2 hours (0-23), 3 weekdays
                                     (0 Sunday), 4 days of the year (not in
                                     All Time), 5 decades of release (All
                                     Time, from HISTORY_YH_FIRST_DECADE) */
#define HISTORY_SEC_SONG_LIST 5   /* S: 100+m month m's On Repeat (25),
                                     200+h hour h's (10), 300+r row r's
                                     (25), 1000+m small genre m's (10), 500
                                     Favourites (50), 501 Discoveries (100),
                                     510 On Repeat (50) and 511 Forgotten
                                     Favourites (50) in All Time, 600+d
                                     decade d's (50, All Time) */
#define HISTORY_SEC_ARTIST_LIST 6 /* A: 300+r row r's (25), 1000+m small genre
                                     m's (10), 700 new artists (200) */
#define HISTORY_SEC_GENRES    7   /* 0: G, the Genres rows; 1: F families */
#define HISTORY_SEC_GENRE_ROWS 8  /* r: G, the genres of family row r */
#define HISTORY_SEC_HIGHLIGHTS 9  /* 0: H, 8 */
#define HISTORY_SEC_YEARS     10  /* 0: Y, All Time */
#define HISTORY_SEC_GENRE_YEARS 11 /* 0: u32 name, u32 key, u16 first year,
                                     u16 n, n x u32 seconds: each genre that
                                     is a row of a year or All Time */
#define HISTORY_SEC_ARTIST_YEARS 12 /* 0: u32 name, u16 first year, u16 n,
                                     n x u32 seconds: each artist of a
                                     year's Top Artists */
#define HISTORY_SEC_MILESTONES 13 /* 0: M, 50, All Time */

#define HISTORY_HL_YEAR       0   /* value1 minutes, value2 plays */
#define HISTORY_HL_SONG       1   /* value1 plays, value2 seconds */
#define HISTORY_HL_ARTIST     2   /* value1 seconds, value2 plays */
#define HISTORY_HL_ALBUM      3   /* value1 seconds, value2 plays */
#define HISTORY_HL_GENRE      4   /* value1 its share, value2 its family's,
                                     in 1/1000; text2 the family's word */
#define HISTORY_HL_DISCOVERY  5   /* value1 plays, value2 seconds */
#define HISTORY_HL_WHEN       6   /* value1 the hour, value2 the weekday */
#define HISTORY_HL_COMEBACK   7   /* value1 seconds, value2 the year last
                                     heard before */
#define HISTORY_HL_MILESTONE  8   /* value1 its kind, value2 its value */
#define HISTORY_HIGHLIGHTS    8

#define HISTORY_MS_FIRST      0   /* the first play logged */
#define HISTORY_MS_PLAYS      1   /* kinds 1-4: the 100th, 250th, 500th and
                                     1000th counted play */
#define HISTORY_MS_MINUTES    5   /* kinds 5-7: 10,000, 50,000 and 100,000
                                     minutes heard */

#define HISTORY_ART_HEAD      64
#define HISTORY_ART_SMALL     36

/* Readers, for the screens: none of these takes memory or yields but in
   its reads. */

/* the time the report was made (local seconds since 2000), 0 for never */
uint32_t history_report_built(void);
/* the years with a cache, oldest first, as the last build made them: how
   many, at most max in years */
int history_report_years(uint16_t *years, int max);

/* A cache (year, 0 for All Time) as the report has it: read through once,
   its crc and its stamp checked against state.dat's, through a small
   buffer on the stack. False, and the file removed so the next request
   makes it again, if it is damaged or of another build. */
bool history_cache_check(int year);
/* its head's bytes, HISTORY_YEAR_HEAD of them: false if none */
bool history_cache_head(int year, uint8_t *head);
/* a string of the head's pool, into buf */
bool history_cache_head_string(int year, uint32_t offset, char *buf,
                               size_t size);
/* a section into buf, its entries then its strings: the size, with its
   entries' count in *entries, or -1 if there is none or it doesn't fit */
ssize_t history_cache_section(int year, int type, int key, void *buf,
                              size_t size, uint32_t *entries);
/* a song of songs.dat: its id, length, year and flags, and its title,
   artist, album and path into the four buffers of size bytes */
struct history_song
{
    uint64_t id;
    uint32_t length;
    uint16_t year, flags;
};
bool history_song_get(uint32_t index, struct history_song *song,
                      char *title, char *artist, char *album, char *path,
                      size_t size);
/* the art of a year (0 for All Time): its pictures into big (side*side
   pixels) and small, and the Highlights pages' colours; false if none */
bool history_art_get(int year, uint16_t *big, uint16_t *small,
                     uint32_t *colours);

#endif /* _HISTORY_CACHE_H_ */
