/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 Björn Stenberg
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
#ifndef _WPS_H_
#define _WPS_H_

#include <stdbool.h>

struct mp3entry;

/* Please don't add anything else to here... */
/* What the centre button cycles through on the WPS, in the stock iPod's order,
   which next_display_mode() has. Skins see the current mode through %mw, by the
   numbers here, but for Album Notes, which they see as the lyrics. */
enum wps_display_mode
{
    WPS_MODE_VOLUME = 0, /* normal view, the wheel sets the volume */
    WPS_MODE_SCRUB,      /* the wheel moves through the track */
    WPS_MODE_ALBUMART,   /* full screen album art */
    WPS_MODE_LYRICS,     /* the wheel scrolls the lyrics */
    WPS_MODE_RATING,     /* the wheel sets the rating */
    WPS_MODE_SPEED,      /* the wheel sets a podcast's or an audiobook's speed,
                            or music's Pitch, opened from the menu or, with
                            Pitch in Now Playing, by Select */
    WPS_MODE_NOTES,      /* Album Notes: the lyrics' view of the song's
                            Comments, or its folder's info.txt (lyrics.h) */
    WPS_MODE_COUNT
};

/* a page of text in the lyrics' view, which the wheel scrolls: the lyrics,
   or Album Notes */
static inline bool wps_text_page(enum wps_display_mode mode)
{
    return mode == WPS_MODE_LYRICS || mode == WPS_MODE_NOTES;
}

struct wps_state
{
    struct mp3entry *id3;
    struct mp3entry *nid3;
    int ff_rewind_count;
    bool paused;
    enum wps_display_mode display_mode;
};

long gui_wps_show(void);

enum wps_do_action_type
{
    WPS_PLAY,
    WPS_PAUSE,
    WPS_PLAYPAUSE, /* toggle */
};

void wps_do_action(enum wps_do_action_type, bool updatewps);
/* fade (if enabled) and pause the audio, optionally rewind a little */
#define pause_action(update) wps_do_action(WPS_PAUSE, update)
#define unpause_action(update) wps_do_action(WPS_PLAY, update)
#define wps_do_playpause(update) wps_do_action(WPS_PLAYPAUSE, update)

struct wps_state *get_wps_state(void);
/* whether the wheel goes through the volume in Now Playing's view, and not the
   track, the lyrics, the rating or the speeds */
bool wps_wheel_is_volume(void);
/* the lyrics drawn again in their view, from the skin, after it drew their
   viewport afresh */
void wps_view_redraw(void);
#ifdef HAVE_PITCHCONTROL
/* Now Playing's menu: back in Now Playing, Pitch's view opens, if music
   plays in a skin with a place for it (wps_pitch_view_available()) */
void wps_pitch_view_ask(void);
bool wps_pitch_view_available(void);
/* the speed view's value as the skin draws it (%kb, %kK, %kv) */
bool wps_speed_view_place(int *at, int *normal, int *last);
const char *wps_speed_view_text(char *buf, size_t size);
#endif

/* in milliseconds */
#define DEFAULT_SKIP_THRESH          3000l

#endif /* _WPS_H_ */
