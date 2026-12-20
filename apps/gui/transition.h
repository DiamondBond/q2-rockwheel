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
#ifndef _TRANSITION_H_
#define _TRANSITION_H_

#include "config.h"
#include "lcd.h"

/* The slide between two screens, as on a stock iPod: the new one comes in
   from the right going into a menu, and from the left going back.
   transition_begin() keeps what the screen shows and holds the display while
   the next screen is drawn; get_action() runs the slide once it's waited for,
   with that screen drawn in full. */
enum transition_dir {
    TRANSITION_FORWARD,
    TRANSITION_BACK,
};

#if LCD_DEPTH == 16 && LCD_STRIDEFORMAT != VERTICAL_STRIDE && !defined(BOOTLOADER)
void transition_begin(enum transition_dir dir);
/* the same from a screen of the whole width, whatever the list's is: a
   plugin's last frame, kept as it ends (plugin_load_slide_off()) */
void transition_begin_wide(enum transition_dir dir);
/* Now Playing's view changed, in a theme whose views slide as a stock
   iPod's (UI_METRIC_NP_SLIDE): the rows from top down, as shown, slide out
   to the left as the view drawn next comes in from the right, at the
   theme's pace. strip: only what the skin drew over its backdrop there
   moves, the backdrop, a cover's reflection in it, staying */
void transition_begin_view(int top, bool strip);
/* Now Playing's idle clock (wps.c), in such a theme, all of the screen as
   shown: coming in, the clock drawn next comes from the left, pushing it off
   to the right, as a Menu step back; going, Now Playing drawn next comes
   from the right over it, as a stock classic's does on the first press */
void transition_begin_clock(bool in);
/* A band over a list going or coming back, as Search's letters
   (music_search.c): rows y to y + h of the screen with it, its list under
   it there and at y without it. Going (up), the band slides up off the
   screen as the list drawn next comes up after it; coming back, the band
   drawn next comes down from the top, pushing the list shown down. foot:
   the rows at the bottom under the list drawn next, which stay as drawn.
   pitch: the list's rows; spread: how many of the first of them are a
   pixel row higher at their top without the band (list_row_spread()), as
   they become while it goes and stop being while it comes. At a menu
   slide's pace; anything in the button queue (a key, the wheel, an event)
   ends it at once. None while the display is dark: the screen drawn next
   shows as it is */
void transition_begin_band(int y, int h, int foot, int pitch, int spread,
                           bool up);
void transition_run(void);
/* begun, and not run yet: the screen being drawn is to slide in */
bool transition_pending(void);
/* begun, and not over yet */
bool transition_active(void);
/* the display as drawn, without a slide, as before a plugin loads */
void transition_cancel(void);
/* no slide, and what was drawn since it began not shown: the screen stays as
   it was until the next update */
void transition_drop(void);
/* the next screen comes later than most, as Now Playing after a song is
   chosen: the slide waits for it this long from now */
void transition_wait(long ticks);
/* Between slides, one of their two screens' memory lent, of LCD_WIDTH *
   LCD_HEIGHT pixels: the framebuffer kept there while the theme's title bar
   is drawn for a plugin (sb_skin_title_bar()). NULL while a slide is begun
   or running, a screen kept (transition_keep()) or the memory lent to the
   Control Center. The borrower gives it back before anything can begin
   one */
fb_data *transition_spare(void);
/* The Control Center's (control_center.c), for as long as it shows: the
   first of them, for the screen under it, and the second in *second, for
   its frame as it slides (transition_shade()); no slide begins until
   they're given back. NULL
   while a slide is begun or running; with a screen kept for a plugin's
   open, the first is the second and *second NULL */
fb_data *transition_lend(fb_data **second);
void transition_give_back(void);
/* The Control Center's slides, with the memory lent. As it opens,
   transition_shade_hold() keeps the display as it is while its first
   frame is drawn, then transition_shade(over, under, true) brings that
   frame, all of the screen in over, down from the top over the screen
   under it, in under. As it closes over the screen given back as it was,
   the display held again while that is drawn: transition_shade(over,
   under, false) takes the frame it showed, in over, back up off that
   screen, in under. Either way the framebuffer holds the last frame
   already. At a menu slide's pace; at once if the hold had lapsed, or with
   the display asleep or dark. Where the screen under it draws itself again
   instead, in a theme changed in it: transition_give_back_shade(), its
   frame in the first, gives the memory back and begins the slide up off
   the screen drawn next, as transition_begin() does */
void transition_shade_hold(void);
void transition_shade(const fb_data *over, const fb_data *under, bool down);
void transition_give_back_shade(void);
/* A plugin that opens over the screen shown, a list beside the theme's pane
   (plugin_load_slide_off()), as stock 2.0.5's Cover Flow does:
   transition_keep() keeps that screen as the plugin loads. The plugin draws
   its first frame without showing it, and transition_open() shows it with
   the doors: the kept list leaves to the left with its shadow, the pane to
   the right, both faster as they go, and between them the new frame at
   rest. It returns false, the frame shown at once, with nothing kept.
   transition_close() as the plugin ends: with back, its last frame, as
   shown, slides back off to the list it opened over as Classic (7G)'s slides
   back to a list beside the pane do, in any theme; nothing kept after it */
void transition_keep(void);
bool transition_open(void);
void transition_close(bool back);
#else
static inline void transition_begin(enum transition_dir dir) { (void)dir; }
static inline void transition_begin_wide(enum transition_dir dir) { (void)dir; }
static inline void transition_begin_view(int top, bool strip) { (void)top; (void)strip; }
static inline void transition_begin_clock(bool in) { (void)in; }
static inline void transition_begin_band(int y, int h, int foot, int pitch,
                                         int spread, bool up)
{ (void)y; (void)h; (void)foot; (void)pitch; (void)spread; (void)up; }
static inline void transition_run(void) {}
static inline bool transition_pending(void) { return false; }
static inline bool transition_active(void) { return false; }
static inline void transition_cancel(void) {}
static inline void transition_drop(void) {}
static inline void transition_wait(long ticks) { (void)ticks; }
static inline fb_data *transition_spare(void) { return NULL; }
static inline fb_data *transition_lend(fb_data **second) { *second = NULL; return NULL; }
static inline void transition_give_back(void) {}
static inline void transition_shade_hold(void) {}
static inline void transition_shade(const fb_data *over, const fb_data *under, bool down)
{ (void)over; (void)under; (void)down; lcd_update(); }
static inline void transition_give_back_shade(void) {}
static inline void transition_keep(void) {}
static inline bool transition_open(void) { lcd_update(); return false; }
static inline void transition_close(bool back) { (void)back; }
#endif

#endif /* _TRANSITION_H_ */
