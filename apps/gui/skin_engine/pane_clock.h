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
#ifndef _PANE_CLOCK_H_
#define _PANE_CLOCK_H_

#include <stdbool.h>
#include "screen_access.h"

/* The Extras pane's clock on the Video and the iPod photo. Classic (7G)'s,
   Classic's and Dieter's: a skin viewport labelled "paneclock" holds the
   clock's face, a picture of the skin's, and the firmware draws the hands
   over it, as they turn with the time, in Classic (7G)'s geometry (the
   photo's at its pane's scale), their colours by the theme and its look.
   Modern's and Neo's: a viewport labelled "panetime" holds the time in
   digits, the skin's text. The skin engine draws either viewport
   whole again as the minute turns, and in a full redraw; a part update
   between leaves it alone */

/* whether the viewport of this label is the clock, drawn for another minute
   than now's */
bool pane_clock_due(const char *label);
/* whether it is the clock: drawn only whole, as a face drawn again in a part
   update would cover the hands, and the time changes only with the minute */
bool pane_clock_is(const char *label);
/* before the viewport is drawn whole, if it's the clock: the time it is drawn
   for, its minute recorded as drawn. Its text may show a later minute, if
   the time turns while it is drawn, which leaves it due again; never an
   earlier one */
void pane_clock_begin(struct screen *display, const char *label);
/* after the viewport is drawn whole, if it's the clock with hands: the hands
   over its face, at the time pane_clock_begin() took */
void pane_clock_draw(struct screen *display, const struct viewport *vp,
                     const char *label);

#endif /* _PANE_CLOCK_H_ */
