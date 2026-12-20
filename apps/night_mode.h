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
#ifndef _NIGHT_MODE_H_
#define _NIGHT_MODE_H_

#include <stdbool.h>
#include <stddef.h>

#include "gui/ui_theme.h"

/* The plain background of the dark theme */
#define THEME_DARK_BG_R UI_CLASSIC_DARK_GROUND_R
#define THEME_DARK_BG_G UI_CLASSIC_DARK_GROUND_G
#define THEME_DARK_BG_B UI_CLASSIC_DARK_GROUND_B

/* At boot, after the settings are read and before they're applied: the theme's files
   and what the mode has changed, for the time it is now */
void night_mode_boot(void);

/* A file of settings is about to be read while running: the same goes for it, and
   night_mode_boot() is called afterwards */
void night_mode_settings_loading(void);

/* From the action loop of the UI. True if the screen has to be drawn again, as the mode
   has just changed by its schedule, or a change held has been made. It only does in a
   context that can draw again. */
bool night_mode_poll(int context);
/* the theme can change on the screen whose context that is, at its top level, and isn't
   held */
bool night_mode_theme_can_change(int context);
/* While the Control Center shows over a screen that can't take a change of the theme
   (control_center.c): one made meanwhile, by Dark Theme, Night Mode or the schedule,
   waits for a screen that can (night_mode_poll()) */
void night_mode_hold_theme(bool hold);
/* the theme's files loaded anew, or its colours changed (night_mode_colours_changed()),
   so many times: a change of either, as one in the Control Center, seen */
unsigned int night_mode_theme_serial(void);

/* Callbacks of the settings */
void dark_theme_changed(bool dark);
void theme_colour_changed(int colour);
void tinted_background_changed(bool tinted);
void classic_colour_changed(int colour);
void dieter_colour_changed(int colour);
void ui_theme_changed(int theme);
/* the theme's files loaded anew with the music stopped, which goes on after:
   also after the setting changed otherwise than by its row, as by a config
   file */
void ui_theme_switch(void);
void night_mode_changed(bool on);
void night_action_changed(bool on);
void night_brightness_changed(int value);
#ifdef HAVE_LCD_TINT
/* Night Shift's values, Settings > Display's (night_shift) and Night Mode's
   (night_night_shift): Off, or the strength in percent, 10 to 100 by 10 */
#define NIGHT_SHIFT_OFF  0
#define NIGHT_SHIFT_STEP 10
#define NIGHT_SHIFT_MAX  100
void night_shift_changed(int value);
void night_night_shift_changed(int value);
#endif
void night_schedule_changed(bool on);
const char *night_time_format(char *buffer, size_t buffer_size, int value,
                              const char *unit);

/* After a value of the mode has been chosen on its screen */
void night_settings_chosen(void);

/* Its first row: Off, On, or Automatic, which is on by Night Hours, the
   schedule (night_schedule), night_mode then following it. Two settings for
   the three, as they were kept before the row had them */
enum { NIGHT_CHOICE_OFF, NIGHT_CHOICE_ON, NIGHT_CHOICE_AUTOMATIC };
int night_mode_choice(void);
void night_mode_choose(int choice);
/* the value of its list of the three while it's open (display_menu.c), and a
   value's hint there (option_select.c): Automatic's */
extern int night_choice;
const char *night_choice_hint(int choice);
#if CONFIG_RTC
/* the hint under its first row in its menu: the hours while it's Automatic,
   as Starts and Ends show them; NULL otherwise */
const char *night_hours_hint(void);
#endif

/* What the theme's change means for Now Playing, once: true if it has to be set up again */
bool night_mode_theme_changed(void);
/* the theme's colours alone have changed, its tone: Now Playing sets
   itself up again at ACTION_REDRAW as after a change of theme */
void night_mode_colours_changed(void);

#endif /* _NIGHT_MODE_H_ */
