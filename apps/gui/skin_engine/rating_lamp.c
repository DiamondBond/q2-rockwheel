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
#include <stdbool.h>
#include <stdlib.h>
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "lcd.h"
#include "backlight.h"
#include "tagcache.h"
#include "skin_engine.h"
#include "wps_internals.h"
#include "rating_lamp.h"

/* Quake's light style 10, "fluorescent flicker", at its 10 letters a second:
   'm' lit, 'a' out (world.qc's lightstyle) */
static const char style[] = "mmamammmmammamamaaamammma";
#define LETTER (HZ / 10)
/* each change starts with the lamp dim, a filament lagging, both ways */
#define LAG    (HZ / 25)
/* out before the string, as the contact goes */
#define LEAD   (3 * HZ / 10)
/* between flickers, a random wait of so many seconds */
#define WAIT_LEAST 20
#define WAIT_MORE  40

/* the flicker's steps, made once: its states, each for so many ticks, a
   state's ticks run together */
static struct { unsigned char state, ticks; } steps[48];
static int count;
static int step = -1;   /* the step shown; -1 lit, between flickers */
static long step_end;   /* while one is shown: when the next one is */
static long next_flicker;
static long last_asked;
static long last_drawn; /* when a drawing last asked for the lamp (%rl) */

static void add(int state, int ticks)
{
    if (count && steps[count - 1].state == state)
        steps[count - 1].ticks += ticks;
    else if (count < (int)ARRAYLEN(steps))
    {
        steps[count].state = state;
        steps[count].ticks = ticks;
        count++;
    }
}

static void make_steps(void)
{
    add(RATING_LAMP_DIM, LAG);
    add(RATING_LAMP_OUT, LEAD - LAG);
    bool lit = false;
    for (const char *c = style; *c; c++)
    {
        const bool on = *c == 'm';
        if (on != lit)
        {
            add(RATING_LAMP_DIM, LAG);
            add(on ? RATING_LAMP_LIT : RATING_LAMP_OUT, LETTER - LAG);
        }
        else
            add(on ? RATING_LAMP_LIT : RATING_LAMP_OUT, LETTER);
        lit = on;
    }
    if (!lit)
        add(RATING_LAMP_DIM, LAG); /* and on, to stay */
}

/* when the lamp changes next */
static long next_change(void)
{
    return step < 0 ? next_flicker : step_end;
}

/* asked now: after a while not asked (away from Now Playing, a whole
   rating, the screen asleep), lit and a new wait */
static void asked(void)
{
    if (!count)
        make_steps();
    if (TIME_AFTER(current_tick, last_asked + HZ))
    {
        step = -1;
        next_flicker = current_tick + WAIT_LEAST * HZ + rand() % (WAIT_MORE * HZ);
    }
    last_asked = current_tick;
}

/* whether the backlight is on; off, the lamp stays lit, nothing flickers,
   and a new wait begins once it is on again */
static bool lit_screen(void)
{
    if (is_backlight_on(true))
        return true;
    step = -1;
    last_asked = current_tick - HZ - 1;
    return false;
}

/* The steps go on as the lamp is drawn, one a drawing: each is shown, the
   next counted from then */
int rating_lamp_state(void)
{
    if (!lit_screen())
        return RATING_LAMP_LIT;
    last_drawn = current_tick;
    asked();
    if (!TIME_BEFORE(current_tick, next_change()))
    {
        if (++step < count)
            step_end = current_tick + steps[step].ticks;
        else
        {
            step = -1;
            next_flicker = current_tick + WAIT_LEAST * HZ + rand() % (WAIT_MORE * HZ);
        }
    }
    return step < 0 ? RATING_LAMP_LIT : steps[step].state;
}

/* Now Playing's skin has the lamp and has drawn it lately (not in a view or
   a line without it, as the large cover, the lyrics, Rating set to Never, an
   episode), the song's rating is a half, the screen is on and lit */
static bool flickers(const struct mp3entry *id3)
{
#ifdef HAVE_TAGCACHE
    const struct wps_data *data = skin_get_gwps(WPS, SCREEN_MAIN)->data;
    if (!data->rating_lamp || !id3 || !(tagcache_track_rating(id3) & 1)
        || TIME_AFTER(current_tick, last_drawn + HZ / 2))
        return false;
#if defined(HAVE_LCD_ENABLE) || defined(HAVE_LCD_SLEEP)
    if (!lcd_active())
        return false;
#endif
    if (!lit_screen())
        return false;
    asked();
    return true;
#else
    (void)id3;
    return false;
#endif
}

int rating_lamp_wait(const struct mp3entry *id3, int timeout)
{
    if (!flickers(id3))
        return timeout;
    return MAX(1, MIN(timeout, next_change() - current_tick));
}

bool rating_lamp_due(const struct mp3entry *id3)
{
    return flickers(id3) && !TIME_BEFORE(current_tick, next_change());
}
