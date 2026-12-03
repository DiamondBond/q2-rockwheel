/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 by Linus Nielsen Feltzing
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
#include "config.h"
#include <stdlib.h>
#include "cpu.h"
#include "kernel.h"
#include "thread.h"
#include "i2c.h"
#include "debug.h"
#include "rtc.h"
#include "usb.h"
#include "power.h"
#include "system.h"
#include "button.h"
#include "timer.h"
#include "backlight.h"
#include "backlight-target.h"

/* Index 0 is a dummy, 1..31 are used */
static unsigned char log_brightness[32] = {
      0,   1,   2,   4,   6,   9,  12,  16,  20,  25,  30,  36,
     42,  49,  56,  64,  72,  81,  90, 100, 110, 121, 132, 144,
    156, 169, 182, 196, 210, 225, 240, 255
};

static unsigned brightness = 100;   /* 1 to 255 */
static bool enabled = false;

/* B03 is set in light_on() and cleared in backlight_hw_off(), so the light
 * goes off at once; left set, it would go off in a short (fixed) hardware
 * fade-out. */

static void light_on(void)
{
    /* brightness full */
    outl(0x80000000 | (brightness << 16), 0x7000a010);
    GPIO_SET_BITWISE(GPIOB_OUTPUT_VAL, 0x08);
    enabled = true;
}

void backlight_hw_on(void)
{
#ifdef HAVE_LCD_SLEEP
    /* the panel on with its picture, if it was off, and that picture drawn
       again, before the light shows it */
    lcd_awake_redrawn();
#endif
    light_on();
}

#ifdef HAVE_HANG_CATCHER
#include "hang.h"
/* The HANG screen's light (panic.c), interrupts off: the panel already woken
   by lcd_awake_crash(), and lcd_awake_redrawn()'s wait for the UI's redraw
   by sleep() of no use */
void backlight_hw_crash_on(void)
{
    light_on();
}

void backlight_hw_crash_off(void)
{
    backlight_hw_off();
}
#endif

void backlight_hw_off(void)
{
    outl(0x80000000, 0x7000a010);
    GPIO_CLEAR_BITWISE(GPIOB_OUTPUT_VAL, 0x08);
    enabled = false;
}

#ifdef LCD_SLEEP_ASLEEP_ONLY
bool backlight_hw_lit(void)
{
    return enabled;
}
#endif

void backlight_hw_brightness(int val)
{
    brightness = log_brightness[val];
    if (enabled)
        outl(0x80000000 | (brightness << 16), 0x7000a010);
}

bool backlight_hw_init(void)
{
    GPIO_SET_BITWISE(GPIOB_ENABLE, 0x0c); /* B02 and B03 enable */
    GPIO_SET_BITWISE(GPIOB_OUTPUT_VAL, 0x08); /* B03 = 1 */
    GPO32_ENABLE &= ~0x2000000; /* D01 disable, so pwm takes over */
    DEV_EN |= DEV_PWM;   /* PWM enable */

    backlight_hw_on();
    return true;
}
