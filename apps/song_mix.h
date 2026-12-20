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

#ifndef _SONG_MIX_H_
#define _SONG_MIX_H_

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* Start Mix: a mix of the library's music like a song, its seed. Songs of
   its genre (the first of its genres Smart Mixes makes a mix of, as they
   match one) and its decade; with fewer than 50, of that genre in any year;
   then of its genre's family and its decade, of the family; a song of
   neither, of its decade; else the whole library's. Each of these but the
   library is passed over with fewer than eight artists. An artist has at
   most one in eight of a mix's songs, drawn at random, the seed's always
   in it; only a library of fewer than eight artists lets each have an
   eighth of its songs instead, so that one of a single artist gives a mix
   of theirs alone. It plays as Smart Mixes' do, shuffled, each artist's
   songs apart, in endless rounds (PLAYLIST_FLAG_MIX); made as it's asked
   for, Making Mix shown if that takes long. Nothing is taken from the
   heap, the core or buflib, nor the plugin buffer, which Cover Flow may
   hold: all is worked out in the room the playlist keeps for its shuffles
   (playlist_room_lend()), the music playing on meanwhile. */

/* whether a file is a song of the library's music, in the database in
   memory, to start a mix from */
bool song_mix_possible(const char *path);
/* The mix of path's song, started from it. The song playing (or paused)
   plays on, the mix after it, as if it had begun the mix; another stops the
   music, which starts again at it. True if it started, for Now Playing;
   else it was said why. With after, as music stopped after the song (After
   an Album), the song comes at the first round's end, or near it where a
   trade parts two songs of an artist (mix_order()); made unseen, and
   nothing said if it can't be. */
bool song_mix_start(const char *path, bool after);
/* A song's mix made again as a resume loads it (smart_mix_resume()), music
   stopped, the library changed since: by the conditions its record has,
   with keep, if given, the song to go on with if it's still one of them.
   The current playlist is then the new mix, not started: the place to
   resume at, *kept whether that's keep's. SONG_MIX_UNMADE if none of its
   songs is there or it couldn't be made, the list then as it was. */
#define SONG_MIX_UNMADE (-2)
int song_mix_remake(const char *conditions, const char *keep, bool *kept);
/* After an Album's (after_album.c), music stopped, made unseen in the same
   room, as the current playlist, not started, and played as Smart Mixes'
   are: the mix of a line of conditions, all of its songs, as Smart Mixes'
   own of a genre, a genre family or a decade: those Smart Mixes' table has
   of it, if masks() reads its entries' bytes into to and gives the bit of
   its songs, else those a pass over the library finds. masks() is given
   the room's part before to, of size, as its own until it returns. With
   no line, those masks() gives alone, as an own smart playlist's page's
   (smart_mix.c), none if it gives none. The first place, SONG_MIX_UNMADE
   if it couldn't be made, the list then as it was. */
int song_mix_of(const char *conditions,
                int (*masks)(uint8_t *to, int entries, char *room,
                             size_t size));
/* The same room's count of the library's music as smart_library_counts()
   gives it, each() the same; false if it can't be counted there */
bool song_mix_counts(int least,
                     void (*each)(int by, unsigned value, const char *name,
                                  int songs, void *data),
                     void *data);

#endif /* _SONG_MIX_H_ */
