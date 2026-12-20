/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 Björn Stenberg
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
#ifndef _USB_SCREEN_H_
#define _USB_SCREEN_H_

#include <stdint.h>

#ifdef USB_NONE
#define gui_usb_screen_run(early_usb, seqnum) do {(void)seqnum;} while(0)
#else
extern void gui_usb_screen_run(bool early_usb, intptr_t seqnum);
#endif

#include "usb.h"
#ifdef HAVE_USB_ASK
/* A session over with another firmware on the disk: gui_usb_screen_run()
   returned with its screen still up, nothing given back, so that the screen
   shows until that firmware's boot logo (misc.c's check_bootfile(true)) */
bool gui_usb_screen_up(void);
/* if it's up: the session's end, as gui_usb_screen_run()'s own, for the
   firmware that goes on, the new one not started */
void gui_usb_screen_close(void);
/* A session's end gives the theme of the screen it returned to back
   undrawn: this draws it whole, with its status line, right before that
   screen is drawn over it (misc.c). Nothing if something drew it since, as
   the eject's or charging screen's end does */
void gui_usb_screen_theme_draw(void);
#else
#define gui_usb_screen_up() false
#define gui_usb_screen_close() do {} while (0)
#define gui_usb_screen_theme_draw() do {} while (0)
#endif

#ifdef USB_IPOD_IDENTITY
/* The frame of the battery on the charger as the theme's skins show it,
   of the frames its tool makes for them (themes/tools, %bl's 24 cases): 0
   charged, the charge done; 1 + n charging at level n of twenty, the last
   full with the bolt.
   The screens drawn in C with the skins' bar draw it on the charger, as the
   skins do (%bp): the USB screens, the car's, Updating Library's, Not
   Enough Space's, Cover Flow's; Classic's light battery on its bar
   (classic_power.c) its own picture of it */
int ipod_battery_frame(void);

/* Each glyph of the text as drawn (Arabic's joined forms, a fallback
   font's) read into the fonts' caches, while their files may be read; in
   cache-only mode (font_set_cache_only()) only looked up, each one not in
   a cache counted as a miss (classic_power.c's Connect to Power) */
void ipod_usb_cache_letters(const char *text, int font);

/* The car's screen while iPhone Mode's table is made (root_menu.c's
   library_work_shown()): in the theme's look, as its USB screen, the
   theme's car, "Preparing Car Connection" and a bar at percent, 0..100,
   the battery at its level or, on the charger, charging or charged as the
   menus' bar has it; the whole screen, the display updated. Every theme
   has one */
void car_screen_show(int percent);
/* its bar again at percent, if that's another, its rectangle updated; the
   whole screen again if its battery shows otherwise now */
void car_screen_bar(int percent);

/* Updating Library's screen (root_menu.c's library_update_show()), in
   every theme: as the car's, the library's sign in the car's place, words
   in the place of the car's, a bar at percent, 0..100, and under it count,
   a step's count of covers ("" or NULL none), in the theme's subline font;
   the whole screen, the display updated. The words with the update's step
   k of n, "(k / n)", for n > 0. Nothing is allocated */
void library_screen_show(const char *words, const char *count, int percent,
                         int k, int n);
/* its bar again at percent, if that's another, its rectangle updated; the
   whole screen again if its battery shows otherwise now */
void library_screen_bar(int percent);
/* its count again, "" or NULL none; its rows updated */
void library_screen_count(const char *count);
/* on the disc of the Classics' screen, its arrows' next step, if half a
   second has gone since the last, the disc's middle updated; nothing in
   another theme. The whole screen again, in every theme, if its battery
   shows otherwise now. Called as the work comes round, while the screen
   shows: the arrows turn the whole time, as the work goes on */
void library_screen_turn(void);
/* Not Enough Space (root_menu.c's library_no_space_show()), in every
   theme: as the car's screen, a drive with its light in the sign's place,
   title in the words' place and text under it in the theme's subline font
   (Classic's line under the USB screen's bold one), at most four lines as
   even as their number lets them be; the whole screen, the display
   updated. The battery as the car's screen's */
void no_space_screen_show(const char *title, const char *text);
/* that screen whole again if its battery shows otherwise now: called as
   it waits for a press, as the charger goes in or out and now and then */
void no_space_screen_battery(void);
/* the count's gap under the bar, and the rows the screen's foot keeps
   clear of it */
#ifdef UI_220X176
#define LIBRARY_COUNT_GAP 4
#else
#define LIBRARY_COUNT_GAP 6
#endif
#define LIBRARY_COUNT_FOOT 2
/* how far a screen's block whose bar ends over row foot is raised for the
   count's room in font under it: 0 for font -1, the car's screen */
int library_count_lift(int foot, int font);
/* a capsule h high, its ends round, from x to x + end of a track w long,
   in colour over what is there; w and h at most CAR_CAPSULE_MAX_W, _H. At
   least twice CAR_CAPSULE_ENDS(h) long, only that many columns at each of
   its ends let what is under it show: those between are whole */
#define CAR_CAPSULE_MAX_W 160
#define CAR_CAPSULE_MAX_H 8
#define CAR_CAPSULE_ENDS(h) ((4 * (h) + 7) / 8)
void car_capsule(int x, int y, int w, int h, int end, unsigned colour);
#endif
#ifdef HAVE_USB_ASK
/* SYS_USB_CHARGE_HOST, and the main menu's loop: a computer that has the
   iPod in charge-only (usb_charge_host()) gets its screen once a connection,
   where that's safe: Ask Every Time's question, then the disk or the
   charging screen; or that screen at once. SYS_USB_CONNECTED once shown, so
   that the screens go back to the main menu; 0 if none */
long usb_charge_screen(void);
/* whether usb_charge_screen() would show one now */
bool usb_charge_screen_due(void);
/* After a USB session (misc.c): if it ended by the disk given back after an
   eject, the cable still in, the charging screen at once, as a stock 5G's,
   without words; in Classic (7G), a stock iPod classic's "OK to
   Disconnect" with a bar that follows the work. True if it shows, and the
   caller then does the work after USB under it, for the screen below
   (usb_work_activity()). was is for usb_charge_after_session(), which
   follows: the charging screen until a button or the cable out if wait,
   Classic (7G)'s until the work's end, its bar full, else closed at once,
   as when another session came meanwhile or the cable is out already.
   Each session's screen keeps its own was, so one within another's leaves
   the screens' state as the outer found it. */
bool usb_charge_after_session_open(int *was);
void usb_charge_after_session(bool wait, int was);
#endif

#endif

