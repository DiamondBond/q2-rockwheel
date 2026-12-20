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
#ifndef _CONTROL_CENTER_H_
#define _CONTROL_CENTER_H_

#include <stdbool.h>
#include "config.h"

/* The Control Center: Select and Menu pressed together, on any screen that
   doesn't take the two itself (action.c), as on a stock iPod's none: two
   pages over the screen, the page dots under them, Previous and Next
   between them.
   - Page 1: Volume and Brightness, each with its bar, Shuffle and Repeat
     side by side under them. The wheel sets the one selected, Select goes
     to the next, Menu closes; Play plays or pauses. Shuffle is done to the
     music playing as it closes, Repeat as page 2 opens or as it closes.
     Without a brightness the target has Volume and the tiles alone, as far
     apart.
   - Page 2: the rows of Settings added to it, its settings and folders, in
     their order, as Settings has them: one with two values switches in
     place, one with more opens its list, a folder opens. Held Select on one
     gives Remove, Move and Cancel, Move as Up Next's. Its last row, Add
     Setting…, opens Settings' rows by Settings' folders, a check at the end
     of those on page 2, Select putting one there or taking it off; held
     Select in Settings adds or removes one too.
   Classic (7G) draws page 1 on its About's ground, without the skin, and
   page 2 as its Settings' lists; the other themes both in their own
   lists' look.

   It runs inside get_action() of the screen under it, on its thread, until
   it closes; that screen's pixels are kept in the slides' memory
   (transition_lend()), as are the menus' (menu_state_save()), and put back
   as they were. No slide begins meanwhile, and a change of the theme waits
   for a screen it can change on (night_mode_hold_theme()), unless the one
   under it is one. */

#if (CONFIG_KEYPAD == IPOD_4G_PAD) && (LCD_DEPTH >= 16) && !defined(BOOTLOADER)
#define HAVE_CONTROL_CENTER

struct menu_item_ex;
struct gui_synclist;
struct viewport;

/* At the boot, with the settings: page 2's rows from
   /.rockbox/control_center.txt, Settings' config names and folders' keys
   in order; without the file, the six of the defaults (control_center.c) */
void control_center_init(void);

/* Open, over the screen whose get_action() context is context; held, the
   buttons down as it opens, whose repeats and releases it takes too. What
   get_action() is to give comes back, every button up:
   - a system event that came while it showed, closing it, given to the
     screen under it as it came (a USB connection's screen ran on page 2:
     usb_session_handled_inside());
   - ACTION_TREE_WPS, where Now Playing was asked for there;
   - else ACTION_REDRAW, the screen drawn again whole (its scrolling lines,
     stopped as it opened, going again), as it was but for what changed */
int control_center_run(int held, int context);
/* page 2 changed a setting over a browser's list, which loads it again,
   its row kept, as it gets the button that closed it (tree.c); once */
bool control_center_settings_changed(void);
/* and over the main menu, whose rows Main Menu changes: made again so
   (menu.c); once */
bool control_center_main_menu_changed(void);
/* it shows: Select and Menu together don't open it again, ⏮ and ⏭ don't
   skip a song (gui_list_skip_track()), Now Playing isn't returned to in the
   dark */
bool control_center_shows(void);

/* page 2's list, which shows values and changes them in place as Settings'
   does (menu.c) */
bool control_center_menu(const struct menu_item_ex *menu);
/* Settings' held Select on item, a row of menu, a setting or a folder: Add
   to Control Center, or Remove from it for one there, then Cancel; with
   page 2's sixteen rows there, a splash saying it's full rather than Add.
   For the theme, Large Lyrics and the brightness, and a folder with one of
   them in it, a splash saying it can't come. True if any of them showed */
bool control_center_settings_context(const struct menu_item_ex *item);

/* page 2's band of page dots under its rows, its rows high (list.c); 0 for
   another list */
int control_center_list_band(const struct gui_synclist *list);
/* the dots in it (bitmap/list.c) */
void control_center_draw_band(const struct viewport *band);

/* Settings > Reset Settings: page 2's defaults again */
void control_center_reset(void);
/* the list written, if it changed, with the settings (settings_save()) */
void control_center_flush(void);
/* changed since it was last written, and not a change whose write failed */
bool control_center_unsaved(void);
#endif

#endif /* _CONTROL_CENTER_H_ */
