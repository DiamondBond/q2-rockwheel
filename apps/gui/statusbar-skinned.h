/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2009 Thomas Martitz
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
#ifndef __STATUSBAR_SKINNED_H__
#define __STATUSBAR_SKINNED_H__

#define DEFAULT_UPDATE_DELAY (HZ/7)

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "config.h"
#include "icon.h"
#include "skin_engine/skin_engine.h"

struct wps_data;

char* sb_create_from_settings(enum screen_type screen);
void sb_skin_init(void) INIT_ATTR;
struct viewport *sb_skin_get_info_vp(enum screen_type screen);
struct viewport *sb_skin_peek_info_vp(enum screen_type screen);
/* The lists' viewport the main screen's theme chose as last drawn, kept
   before a screen over it has it drawn otherwise (the Control Center's, in
   the whole width over the pane), and given back as that closes, the theme
   not loaded anew meanwhile: the screen under it is drawn next in its own,
   as before, and the theme's next drawing, choosing that one, doesn't
   switch the theme off and on, which takes the title off
   (sb_skin_get_info_vp()) */
void sb_skin_keep_info_vp(void);
void sb_skin_restore_info_vp(void);
int sb_skin_bar_icons(enum screen_type screen, int top, int width);
void sb_skin_update(enum screen_type screen, bool force);
#if LCD_DEPTH == 16 && LCD_STRIDEFORMAT != VERTICAL_STRIDE
/* The theme's title bar as its skin draws it over a screen of the whole
   width, with title, for a plugin that draws the screen without the theme,
   as Cover Flow with the stock motion: its rows, the status line's
   (ui_theme_status_rows()), LCD_WIDTH pixels each, into out, which has room
   for max_rows. How many, 0 for none: no skin, a skin without a title or
   not loaded, no status line or one of more rows than max_rows, or the
   slides' spare memory in use (transition_spare()), which keeps the
   framebuffer meanwhile; with out NULL, the status line's rows of a skin
   with a title, the other conditions not checked. The framebuffer and
   what the theme shows as they were after; drawn in meanwhile, so not
   while it is being sent to the display */
int sb_skin_title_bar(const char *title, fb_data *out, int max_rows);
/* true while sb_skin_title_bar() draws the skin, whose title, the
   plugin's, is then never the title's time (%?LK reads false) */
bool sb_skin_title_bar_drawing(void);
#else
static inline bool sb_skin_title_bar_drawing(void) { return false; }
#endif

void sb_skin_set_update_delay(int delay);
void sb_skin_force_next_update(void);
bool sb_set_title_text(const char* title, enum themable_icons icon, enum screen_type screen);
bool sb_set_persistent_title(const char* title, enum themable_icons icon,
                             enum screen_type screen);
void sb_skin_has_title(enum screen_type screen);
const char* sb_get_title(enum screen_type screen);
const char* sb_get_persistent_title(enum screen_type screen);
enum themable_icons sb_get_icon(enum screen_type screen);
/* The theme's speaker after the title the skin shows (%Lt), as Classic
   (5G)'s Smart Mixes page has it after the name of the mix playing: on
   after the title is set, until a title is set again (line_desc.speaker) */
void sb_set_title_speaker(enum screen_type screen, bool on);
bool sb_title_speaker(enum screen_type screen);

#ifdef HAVE_TOUCHSCREEN
void sb_bypass_touchregions(bool enable);
int sb_touch_to_button(int context);
#endif

int sb_get_backdrop(enum screen_type screen);
void sb_process(enum screen_type screen, struct wps_data *data, bool preprocess);

void do_sbs_update_callback(unsigned short id, void *param);
#endif /* __STATUSBAR_SKINNED_H__ */
