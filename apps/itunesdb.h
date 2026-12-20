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
#ifndef _ITUNESDB_H_
#define _ITUNESDB_H_

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include "config.h"

/* the database Finder writes when it syncs the iPod */
#define ITUNESDB_DIR  "/iPod_Control/iTunes"
#define ITUNESDB_FILE ITUNESDB_DIR "/iTunesDB"

/* true when Finder has synced since the last import */
bool itunesdb_changed(void);
/* The pass of the import after a sync is to be made over the iTunesDB that is
   there, though it hasn't changed: one was cut short, or the last was an
   older firmware's, which left the dates of the songs Finder wrote again to
   the scan (itunesdb_import()). Once: the pass notes itself. */
bool itunesdb_pass_due(void);
bool itunesdb_exists(void);
/* iTunesDB's size and time, which each sync changes */
bool itunesdb_stamp(uint32_t *size, uint32_t *mtime);
/* those of the iTunesDB the last import was made from, as itunesdb.dat of any
   version has them, or during a rebuild the one set aside: false without one */
bool itunesdb_imported_stamp(uint32_t *size, uint32_t *mtime);
/* the name given to the iPod in Finder, or else "iPod" */
const char *itunesdb_device_name(void);
/* read again now, as Updating Library ends, while the disk spins */
void itunesdb_device_name_refresh(void);
/* when Finder last wrote the database */
struct tm;
bool itunesdb_sync_date(struct tm *tm);
/* Finder's folder of the music, and a path in it */
#define ITUNESDB_MUSIC_DIR "/iPod_Control/Music"
bool itunesdb_synced_path(const char *path);

/* Brings the ratings and play counts in line with what
   itunesdb_import_tracks() read after the sync. Runs on the tagcache thread
   once the database has been updated from the files. room(), if not NULL,
   as for itunesdb_import_tracks(). */
void itunesdb_import(bool (*room)(void));
/* What the last itunesdb_import() did, and its parts' ticks, for Updating
   Play Counts' line in health.log (tagcache.c); -1 for a part not made */
enum {
    ITUNESDB_IMPORT_NONE,        /* the pending file or its dates not read */
    ITUNESDB_IMPORT_NOTHING_NEW, /* nothing new: the state stamped, no pass */
    ITUNESDB_IMPORT_PASS,        /* the pass over the database */
};
enum {
    ITUNESDB_OFFERS_KEPT,    /* none looked at: the counts kept */
    ITUNESDB_OFFERS_READ,    /* the file's, of the last connection */
    ITUNESDB_OFFERS_NONE,    /* none to count from */
    ITUNESDB_OFFERS_MADE,    /* made in a walk of the names' table */
    ITUNESDB_OFFERS_EVERY,   /* made in a pass over every entry */
    ITUNESDB_OFFERS_UNKNOWN, /* not known: the pass put off, or made
                                without them after a boot's wait or
                                with the disk full */
};
struct itunesdb_import_parts {
    long ticks;
    int kind;                  /* ITUNESDB_IMPORT_... */
    bool stamped;              /* nothing new: the stamp written */
    int offers;                /* ITUNESDB_OFFERS_... */
    long offers_ticks, pass_ticks, state_ticks;
    long looked, set, removed; /* the pass's entries */
};
void itunesdb_import_parts(struct itunesdb_import_parts *parts);
void itunesdb_forget_state(void);
/* The database committed anew with deleted entries left out and none added,
   from commit id from to to: an import that went through all of it before
   still has, and the next one with nothing new needn't go through it again */
void itunesdb_imported_recommitted(int32_t from, int32_t to);
/* At boot, before anything reads them: the files of ours that can't be made
   again (file_write.h, FW_KEEP) as a cut left them, put right: the import's
   counts and plays, the marks, notes, ids and moved list, On-The-Go, and the
   playlists in the catalogue's folder (lp_files_boot()). */
void itunesdb_files_boot(void);
/* A database of another format is built again: its state kept as this for the
   import after, which counts its unsynced plays from it */
#define ITUNESDB_OLD_STATE ROCKBOX_DIR "/itunesdb_old.dat"
void itunesdb_state_aside(void);

/* Writes iPod_Control/iTunes/Play Counts, for Finder to take what was played
   and rated on the iPod into the library: the plays it hasn't had and the
   ratings, in iTunesDB's order */
void itunesdb_write_playcounts(void);

/* The first lines of each playlist file the import writes, by which it knows
   its own: written so again from the iPod's own changes to them */
#define ITUNESDB_PLAYLIST_HEAD "#EXTM3U\n"
#define ITUNESDB_PLAYLIST_MARK "# From the iPod's library, written again after each sync"
/* and after them, the column the Mac shows it by, as iTunesDB numbers them,
   if not its own order: the songs stay in iTunesDB's order, the column
   places those a live smart one gains on the iPod (lp_merge()) */
#define ITUNESDB_PLAYLIST_SORT "# Sorted by "
#define ITUNESDB_SORT_MANUAL   1
#define ITUNESDB_SORT_TITLE    3
#define ITUNESDB_SORT_ALBUM    4
#define ITUNESDB_SORT_ARTIST   5
#define ITUNESDB_SORT_GENRE    7
#define ITUNESDB_SORT_COMPOSER 18
/* one of the import's, by its second line */
bool itunesdb_own_playlist(const char *file);
/* a folder holding, in it or in one in it, a file that isn't a playlist (a
   song, a picture), dot files and bookmarks aside, or a folder too deep, or
   with too long a path, to look into: never the import's */
bool itunesdb_holds_foreign(const char *folder);
/* The playlists the last import wrote and the folders it made, a line each:
   "<hash> <size> <time> <file>", and "dir <folder>"; after a smart
   playlist's, "smart <file>"; and first "version <n>" (neither before
   1.4.1), then the iTunesDB it was written from, "itunesdb <size> <time>"
   as itunesdb_stamp() has them (not before 2.1.0). A playlist kept from an
   older list has "<hash> <size> <file>", and 1.4.0's lines were "<file>". */
#define ITUNESDB_PLAYLISTS_LIST ROCKBOX_DIR "/itunesdb_playlists.txt"
#define ITUNESDB_PLAYLISTS_STAMP "itunesdb "
/* Songs a sync wrote again under another path, as their dbid has it, by
   their old path's hash, sorted by it: for the import, and for the playlists
   made on the iPod, which keep them, at Updating Library, which then removes
   the list once the import is done */
#define ITUNESDB_MOVED_LIST ROCKBOX_DIR "/itunesdb_moved.dat"
struct itunesdb_moved {
    uint64_t old_hash;
    char path[56];      /* "/iPod_Control/Music/F07/CWZV.m4a" and the like */
};
/* the path now of a song moved from the path of old_hash */
bool itunesdb_moved_to(uint64_t old_hash, char *path, size_t size);
/* The same lookups, many of them, as a playlist's cleaning makes, through
   the caller's room, from begin to end: the list read into it whole if it
   fits, else its hashes alone, each path then read as it's found from the
   list kept open, else each lookup itunesdb_moved_to()'s own from the disk,
   as also where begin couldn't open it for another reason than its
   absence. Each answer is itunesdb_moved_to()'s, probe for probe: read
   into memory, of the list as begin found it, so that an old path there
   twice, or a list an import cut short left unsorted, gives the same; from
   the disk, of the list as that lookup finds it. None if begin found no
   list, or one of no entry. Only an import writes the list, and none runs
   beside Updating Library's playlists; a playlist opened while one goes on
   behind the menus is cleaned by the list as begin read it, or as each
   lookup from the disk finds it. Nothing is allocated. */
struct itunesdb_moved_run {
    const struct itunesdb_moved *list; /* the whole list, or NULL */
    const uint64_t *hashes;            /* or its hashes alone, or NULL */
    int count;                         /* of either */
    int fd;                            /* the list, for the hashes' paths */
    bool none;                         /* begin found no list */
};
void itunesdb_moved_begin(struct itunesdb_moved_run *run, void *room,
                          size_t size);
bool itunesdb_moved_find(struct itunesdb_moved_run *run, uint64_t old_hash,
                         char *path, size_t size);
void itunesdb_moved_end(struct itunesdb_moved_run *run);
/* The dbid and path hash of each song of the last sync, sorted by dbid,
   after a head of the magic and their count: kept for the moved list, and
   read by iAP2 for its keys (firmware/usbstack/iap2/library.c) */
#define ITUNESDB_IDS_FILE  ROCKBOX_DIR "/itunesdb_ids.dat"
#define ITUNESDB_IDS_MAGIC 0x49445331  /* "IDS1" */
struct itunesdb_id_pair {   /* as the file has them */
    uint64_t dbid;
    uint64_t hash;          /* itunesdb_path_hash() of its path */
};

/* the hash that a database entry and an iTunesDB track are matched by */
uint64_t itunesdb_path_hash(const char *path);
/* and of name in the folder dir, as of "<dir>/<name>", without making it */
uint64_t itunesdb_path_hash_in(const char *dir, const char *name);
/* the same from itunesdb_path_hash_in(dir, ""), for each name of a folder */
uint64_t itunesdb_path_hash_name(uint64_t dir_hash, const char *name);

/* What iTunesDB says a track does differently, as the stock firmware
   plays it */
#define ITUNESDB_REMEMBERS_PLACE 0x01 /* podcasts, audiobooks */
#define ITUNESDB_AUDIOBOOK       0x02 /* plays at the audiobook speed */
#define ITUNESDB_SKIP_SHUFFLE    0x04 /* not in Shuffle Songs */
#define ITUNESDB_PODCAST         0x08
/* iTunes' "part of a compilation" (mhit+30): Music > Compilations lists it,
   and Artists leaves it out */
#define ITUNESDB_COMPILATION     0x80
/* Of a podcast or an audiobook, in the flags' file alone, not in the counts'
   (itunesdb.dat). The Mac's mark at the last import, "not played"; the mark
   as it is now, the Mac's until an episode ends or is marked on the iPod,
   and the Mac's again when the Mac changes its own; and the Mac's place is
   another than at the import before, for the import's pass to take */
#define ITUNESDB_MAC_UNPLAYED    0x10
#define ITUNESDB_UNPLAYED        0x20
#define ITUNESDB_PLACE_FROM_MAC  0x40
/* Of a compilation's track, in the flags' file alone: its album artist
   given (mhod 22), so that its album is of that album artist rather than
   one of its name (album_years.c) */
#define ITUNESDB_ALBUMARTIST     0x100

/* Notes what playback needs from iTunesDB: the tracks with flags and where
   each cover is. Until then no track has flags and the covers come from the
   files. At boot after a sync (synced), it also writes Finder's playlists
   as .m3u8 files and keeps the tracks' counts for itunesdb_import(), so
   that iTunesDB is read only once. Returns the number of tracks read; done
   and total, which may be NULL, say how far it is meanwhile.
   room(), if not NULL, is called on that thread when the import finds no
   memory for what it reads, to give some back, never while it holds a
   search of the database; false once it has none to give. */
int itunesdb_import_tracks(bool synced, bool (*room)(void),
                           volatile int *done, volatile int *total);
/* Whether the last import was a sync's that found no memory for the index
   of Finder's covers though given all there was: the index left due, for an
   import without the sync's tables for its scan to make */
bool itunesdb_covers_short(void);
/* Of the last itunesdb_import_tracks(): NULL when it read a sync's iTunesDB
   whole, and it lists by path the songs the last import that went through
   had, each with the tags it had as far as the tracks' digests see them
   (itunesdb_tags.dat); else why not, for health.log. Plays, ratings and
   dates aren't compared: itunesdb_import() takes them in. */
const char *itunesdb_songs_changed(void);
/* and a sum of its songs' paths' hashes, which the database's fingerprint
   keeps: false, the sum 0, for a reading not whole or not of a sync */
bool itunesdb_songs_sum(uint64_t *sum);

/* Reads what itunesdb_import_tracks() noted into memory, at boot before
   music plays. False when that was noted from another iTunesDB, or by a
   firmware before this: the counts are then still to be kept, as they hold
   plays Finder hasn't had, but the tracks are to be imported again. */
bool itunesdb_load_tracks(void);

/* The playlists the last import wrote, listed by a firmware before this,
   which noted less of them (the smart ones' marks), or not listed at all, the
   list lost with files of the import's left: true when they're to be made
   again at boot under Updating Library, from the iTunesDB the last import
   took in, until a list of this version is written; but not over an
   iTunesDB whose playlists couldn't be read, or whose songs found no memory
   through a boot's tries. A file the list has as iTunesDB has it stays,
   though the iPod may have written it since, as a live smart one; those that
   move, as into a folder of their own, are written. */
bool itunesdb_playlists_due(void);
/* room() as for itunesdb_import_tracks(), asked at its last try */
void itunesdb_import_playlists(bool (*room)(void), volatile int *done,
                               volatile int *total);

/* What iTunesDB says of a file Finder added since the last import, or of one
   whose tags changed there (itunesdb_has_record()), by its path's hash
   (itunesdb_path_hash()), as its tags would, its play count and rating, and
   its dates of release and when it was added, as tag_date and tag_dateadded
   have them: false when it doesn't know the file.
   Kept from itunesdb_import_tracks() until itunesdb_forget_metadata(), for
   the scan. */
struct mp3entry;
struct tagcache_runtime;
bool itunesdb_get_metadata(uint64_t hash, struct mp3entry *id3,
                           struct tagcache_runtime *rt, long *date,
                           long *added);
void itunesdb_forget_metadata(void);
/* There is a record of the file of this path hash: of a track new to the last
   import, or whose tags in iTunesDB changed since or aren't known as the
   database has them. A file the database has, the same on the disk, the scan
   compares with it, and adds again with the record's tags if they differ,
   its counts and rating the entry's, not the record's. */
bool itunesdb_has_record(uint64_t hash);
/* The Finder song at path, which the database had, added again from its
   file's tags as the file changed, and iTunesDB has no record of it: its
   tags then compared with iTunesDB's at a later import */
void itunesdb_tags_forget(const char *path);
/* The file of this path hash surely not listed in iTunesDB, as the import
   just before read all of it: false for one it lists, or where it can't
   tell. Read from the disk, for the scan (tagcache.c). */
bool itunesdb_not_listed(uint64_t hash);
/* This import's digests not to go in: a commit couldn't delete the strings
   of the songs it added again, which a name of another case would take, and
   the tracks the last import's digests tell changed are compared again */
void itunesdb_tags_hold(void);
/* Whether the Finder song of this path hash is the one the last sync had
   there, by iTunesDB's dbid: 1 the same, 0 another, the last sync's having
   gone or moved, -1 not known, as for a path new to this sync or without the
   last sync's ids.
   Kept from itunesdb_import_tracks() until itunesdb_forget_metadata(). */
int itunesdb_same_song(uint64_t hash);

/* the flags of the file at path, or with this itunesdb_path_hash() */
unsigned itunesdb_track_flags(const char *path);
unsigned itunesdb_hash_flags(uint64_t hash);
/* Some track neither a podcast nor an audiobook has one of flags, by those
   in memory: false while there are none, as itunesdb_track_flags() then
   gives none. Read from memory, without a path's hash */
bool itunesdb_music_flagged(unsigned flags);

/* The mark of the podcast or audiobook at path, not played or played, as a
   listener or an episode's end makes it: in memory, and in the flags' file
   once the disk is next idle (itunesdb_save_flags()). False for a file
   without flags, as one outside Finder's folder */
bool itunesdb_set_unplayed(const char *path, bool unplayed);
/* the marks changed since the flags' file was written, written: as the disk
   is idle, at shutdown and before USB. Nothing is allocated */
void itunesdb_save_flags(void);
/* and at USB and shutdown, after a save that is under way */
void itunesdb_flush_flags(void);

/* The notes of the track at path as UTF-8 into buf, without an end: their
   length, 0 for none. A podcast's or an audiobook's description in
   iTunesDB, or else its subtitle; a song's Comments. buf is also the room
   the file's index is searched in, a few hundred bytes at least. Reads the
   disk, three reads: for when the view opens. */
int itunesdb_read_notes(const char *path, char *buf, size_t size);
/* The most a text has there, in bytes: a longer one was cut between
   characters, and so is within 3 bytes of it */
#define ITUNESDB_NOTES_MAX 8192
/* and they are noted from this iTunesDB, or there is none */
bool itunesdb_notes_ready(void);

/* the flags are noted by this firmware, or there is no iTunesDB */
bool itunesdb_flags_ready(void);
/* Sound Check's gains are noted from this iTunesDB, or there is none */
bool itunesdb_gains_ready(void);
/* and the Sort fields of its tracks (tagcache.h), which the database sorts
   by */
bool itunesdb_sort_ready(void);

/* Puts the gain Finder worked out for this file into its entry, for Sound
   Check to use over any ReplayGain tags it has. Reads the disk: for when a
   track loads. */
void itunesdb_set_track_gain(struct mp3entry *id3);

/* true when the file at path is to play from where it was left: a podcast
   or an audiobook, or any file with Rockbox's automatic resume on */
bool itunesdb_resumes(const char *path);

/* whether the last import kept the covers' index and slides as they were,
   and the database */
bool itunesdb_import_kept_art(void);
/* Cover Flow's album list, which Updating Library checks is of the database */
#define ITUNESDB_ALBUM_INDEX PLUGIN_DEMOS_DATA_DIR "/pictureflow/pictureflow_album.idx"
/* Its header, as pictureflow.c writes it and both it and root_menu.c check
   it: this magic, the database's commit id, its entries and the size of its
   albums' file. U: with that size; V: made again for the first tracks, which a
   list made by searches lacks, so that each cover was a search of every track:
   one made at boot before the database was in memory had none; W: one entry
   for each album of each artist, a list of the pass before made again once,
   at the next update's album list or Cover Flow; X: the same made by
   searches, where a list of W had each name's first album artist alone, and
   never an album left out for want of room. */
#define ITUNESDB_ALBUM_INDEX_MAGIC "PFIX"
/* A list is stamped as music alone when it is made with the tracks' kinds
   known (the database in memory: MUSIC_ONLY, kind_if_known being
   tagcache_kind_if_known(), the plugin's through its API), and its stamp has
   the entries' complement then (ENTRIES). A list whose stamp differs from
   that of one made now, by MUSIC_ONLY now, is made again. */
#define ITUNESDB_ALBUM_INDEX_MUSIC_ONLY(kind_if_known) ((kind_if_known)(0) >= 0)
#define ITUNESDB_ALBUM_INDEX_ENTRIES(entries, music_alone) \
    ((music_alone) ? ~(entries) : (entries))

/* the covers Finder makes for the stock firmware are RGB565 frames */
#if defined(HAVE_ALBUMART) && (LCD_DEPTH == 16) && (LCD_PIXELFORMAT == RGB565)
#define ITUNESDB_HAVE_ART

/* the parameter of Cover Flow's plugin for making its album list and leaving,
   at the end of an import */
#define ITUNESDB_ALBUM_LIST "--album-list"
/* and for opening it again at the album playing, from Now Playing's Menu, as
   it was left for Now Playing: its tracks, at the one playing, if it was left
   from them; the music as it is, not paused by Pause in Cover Flow, as
   going back changes nothing of it */
#define ITUNESDB_COVER_FLOW_BACK "--back"
/* and for opening it as with none, from a list beside the pane in a theme
   whose Cover Flow opens there with the doors (UI_METRIC_COVERFLOW_STOCK):
   over the screen left, kept (plugin_load_slide_off()), which it opens with
   them (transition_open()) */
#define ITUNESDB_COVER_FLOW_SLIDE "--slide"

struct bitmap;

/* where a track's cover is */
struct itunesdb_art {
    char path[64];      /* its ithmb file */
    uint32_t offset;
    int width, height;  /* of the frame */
    int slide;          /* its album's slide for Cover Flow, 0 for none */
    uint32_t colour;    /* its album's colour: see cover_palette.h */
    int reason;         /* none found: why the picture there isn't shown
                           (enum itunesdb_cover_reason), 0 for no picture */
};

/* Why a song with a picture has no cover: one the core's decoder can't read,
   known as Updating Library prepared it */
enum itunesdb_cover_reason {
    ITUNESDB_COVER_SHOWN = 0,   /* or no picture */
    ITUNESDB_COVER_PNG,         /* a PNG, in the song or as its folder's image */
    ITUNESDB_COVER_PROGRESSIVE, /* a progressive JPEG */
    ITUNESDB_COVER_UNREADABLE,  /* another kind, damaged, or one that crashed
                                   or hung the decoder */
};

/* Cover Flow's slides, one an album, made after an import: covers this
   many pixels a side at most, as Cover Flow's stock pose shows the one in the
   middle, a pixel each: 128 on a screen 320 wide, the size of the classic's
   frames that stock shows so (Finder's 1055), and 88 on the iPod photo's.
   They were 136 and 99 before (SLIDE_MAGIC in itunesdb.c) */
#define ITUNESDB_SLIDE_SIZE (LCD_WIDTH * 2 / 5)
/* what itunesdb_load_slide() needs in its buffer beyond the slide: the rest
   of its slot, which it reads whole (its header of 16 bytes and the slide, in
   whole sectors of 2048), and the way to an address storage can take, as
   STORAGE_PAD() (system.h) has it: a cache line less a byte, 31 bytes on the
   classic and 15 on the PortalPlayers, none in the simulator */
#define ITUNESDB_SLIDE_PIXEL_BYTES (ITUNESDB_SLIDE_SIZE * ITUNESDB_SLIDE_SIZE * 2)
#define ITUNESDB_SLIDE_ROOM STORAGE_PAD((16 + ITUNESDB_SLIDE_PIXEL_BYTES + 2047) \
                                        / 2048 * 2048 - ITUNESDB_SLIDE_PIXEL_BYTES)

/* the side of the larger picture, Finder's large frame's (the Video's 1024,
   the photo's 1013) and the one Updating Library makes: as the menus' pane
   shows a song's sharp cover (not on the iPod photo), and as the slideshow
   shows an album's picture (menu_slideshow.c) */
#define ITUNESDB_LARGE_SIDE LCD_HEIGHT
#ifdef IPOD_6G
/* The iPod classic's large frame, Finder's 1060, is 320x320: the pane shows
   it at 240, reduced as it is loaded (itunesdb.c, large_reduced()), and
   Cover Flow's slides are made of it halved (slide_large_format()) */
#define ITUNESDB_LARGE_REDUCED
#endif

/* the cover Finder made for the file at path: none, as if Finder had made
   none, for a song of an album whose frames were all noise (cover_noise.h),
   until Finder writes them again */
bool itunesdb_find_art(const char *path, struct itunesdb_art *art);

/* Finder's larger frame of that cover, if it wrote one (a format the iPod's
   description must list): the picture, width by height, starts x pixels
   into row y of a frame pitch pixels a row. find() reads its record from
   the disk; load() the picture's rows into pixels, through the covers' own
   room; the bytes, or -1. */
struct itunesdb_large_art {
    char path[64];      /* its ithmb file */
    uint32_t offset;
    int pitch, x, y, width, height;
    bool turned;        /* stored a quarter turn anticlockwise, as Finder
                           stores the iPod photo's format 1013: load() turns
                           it upright (square only) */
#ifdef ITUNESDB_LARGE_REDUCED
    bool reduced;       /* stored at four thirds of width by height, as the
                           classic's 1060: load() reduces it */
#endif
};
bool itunesdb_find_large_art(const char *path, struct itunesdb_large_art *art);
/* That frame of the cover at art, whichever's it is, Finder's or one made on
   Updating Library (ITUNESDB_LARGE_SIDE a side at most, its shape as art's
   frame's): find() reads its record from the disk, has() tells without the
   disk if there may be one */
bool itunesdb_find_large_of(const char *path, const struct itunesdb_art *art,
                            struct itunesdb_large_art *large);
bool itunesdb_has_large_of(const char *path, const struct itunesdb_art *art);
/* the songs with a cover of the computer's, by the index in memory */
uint32_t itunesdb_art_count(void);
/* the artwork was put back in place, or is about to move: its index is
   made at the next boot's import, unless one is before, which keeps its
   slides where they are of the same covers */
void itunesdb_art_due(void);
/* the artwork set aside is back in place: the index's slides made of it
   are of the frames there, and are kept for them */
void itunesdb_art_back(void);
/* Rebuild Synced Covers is about to set the artwork aside: the import after
   it records the old cover each song shows, by the links iTunesDB has now,
   which a sync may change. Kept as it is for the same artwork put back. */
void itunesdb_old_covers_begin(void);
/* an index of the covers of this version is on the disk */
bool itunesdb_art_indexed(void);
/* Rebuild Synced Covers' ArtworkDB (synced_covers.h): art_empty_write()
   writes one that lists no image, in Apple's shape, in the Artwork folder;
   art_none() says that one there lists none, or that there is none, false
   for one not read whole or of another shape; art_none_remove() removes one
   that lists none, and what a cut left of its writing: false if one stays */
bool itunesdb_art_empty_write(void);
bool itunesdb_art_none(void);
bool itunesdb_art_none_remove(void);
/* false if the cover index on the disk has no file of them made for it, as
   one an older firmware wrote: the import makes it, once */
bool itunesdb_large_art_ready(void);
/* the cover index on the disk is of artwork that is gone: the import, which
   removes it */
bool itunesdb_art_orphaned(void);
int itunesdb_load_large_art(const struct itunesdb_large_art *art,
                            void *pixels);
/* rows y to y + rows - 1 of it, upright, its width a row: a band of it at a
   time, for a car's cover; the bytes, or -1 */
int itunesdb_load_large_art_rows(const struct itunesdb_large_art *art,
                                 int y, int rows, void *pixels);

/* The covers of songs Finder made none for, made on Updating Library in
   Finder's forms: the 200 px frame, its slide and the large picture of each
   song's own picture, found by the song's path, one for each picture however
   many songs have it; and one an album, for Cover Flow, the lists and the
   album's header, found by the album. An album's key: its name and album
   artist, as the database has them (the track's artist without one), Latin
   letters in either case as one; or else the folder of path. */
struct mp3entry;
uint64_t itunesdb_album_key(const char *album, const char *artist,
                            const char *path);
/* The cover of the track at path with these tags: Finder's, or else the one
   made of its own picture, or else its album's. Without the disk. A song
   whose file has changed since its own was made (by id3's size and picture,
   when id3 is of path and read from the file) has none, rather than the old
   one. False with
   art->reason set for a picture that isn't shown. */
bool itunesdb_find_track_art(const struct mp3entry *id3, const char *path,
                             struct itunesdb_art *art);
/* an album's of ours, by what itunesdb_album_key() takes; or, for a song of
   Finder's at path whose album's frames were noise, the one made of the
   song's own picture */
bool itunesdb_find_album_art(const char *album, const char *artist,
                             const char *path, struct itunesdb_art *art);
/* not made yet for the database as it is now, or made by an older
   firmware, whose making left out what it hadn't room for */
bool itunesdb_covers_stale(void);
/* Making them, by Cover Flow's plugin, on Updating Library: begin() with
   room for this many albums and songs, whether the images outside Finder's
   folder changed since the last making, and the database's songs counted by
   their path hashes' buckets (ITUNESDB_COVERS_BUCKETS of them, the bucket a
   hash's top ITUNESDB_COVERS_BUCKET_BITS). Its memory is the core's, the
   music's stopped buffer given back first, or, with too little of that,
   lend_size bytes at lend, the plugin's, kept for it until end(): 0 with the
   core's, 1 with lend's, -1 for neither or with music playing or paused,
   nothing begun. Then the songs, a window at a time, as many as the memory holds:
   songs_next() for the window's stretch of hashes, from lo, below hi (0 for
   none above), 1 with one, 0 after the last, -1 for a failure, which ends
   the making cut short. For each song of the stretch Finder has no cover
   of, song_known(); once every one was, songs_decided(); for one to be
   made, its picture's sums to song_picture(), and, if that isn't known,
   song_making() before its decode and song_put() with the picture,
   ITUNESDB_LARGE_SIDE a side at most, or none and why. song_cover_code() of
   each song of the window, made or known, for the albums. Then the albums,
   a round at a time, round_room() at most: round() with the stretch of
   keys, from from, below to (0 for none above), and how many albums of the
   database it has, false without room for them and the file's, or for a
   failed read; then, for an album with a song of Finder's, cover_known()
   and cover_put() with Finder's frame, up to 200 by 200; for the others,
   cover_of_code() of the song whose cover it takes. Every album has a
   round, every song a window, each once. Then end(). */
#define ITUNESDB_COVERS_BUCKET_BITS 12
#define ITUNESDB_COVERS_BUCKETS     (1 << ITUNESDB_COVERS_BUCKET_BITS)
int itunesdb_covers_begin(int albums, int songs, bool images_changed,
                          const uint32_t *by_hash, void *lend,
                          size_t lend_size);
int itunesdb_covers_songs_next(uint64_t *lo, uint64_t *hi);
void itunesdb_covers_songs_decided(void);
int itunesdb_covers_round_room(void);
bool itunesdb_covers_round(uint64_t from, uint64_t to, int albums);
/* Finder's artwork is set aside for the next sync (Rebuild Synced Covers),
   which writes every cover again, and none of the new is in place yet:
   until then a song of Finder's folder has none made of its own picture,
   and its record of one made before is kept as it is (song_keep()) */
bool itunesdb_covers_aside(void);
/* After it, until a sync after which none waits, the songs of Finder's whose
   iTunesDB links an image ArtworkDB hasn't wait for the sync that writes it:
   song_waiting() of one, in a making, says to make none of its own picture
   but one the computer's covers have (the inbox, below), and to keep its
   record (song_keep()). A sync that brings none of those that waited, once
   ArtworkDB has had images, ends the wait, and they're made here then.
   covers_waiting() is how many wait: 0 with none, and before a sync wrote
   any of the new artwork. wait_begin() as the artwork is set aside;
   wait_end() to make them here at the next Updating Library, with the old
   covers still shown from the folder set aside, or as the old artwork is
   put back. */
bool itunesdb_song_waiting(uint64_t path);
int itunesdb_covers_waiting(void);
void itunesdb_covers_wait_begin(void);
void itunesdb_covers_wait_end(void);
/* none to be made for this database, as of a library without albums */
void itunesdb_covers_skip(void);
/* the making said cut short without one, for the next Updating Library,
   as when the database isn't in memory */
void itunesdb_covers_later(void);
int itunesdb_cover_known(uint64_t key, uint32_t stamp);

/* A song as the making takes it: its path's itunesdb_path_hash(), its file's
   size and time, covers_file_check() of its tags, where its picture is (in
   the file, or the folder's image of that stamp, 0 for the song's own), and
   that picture's sums; and its album's key and the stamp a making of the
   album would have from it, for a cover of the album made before from this
   song, which its own is then made into */
struct itunesdb_song_cover {
    uint64_t path;
    uint32_t size, mtime, check;
    uint32_t pic_pos, pic_size, source;
    uint32_t crc, adler;
    uint64_t album;
    uint32_t album_stamp;
};
/* The song known as it is: 1 kept as it was; 0 to be made; 2 to be asked
   again with source, the stamp of its folder's image now (0 for none), when
   the images changed and its cover may come of one; source ~0 when not
   known yet; 3 one whose picture wasn't shown, to be looked for in the
   computer's covers (below) and not decoded */
int itunesdb_song_known(uint64_t path, uint32_t mtime, uint32_t source);
/* the song's record kept as it is, whatever song_known() said of it, for a
   song not made now (itunesdb_covers_aside(), itunesdb_song_waiting()) */
void itunesdb_song_keep(uint64_t path);
/* 1 its picture is one made already, and the song has it now, or a new one
   with all the covers' slots taken, and the song has none; 0 it is to be
   decoded; -1 a decode of it was cut short twice, by a crash or a hang, and
   the song has none, as unreadable */
int itunesdb_song_picture(const struct itunesdb_song_cover *song);
/* said just before the song's picture is decoded */
void itunesdb_song_making(const struct itunesdb_song_cover *song);
/* the song's picture decoded into bm, ITUNESDB_LARGE_SIDE a side at most;
   or NULL with why there is none (enum itunesdb_cover_reason, 0 for no
   picture). 1 made, 0 not, as with no place left (all the covers' slots
   taken): the song has none, made again by a making that begins with a slot
   free; -1 with nothing put, for no room left on the disk or a write failed,
   which ends the making: the rest at the next one. */
int itunesdb_song_put(const struct itunesdb_song_cover *song,
                      const struct bitmap *bm, int reason);
/* After the wait (covers_waiting()), each song whose cover the index shows
   from the folder set aside is made here: old_cover() true for one to
   make, of its own picture or else, with old_cover_take(), of that old
   frame read into buf (size bytes), as song_put() puts one; none while
   covers_old_wait(). covers_old() is how many the index shows so that
   aren't made here yet, by their slots; -1 if it can't say there are none:
   no index, or one that couldn't look for every song in the folder. The
   folder goes after a whole making that made them all, in any boot
   (itunesdb.c, aside_load()), or with covers_old_unused() if the index has
   no entry of it: false, it stays, and a making, which looks at each song's
   file, is to come first. */
bool itunesdb_old_cover(uint64_t path, uint32_t mtime);
int itunesdb_old_cover_take(struct itunesdb_song_cover *song, void *buf,
                            size_t size);
int itunesdb_covers_old(void);
bool itunesdb_covers_old_unused(void);
/* The database may lack the last sync's files (covers_old_wait()): that
   sync's import is still to come (itunesdb_changed()), or it left songs of
   Finder's as they were, its commit dropped for want of memory or its scan
   unable to read them. Each import says which with covers_old_lag(), before
   its stamp: dropped, and failed, the sum of the paths' hashes its scan
   failed at there, 0 for none, failed_at the first of them; false when the
   mark couldn't be written, the import then not done. The same failures met
   again by the next import's scan, with its commit whole, are taken as left
   out, as no import gets through them. A wait ended has the old covers'
   making come after the import. */
bool itunesdb_covers_old_lag(bool dropped, uint64_t failed,
                             const char *failed_at);
bool itunesdb_covers_old_wait(void);
/* An album without a song of Finder's takes the cover of its first song
   whose picture is shown; with none, its first song's, which is none or why
   its picture isn't shown. song_cover_code() is a song's of the window, as
   made: its slot, shown; ITUNESDB_COVER_CODE_REASON with why it has none;
   or 0 for none. cover_of_code() gives the album that song's: 1 made or
   kept, 2 one of a picture not shown that wasn't before, 0 none. */
#define ITUNESDB_COVER_CODE_REASON 0x8000
uint16_t itunesdb_song_cover_code(uint64_t song);
int itunesdb_cover_of_code(uint64_t key, uint32_t stamp, uint16_t code);
/* The covers a computer prepared (covers_table.h), taken by the making of
   the songs rather than decoded. inbox() says the file waits, for Updating
   Library to make the covers; offered() that the making has it. find() the
   picture of song->pic_size bytes with that quick key: its sums into song,
   1 with its pictures, 2 without them, as one made here; 0 none, as for a
   picture whose file's time, song->mtime, isn't trusted (below). take() it
   for the song, its sums as find() gave them or as read here, through buf:
   1 put; 0 not, as it has no blocks, they were unsound, or
   itunesdb_song_put() put nothing, to be made here; -1 as
   itunesdb_song_put(). row() a list row's cover, side pixels square, of a
   picture it took, into pixels, for the lists' covers made after the
   making. done() as Updating Library ends, the file removed once a making
   is over with it; drop() at once, as without room for the covers it'd
   take. */
bool itunesdb_covers_inbox(void);
bool itunesdb_inbox_offered(void);
/* whether a picture in a file of that time, as the disk has it, is known by
   its quick key: not in one later than the inbox's file, nor of no known
   time (0); one that isn't is taken only by its sums, read on the iPod */
bool itunesdb_inbox_trusted(uint32_t mtime);
int itunesdb_inbox_find(struct itunesdb_song_cover *song, uint32_t quick);
int itunesdb_inbox_take(const struct itunesdb_song_cover *song, void *buf,
                        size_t size);
bool itunesdb_inbox_row(const struct itunesdb_art *art, void *pixels,
                        int side);
void itunesdb_covers_inbox_done(void);
void itunesdb_covers_inbox_drop(void);
/* Where the picture of a song the database's scan found new or changed is,
   as its tags were read then: for the covers' making after it, in the same
   Updating Library, which then needn't read them again. song() from the
   scan, never while music plays; tags() for the making, by the song's path
   and the time the scan saw; forget() as Updating Library ends. */
struct itunesdb_scan_tags {
    uint32_t filesize;
    uint32_t pic_pos, pic_size;
    int32_t pic_type;   /* albumart.type, -1 for no picture */
};
void itunesdb_scan_song(const char *path, uint32_t mtime,
                        const struct mp3entry *id3);
bool itunesdb_scan_tags(uint64_t path, uint32_t mtime,
                        struct itunesdb_scan_tags *tags);
void itunesdb_scan_forget(void);
/* the images outside Finder's folder changed since the covers were made, by
   the check after USB: they're to be looked at again */
bool itunesdb_covers_images_changed(void);
/* the songs, those of them with a cover or a reason, which the songs'
   table in memory has, and their distinct pictures, as the last whole
   making left them (/.rockbox/covers_songs.dat); false without */
bool itunesdb_covers_counts(uint32_t *songs, uint32_t *shown,
                            uint32_t *pictures);
/* the memory of the covers' tables of albums, songs and pictures, and of the
   Photo's pane's songs, as they are now */
size_t itunesdb_covers_bytes(void);
/* room for a cover more, the next import's kept; else the message (misc.h) */
bool itunesdb_covers_room(void);
/* 1 made, 0 not, as with no place left: none, made again by a making that
   begins with a slot free; -1 for no room left on the disk or a write
   failed, which ends the making, the album made again at the next */
int itunesdb_cover_put(uint64_t key, uint32_t stamp, const struct bitmap *bm);
/* how they end: every album and song looked at, those not being gone; cut
   short by Menu or USB, the rest made the next time; or not all of them
   known, those not seen kept */
#define COVERS_CUT    0
#define COVERS_WHOLE  1
#define COVERS_PARTLY 2
void itunesdb_covers_end(int how);

#ifdef IPOD_COLOR
/* The iPod photo's slideshow (menu_slideshow.c) takes Finder's 1013 frame of
   the cover of an album's song, which Finder writes as the description lists
   that format (itunesdb.c, read_image()). A song without one, as of a cover
   Finder wrote before the format was listed or one that isn't square, would
   show Finder's 140 px frame, with bands of the pane's ground above and below
   it. So Updating Library makes a picture of up to 176 px a side of each such
   song, of the song's own picture when that is Finder's cover, into
   COVERS_LARGE; covers_finder.dat keeps which, for itunesdb_find_large_of().
   In the covers' making, between itunesdb_covers_begin() and _end(). */
#define ITUNESDB_FINDER_LARGE
struct itunesdb_finder_song {
    uint64_t path;              /* itunesdb_path_hash() */
    uint32_t mtime, check;      /* as itunesdb_song_cover's */
    uint32_t pic_size, crc, adler;
};
/* The song of Finder's cover art (itunesdb_find_art()): 1 if none is to be
   made, as it has Finder's 1013 frame that the pane takes, its picture is
   known as it is, or there is no memory for the making; 0 to be made.
   Decided for each song. With Finder's artwork changed since, its index or
   its files, a known one's frame is read and summed again. */
int itunesdb_finder_large_known(uint64_t path, uint32_t mtime,
                                const struct itunesdb_art *art);
/* its picture, given by its sums, one made or found unlike Finder's frame
   already, or one with no place left: 1 put so, without a decode, as having
   none for want of a place for the last; 0 to be decoded; -1 a decode of it
   was cut short twice, and the song has none */
int itunesdb_finder_large_picture(const struct itunesdb_finder_song *song,
                                  const struct itunesdb_art *art);
/* The song's picture decoded into bm (up to ITUNESDB_LARGE_SIDE a side), or
   NULL for none: its pane's picture made if it is Finder's cover, by Finder's
   frame. 1 put, also as having none with no place left, tried again by a
   making that begins with one free; 0 not; -1 with nothing put, for no room
   left on the disk or a write failed, which ends the making. bm's pixels are
   changed. */
int itunesdb_finder_large_put(const struct itunesdb_finder_song *song,
                              const struct itunesdb_art *art,
                              struct bitmap *bm);
#endif

/* reads the cover into bm, scaled up or down to fit its width and height;
   returns the size of the pixels or -1. It opens the ithmb file itself, and
   only when the frame isn't the one read last. */
int itunesdb_load_art(const struct itunesdb_art *art, struct bitmap *bm,
                      int max_size);
/* rows y to y + rows - 1 of the frame as it is, its width a row, the frame
   kept in the covers' own room for the next rows: a band at a time, for a
   car's cover; the bytes, or -1 */
int itunesdb_load_art_rows(const struct itunesdb_art *art, int y, int rows,
                           void *pixels);

/* the same from a cover already in memory, such as one in the buffer */
int itunesdb_scale_art(const struct bitmap *src, struct bitmap *bm, int max_size);

/* both, for a cover shown small, as in an album's header: shrunk to half its
   size or less, each pixel the mean of those of the frame it covers, rather
   than bilinear's four of them */
int itunesdb_load_small_art(const struct itunesdb_art *art, struct bitmap *bm,
                            int max_size);
/* the same filling bm whole, at its width and height: the frame's middle as
   wide or as high as bm's shape takes, as a cell of a playlist's collage of
   covers has half a cover */
int itunesdb_load_small_art_filled(const struct itunesdb_art *art,
                                   struct bitmap *bm, int max_size);
int itunesdb_scale_small_art(const struct bitmap *src, struct bitmap *bm,
                             int max_size);

/* reads the slide of the cover's album into buf, ITUNESDB_SLIDE_SIZE
   squared pixels at most, column after column, and its size into width and
   height; returns the size of the pixels, or -1 when it isn't made (yet) */
int itunesdb_load_slide(const struct itunesdb_art *art, void *buf,
                        int *width, int *height);
/* the slides file closed, which itunesdb_load_slide() keeps open: as Cover
   Flow ends, and before the disk goes to USB */
void itunesdb_slides_done(void);

/* true when an import left slides to make, or the index of covers is of
   an older version, whose import at boot will, or the slides' colours aren't
   known yet, or the slides made before haven't been checked for noise yet
   (cover_noise.h) */
bool itunesdb_slides_todo(void);
/* only the first of those: a making an import or a cut short one left to
   finish, as USB stopping the first after an update leaves, or one due for
   colours of an older version; not given up after failed reads or writes */
bool itunesdb_slides_owed(void);

/* The slides the making made again as they were noise, as their numbers
   (struct itunesdb_art's slide), one uint32_t each: the lists' covers of
   those albums are made again from them, not kept (list_covers.c), and
   the file removed once they are. */
#define ITUNESDB_REMADE_FILE ROCKBOX_DIR "/covers_remade.dat"

/* makes them, and notes the colour of each, counting done of total, until
   stop() says to stop: the next call goes on from there. On the tagcache
   thread. */
void itunesdb_make_slides(volatile int *done, volatile int *total,
                          bool (*stop)(void));
#endif

#endif /* _ITUNESDB_H_ */
