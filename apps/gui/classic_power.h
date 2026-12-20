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
#ifndef CLASSIC_POWER_H
#define CLASSIC_POWER_H

#include "config.h"
#include <stdbool.h>

#ifdef USB_IPOD_IDENTITY
/* Classic's charging, USB and low-battery screens in the iPod classic's
   form (classic_power.c). The draws and redraws below draw into the whole
   screen's viewport, which the caller has set; the draws leave the display
   to the caller, the redraws update their rectangles. Connect to Power
   sets its own viewport and updates the display. */

/* The charging screen: the bar with its title, the battery green to the
   level (0..100) with the bolt while charging, or whole with the plug; low,
   a battery below the disk's safe level, the red sliver and the warning
   triangle instead. words in words_font under it, or NULL */
void classic_charge_draw(const char *title, int title_font, bool charging, int level,
                         bool low, const char *words, int words_font);
/* the battery again at another level, while charging and not low, and its
   reflection, the ground under them first; the display's rectangle updated */
void classic_charge_redraw(int level);

/* Classic (7G)'s USB screens are a stock iPod classic's: the sync arrows
   while the computer moves data, and the eject's bar (usb_screen.c). The
   car's and Updating Library's screens drawn here (classic_car_draw())
   have that bar, and Updating Library's disc those arrows, in every
   Classic */
bool classic7g_power(void);
/* the sync arrows' steps round half a turn, which shows them as at the
   start: one every half second */
#define CLASSIC_SYNC_STEPS 20

/* The USB screens: the bar with the name at name_x and a light battery at
   the level, on the charger charging at its step with the bolt or charged
   as the menus' bar (ipod_battery_frame()), classic_usb_pct()'s level
   beside it, the orange disc with the dock connector, or its arrow once
   ejected, or the sync arrows at step arrows (0 or more), the bold line
   head and the line sub under it, or none */
void classic_usb_draw(const char *name, int name_font, int name_x, int level, bool ejected,
                      int arrows, const char *head, int head_font, const char *sub,
                      int sub_font);
/* the middle of the disc of the last of the USB, car and Updating Library
   screens drawn here (classic_usb_draw(), classic_car_draw()) again, with
   the sync arrows at step arrows, or the dock connector (arrows -1) on the
   USB screens' disc; the display's rectangle updated. For that screen while
   it is up: drawn over another, it lands where that disc was */
void classic_usb_disc_redraw(int arrows);
/* the bar's battery's left column */
int classic_usb_icon_left(void);
/* what the bar's battery shows for a level now, a value that changes as
   its picture does: the charger's frame or the columns the level fills */
int classic_usb_icon_look(int level);
/* that battery again, with Battery Percentage's level beside it as
   classic_usb_pct() set it; the display's rectangle updated */
void classic_usb_icon_redraw(int level);
/* Settings > Battery > Battery Percentage on the bars of the screens drawn
   next here (the USB screens', the car's, Updating Library's, Not Enough
   Space's) and on classic_usb_icon_redraw()'s: the level (-1 not known,
   none shown) in font left of the bar's battery, as Classic's skins show
   it; font -1 for none at all, the setting off. classic_usb_pct_left(): the
   left column of the room the level takes in font, "100%" */
void classic_usb_pct(int level, int font);
int classic_usb_pct_left(int font);

/* what the disc of classic_car_draw()'s screens shows */
enum classic_sign
{
    CLASSIC_SIGN_CAR,
    CLASSIC_SIGN_LIBRARY,
    CLASSIC_SIGN_EJECTED, /* the dock connector's arrow: Classic (7G)'s eject */
};
/* The car's screen while iPhone Mode's table is made: the bar with the
   name and the battery as the USB screens', the disc with the car, the
   words in font, line1 under line0 or none, and a bar at percent, 0..100,
   under them. Updating Library's, CLASSIC_SIGN_LIBRARY: the sync arrows
   at step arrows on the disc and, under the bar, count in count_font ("" none),
   whose room is kept; count_font -1 for the car's, which has none, and for
   Classic (7G)'s eject, CLASSIC_SIGN_EJECTED, whose disc must not be
   raised for it; each is raised where its bar would reach the screen's
   foot. The bar on each of them is a stock iPod classic's, Classic
   (7G)'s after an eject */
void classic_car_draw(const char *name, int name_font, int name_x, int level,
                      enum classic_sign sign, int arrows, const char *line0,
                      const char *line1, int font, int percent, const char *count,
                      int count_font);
/* its bar again at percent; the display's rectangle updated */
void classic_car_bar(int percent);
/* Classic (5G)'s, on the Video (UI_CLASSIC_5G_POWER), over its USB
   screen's title bar and ground (classic5g_power.h's classic5g_car_frame()):
   the battery in that bar at the level, or on the charger as the menus'
   bar has it, the disc with the car (arrows -1)
   or Updating Library's sync arrows at step arrows, the words in font in
   black, the theme's bar (volume_limit.h's theme_bar_draw()) at percent and
   the count under it as Classic's */
void classic5g_car_draw(int level, int arrows, const char *line0, const char *line1,
                        int font, int percent, const char *count, int count_font);
void classic5g_car_bar(int percent);
/* Updating Library's count again under the bar of the screen drawn last,
   Classic's or Classic (5G)'s, in place of the one before, "" none; the
   display's rectangle updated */
void classic_car_count(const char *count, int font);
/* Not Enough Space's screen (usb_screen.c's no_space_screen_show()): as
   the USB screens', the bar with the name and the battery, the disc with a
   drive, the bold words in font, line1 under line0 or
   none, and body's lines in body_font under them, all of it raised
   where those would reach the foot. Classic (5G)'s on its frame
   (classic5g_car_frame()), the battery in its bar, the words in black and
   body in its values' grey, the block in the middle of the ground */
void classic_full_draw(const char *name, int name_font, int name_x, int level,
                       const char *line0, const char *line1, int font,
                       const char *const *body, int lines, int body_font);
void classic5g_full_draw(int level, const char *line0, const char *line1, int font,
                         const char *const *body, int lines, int body_font);

/* Connect to Power, Classic's in place of "Battery empty!" at a power-off
   on a battery too low for the disk: nothing is read from it, the words
   only if each of their glyphs is in memory, the art alone otherwise. The
   display updated. False, and nothing drawn, in another theme */
bool classic_power_empty_screen(void);
/* Connect to Power's glyphs read into the UI font's cache, while the disk
   may be read: as the language or the fonts are set */
void classic_power_prime(void);
#else
static inline void classic_power_prime(void) {}
#endif

#endif
