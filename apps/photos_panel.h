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
#ifndef _PHOTOS_PANEL_H_
#define _PHOTOS_PANEL_H_

#include <stdbool.h>
#include <stdint.h>
#include "rbpaths.h"
#include "lcd.h"
#include "gui/ui_theme.h"

/* The Photos pane, where the main menu has its pane (ui_theme.h; Classic
   (5G)'s has none): beside the main menu's Photos row, and on the Video and
   the classic beside Photos' own menu too (UI_MENU_PANE); the iPod photo's
   own menu is of the screen's whole width. The photos' slideshow
   (menu_slideshow.h), or the theme's icon and the count below. */
#if defined(UI_MENU_PANE) || defined(UI_MAIN_MENU_PANE)
#define HAVE_PHOTOS_PANEL
#endif

/* How many photos Finder has synced, from the header of the database */
int photos_count(void);

/* The same, remembered, for what the theme shows: read at Updating Library
   (root_menu.c), while the disk spins, and not as the theme first shows it;
   again once the database is another */
int photos_panel_count(void);

/* Whether the list of the photos' screens below (HAVE_PHOTOS_SLIDES) is of
   another database than there is now */
bool photos_panel_stale(void);

/* At Updating Library: the list made again if it's stale */
void photos_panel_update(void);

/* At the library check, while the disk spins, once a boot: the files the
   collages of earlier builds left, which the firmware no longer reads,
   deleted, without Updating Library's screen. health.log says it if all
   went, or how many are left, which the next boot tries again. */
void photos_panel_old_files_remove(void);

/* The main menu's Photos pane, where the theme has the slideshow
   (menu_slideshow.h, HAVE_PHOTOS_SLIDES): each photo's full-screen frame as
   Finder stores it, black bars and all, the iPod Video's and the classic's
   320x240 (1024), the iPod photo's 220x176 (1013), whose rows are its
   columns or the screen's, little- or big-endian. Listed at Updating Library
   in PHOTOS_SLIDES_FILE, in the order of the database's list of images, by
   the stamp of the database it was made of and of the frames' files in
   Thumbs: a photo whose frame its file doesn't hold whole, as after a sync
   that wrote the database but not all the frames, left out, its file's
   size read then from the folder's listing; made again as either stamp
   changes, so frames written later are listed then. On the iPod photo with
   the way its frames lie, told then by the first photos as plugins/photos.c
   tells it (photos_panel.c), else the description's, a quarter
   anticlockwise. */
#define PHOTOS_SLIDES_FILE ROCKBOX_DIR "/photos_slides.idx"
#if (LCD_WIDTH == 320) && (LCD_HEIGHT == 240)
#define PHOTOS_SLIDE_FORMAT 1024
#else
#define PHOTOS_SLIDE_FORMAT 1013
#define PHOTOS_SLIDE_TURNED
/* stored rows read at a time into the stage below, each a column of the
   screen when the frames are turned */
#define PHOTOS_SLIDE_STAGE_ROWS 16
#define PHOTOS_SLIDE_STAGE_BYTES (PHOTOS_SLIDE_STAGE_ROWS * LCD_HEIGHT \
                                  * (int)sizeof(fb_data))
#endif
#define PHOTOS_SLIDE_W LCD_WIDTH
#define PHOTOS_SLIDE_H LCD_HEIGHT

/* the list's identity, other each time Updating Library finds it current or
   makes it: the order through it begins again and a list found without a
   photo to show is asked again */
unsigned photos_slides_id(void);

/* the list's making: other only as Updating Library makes it anew, not as
   it finds it current; the photos read of the one before, which may be gone
   from it, aren't shown any more (menu_slideshow.c) */
unsigned photos_slides_made(void);

enum photos_slide_result {
    PHOTOS_SLIDE_READ,      /* the frame in pixels, upright, the screen's rows */
    PHOTOS_SLIDE_NONE,      /* no list, none in it, or of another database */
    PHOTOS_SLIDE_FAILED,    /* the frame not read, or not whole in its file */
    PHOTOS_SLIDE_GIVEN_UP,  /* go_on() said no */
};
/* On the album cover reader's thread: the photo pick() takes of the list's
   count (0 to count - 1) into pixels, PHOTOS_SLIDE_W by PHOTOS_SLIDE_H; the
   iPod photo's through stage, PHOTOS_SLIDE_STAGE_BYTES. go_on() is asked
   between the parts it's read in, and lets the other threads run. Read from
   the list's file and the frame's alone, nothing of them kept. */
int photos_slide_read(uint32_t (*pick)(uint32_t count, unsigned id),
                      fb_data *pixels, fb_data *stage, bool (*go_on)(void));

/* A photo's frame of PHOTOS_SLIDE_FORMAT: where it is, in
   Thumbs/F<format>_<file>.ithmb. The list's entries (photos_panel.c), and
   those of an album Photos' own menu lists (photos_panel_slides()) */
struct photos_slide {
    uint32_t offset;
    uint32_t file;
};
/* Where the frames are the screen's rows, the Video's and the classic's: the
   one at slide into pixels, as photos_slide_read() reads the one it picks,
   *slide taken before anything is read */
#ifndef PHOTOS_SLIDE_TURNED
int photos_slide_read_at(const struct photos_slide *slide, fb_data *pixels,
                         bool (*go_on)(void));
#endif

/* Photos' own menu, from the Photos plugin, which calls it on the UI's
   thread as each row is selected: the photos of the row in the pane beside
   it, as the main menu's Photos row has them (menu_slideshow.c), where the
   menu has the pane. Key 0 for Photo Library and Slideshow Settings: the
   library's, from the list above in its random order. Key > 0 an album's,
   other for each album: list its count frames in the album's order, in the
   plugin's memory, read from the first until the next call; photos the
   album's own count for the caption under the theme's icon, the frames
   listed being those the photos have. No frames: the icon and that count,
   "No Photos" with none. The theme is drawn again, unshown, only if it shows
   otherwise now (%?LP, or the caption with the icon): the list beside it
   drawn next goes on the screen with it. Key < 0 as the plugin ends, and
   once more after it (plugin_load()): nothing of the plugin's memory read
   any more when it returns, the caption the library's again. */
void photos_panel_slides(int key, const struct photos_slide *list, int count,
                         int photos);
/* the count for the theme's caption: the album's, or the library's */
int photos_panel_shown_count(void);

#endif /* _PHOTOS_PANEL_H_ */
