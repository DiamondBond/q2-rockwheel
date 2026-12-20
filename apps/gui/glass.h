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
#ifndef _GLASS_H_
#define _GLASS_H_

#include <stdbool.h>
#include "lcd.h"

/* Neo's large signs, named glass for the look they were first drawn in:
   flat now (themes/tools/neo_icons.py), each a 4-bit mask drawn in one
   paint, the storage ring's (ui_theme_sign_paint()): its parts in the
   paint whole, its parts behind at the ring's track's share of it over the
   ground. The paint is taken as a sign is drawn, so the signs take the
   user's tint and, where the theme takes a cover's, the cover's. Drawn on
   the main screen in its current viewport, over what is there; nothing is
   taken for it */
enum glass_sign {
    GLASS_SYNC,         /* Updating Library */
    GLASS_DRIVE,        /* Not Enough Space */
    GLASS_CAR,          /* the car's screen */
    GLASS_QUESTION,     /* a cover that can't be shown: the 320 x 240 screen's */
    GLASS_CHARGING,     /* empty, the bolt in the middle */
    GLASS_CHARGED,
    /* in Charging's box, which the charging screen puts together at the
       level (usb_screen.c): the charge whole, and the bolt's hole in it */
    GLASS_CHARGING_CHARGE,
    GLASS_CHARGING_HOLE,
    /* the USB connector: its top, and under it its cable or an arrow
       (glass_draw_connector()) */
    GLASS_USB_TOP,
    GLASS_USB_CABLE,
    GLASS_USB_ARROW,
    GLASS_SIGNS
};

#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP) && LCD_DEPTH == 16
/* whether the build has the sign: some are made for one screen's size */
bool glass_has(enum glass_sign sign);
/* the sign, its ink's top left at x, y */
void glass_draw(enum glass_sign sign, int x, int y);
/* the sign, its ink in the middle of the box */
void glass_draw_in(enum glass_sign sign, int x, int y, int w, int h);
/* a sign's stored box, which glass_draw() places by its ink's */
struct glass_box { int w, h, ink_x, ink_y, ink_w, ink_h; };
void glass_box_of(enum glass_sign sign, struct glass_box *box);
/* columns from..to of the sign's stored box, column from at x and the box's
   top at y, in the paint given */
void glass_draw_columns(enum glass_sign sign, int from, int to, int x, int y, unsigned paint);
/* the paint at the track's share over the ground, as a sign's parts behind
   are drawn */
unsigned glass_track(unsigned ground, unsigned paint);
/* the USB connector in the middle of the box, with its cable or its arrow */
void glass_draw_connector(bool arrow, int x, int y, int w, int h);
/* rows src_y on of a skin's picture of a large sign (%xG), its top left at
   x, y: its alpha in the paint, its colours not read */
void glass_draw_bitmap(const struct bitmap *bm, int src_y, int height, int x, int y);
#endif

#endif /* _GLASS_H_ */
