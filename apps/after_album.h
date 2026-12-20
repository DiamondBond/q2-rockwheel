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

#ifndef _AFTER_ALBUM_H_
#define _AFTER_ALBUM_H_

#include <stdbool.h>

/* After an Album (Settings > Playback): what follows an album started on
   its own (PLAYLIST_FLAG_ALBUM) once it has played to its end with Repeat
   Off. The music stops there as ever; then, on the screen's thread, a
   Smart Mix starts afresh, unseen, Now Playing staying on it if it was
   showing: one of Smart Mixes' drawn at random, none hidden
   (smart_mix_random()), or a mix of the album's last song
   (song_mix.c), which comes at its first round's end or near it. None to
   start, the music stays stopped. */
enum { AFTER_ALBUM_STOP, AFTER_ALBUM_RANDOM_MIX, AFTER_ALBUM_LAST_SONG };

struct playlist_stamp;
/* the audio thread's, under the playlist's lock: the album's list has no
   song after the one ending, as it was then */
void after_album_mark(const struct playlist_stamp *stamp);
/* the audio thread's, as the music stops, while it's still seen playing:
   at the list's end (ended), path the song it ended at; or any other stop,
   which takes the mark back */
void after_album_stopping(bool ended, const char *path);
/* the same once it's seen stopped: the screen's thread is told
   (SYS_ALBUM_END) */
void after_album_stopped(void);
/* whether the music, stopped at an album's end, is about to go on with what
   follows it: Now Playing stays */
bool after_album_go_on(void);
/* SYS_ALBUM_END, on the screen's thread */
void after_album_event(void);

#endif /* _AFTER_ALBUM_H_ */
