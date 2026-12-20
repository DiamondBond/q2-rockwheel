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
#ifndef _BRIGHTNESS_STRIP_H_
#define _BRIGHTNESS_STRIP_H_

#include <stdbool.h>
#include "config.h"

#ifdef HAVE_BACKLIGHT_BRIGHTNESS
#ifdef HAVE_LCD_COLOR
/* Settings > Brightness: a slider screen laid out as Volume Limit's, its
   text over the bar in Volume Limit's row, the suns at its speakers' places,
   no number. The wheel sets it at once; Select or Menu leaves with it so,
   held Menu for the main menu. True if USB was connected meanwhile, as
   option_screen() */
bool brightness_slider_screen(void);
/* while it shows: Select and Menu together don't open the Control Center
   over it (action.c) */
bool brightness_slider_shows(void);
#else
/* a greyscale screen, the iPod 4G's, has the setting's list of values
   (option_select.c), as before */
static inline bool brightness_slider_shows(void) { return false; }
#endif

/* A brightness as its rows show it, the setting's value being the level: a
   percent of MAX_BRIGHTNESS_SETTING, rounded, the least 3% on either iPod */
static inline int brightness_percent(int level)
{
    return (level * 100 + MAX_BRIGHTNESS_SETTING / 2) / MAX_BRIGHTNESS_SETTING;
}
#endif

#endif /* _BRIGHTNESS_STRIP_H_ */
