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
/* The brightness strip at the foot of the screen, over whatever shows: the
   status line's ground, a small sun, the bar, a large sun. The wheel sets
   the brightness at once, a step of MIN..MAX_BRIGHTNESS_SETTING a step of
   it, with the clicker's click as a list's; it goes 2 s after the last turn,
   or at a press, which clicks and does nothing else but for a remote's
   volume. Select and Menu pressed together open it where Settings >
   Brightness Shortcut is on (action.c), and Now Playing's menu's Brightness
   over Now Playing.

   It runs on the caller's thread until it goes, the UI's, inside
   get_action(): nothing else draws meanwhile. The rows under it are kept in
   the slides' spare memory (transition_spare()) and put back as they were;
   it sends only its own rows to the display, owning its updates while it
   shows, so that neither another thread's nor the pane's shadow
   (lcd_update_filter) come over it.

   held: the buttons down as it opens, whose repeats and releases it takes
   too, 0 for none. What get_action() is to give comes back:
   - a system event that came while it showed or while buttons were still
     down after: at once, the event closing it, buttons maybe still held;
   - else, once every button is up, ACTION_REDRAW if the brightness changed,
     for a screen that shows its number, or ACTION_NONE.
   A remote's volume button pressed while it shows closes it and comes back
   in *pass, with the strip's own buttons up, for get_action() to take as
   that press, as if the strip hadn't been there; else *pass is BUTTON_NONE */
int brightness_strip_run(int held, int *pass);

/* Now Playing's menu's Brightness: the strip over Now Playing as it shows
   again, within 2 s */
void brightness_strip_ask(void);
/* that asked for and due: on Now Playing (wps); once */
bool brightness_strip_due(bool wps);

/* Settings > Brightness: a slider screen laid out as Volume Limit's, its
   text over the bar in Volume Limit's row, the suns at its speakers' places,
   no number. The wheel sets it at once; Select or Menu leaves with it so,
   held Menu for the main menu. True if USB was connected meanwhile, as
   option_screen() */
bool brightness_slider_screen(void);
/* while it shows: Select and Menu together don't open the strip over it */
bool brightness_slider_shows(void);

/* A brightness as its rows show it, the setting's value being the level: a
   percent of MAX_BRIGHTNESS_SETTING, rounded, the least 3% on either iPod */
static inline int brightness_percent(int level)
{
    return (level * 100 + MAX_BRIGHTNESS_SETTING / 2) / MAX_BRIGHTNESS_SETTING;
}
#endif

#endif /* _BRIGHTNESS_STRIP_H_ */
