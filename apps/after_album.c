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
#include <string.h>
#include "string-extra.h"
#include "system.h"
#include "kernel.h"
#include "button.h"
#include "powermgmt.h"
#include "audio.h"
#include "playback.h"
#include "settings.h"
#include "playlist.h"
#include "root_menu.h"
#ifdef HAVE_TAGCACHE
#include "song_mix.h"
#include "smart_mix.h"
#endif
#include "after_album.h"

/* the screen's thread takes the stop as an album's end this long after it,
   no later: music that would start long after the silence came is left
   stopped */
#define AFTER_ALBUM_WAIT (3 * HZ)

/* Written by the audio thread while the music plays or stops, and read by
   the screen's once it's stopped: only marked is written by both, and the
   screen's thread only clears it */
static struct {
    volatile bool marked;   /* an album's list ended, as stamp was */
    volatile bool ended;    /* and the music stopped there */
    long stop_tick;
    struct playlist_stamp stamp;
    char last[MAX_PATH];    /* the song it ended at */
} aa;

void after_album_mark(const struct playlist_stamp *stamp)
{
    aa.ended = false;
    aa.stamp = *stamp;
    aa.marked = true;
}

void after_album_stopping(bool ended, const char *path)
{
    if (!aa.marked)
        return;
    if (!ended)
    {
        aa.marked = false;
        return;
    }
    strmemccpy(aa.last, path ? path : "", sizeof(aa.last));
    aa.stop_tick = current_tick;
    aa.ended = true;
}

void after_album_stopped(void)
{
    if (aa.marked && aa.ended)
        button_queue_post(SYS_ALBUM_END, 0);
}

bool after_album_go_on(void)
{
    return aa.marked && aa.ended
           && TIME_BEFORE(current_tick, aa.stop_tick + AFTER_ALBUM_WAIT);
}

/* the mark taken: whether what follows the album may start now, the music
   stopped at its end as it was then, nothing else begun since */
static bool take(void)
{
    if (!aa.marked)
        return false;
    aa.marked = false;
    if (!aa.ended || global_settings.after_album == AFTER_ALBUM_STOP
        || global_settings.repeat_mode != REPEAT_OFF
        || audio_status() || audio_reload_held()
        || !TIME_BEFORE(current_tick, aa.stop_tick + AFTER_ALBUM_WAIT)
        || !root_menu_playlist_ready())
        return false;
#ifdef HAVE_IDLE_SLEEP
    /* asleep since, by the Sleep Timer as the album ended */
    if (powermgmt_asleep())
        return false;
#endif
    struct playlist_stamp now;
    playlist_stamp_take(&now);
    return now.created == aa.stamp.created && now.starts == aa.stamp.starts
           && now.seed == aa.stamp.seed && now.index == aa.stamp.index
           && now.amount == aa.stamp.amount;
}

void after_album_event(void)
{
    if (!take())
        return;
#ifdef HAVE_TAGCACHE
    if (global_settings.after_album == AFTER_ALBUM_LAST_SONG)
    {
        if (aa.last[0])
            song_mix_start(aa.last, true);
    }
    else
        smart_mix_random();
#endif
}
