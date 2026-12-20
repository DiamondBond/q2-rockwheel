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

#ifndef _SMART_PLAYLISTS_H_
#define _SMART_PLAYLISTS_H_

#include <stdbool.h>
#include <stdint.h>

#include <stddef.h>

/* The rules of a live smart playlist of iTunesDB (mhod 50 and 51), as far as
   the iPod keeps them up to date itself: by ratings, plays, when last played,
   length and kind, as the stock firmware does */
#define SMART_RULES_MAX 8

struct smart_rule {
    uint32_t field;
    uint32_t action;
    int64_t from, to;           /* values, or dates in Mac time */
    int64_t from_date;          /* "in the last": that many units back, < 0 */
    int64_t from_units;         /* seconds a unit */
};

struct smart_rules {
    uint8_t any;                /* matched by any rule, else by all */
    uint8_t check_rules, check_limits, limit_type;
    uint32_t limit_sort;        /* its top bit: the other way round */
    uint32_t limit_value;
    uint8_t count;
    struct smart_rule rule[SMART_RULES_MAX];
};

/* the import's: before its playlists, for each smart one written, after;
   each is worked out again as it next opens */
void smart_import_begin(void);
void smart_import_note(const char *file, uint32_t time,
                       const struct smart_rules *rules);
/* or for one the last import wrote, kept as it is: its rules as the last
   import's file has them; false if it has none */
bool smart_import_keep(const char *file);
void smart_import_end(bool complete);
/* whether the iPod can work it out by itself */
bool smart_rules_supported(const struct smart_rules *rules);

/* Their songs, from the database as it is now, into their indexes, each
   only as they're wanted (the owner, 2026-12-06): a playlist opened in
   Playlists, played, shuffled or queued (lp_view(), lp_play_file(),
   lp_sync()), or made and edited (smart_own_write()); never at boot nor at
   Updating Library, nor for a car, whose lists and iPhone Mode's table have
   each as it was last worked out on the iPod or written by Finder's sync.
   On the screen's thread, through the plugin buffer, if file is one of them
   not known to be right: worked out once a boot, then again only once the
   database, its ratings, its plays for one by them, or the day for one by
   the date added changed, or its index was written by another
   (smart_index_written()). With files, its file written from its index too,
   but for the one the music is from, which goes by places in its file.
   True if Making Playlist was shown, the screen under it to be drawn again
   whole. */
bool smart_prepare(const char *file, bool files);
/* each worked out again as it next opens: the import's counts just in. Any
   thread. */
void smart_forget(void);
/* An index was written: the one of file, if one of them, worked out again
   as it next opens. Any thread. */
void smart_index_written(const char *file);
/* At Updating Library: the file of the iPod's own lost or damaged made again
   by the playlists' pass after it, which isn't skipped then */
void smart_own_check(void);

/* The iPod's own smart playlists, beside Finder's: a playlist of Playlists,
   not the import's, whose file begins with "#EXTM3U" and then SMART_OWN_HEAD
   and its conditions, which may go on over lines beginning SMART_OWN_MORE
   (smart_playlists.c has their form), made and edited on the iPod
   (smart_editor.c). Their songs worked out as Finder's are, by the database
   and the clock, into their indexes, at the same times; their files written
   from those as Finder's are, the conditions kept; a live one whose head has
   a line longer than the firmware writes, as one made by hand may, written
   in the firmware's lines as it next opens, even with its songs in order.
   The import takes a file for its own by the mark on its second line, or if
   an older version's list of its playlists names it (itunesdb.c). */
#define SMART_OWN_MARK "#RWSMART:"
#define SMART_OWN_HEAD SMART_OWN_MARK "1:"
#define SMART_OWN_MORE "#RWSMART+"
/* the conditions joined, with their end, and a key's values, at most: the
   editor makes no more */
#define SMART_OWN_LINE_MAX   4096
#define SMART_OWN_VALUES_MAX 64
struct fw;
/* Whether a file is one of this version, by its head; with out, "#EXTM3U"
   and its conditions written there again, in lines as the firmware makes
   them, a BOM and each '\r' left out, as a file written again from its
   index (lp_write_file()) keeps them. Through a small block on the
   stack. */
bool smart_own_copy_head(const char *file, struct fw *out);
/* Which they are, kept in a file of them by Updating Library's pass over the
   playlists, a whole one only (lp_index_all()): begin, then seen for each
   playlist of the iPod's own, with its size and time from its folder and a
   block of the pass's for reading its head, true if it's one of them of
   this version, whose songs the pass then finds again by their keys, none
   of its file read (library_playlists.c; one whose index has no keys, as
   an older firmware wrote it, made from its file as before); then end,
   whole if the pass went through all of them. A file of them lost is
   made again at the next pass, which isn't skipped then. */
void smart_own_begin(void);
bool smart_own_seen(const char *file, long size, long time, char *buf,
                    size_t buf_size);
void smart_own_end(bool whole);
/* One renamed or moved on the iPod from from to to, or deleted (NULL), the
   file done: its record in that file with it, its songs worked out again as
   it next opens. Any playlist of the iPod's own: nothing changes for one
   that isn't one of them. */
void smart_own_moved(const char *from, const char *to);
/* whether a file is one of them, of any version, by the mark on its second
   line: no songs added to it nor removed, as it chooses them itself */
bool smart_own_is(const char *file);
/* whether the file of them has it, for the catalogue's mark of a smart one:
   no file read for it but that one, once */
bool smart_own_listed(const char *file);
/* its conditions, joined, into buf, of SMART_OWN_LINE_MAX bytes and 512
   more to read the file through: false if it isn't one of this version */
bool smart_own_read(const char *file, char *buf, size_t size);
/* whether the music plays from file straight, by places in it, playing or
   paused: its conditions aren't to be edited then (smart_own_write()) */
bool smart_own_playing(const char *file);
/* The editor's Done: file written with the conditions of line, made new or
   in place of the one it was, its songs chosen again and written at once,
   Making Playlist shown if that takes long, and its record in the file of
   them; and its page in Smart Mixes made again under the same screen if it
   has one or is to have one (smart_mix_own_due()). False if it couldn't be
   written, or the music plays from it straight, by places in it. Its record
   not written, Failed is shown and the file kept, which the next pass over
   the playlists records. Takes the plugin buffer once line is written: line
   may be in it. */
bool smart_own_write(const char *file, const char *line);

/* Show in Smart Mixes (the owner's decisions, 2026-12-08): one of them
   whose conditions have SMART_OWN_SHOWN has a page of its own in Smart
   Mixes (smart_mix.c), SMART_OWN_SHOWN_MAX of them at most, the first by
   name, each of SMART_OWN_SHOWN_LEAST songs or more. The key chooses no
   song; "mix=off" is as none */
#define SMART_OWN_SHOWN       "mix=on"
#define SMART_OWN_SHOWN_MAX   8
#define SMART_OWN_SHOWN_LEAST 10
/* whether a line of conditions has it, and whether it has a key by the
   clock, the date added or the last play, which choose nothing without it */
bool smart_line_shown(const char *line);
bool smart_line_dated(const char *line);
/* Those the file of them has with it: how many, each() given each one's
   path and line, read through buf, of SMART_OWN_LINE_MAX bytes at least,
   if not NULL */
int smart_own_shown(char *buf, size_t size,
                    void (*each)(const char *path, const char *line,
                                 void *data),
                    void *data);
/* how many times the file of them changed since the boot, by this
   firmware's writes or as Updating Library's check found it: for whether
   Smart Mixes' pages of them may be of it still */
unsigned smart_own_generation(void);
/* The editor's: how many songs the conditions of line choose now, and their
   length in seconds. Through buf, of size, each song's numbers read from the
   database in memory as it goes; the genre table read into it is kept for
   the next call while the plugin buffer isn't handed out again
   (plugin_buffer_gen()) and the library is as then, else read anew. False
   if it can't tell, as without the database in memory, or for a date added
   without the clock set. */
bool smart_count_songs(const char *line, char *buf, size_t size,
                       int *songs, unsigned long *seconds);
/* the bytes smart_count_songs() needs of buf for the library as it is: two
   bits an entry, about 77 KB, and 8 bytes a song of music for a limit's
   order, 512 KB at most; with less, an order takes more passes */
size_t smart_count_room(void);
/* The same choice's songs, by their entries in the database, into songs, as
   many as max, songs not in buf: how many, -1 if it can't tell; the songs
   it has in *all, if given. Of more than it writes, without a limit, those
   written chosen at random from them all, each as likely, in the entries'
   order: a mix's, shuffled as it plays. LP_MAX at most. */
int smart_choose_songs(const char *line, char *buf, size_t size,
                       uint32_t *songs, int max, int *all);
/* The same choice through another room: After an Album's Random Mix of a
   playlist's page in Smart Mixes (smart_mix.c), in the room the current
   playlist lends (song_mix.c), as the plugin buffer may be Cover Flow's.
   Two bits an entry, about 77 KB and 16 KB besides, line not in buf. Each
   song chosen sets masks[idx] to 1, of entries, the rest 0. How many, -1 if
   it can't tell, as when it has more songs than LP_MAX. What
   smart_count_songs() kept is forgotten. */
int smart_choose_masks(const char *line, char *buf, size_t size,
                       uint8_t *masks, int entries);
/* Smart Mixes' automatic ones (smart_mix.c), through buf as above: the
   library's music by each family of the genre table but Other, each shown
   genre but a family's own row and those of Other or of no family of music,
   and each decade, by its first year; each() for each of least songs or
   more, in that order, with its name, none for a decade. As family= ,
   genre= and years= choose them. False without the database in memory */
enum { SMART_BY_FAMILY, SMART_BY_GENRE, SMART_BY_DECADE };
bool smart_library_counts(char *buf, size_t size, int least,
                          void (*each)(int by, unsigned value,
                                       const char *name, int songs,
                                       void *data),
                          void *data);
/* Smart Mixes' table (smart_mix.c), right after smart_library_counts()
   through the same buf, from what it read: each song of music by the rows
   whose lines of conditions it meets, rows of genre= , family= and years=
   alone, as smart_choose_songs() would choose them, bit r of masks[idx] for
   lines[r], every one of the entries' bytes set, all of each row's songs;
   and their count in counts[r], -1 for one it can't choose by. Its scratch
   in room, of smart_rows_room() bytes. False if it can't tell */
#define SMART_ROWS_MAX 8
#define SMART_ROW_LINE 160
size_t smart_rows_room(void);
bool smart_rows_masks(char *buf, size_t size, const char *const *lines,
                      int rows, void *room, size_t room_size, uint8_t *masks,
                      int entries, int *counts);

/* Making Mix, for a mix's making (smart_mix.c), the screen of Making
   Playlist with its words, by the same rule: begun, each part's share of
   its bar, how far that part is, and ended, true if it was shown, its time
   in health.log as what was made (no line for NULL), with the longest it
   went between two steps. Each call of smart_making_span() or
   smart_making_at() is a step, as the work's progress or after a part
   without one: a chance to turn the Classics' arrows, and on the UI's
   thread, seen or not, a sign to the hang catcher that the UI goes on
   (hang.h), which a making gives in bounded stretches. The CPU is boosted from each begin to its end, which every
   begin is to have. A playlist worked out within it (smart_prepare()) goes
   over its part */
void smart_making_begin(void);
/* the same with no screen at all: After an Album's (after_album.c) */
void smart_making_begin_unseen(void);
void smart_making_span(int lo, int hi);
void smart_making_at(int percent);
bool smart_making_end(const char *what);
/* Shuffle Songs' and Shuffle Albums' screen (tagtree.c): smart_making_begin()
   with their own words in place of Making Mix's, a str() kept until the end,
   and a line under the bar, copied ("" or NULL for none) */
void smart_making_begin_as(const char *words, const char *line);
/* Whether the making's screen shows now: from then on its caller may read
   Menu. Before, the main menu is still there, and an action read over it
   would draw the theme's skin over the menu's pane */
bool smart_making_shown(void);
/* After smart_count_songs(), from what it read, while that is kept: the
   years the library's music has, of the SMART_YEARS from
   SMART_DECADE_FIRST: bit n % 32 of years[n / 32] for the year
   SMART_DECADE_FIRST + n; all 0 once it's gone */
#define SMART_DECADE_FIRST 1800
#define SMART_YEARS        320
void smart_years(uint32_t years[SMART_YEARS / 32]);
/* After smart_count_songs(), while what it read is kept: the genre table, if
   there is one, and the scratch its calls take (genres.h), the values of a
   split too; false without it, or once that's gone. Valid until the next
   smart_count_songs() or the plugin buffer's next user. */
struct genre_table;
struct genre_work;
bool smart_genre_table(const struct genre_table **table,
                       struct genre_work **work, char **values,
                       size_t *values_size);
/* a family by the name of its own genre, the case of a Latin letter aside,
   or -1; and the shown genre a name of the table is (not by its ending nor a
   word in it), or GENRE_NO_SHOWN */
int smart_family_of(const struct genre_table *t, const char *name);
unsigned smart_shown_of(const struct genre_table *t, struct genre_work *w,
                        const char *name);
/* the room that holds genre-table.dat, as large as it may grow (28 KB in
   2.3), for smart_table_read() */
#define GENRE_TABLE_ROOM (48 * 1024)
/* The genre table read into data, of size, which keeps it, as genres.dat's
   maker reads it (history_build.c): false without it, too large, or
   damaged */
bool smart_table_read(struct genre_table *t, uint8_t *data, size_t size);

#endif /* _SMART_PLAYLISTS_H_ */
