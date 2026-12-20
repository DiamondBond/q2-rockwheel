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
#ifndef _GUI_POPUP_H_
#define _GUI_POPUP_H_

#include <stdbool.h>
#include "config.h"

/* The main screen's messages, progress and yes/no questions as popups in
   the middle of the screen, in each theme's look (gui/popup.c): on a
   colour screen of RGB565, every colour iPod's */
#if defined(HAVE_LCD_COLOR) && (LCD_DEPTH == 16) \
    && (LCD_PIXELFORMAT == RGB565) && !defined(BOOTLOADER)
#define HAVE_POPUPS

/* a message, a splash()'s text; lang_id, the phrase's ID or -1, picks the
   symbol of the messages that have one. False, and nothing drawn, for a
   text of more lines than the screen holds or longer than the popup's
   buffer, which the caller shows its own way */
bool popup_message(const char *text, int lang_id);
/* a message with a progress bar of current of total; false as
   popup_message()'s */
bool popup_progress(const char *text, int current, int total);
/* whether a yes/no question of count lines goes in a popup: with its
   hints in two rows, one or none, as the screen's height lets it */
bool popup_yesno_fits(const char *const *lines, int count);
/* the question; seconds >= 0 the time left on the default answer, Yes's if
   yes_default, No's otherwise */
void popup_yesno(const char *const *lines, int count, int seconds,
                 bool yes_default);
/* whether a popup that goes past the list's viewport, over the theme's
   pane or its status line, is on the screen untouched since it was drawn:
   the theme is not to draw over it then. Once it's drawn over, or what's
   outside the list is put back for a list, false until the next */
bool popup_over_theme(void);
#endif

#endif /* _GUI_POPUP_H_ */
