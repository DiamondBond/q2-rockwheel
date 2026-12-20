/***************************************************************************
*             __________               __   ___.
*   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
*   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
*   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
*   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
*                     \/            \/     \/    \/            \/
*
* Copyright (C) 2007 Jonathan Gordon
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
#ifndef __ROOT_MENU_H__
#define __ROOT_MENU_H__

#include "config.h"
#include "gcc_extensions.h"

/* Photos, in the main menu and its settings: its plugin is made for the iPod
   Video's and the iPod photo's screens and keys, and apps/plugins/SOURCES
   builds it there alone */
#if (CONFIG_KEYPAD == IPOD_4G_PAD) && (LCD_PIXELFORMAT == RGB565) \
    && (((LCD_WIDTH == 320) && (LCD_HEIGHT == 240)) \
        || ((LCD_WIDTH == 220) && (LCD_HEIGHT == 176)))
#define HAVE_PHOTOS_MENU
#endif

/* A screen asked for from within another (a menu of Now Playing's, a song's,
   Cover Flow's): the root loop opens it over that one, as an entry of the
   history of its own, once that one has left, as it leaves for Now Playing.
   Whether one is asked for: the screen asking leaves then. Cover Flow at the
   album playing, Up Next, a playlist's screen by its file, and the Music lists
   at the song playing, where it was started (Playing From), at a song by its
   file or its database index, at an artist (tag_virt_canonicalartist, by name)
   or at an album's songs (tag_album), by name and its album artist's seek (-1:
   by name alone), as Albums has the albums of a name apart */
bool root_menu_leave_asked(void);
void root_menu_ask_cover_flow(void);
void root_menu_ask_up_next(void);
void root_menu_ask_playlist(const char *file);
void root_menu_ask_go_to_playing(bool artist);
void root_menu_ask_playing_from(void);
void root_menu_ask_go_to_track(const char *path, bool artist);
void root_menu_ask_go_to_song(int idx, bool artist);
void root_menu_ask_go_to_name(int tag, const char *name);
void root_menu_ask_go_to_album(const char *name, int32_t artist);
/* Smart Mixes at the mix playing (smart_mix.h) */
void root_menu_ask_smart_mixes(void);
/* Cover Flow's Go to Artist, the song's file, as it quits: false if it isn't
   offered, as Cover Flow isn't open as the root loop's screen; with NULL, that
   alone. And Cover Flow's state as it quits, which it is opened with again
   from the history (the plugin's own words) */
bool root_menu_go_to_later(const char *path);
void root_menu_cover_flow_left(const char *state);
/* Now Playing's Menu goes back to Cover Flow, which opens over it as it is */
bool root_menu_back_to_cover_flow(void);
#ifdef HAVE_TAGCACHE
/* Play on an album (tag_album) or an artist Search found: its songs played as
   from its row in Albums or Artists, the lists left as they were. True if
   the music plays */
bool root_menu_play_found(int tag, const char *name, int32_t artist);
/* Music's lists open, on the screen or under a screen of theirs, as a held
   Select's menu */
bool root_menu_db_lists_open(void);
/* Settings > Music Menu > Group by Album Artist's callback: the lists of
   artists change, and where the lists were left in them with them, or where
   they are, on the screen under the Control Center (tree_db_lists_shown()) */
void root_menu_artists_grouping_changed(bool on);
/* and Music Menu > Compilations', which Artists' rows go by; and the same
   only if it changed since the last call, as settings applied from a .cfg
   or a reset, which call no callback */
void root_menu_compilations_changed(bool on);
void root_menu_compilations_check(void);
#endif
void root_menu(void) NORETURN_ATTR;
/* Whether Now Playing has a song: one playing or paused, one stopped at a
   place to resume, or a list played to its end, which starts again from its
   first. The main menu has its row then, and holding Play goes there,
   showing a song stopped paused (wpsscrn()) */
bool now_playing_available(void);
/* the boot screen to save at the power-off, before the status is saved */
void root_menu_power_off(void);
/* The boot is over and no step of Updating Library runs: an accessory may
   have the saved playlist loaded (iap-core.c) */
bool root_menu_playlist_ready(void);
#ifdef HAVE_TAGCACHE
/* the boot logo and the import's progress, while there is an import: true
   if a screen showed or the library changed, for the screen under it to be
   drawn again */
bool show_library_update(void);
/* the bytes of text's first line in width in font: up to a space, or the
   characters that fit in a line with none */
int text_line_bytes(const unsigned char *text, int width, int font);
/* The menu language just chosen: the library sorted for its alphabets at
   once, if they come first otherwise; true if it was */
bool library_language_changed(void);
void library_language_stop_music(void);
/* and the same for Settings > Use Sort Fields, by its row, a reset or a
   .cfg, as Updating Library's "Sorting Library" */
bool library_sort_fields_changed(void);
void library_sort_fields_stop_music(void);
/* After USB, once the screen it came in has closed: from within a plugin's,
   it took the plugins' buffer from under the plugin itself */
void library_update_after_usb(void);
/* the disk's free clusters counted again, if that's owed, as a step of
   Updating Library would be (free_space.h): USB or a switch off, come
   meanwhile, answered after it; true if USB was */
bool library_free_recount(void);
/* After it, if it didn't answer USB: Cover Flow's slides a making left to
   finish, then the library's check, on one Updating Library; else the
   library's check, or an import USB stopped, and its Updating Library if it
   finds a change; else About's count of the disk's use, which that screen
   would have made. As show_library_update()'s */
bool library_check_after_usb(void);
/* on that screen, for a plugin working at the end of it: total is 0 when it
   only says that it still works */
void library_update_progress(int done, int total);
void library_update_covers_progress(int done, int total);
/* the covers' count on the step's screen: songs, or albums, done of
   total; none for a total of 0 */
void library_update_covers_count(int done, int total, bool songs);
/* USB or power off, come meanwhile: answered once Updating Library is over */
void library_update_hold(long event);
/* In the loops of the library's work that has no progress of its own: a
   time check, and the turn of Updating Library's screen when one is due
   (the Classics' arrows), only while that screen is up: its words set,
   which are cleared as each of its screens ends and, in its own loops,
   before an event is answered under it; on the thread that drew it, and
   the screen usb_screen.c drew last its own. Nothing is drawn over
   another screen */
void library_update_poll(void);
void library_update_songs_progress(int done, int total);
/* Work of the library's done at once on a screen of its own, the bar by
   the work's progress(): as the car's table is made when iPhone Mode is
   chosen, music maybe playing, or at an Updating Library that showed
   nothing, as after USB, and its copy can't stand for it
   (firmware/usbstack/iap2/library.c). The screen is the car's in the
   theme's look (usb_screen.c's car_screen_show()), which every theme has.
   Nothing else of the update runs, and no event is
   read meanwhile but by the work itself, as Updating Library's go_on given
   it after USB reads them: presses dropped, USB and a switch off held for
   that screen to answer. The presses and wake-ups left at its
   end are dropped too, their releases and the system's events kept. On the
   UI thread; the screen under it is the caller's to draw again, whole. Each
   is counted: a menu doesn't slide back off that screen to its list
   (menu.c), which comes up whole. */
void library_work_shown(void (*work)(void (*progress)(int done, int total)));
unsigned int library_work_screens(void);
#else
/* without the library's screens, nothing to turn (playlist.c's polls) */
static inline void library_update_poll(void) {}
#endif
struct menu_table {
    char *string;
    const struct menu_item_ex *item;
};

struct menu_table *root_menu_get_options(int *nb_options);

enum {
    /* from old menu api, but still required*/
    MENU_ATTACHED_USB = -10,
    MENU_SELECTED_EXIT = -9,

    GO_TO_ROOTITEM_CONTEXT = -5,
    GO_TO_PREVIOUS_MUSIC = -4,
    GO_TO_PREVIOUS_BROWSER = -3,
    GO_TO_PREVIOUS = -2,
    GO_TO_ROOT = -1,
    GO_TO_FILEBROWSER = 0,
#ifdef HAVE_TAGCACHE
    GO_TO_DBBROWSER,
#endif
    GO_TO_WPS,
    GO_TO_MAINMENU,
#ifdef HAVE_RECORDING
    GO_TO_RECSCREEN,
#endif
#if CONFIG_TUNER
    GO_TO_FM,
#endif
    GO_TO_RECENTBMARKS,
    GO_TO_PLUGIN,
    /* Do Not add any items above here unless you want it to be able to 
       be the "start screen" after a boot up. The setting in settings_list.c
       will need editing if this is the case. */
    GO_TO_BROWSEPLUGINS,
    GO_TO_TIMESCREEN,
    GO_TO_PLAYLISTS_SCREEN,
    GO_TO_PLAYLIST_VIEWER,
    GO_TO_SYSTEM_SCREEN,
    GO_TO_SHORTCUTMENU,
    GO_TO_EXTRAS,
#ifdef HAVE_TAGCACHE
    GO_TO_SHUFFLE_SONGS, /* an action, not a screen to come back to */
    GO_TO_SHUFFLE_ALBUMS, /* as well */
#endif
    GO_TO_PHOTOS,
#ifdef HAVE_TAGCACHE
    GO_TO_SEARCH, /* in Music, a screen of its own */
    /* sections of Music added to the main menu by Settings > Main Menu;
       Search and Playlists are the screens above */
    GO_TO_COVER_FLOW,
    GO_TO_ARTISTS,
    GO_TO_ALBUMS,
    GO_TO_SONGS,
    GO_TO_PODCASTS,
    GO_TO_GENRES,
    GO_TO_COMPOSERS,
    GO_TO_AUDIOBOOKS,
    GO_TO_COMPILATIONS, /* its number is kept */
    GO_TO_HISTORY, /* Listening History, a screen of its own as Search */
    GO_TO_SMART_MIXES, /* in Music, a screen of its own, as Search; last, as
                          it came last */
#endif
};
#ifndef PLUGIN
extern struct menu_item_ex root_menu_;

void root_menu_load_from_cfg(void* setting, char *value);
char* root_menu_write_to_cfg(void* setting, char*buf, int buf_len);
void root_menu_set_default(void* setting, void* defaultval);
bool root_menu_is_changed(void* setting, void* defaultval);
#endif


#endif /* __ROOT_MENU_H__ */
