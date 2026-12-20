/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 by Daniel Stenberg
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
#ifndef _BUTTON_H_
#define _BUTTON_H_

#include <stdbool.h>
#include <inttypes.h>
#include "config.h"
#if defined(CHECKWPS) || !defined(__PCTOOL__)
#include "button-target.h"
#endif

#ifndef BUTTON_REMOTE
# define BUTTON_REMOTE 0
#endif

void button_init_device(void);
#ifdef HAVE_BUTTON_DATA
int button_read_device(int *);
#else
int button_read_device(void);
#endif

#ifdef HAS_BUTTON_HOLD
bool button_hold(void);
#endif
#ifdef HAS_REMOTE_BUTTON_HOLD
bool remote_button_hold(void);
#endif

void button_init (void) INIT_ATTR;
void button_close(void);

int button_status(void);
#ifdef HAVE_BUTTON_DATA
int button_status_wdata(int *pdata);
#endif

void button_set_flip(bool flip); /* turn 180 degrees */
#ifdef BACKLIGHT_FILTER_EXEMPT
/* As Wake Screen says, with the screen dark: every press acting and lighting
   it (stock), the first press passed on whatever filters it; or the music's
   buttons, and the wheel too, working and leaving it dark, only the others
   lighting it. A remote's music key works and leaves it dark under each
   (button.c), a dock remote's ⏮/⏭ where remote_tracks says they are the
   music's. */
void button_set_dark_controls(bool stock, bool buttons, bool wheel,
                              bool remote_tracks);
bool button_dark_wheel(void);
#else
static inline void button_set_dark_controls(bool stock, bool buttons,
                                            bool wheel, bool remote_tracks)
{ (void)stock; (void)buttons; (void)wheel; (void)remote_tracks; }
#endif
#ifdef HAVE_IDLE_SLEEP
/* After a sleep the first press of the iPod's own buttons only wakes it, as
   on Apple's firmware: what arms and disarms it is in button.c, above its
   wake_armed */
void button_wake_silence(bool on);
#endif
#ifdef HAVE_BACKLIGHT
void set_backlight_filter_keypress(bool value);
#ifdef HAVE_REMOTE_LCD
void set_remote_backlight_filter_keypress(bool value);
#endif
#endif

/* button queue functions (in button_queue.c) */
void button_queue_init(void);
void button_queue_post(long id, intptr_t data);
void button_queue_post_remove_head(long id, intptr_t data);
bool button_queue_try_post(long button, int data);
bool button_queue_post_press(long button, intptr_t data);
/* the tick of the last input posted, a button's or the wheel's, whether it
   was queued or not */
long button_input_tick(void);
int button_queue_count(void);
bool button_queue_empty(void);
unsigned int button_queue_clears(void);
bool button_queue_full(void);
long button_queue_next(void);
#ifdef HAVE_EXTENDED_MESSAGING_AND_NAME
bool button_queue_holds(long id);
#endif
void button_clear_queue(void);
void button_clear_pressed(void);
long button_get(bool block);
long button_get_w_tmo(int ticks);
intptr_t button_get_data(void);
#ifndef BOOTLOADER
/* the UI's thread, the CPU's that last waited for a button (button_queue.c):
   the hang catcher's D2 and the disk's holds (ata_wait.c) follow it */
unsigned int button_ui_thread(void);
#endif
/* The boot's boost, held from init() on, given back as the UI next waits for
   a button (its first screen drawn), or by button_unboost_now() if it's still
   held then; none without an adjustable clock */
#ifdef HAVE_ADJUSTABLE_CPU_FREQ
void button_unboost_at_wait(void);
void button_unboost_now(void);
/* True while the boot's steps still hold that boost, before it's handed to
   the first wait. A wait of theirs for a press, unbounded, gives it back
   around itself with cpu_boost(), not by button_unboost_at_wait(): armed a
   second time, that would give back another holder's boost. */
bool button_boot_boost_held(void);
#else
static inline void button_unboost_at_wait(void) {}
static inline void button_unboost_now(void) {}
static inline bool button_boot_boost_held(void) { return false; }
#endif

#ifdef HAVE_HEADPHONE_DETECTION
bool headphones_inserted(void);
#endif
#ifdef HAVE_LINEOUT_DETECTION
bool lineout_inserted(void);
#endif
#ifdef HAVE_WHEEL_POSITION
int wheel_status(void);
void wheel_send_events(bool send);
/* the turns posted as events: false while a screen reads the wheel's place
   itself (wheel_status()), as Cover Flow over its covers */
bool wheel_sends_events(void);
/* how long the wheel has been without a finger, 0 while it has one; with Hold
   on, as if for ever */
long button_wheel_untouched_ticks(void);
/* A finger on the wheel, its sensor on, and its last reading recent enough
   for a lift not to have been lost: the backlight's time doesn't run, and
   counts from the lift (backlight.c, button-clickwheel.c) */
bool button_wheel_holds_light(void);
#endif

#ifdef HAVE_WHEEL_ACCELERATION
/* A wheel event's data, and what it makes of a turn, are wheel_policy.h's.
   Steps of the wheel half as far, for the volume in Now Playing: its hundred
   steps in the two turns its fifty took. Only a driver with fine steps has
   them, the click wheel's */
void button_wheel_fine(bool fine);
bool button_wheel_is_fine(void);
/* No steps under a pressed button and WHEEL_PRESS_QUIET_USEC after it, the
   finger's press and not a turn: on except while a game runs
   (plugin_load(), the games' folder), as games turn the wheel with a button
   held; on in every other plugin, as Cover Flow and Photos. The click
   wheel's driver reads it, and plugin_load() to put it back */
void button_wheel_press_quiet(bool quiet);
bool button_wheel_is_press_quiet(void);
#endif

#define BUTTON_NONE         0x00000000

/* Button modifiers */
#define BUTTON_REL          0x02000000
#define BUTTON_REPEAT       0x04000000
/* Special buttons */
#define BUTTON_TOUCHSCREEN  0x08000000
#define BUTTON_MULTIMEDIA   0x10000000
#define BUTTON_REDRAW       0x20000000

#define BUTTON_MULTIMEDIA_PLAYPAUSE (BUTTON_MULTIMEDIA|0x01)
#define BUTTON_MULTIMEDIA_STOP      (BUTTON_MULTIMEDIA|0x02)
#define BUTTON_MULTIMEDIA_PREV      (BUTTON_MULTIMEDIA|0x04)
#define BUTTON_MULTIMEDIA_NEXT      (BUTTON_MULTIMEDIA|0x08)
#define BUTTON_MULTIMEDIA_REW       (BUTTON_MULTIMEDIA|0x10)
#define BUTTON_MULTIMEDIA_FFWD      (BUTTON_MULTIMEDIA|0x20)
#define BUTTON_MULTIMEDIA_VOLUME_UP   (BUTTON_MULTIMEDIA|0x40)
#define BUTTON_MULTIMEDIA_VOLUME_DOWN (BUTTON_MULTIMEDIA|0x80)

#define BUTTON_MULTIMEDIA_ALL       (BUTTON_MULTIMEDIA_PLAYPAUSE| \
                                     BUTTON_MULTIMEDIA_STOP| \
                                     BUTTON_MULTIMEDIA_PREV| \
                                     BUTTON_MULTIMEDIA_NEXT| \
                                     BUTTON_MULTIMEDIA_REW | \
                                     BUTTON_MULTIMEDIA_FFWD| \
                                     BUTTON_MULTIMEDIA_VOLUME_UP| \
                                     BUTTON_MULTIMEDIA_VOLUME_DOWN)

#ifdef HAVE_TOUCHSCREEN
long touchscreen_last_touch(void);

#if (!defined(BUTTON_TOPLEFT) || !defined(BUTTON_TOPMIDDLE) \
 || !defined(BUTTON_TOPRIGHT) || !defined(BUTTON_MIDLEFT) \
 || !defined(BUTTON_CENTER) || !defined(BUTTON_MIDRIGHT) \
 || !defined(BUTTON_BOTTOMLEFT) || !defined(BUTTON_BOTTOMMIDDLE) \
 || !defined(BUTTON_BOTTOMRIGHT)) && !defined(__PCTOOL__)
#error Touchscreen button mode BUTTON_* defines not set up correctly
#endif

#include "touchscreen.h"
#endif

#ifdef HAVE_TOUCHPAD
#include "touchpad.h"
#endif

#if (defined(HAVE_TOUCHPAD) || defined(HAVE_TOUCHSCREEN)) && !defined(HAS_BUTTON_HOLD)
void button_enable_touch(bool en);
#endif

#ifdef HAVE_SW_POWEROFF
void button_set_sw_poweroff_state(bool en);
bool button_get_sw_poweroff_state(void);
#endif


#endif /* _BUTTON_H_ */
