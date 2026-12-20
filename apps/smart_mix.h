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

#ifndef _SMART_MIX_H_
#define _SMART_MIX_H_

#include <stdbool.h>

/* Music > Smart Mixes, a page a mix: first the iPod's own smart playlists
   marked Show in Smart Mixes, 8 at most, by name, each of 10 songs or more,
   one by the clock only with it set; then the two kinds of plays,
   Forgotten Favourites (songs played 3 times or more, the last time more
   than 90 days ago), made and shown only with the clock set, and Never
   Played; then the library's largest genres, genre families and decades, 8
   at most; each of 50 songs or more. A mix hidden on its page stays
   hidden, by what it is of, until Restore Hidden Mixes brings every one
   back (smart_mixes_deleted.dat); an own one's page has Edit Conditions
   instead, its mark the way to leave Smart Mixes. Other smart playlists
   stay in Playlists. A mix plays its songs shuffled, each artist's spread,
   in endless rounds (PLAYLIST_FLAG_MIX), an own one's chosen by its
   conditions as it starts. The rows and their collages are made at Updating
   Library, kept in a table across a boot with each mix's songs but the kinds
   of plays', which are chosen as the mix starts, and each page's mosaic of
   covers in a file of their own, which a page draws at once; for a library
   it isn't of, the rows are worked out as the screen opens, Making Mix shown
   if that takes long, a page's covers read one at a time, and a mix's songs
   as it starts. A record of the mix last started is kept too, which a resume
   after a library change makes the mix again by. */

/* the screen, as the root loop's: GO_TO_WPS for a mix started or the one
   playing, paused or stopped to resume, GO_TO_PREVIOUS back, GO_TO_ROOT for
   the main menu or USB */
int smart_mix_screen(void);
/* the screen opens next at the mix playing, as from Playing From */
void smart_mix_open_at_playing(void);
/* the music playing, paused or stopped to resume is a mix started here, or
   one of a song's (song_mix.c); and one the screen has a page for, which
   Playing From goes to: of a kind it lists, not hidden, and Forgotten
   Favourites only with the clock set. One hidden plays on without */
bool smart_mix_playing(void);
bool smart_mix_playing_listed(void);
/* For a song's mix: before its file is written into the lists' free slot,
   which an old record may name; and once it's the current playlist, its
   record, with the conditions it chose its songs by, for a resume after a
   library change (song_mix_remake()) */
void smart_mix_song_writing(void);
void smart_mix_song_made(const char *conditions);
/* Before a resume starts the mix it loaded (wpsscrn()): made again if the
   library changed since it was made, its song and place kept if it's still
   in it, else a new round from its start; as it was otherwise, and if none
   could be made, which is then taken as of this library. A smart playlist's
   mix of before the lists left Smart Mixes is never made again: it plays on
   as it was loaded, a Smart Mix no more */
void smart_mix_resume(void);
/* After an Album's Random Mix (after_album.c), the music stopped: one of
   the screen's kind of mixes drawn at random, each as likely, and started,
   unseen, its record as the screen's own; without the plugin buffer, which
   Cover Flow may hold. None hidden. The screen's rows, if they're of the
   library as it is, the kinds of plays among them as its pages have them
   (Forgotten Favourites only with the clock set), its songs from the table
   if it is; else, without the kinds of plays, the library's largest
   genres, genre families and decades, counted in the playlist's room once
   for each library, and passed by the same check as the screen's rows
   (auto_listed()), which the screen counts again as it makes them. The
   own ones' pages among them, if they're of the library and of the file of
   the iPod's own as they are, each chosen by its conditions in the same
   room (smart_choose_masks()), which takes two bits a database entry. One
   that chooses more songs than a playlist has (LP_MAX) is passed over as
   one that makes no mix. One that makes no mix, as a kind of plays' may
   have no songs by the plays as they are now, is passed over for another of
   the rest, as many times as there are rows at most. False if there was
   none to start, or none could be made */
bool smart_mix_random(void);

/* Updating Library's (root_menu.c): the table isn't of the library as it
   is, nor of its table of years and genres; made, after the lists' covers,
   whose albums the collages are of, in the plugins' buffer, until go_on()
   says to stop, and taken into memory, the screen's rows from then; read
   back, the rows into memory, if it's of the library as it is, true then;
   and forgotten, as the lists' covers are made again, the rows staying in
   memory, a mix's songs chosen as it starts until it's made again */
bool smart_mixes_stale(void);
void smart_mixes_make(void (*progress)(int done, int total), bool (*go_on)(void));
bool smart_mixes_load(void);
void smart_mixes_forget(void);

/* The own ones' pages (the owner's decisions, 2026-12-08), kept in memory
   and in smart_mixes_own.dat, of the library and of the iPod's own marked
   Show in Smart Mixes, their paths and conditions, as they were made:
   Updating Library's (root_menu.c), after its pass over the playlists,
   which writes the file of the iPod's own: read back if it's of both as
   they are now, else made in the plugins' buffer, until go_on() says to
   stop, the bar standing meanwhile; nothing if those in memory are of
   both. True if they were made, not read nor kept. */
bool smart_mixes_own_update(bool (*go_on)(void));
/* The pages' mosaics of covers (the owner's request, 2026-12-09), kept in
   smart_mixes_covers.dat for a page to show its covers with its first draw:
   Updating Library's (root_menu.c), in one pass after the table is made
   and the own ones' pages, each row's whose albums are of the table of
   years as it is: those the file has of the same albums with the same
   covers kept, as the library changes too (the owner's choice, 2026-12-10),
   the others made of their covers in the plugins' buffer, until go_on()
   says to stop, progress, if given, after each of those, done of those to
   make; one left out if a cover of it isn't read, its page then reading
   them as it opens; nothing if the file has them all, nor, unless only its
   head is written over its own, without the next import's room. A line in
   health.log each time it looks at the file, of those kept and made, and
   why, or that the room kept them from being made. True if the file or its
   head was written. Forgotten as the covers change and as the lists'
   covers are made again (list_covers.c): not shown until the next one has
   looked at their covers */
bool smart_mixes_mosaics_update(void (*progress)(int done, int total),
                                bool (*go_on)(void));
void smart_mixes_mosaics_forget(void);
/* The editor's Done (smart_own_write()): whether the page of file, to be
   written with the conditions of line, is to be made again, as when line
   is marked or the file was; told before the plugin buffer is taken. Then,
   the file and its record written, made: with due, the pages again
   through the plugin buffer, the one of file alone if it's the only change
   since they were made; without, they're taken as of the file of them as
   it is now. Smart Mixes' rows are left as they are, their screen making
   them again as it opens if these couldn't be */
bool smart_mix_own_due(const char *file, const char *line);
void smart_mix_own_made(const char *file, bool due);
/* One of the iPod's own renamed or moved from from to to, or deleted
   (NULL), its record in the file of them done (smart_own_moved()): the
   record of its mix playing by its new path, which a delete leaves to play
   on as it was made; and if it's one of those marked, its mark and its page
   if it has one with it, their file written again. With more than
   SMART_OWN_SHOWN_MAX marked, or the pages already behind the file of
   them, they're left to be made again instead. Nothing for any other
   playlist. Without the plugin buffer */
void smart_mix_own_moved(const char *from, const char *to);

#endif /* _SMART_MIX_H_ */
