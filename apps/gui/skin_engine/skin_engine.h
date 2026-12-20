/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2007 Nicolas Pennequin
 * Copyright (C) 2009 Jonathan Gordon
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

#ifndef _SKIN_ENGINE_H
#define _SKIN_ENGINE_H

#ifndef PLUGIN

#include "tag_table.h"
#include "screen_access.h"

enum skinnable_screens {
    CUSTOM_STATUSBAR,
    WPS,
#if CONFIG_TUNER
    FM_SCREEN,
#endif
#ifdef HAVE_RECORDING
    RECORDING_SCREEN,   /* none unless a theme sets one */
#endif

    SKINNABLE_SCREENS_COUNT
};

struct skin_stats;
struct skin_viewport;
struct gui_wps;

#ifdef HAVE_TOUCHSCREEN
int skin_get_touchaction(struct gui_wps *gwps, int* edge_offset);
void skin_disarm_touchregions(struct gui_wps *gwps);
#endif

/* A picture the status bar's skin loaded, by its label, for the firmware to
   draw itself (Quick Scroll's key, line.c): NULL if the skin has none such.
   Its data moves with the skin's memory: take it again each time it is drawn */
const struct bitmap *skin_image(const char *label);
#if LCD_DEPTH >= 16
/* The status bar skin's backdrop, the lists', as loaded: the status line's
   rows at its top; NULL for none */
const fb_data *skin_status_backdrop(void);
#endif
/* The volume as Now Playing's volume bar has it, 0 to 1000 */
int skin_volume_share(void);
/* Now Playing's volume bar (%pv) drawn as its skin has it from x, y of the
   screen, width wide, its first rows rows, filled fill columns: its fill
   picture, then its track, its own picture or Now Playing's backdrop where
   the bar stands. Of another width than its picture, the picture's ends at
   its ends: narrower, each half of it is that end of the picture; wider, the
   picture's middle column fills the room between. False, nothing drawn, if
   Now Playing has no bar (Dieter's volume is a knob): the brightness slider
   (brightness_strip.c), Volume Limit's screen (volume_limit.c) */
bool skin_volume_bar_draw(int x, int y, int width, int rows, int fill);
/* the rows of that bar, its picture's height; 0 for none */
int skin_volume_bar_rows(int width);
/* where that bar stands in Now Playing, its width and its rows: false for
   none */
bool skin_volume_bar_place(int *x, int *y, int *width, int *rows);
/* the colour of its fill, a theme's tone's where it takes one: false for
   none */
bool skin_volume_bar_colour(unsigned *colour);
/* A picture of Now Playing's by its label, as its speakers ("v", "V"), and
   where it stands on the screen there: NULL if it has none. Its data moves
   with the skin's memory: take it again each time it is drawn */
const struct bitmap *skin_volume_image(const char *label, int *x, int *y);

/* Do a update_type update of the skinned screen */
void skin_update(enum skinnable_screens skin, enum screen_type screen,
                 unsigned int update_type);
void skin_update_volume(enum skinnable_screens skin, enum screen_type screen);
/* Dieter's half lamp at a step of its flicker (rating_lamp.h): it alone */
void skin_update_lamp(enum skinnable_screens skin, enum screen_type screen);
/* the volume changed: its bar drawn, now or at its frame's time */
void skin_volume_changed(enum skinnable_screens skin, enum screen_type screen);
void skin_mark_dirty(enum screen_type screen);
/* the covers of the database's songs made again (itunesdb.h) */
void skin_forget_db_art(void);
bool skin_is_dirty(enum screen_type screen);
void skin_forget_shown(void);
bool skin_has_sbs(struct gui_wps *gwps);


/* load a backdrop into the skin buffer.
 * reuse buffers if the file is already loaded */
char* skin_backdrop_load(char* backdrop, char *bmpdir, enum screen_type screen);
bool skin_backdrop_init(void);
int skin_backdrop_assign(char* backdrop, char *bmpdir,
                          enum screen_type screen);
bool skin_backdrops_preload(void);
void skin_backdrop_show(int backdrop_id);
struct wps_data;
int skin_shown_backdrop(const struct wps_data *data);
const fb_data *skin_backdrop_buffer(int backdrop_id);
/* the same, where one skin alone loaded it and may draw into it: NULL where
   another uses the same picture */
fb_data *skin_backdrop_own_buffer(int backdrop_id);
#ifdef HAVE_ALBUMART
/* A %Cd's handle, or SKIN_ART_KEPT for the cover shown until the next one is ready */
#define SKIN_ART_KEPT (-2)
/* or for the cover beside the menus, made for it */
#define SKIN_ART_MENU (-3)
/* or none, in Now Playing: the theme's placeholder in its place, if it has one */
#define SKIN_ART_NONE (-4)
int skin_art_handle(const struct wps_data *data, int index, int handle);
bool skin_art_found(const struct wps_data *data, int handle);
bool skin_art_available(int handle);
/* Now Playing's lyrics' header, a theme's (Classic (7G)'s, as a stock
   classic's), its pieces at the places of the skin's viewports labelled
   "lyricshead" (its height), "lyricscover" (the cover, flat, scaled into
   it), "lyricsalbum" and "lyricsartist" (their names in their fonts and
   colours) and "lyricsstars" (the picture "R" at the song's rating), as
   they stand with the text's top in view: its height, 0 for none; and the
   pieces drawn dy lower, within clip, the lyrics' viewport, which is the
   display's again after */
int skin_lyrics_head(void);
void skin_lyrics_head_draw(struct screen *display, struct viewport *clip, int dy);
/* Now Playing's idle clock, a theme's (Classic (7G)'s, as a stock
   classic's): whether its skin has one, the viewport labelled "idleclock";
   and all of the main screen drawn as it, not updated: the ground in the
   viewport's background colour, time in its font and colour, centred in it
   on its top, and the skin's pictures "idleplay" and "idlebattery" at their
   places, "idlecharge" to the battery's level (0-100, below 0 none) and
   "idleroom" past it */
bool skin_idle_clock(void);
void skin_idle_clock_draw(struct screen *display, const char *time, int level);
bool skin_art_colours_update(const struct wps_data *data);
/* For those colours (cover_palette.c), the cover shown from the library
   (COVER_ART_BY_COLOUR): the pixels of its copy that Now Playing's cover
   draws, read now if they aren't yet, as that draw would next where the
   theme draws it (a view without that cover still reads it, once a cover);
   NULL if none */
const fb_data *skin_db_art_pixels(int *width, int *height);
/* Now Playing in its track's section, for Multicolor's colours
   (ui_theme_set_section()): true if they changed, and in a theme with a
   tone a cover's colours made on the old ground are to be made again */
bool skin_section_update(void);
/* The tone has changed in a theme whose surfaces take one: every
   viewport of the main screen's loaded skins gets its background in it */
void skin_surfaces_changed(void);
/* A page's colours came onto the lists' status line or went, in a theme
   without a tone (cover_palette_status_fill()): its viewports get their
   backgrounds by skin_surface() again */
void skin_status_surfaces_changed(void);
/* a viewport's background in the tone: Now Playing's status line may keep
   the user's colour under a cover's; the lists' a page's colours flat
   (cover_palette_status_surface()) */
struct viewport;
unsigned skin_surface(const struct wps_data *data, const struct viewport *vp,
                      unsigned plain);
bool skin_art_kept_expired(void);
#endif
void skin_backdrop_load_setting(void);
void skin_backdrop_unload(int backdrop_id);
#define BACKDROP_BUFFERNAME "#backdrop_buffer#"
void skin_backdrop_set_buffer(int backdrop_id, struct skin_viewport *svp);

/* Enter button loop updating peak meter at a high refresh rate; click and
   click_data the keyclick's callback for its actions (keyclick_set_callback()),
   NULL for none */
int skin_wait_for_action(enum skinnable_screens skin, int context, int timeout,
                         bool (*click)(int action, void *data),
                         void *click_data);

struct gui_wps *skin_get_gwps(enum skinnable_screens skin, enum screen_type screen);
/* Whether a skin file was loaded for the screen - false when it has none, or
 * only a built-in default */
bool skin_has_file(enum skinnable_screens skin, enum screen_type screen);
/* whether it is that skin's, of a screen; without loading it */
struct wps_data;
bool skin_data_is(const struct wps_data *data, enum skinnable_screens skin);
/* The area a skin sets aside for the screen's own list, %Vi(-,...), or NULL
 * if it has none */
struct viewport *skin_get_info_vp(enum skinnable_screens skin,
                                  enum screen_type screen);
void gui_sync_skin_init(void);

bool skin_do_full_update(enum skinnable_screens skin, enum screen_type screen);
void skin_request_full_update(enum skinnable_screens skin);
void skin_request_update_locked(bool locked);

bool dbg_skin_engine(void);

void skin_reload_while_playing(void);

#endif /* !PLUGIN */
#endif
