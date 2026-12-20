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
#include <string.h>
#include "config.h"
#include "string-extra.h"
#include "system.h"
#include "kernel.h"
#include "button.h"
#include "settings.h"
#include "statusbar-skinned.h"
#include "title_time.h"

/* Stock 2.0.5's timing, measured in its emulator: a screen's name shows
   2.0 s after the screen came or a key was pressed, then the time. Wheel
   steps less than 1.6 s apart are one turn: its first step brings the name
   back, the time still comes 2 s after it while the turn goes on, and 1.6 s
   after its last step the name comes back once more, for 2 s. The volume
   on Now Playing is the wheel too */
#define NAME_TICKS (2 * HZ)
#define TURN_TICKS (HZ * 16 / 10)

static long stamp;      /* the name's coming: the time 2 s after it */
static long last_step;  /* the wheel's last step, while turning */
static bool turning;
static struct timeout wake_tmo;

/* the status bar's title last set, to tell a new screen from one drawn
   again; cut short, as two titles alike so far are the same list's */
static char last_title[40];
static int last_icon = -2;

/* a turn over: the name came back 1.6 s after its last step */
static void settle(void)
{
    if (turning && !TIME_BEFORE(current_tick, last_step + TURN_TICKS))
    {
        stamp = last_step + TURN_TICKS;
        turning = false;
    }
}

bool title_time_shown(void)
{
    if (!global_settings.time_in_title)
        return false;
    settle();
    return !TIME_BEFORE(current_tick, stamp + NAME_TICKS);
}

/* The next tick the title changes by itself, or 0 when it stays. Read only,
   as the tick's timeout calls it too: settle() as it would be then */
static long next_change(long now)
{
    long name = stamp;
    if (turning)
    {
        const long back = last_step + TURN_TICKS;
        if (TIME_BEFORE(now, back))
            return TIME_BEFORE(now, name + NAME_TICKS)
                   && TIME_BEFORE(name + NAME_TICKS, back) ? name + NAME_TICKS
                                                           : back;
        name = back;
    }
    return TIME_BEFORE(now, name + NAME_TICKS) ? name + NAME_TICKS : 0;
}

/* in the tick: the status bar drawn at the change, not at its next look
   (update_delay), and the screen's wait for a key ended for it */
static int wake(struct timeout *tmo)
{
    (void)tmo;
    sb_skin_force_next_update();
    button_queue_post(BUTTON_NONE, 0);
    const long next = next_change(current_tick);
    return next ? MAX(next - current_tick, 1) : 0;
}

static void arm(void)
{
    const long next = global_settings.time_in_title ? next_change(current_tick)
                                                    : 0;
    if (next)
        timeout_register(&wake_tmo, wake, MAX(next - current_tick, 1), 0);
    else
        timeout_cancel(&wake_tmo);
}

/* the name now; drawn at once where no list draws it with the key */
static void name_now(void)
{
    const bool was_time = title_time_shown();
    stamp = current_tick;
    if (was_time)
        sb_skin_force_next_update();
    arm();
}

void title_time_title(const char *title, enum themable_icons icon)
{
    if (!title)
        title = "";
    if (icon == last_icon && !strncmp(title, last_title, sizeof last_title - 1))
        return;
    strlcpy(last_title, title, sizeof last_title);
    last_icon = icon;
    if (!global_settings.time_in_title)
        return;
    turning = false;
    name_now();
}

void title_time_key(int button)
{
    if (!global_settings.time_in_title || button == BUTTON_NONE
        || (button & SYS_EVENT))
        return;
#ifdef HAVE_SCROLLWHEEL
    if (button & (BUTTON_SCROLL_BACK | BUTTON_SCROLL_FWD))
    {
        settle();
        const bool first = !turning;
        turning = true;
        last_step = current_tick;
        if (first)
            name_now();
        else
            arm();
        return;
    }
#endif
    if (button & (BUTTON_REL | BUTTON_REPEAT))
        return;
    turning = false;
    name_now();
}

void title_time_changed(void)
{
    turning = false;
    stamp = current_tick;
    arm();
}
