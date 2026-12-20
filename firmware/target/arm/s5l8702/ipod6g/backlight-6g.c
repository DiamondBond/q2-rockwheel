/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2009 by Dave Chapman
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

#include "config.h"
#include "kernel.h"
#include "backlight.h"
#include "backlight-target.h"
#include "pmu-target.h"

#ifdef HAVE_LCD_SLEEP
bool lcd_active(void);
void lcd_awake(void);
void lcd_update(void);
#endif

void backlight_hw_brightness(int brightness)
{
    pmu_write(0x28, brightness);
}

#ifdef HAVE_BACKLIGHT_HW_LIT
/* Off, the PMU dims the light out a level at a time, T_dimstep each (0x2b,
   set to 0x14 below: 9.8 ms), from MAX_BRIGHTNESS_SETTING at the most. The
   LCD put to sleep under it would show white until it is out */
#define BACKLIGHT_OUT_TICKS \
    ((MAX_BRIGHTNESS_SETTING * 16 * 0x14 * HZ + 32767) / 32768)
static bool lit;
static long out_tick;

bool backlight_hw_lit(void)
{
    return lit || TIME_BEFORE(current_tick, out_tick + BACKLIGHT_OUT_TICKS);
}
#endif

void backlight_hw_on(void)
{
#ifdef HAVE_LCD_SLEEP
    if (!lcd_active())
    {
        lcd_awake();
    }
#endif
    pmu_write(0x29, 1);
#ifdef HAVE_BACKLIGHT_HW_LIT
    lit = true;
#endif
}

void backlight_hw_off(void)
{
    pmu_write(0x29, 0);
#ifdef HAVE_BACKLIGHT_HW_LIT
    lit = false;
    out_tick = current_tick;
#endif
}

bool backlight_hw_init(void)
{
    /* LEDCTL: overvoltage protection enabled, OCP limit is 500mA */
    pmu_write(0x2a, 0x05);

    pmu_write(0x2b, 0x14);  /* T_dimstep = 16 * value / 32768 */
    backlight_hw_brightness(DEFAULT_BRIGHTNESS_SETTING);

    backlight_hw_on();

    return true;
}

/* Kill the backlight, instantly. */
void backlight_hw_kill(void)
{
    pmu_write(0x2b, 0);  /* T_dimstep = 0 */
    backlight_hw_off();
}
