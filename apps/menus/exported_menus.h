/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2006 Jonathan Gordon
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
#ifndef _EXPORTED_MENUS_H
#define _EXPORTED_MENUS_H

#include "menu.h"
/* not needed for plugins */
#ifndef PLUGIN 
#include "scrobbler.h"   /* HAVE_SCROBBLER */
#include "powermgmt.h"   /* HAVE_BATTERY_LEVEL_HOLD */

/* Battery Capacity in Settings > Battery, where the iPod goes by it: the
   level shown, which moves and holds full by it (powermgmt.c), on the
   iPod 4G too, which has no sleep */
#if BATTERY_CAPACITY_INC > 0 \
    && (defined(HAVE_IDLE_SLEEP) || defined(HAVE_BATTERY_LEVEL_HOLD))
#define HAVE_BATTERY_CAPACITY_ROW
#endif

extern const struct menu_item_ex 
        display_menu,               /* display_menu.c   */
        playback_settings,          /* playback_menu.c  */
#ifdef HAVE_RECORDING
        recording_settings,         /* recording_menu.c */
        recording_settings_menu,
        peak_meter_menu,            /* also used from within recording_menu */
#endif
        sound_settings,             /* sound_menu.c     */
        settings_menu_item,         /* settings_menu.c  */
        bookmark_settings_menu,
        playlist_settings,          /* playlist_menu.c  */
        viewer_settings_menu,       /* playlist_menu.c  */
        equalizer_menu,             /* eq_menu.c        */
#ifdef AUDIOHW_HAVE_EQ
        audiohw_eq_tone_controls,   /* audiohw_eq_menu.c */
#endif
        radio_region_item,          /* radio_menu.c     */
        theme_menu,                 /* theme_menu.c     */
        extras_menu;                /* extras_menu.c    */

/* The settings of the iPod settings menu, from the menus they are in */
extern const struct menu_item_ex
        shuffle_item, repeat_mode, replaygain_type, /* playback_menu.c */
#ifdef HAVE_CROSSFADE
        crossfade,
#endif
#ifdef HAVE_HEADPHONE_DETECTION
        unplug_mode,
#endif
        resume_rewind, cuesheet,
#ifdef HAVE_COVER_FLOW
        coverflow_pause_item, coverflow_effects_rest_item,
#endif
#ifdef HAVE_SCROBBLER
        lastfm_item,
#endif
        volume_limit, balance, crossfeed, crossfeed_delay, /* sound_menu.c  */
        surround, tape, afr_enabled,
        ipod_eq_row,                                /* eq_menu.c        */
#ifdef HAVE_BACKLIGHT
        backlight_timeout, backlight_folder, wake_screen_item,
        return_to_wps_item,
#endif
#ifdef HAVE_LCD_SLEEP_SETTING
        keep_picture_item,
#endif
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
        brightness_item,
#endif
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
        cover_colours_item, status_icons_item, angled_cover_item,
#endif
#if (CONFIG_BATTERY_MEASURE != 0)
        battery_percentage_item,
#endif
#ifdef HAVE_LCD_COLOR
        dark_theme_item,
#endif
        half_stars_item, appearance_menu,
        night_menu,                                 /* display_menu.c   */
        battery_capacity, ipod_keyclick_menu,       /* settings_menu.c  */
#ifdef HAVE_IDLE_SLEEP
        sleep_poweroff_item,
#endif
        sleep_timer_item, language_item, wps_menu_items, wps_menu_row,
#ifdef HAVE_TAGCACHE
        music_menu_items, music_menu_row, main_menu_items, main_menu_row,
#endif
        browse_themes;                              /* theme_menu.c     */

struct browse_folder_info {
    const char* dir;
    int show_options;
};
int browse_folder(void *param); /* in theme_menu.c as it is mostly used there */

#endif /* ! PLUGIN */
/* Volume Limit's screen, the stock 5G's; the volume capped by the limit
   chosen as it leaves (apps/gui/volume_limit.c) */
void volume_limit_screen(void);
int language_screen(void); /* settings_menu.c: the list of languages */
int turn_off(void); /* main_menu.c: Settings > Turn Off's action */
#ifdef HAVE_IDLE_SLEEP
int sleep_from_menu(void); /* main_menu.c: the main menu's Sleep */
#endif

#endif /*_EXPORTED_MENUS_H */
