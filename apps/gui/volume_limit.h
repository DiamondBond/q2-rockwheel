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
#ifndef _VOLUME_LIMIT_H_
#define _VOLUME_LIMIT_H_

#include <stdbool.h>
#include "config.h"
#include "lcd.h"

/* Volume Limit's layout (volume_limit.c), which Settings > Brightness takes
   too (brightness_strip.c): the bold text over a row at the foot, the row
   Now Playing's volume bar as Now Playing has it, Classic's wider, Dieter's
   a plain one, with Now Playing's speakers ("v" and "V") where its skin has
   them, Classic's at the bar's ends */
struct volume_limit_row {
    int x, y, width, rows;  /* the bar */
    bool plain;             /* a bar of the theme's colours: no Now Playing one */
    const struct bitmap *speaker[2];
    int speaker_x[2], speaker_y[2];
    int top, bottom;        /* all of it, in the screen's rows */
    int triangle;           /* Volume Limit's mark's width, its rows half of it */
};

/* the row as the theme has it now: its pictures are in the skin's memory,
   which moves, so it is made again each time it is drawn */
void volume_limit_row(struct volume_limit_row *r);
/* its bar from x to x + fill filled, the rest its track */
void volume_limit_bar(const struct volume_limit_row *r, int fill);
/* the text, bold in vp's font, in lines broken at spaces as wide as vp less
   the margins, each centred, the lines in the middle of the room between
   vp's top and the row's, a little higher; drawn in vp, which is set */
void volume_limit_text(const struct viewport *vp, const char *text,
                       const struct volume_limit_row *r);

/* The theme's bar of a part done, one look wherever it shows: the Control
   Center's page 1 (control_center.c), Listening History's while its report
   is made, Classic (5G)'s Updating Library's (classic_power.c). The last
   two THEME_BAR_WIDTH wide */
#ifdef UI_220X176
#define THEME_BAR_WIDTH 140
#else
#define THEME_BAR_WIDTH 204
#endif
/* its rows width wide: Now Playing's volume bar's body, or the plain
   bar's where Now Playing has none (Dieter's knob) */
int theme_bar_rows(int width);
/* it from x, y of the screen, width wide, in rows rows, its first fill
   columns filled: Now Playing's volume bar in the theme's colours, a
   hairline round Classic's (and Classic (5G)'s and 7G's) in the row and
   column outside it, so that its light track holds on a light ground; or
   Volume Limit's plain bar (volume_limit_bar()). The viewport, colour and
   draw mode set before stay set */
void theme_bar_draw(int x, int y, int width, int rows, int fill);

#endif /* _VOLUME_LIMIT_H_ */
