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
#ifndef _MENU_SLIDESHOW_H_
#define _MENU_SLIDESHOW_H_

#include <stdbool.h>
#include "config.h"
#include "menu_cover.h"
#include "root_menu.h"
#include "photos_panel.h"

struct viewport;
struct screen;

/* The Music pane of a theme that has it (ui_theme_slideshow()), Classic
   (7G)'s first, as a stock iPod classic's: the albums' pictures one after
   another behind the pane, in a random order. Each moves in legs of 49.5 px
   in half-pixel steps, each leg one of eight ways the picture has room for
   (the classic's 320 px pictures every way, the Video's 240 px and the iPod
   photo's 176 px across only), a picture's first never the way of the one
   before it, nor after a still one the way of the last seen moving, then a
   cross-fade to the next. Its index of the pictures is made at Updating
   Library; its two pictures' memory is taken with the theme, only without
   music. Where Photos is, the Photos row's pane the same way with the
   photos' full-screen frames (HAVE_PHOTOS_SLIDES, photos_panel.h), across
   only and within the photo's picture, never moving over its black bars
   (one narrower than the pane stands with them at its sides), in the same
   two pictures' memory: black while one is to come, else the theme's own pane
   with its icon and count. So is the pane beside Photos' own menu, where
   it has one (HAVE_PHOTOS_MENU_SLIDES): each row's photos, an album's its
   own in its order. */
enum {
    MENU_SLIDESHOW_SHOWN = 1,
    MENU_SLIDESHOW_OWN,
};

#ifdef HAVE_MENU_SLIDESHOW
#if defined(HAVE_PHOTOS_MENU) && defined(HAVE_PHOTOS_PANEL)
#define HAVE_PHOTOS_SLIDES
#endif
/* the Video's and the classic's, whose frames are the screen's rows: the
   iPod photo's menu is of the screen's whole width */
#if defined(HAVE_PHOTOS_SLIDES) && defined(UI_MENU_PANE) \
    && !defined(PHOTOS_SLIDE_TURNED)
#define HAVE_PHOTOS_MENU_SLIDES
#endif

/* The index, at Updating Library: whether it's to be made again, as the
   database, its albums or their covers changed (current, its pictures are
   asked for again if none was found meanwhile); made, by the albums' covers
   (album_header_cover_song()), whatever the theme; and the covers changed
   (list_covers_forget()), made again at the next Updating Library */
bool menu_slideshow_stale(void);
void menu_slideshow_make(void (*progress)(int done, int total),
                         bool (*go_on)(void));
void menu_slideshow_forget(void);

/* %?LP: 1 (MENU_SLIDESHOW_SHOWN) it has a picture to show, the pane drawn
   with it; else 2, the theme's own pane. Asked, as the pane shows Music, its
   first picture is read. With Photos selected (MENU_PANEL_PHOTOS), and
   beside Photos' own menu, 1 too while a photo is to come, the pane black
   till it's read; 2 with none to come, the theme's icon and count */
int menu_slideshow_shows(void);
#ifdef HAVE_PHOTOS_MENU_SLIDES
/* Photos' own menu's row (photos_panel_slides()): the library's photos (key
   0), an album's from list (key > 0, in its order from its first), or the
   plugin's end (key < 0), after which nothing of list is read. True if the
   theme is to be drawn again for it: %?LP answers otherwise than as the
   skin last drew it, or the caption under the icon it shows is another
   (caption) */
bool menu_slideshow_photos(int key, const struct photos_slide *list,
                           int count, bool caption);
#endif
/* after the skin drew the viewport labelled "slideshow" whole: the frame
   of now in it, and the pane's place for the steps */
void menu_slideshow_draw(struct screen *display, const struct viewport *vp,
                         const char *label);

/* For menu_cover.c, whose scroll thread's hook, COP and reader it goes by:
   its pictures' memory as the theme and Album Art have it (and on the iPod
   photo Cover Beside Menu), taken only without music (the UI's thread);
   whether it's held; the hook's look, a
   step when one's due, the ticks until the next look; the step due as a
   list's frame is drawn, as menu_cover_frame_step(); no step until drawn
   again, as the skin's render begins or the pane hides (whether it was
   drawn till then is kept: the other row's picture is held on a row
   change only so); whether vp is its viewport, which is hidden, and its
   place; and the reader's part */
void menu_slideshow_memory(void);
bool menu_slideshow_held(void);
long menu_slideshow_tick(void);
void menu_slideshow_frame_step(void);
void menu_slideshow_stop(void);
bool menu_slideshow_hidden(const struct viewport *vp);
bool menu_slideshow_area(int *x0, int *y0, int *x1, int *y1);
/* the screen's rectangles of the pictures in the frame it drew last, each
   its own, the ground round it left out: the one shown's, and the next's
   as they cross-fade, in rect; how many, none if it isn't placed. Each has
   all the place's columns or its middle ones, so where two share a row the
   narrower's are within the wider's; and its share of 32 in the frame's
   mix: 32 alone, in a cross-fade the next one's that of the fade's frame
   and the shown one's the rest, the pane's ground the other's share where
   only one has the pixel. For the list's shadow, which darkens all of the
   pictures' part of a pixel, one by chance of the backdrop's colour too,
   and none of the ground's */
struct menu_slideshow_rect {
    short x0, y0, x1, y1;
    short share;
};
int menu_slideshow_pictures(struct menu_slideshow_rect rect[2]);
bool menu_slideshow_to_read(void);
void menu_slideshow_read(void);
void menu_slideshow_read_cancel(void);

/* menu_cover.c's, for it: a frame drawn in the pane x0 to x1, y0 to y1,
   sent to the display as Moving Cover's steps are; drawn on the UI's
   thread, the list's shadow over it again; rows of a frame drawn but not
   sent, the shadow over them in the framebuffer; whether the step before
   is sent; the CPU boosted while it moves; flash, or a disk that spins
   on; a thread slot for the reader beside the COP's */
void menu_cover_send_pane(int x0, int y0, int x1, int y1, long show_at);
void menu_cover_pane_anew(int x0, int y0, int x1, int y1);
void menu_cover_shadow_rows(int x0, int y0, int x1, int y1);
bool menu_cover_send_free(void);
void menu_cover_boost(bool on);
bool menu_cover_disk_free(void);
bool menu_cover_reader_slot(void);

#else
static inline bool menu_slideshow_stale(void) { return false; }
static inline void menu_slideshow_make(void (*progress)(int done, int total),
                                       bool (*go_on)(void))
{
    (void)progress; (void)go_on;
}
static inline void menu_slideshow_forget(void) {}
/* the theme's own pane, Photos' its icon and count */
static inline int menu_slideshow_shows(void) { return MENU_SLIDESHOW_OWN; }
static inline void menu_slideshow_draw(struct screen *display,
                                       const struct viewport *vp,
                                       const char *label)
{
    (void)display; (void)vp; (void)label;
}
#endif

#endif /* _MENU_SLIDESHOW_H_ */
