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
#ifndef CLASSIC5G_POWER_H
#define CLASSIC5G_POWER_H

#include "config.h"
#include <stdbool.h>
#include "ui_theme.h"

#if defined(USB_IPOD_IDENTITY) && defined(UI_CLASSIC_5G_POWER)
/* Classic (5G)'s USB and charging screens as a stock 5G's
   (classic5g_power.c), in place of Classic's (classic_power.c) where the
   theme has them (UI_METRIC_POWER_5G), in the look Dark Theme gives as
   each draw starts. The draws draw into the whole screen's viewport, which
   the caller has set, and leave the display to the caller. */

/* the theme has them */
bool classic5g_power(void);

/* The USB screen: the title bar with name in its middle, fitted by the
   caller to CLASSIC5G_TITLE_ROOM, and the battery on the charger as the
   skins' frame battery (usb_screen.h's ipod_battery_frame()), charged or
   charging at its level; the sign while the computer has the disk, the
   check mark once ejected; words under it */
#define CLASSIC5G_TITLE_ROOM 232
void classic5g_usb_draw(const char *name, int name_font, int battery,
                        bool ejected, const char *words, int words_font);
/* that battery over the title bar drawn last (classic5g_car_frame()'s) */
void classic5g_bar_battery_charging(int battery);
/* With Battery Percentage (Settings > Battery): the title's room as the
   skins' is with the level at 100 % (make_classic5g_theme.py title_vp()),
   and the level (-1 not known: none) in font left of the bar's battery,
   as the skins show it, over the title bar drawn last (the USB screen's,
   or classic5g_car_frame()'s and its battery) */
#define CLASSIC5G_TITLE_ROOM_PCT 156
void classic5g_bar_pct(int level, int font);

/* The car's screen's frame (usb_screen.c's car_screen_show()): the USB
   screen's title bar with name in its middle, fitted by the caller to
   CLASSIC5G_TITLE_ROOM, and its ground; no battery in the bar, which
   the car's screen draws (classic_power.c's classic5g_car_draw()): at its
   level, or on the charger as the menus' bar has it */
void classic5g_car_frame(const char *name, int name_font);

/* The charging screen: the title bar with title alone, the big battery
   green to the level (0..100) with the bolt while charging, or whole with
   the plug once charged, words under it or NULL */
void classic5g_charge_draw(const char *title, int title_font, bool charging, int level,
                           const char *words, int words_font);
/* that battery charging again at another level, in the look it was drawn
   in; the display's rectangle updated */
void classic5g_charge_battery(int level);

/* The title bar alone over rows 0-23, as the theme's skin draws it: the
   play or pause glyph, title in its middle, fitted, and the battery; in
   Classic (7G) that theme's over rows 0-19, the title from the left in the
   skin's font. For Cover Flow (pictureflow), which draws it over its
   frame; it calls classic5g_title_bar_state() for a change to draw it
   again for, its value only compared. */
void classic5g_title_bar(const char *title, int font);
int classic5g_title_bar_state(void);
/* As a plugin starts (plugin_load()): the bar keeps the theme's look then,
   light or dark, as Cover Flow keeps the ground it takes then */
void classic5g_title_bar_start(void);

#ifdef UI_CLASSIC_7G
/* Classic (7G)'s screens of Settings that stock 2.0.5 draws on a ground of
   their own (Brightness, Volume Limit, About), in either look: the dark
   title bar over rows 0 to CLASSIC7G_SETTINGS_TOP - 1 with title in its
   middle, fitted, play or pause and the battery, drawn again for a change
   of classic5g_title_bar_state(); the ground under it, columns x0 to x1 - 1
   of rows y0 to y1 - 1, plain, with the shadow of Brightness's box or with
   About's band (rows CLASSIC7G_ABOUT_BAND_TOP to _FOOT - 1); and
   Brightness's box, from row CLASSIC7G_BRIGHT_TOP, its track filled to
   value of most, text (its percentage) under it in font. Volume Limit's
   box is Brightness's with the speakers, its track filled to value of most
   and the limit's pin under it at mark of mark_most, all of it changed
   above row CLASSIC7G_VOLUME_FOOT; its words in lines, line i of n in font
   under it, over the ground drawn already. About's logo is the theme's
   picture, its middle at CLASSIC7G_ABOUT_LOGO_X, _Y */
#define CLASSIC7G_SETTINGS_TOP     22
#define CLASSIC7G_BRIGHT_TOP       105
#define CLASSIC7G_VOLUME_FOOT      140
#define CLASSIC7G_ABOUT_BAND_TOP   61
#define CLASSIC7G_ABOUT_BAND_FOOT  100
#define CLASSIC7G_ABOUT_LOGO_X     160
#define CLASSIC7G_ABOUT_LOGO_Y     76
enum { CLASSIC7G_GROUND_PLAIN, CLASSIC7G_GROUND_BRIGHT, CLASSIC7G_GROUND_ABOUT };
void classic7g_settings_bar(const char *title, int font);
/* the same bar over Photos' grid, as stock 2.0.5's: its darker gradient,
   over the same rows (photos.c) */
void classic7g_photos_bar(const char *title, int font);
/* that bar's play or pause glyph and battery alone, in its grey: for a
   screen of its own ground (smart_mix.c's Classic (7G) page) */
void classic7g_bar_glyphs(void);
void classic7g_settings_ground(int x0, int y0, int x1, int y1, int kind);
void classic7g_bright_draw(int value, int most, const char *text, int font);
void classic7g_volume_draw(int value, int most, int mark, int mark_most);
void classic7g_volume_line(const char *text, int font, int i, int n);
#endif
#else
static inline bool classic5g_power(void) { return false; }
#endif

#endif
