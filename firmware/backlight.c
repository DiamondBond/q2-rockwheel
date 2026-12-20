/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 by Linus Nielsen Feltzing
 * Additional work by Martin Ritter (2007) and Thomas Martitz (2008)
 *                  for backlight thread fading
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
#if !defined(BOOTLOADER)
#include "settings.h"
#include "action.h"
#include "../apps/gui/skin_engine/skin_engine.h"
#endif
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
#include "storage.h"
#include "lcd.h"
#include "screendump.h"
#include "turbo.h"
#ifdef HAVE_IDLE_SLEEP
#include "powermgmt.h"
#endif
#if defined(HAVE_HOLD_CLICKS) && !defined(SIMULATOR)
#include "piezo.h"
#endif

#ifdef HAVE_REMOTE_LCD
#include "lcd-remote.h"
#endif

#ifndef SIMULATOR
/*
    Device specific implementation:
    bool backlight_hw_init(void);
    void backlight_hw_on(void);
    void backlight_hw_off(void);
    void backlight_hw_brightness(int brightness);
*/
#include "backlight-target.h"
#else
#include "backlight-sim.h"
#endif

#if defined(HAVE_BACKLIGHT) && defined(BACKLIGHT_FULL_INIT)

#if (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_SW_SETTING) \
    || (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_SW_HW_REG)
#include "backlight-sw-fading.h"
#endif

#define BACKLIGHT_FADE_IN_THREAD \
    (CONFIG_BACKLIGHT_FADING &  (BACKLIGHT_FADING_SW_SETTING \
                                |BACKLIGHT_FADING_SW_HW_REG \
                                |BACKLIGHT_FADING_PWM) )

#define BACKLIGHT_THREAD_TIMEOUT HZ
/* The light lit by a power-off refused in the iPod's sleep: on long enough to
   read the refusal's "Database busy", which clean_shutdown() shows for 1 s as
   it unlocks the light, and to see the screen it leaves; counted down by the
   thread's timeouts, a second each with no event between */
#define BACKLIGHT_REFUSED_ASLEEP (3*HZ)

enum {
    BACKLIGHT_ON,
    BACKLIGHT_OFF,
    BACKLIGHT_TMO_CHANGED,
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
    BACKLIGHT_BRIGHTNESS_CHANGED,
#endif
#ifdef HAVE_REMOTE_LCD
    REMOTE_BACKLIGHT_ON,
    REMOTE_BACKLIGHT_OFF,
    REMOTE_BACKLIGHT_TMO_CHANGED,
#endif
#if defined(_BACKLIGHT_FADE_BOOST) || defined(_BACKLIGHT_FADE_ENABLE)
    BACKLIGHT_FADE_FINISH,
#endif
#ifdef HAVE_LCD_SLEEP
    LCD_SLEEP,
#endif
#ifdef LCD_SLEEP_ASLEEP_ONLY
    LCD_POWER,
#endif
    BACKLIGHT_UNLOCK,
    BACKLIGHT_KEEP_ON,
#ifdef HAVE_BUTTON_LIGHT
    BUTTON_LIGHT_ON,
    BUTTON_LIGHT_OFF,
    BUTTON_LIGHT_TMO_CHANGED,
#ifdef HAVE_BUTTONLIGHT_BRIGHTNESS
    BUTTON_LIGHT_BRIGHTNESS_CHANGED,
#endif
#endif /* HAVE_BUTTON_LIGHT */
#ifdef BACKLIGHT_DRIVER_CLOSE
    BACKLIGHT_QUIT,
#endif
#ifdef HAVE_HOLD_CLICKS
    BACKLIGHT_HOLD_CLICKS,
#endif
};

static void backlight_thread(void);
static long backlight_stack[DEFAULT_STACK_SIZE/sizeof(long)];
static const char backlight_thread_name[] = "backlight";
static struct event_queue backlight_queue SHAREDBSS_ATTR;
static bool ignore_backlight_on = false;
static int backlight_ignored_timer = 0;
#ifdef BACKLIGHT_DRIVER_CLOSE
static unsigned int backlight_thread_id = 0;
#endif

#ifdef HAVE_BACKLIGHT_BRIGHTNESS
int backlight_brightness = DEFAULT_BRIGHTNESS_SETTING;
#endif
static int backlight_timer SHAREDBSS_ATTR;
/* The holds of backlight_keep_on(), the boot's from power-on, and the
   screens that set them aside (backlight_keep_on_aside()): while a hold is
   on and none sets it aside, the light's timeout isn't counted. Written by
   the UI thread alone, read here: never sent through the queue, which drops
   its oldest event when full, and a lost let-go would keep the light on */
static volatile int keep_on_holds = 1;
static volatile int keep_on_aside;

#ifdef HAVE_HOLD_CLICKS
/* Hold Clicks: two pulses of the clicker as Hold is switched, felt through a
   Taptic Engine mod that the clicker's signal drives. Hold on is "t-TOK", a
   short pulse and a long one close behind; Hold off "TOK... tok", a long one
   and a short one later: told apart by their rhythm too, as a mod may give
   one tap for any length. Each pulse's length in us, and the second's start
   after the first's in ms, counted in whole ticks */
static const struct hold_clicks_pattern
{
    unsigned short first_us;
    unsigned short gap_ms;
    unsigned short second_us;
} hold_clicks_patterns[2] =
{
    /* Hold off */ { 12000, 120,  4000 },
    /* Hold on */  {  4000,  50, 12000 },
};
/* Hold's switches, counted in twos by backlight_hold_changed(), which alone
   writes it, so that a switch is posted as its count with Hold as it left it
   in the lowest bit. Then the thread's: the pattern whose second pulse is
   still to play, -1 for none, its tick, and the count of the switch it plays
   for */
static volatile unsigned int hold_clicks_switches;
static int hold_clicks_pending = -1;
static long hold_clicks_due;
static unsigned int hold_clicks_switch;
#ifdef HAVE_SLEEP_32KHZ
/* the last switch posted and its tick, and the last the thread read, played
   or not: unequal while its event waits in the queue, for
   backlight_hold_clicks_busy() */
static volatile unsigned int hold_clicks_posted;
static volatile long hold_clicks_posted_tick;
static unsigned int hold_clicks_read;
#endif

static void hold_clicks_pulse(unsigned int usec)
{
#ifdef SIMULATOR
    (void)usec; /* no clicker: the DEBUGF lines say what it would play */
#else
    piezo_pulse(usec);
#endif
}

/* A switch of Hold, as posted: its pattern's first pulse now, and what was
   left of one under way not played. Only the last switch plays: one that a
   later switch followed is skipped. With the setting On, the later one's
   event is queued behind it, as an unread event takes a later switch in its
   place only while nothing but ONs is behind it (backlight_hold_changed()) */
static void hold_clicks_start(unsigned int posted)
{
    const unsigned int sw = posted & ~1u;
    hold_clicks_pending = -1;
    if (sw != hold_clicks_switches)
    {
        DEBUGF("hold clicks: switch %u skipped, switch %u came since\n",
               sw / 2, hold_clicks_switches / 2);
        return;
    }

    const bool hold = posted & 1;
    const struct hold_clicks_pattern *p = &hold_clicks_patterns[hold];
    hold_clicks_switch = sw;
    hold_clicks_due = current_tick + (p->gap_ms * HZ + 500) / 1000;
    hold_clicks_pending = hold;
    DEBUGF("hold clicks: switch %u, %s, %u us at tick %ld, "
           "%u us due at tick %ld\n",
           sw / 2, hold ? "on" : "off", p->first_us, current_tick,
           p->second_us, hold_clicks_due);
    hold_clicks_pulse(p->first_us);
}

/* The second pulse, once its tick has come, whatever event woke the thread.
   Not played if Hold was switched again since the first, even back as it
   was: what is left of a pattern never plays after a later switch */
static FORCE_INLINE void hold_clicks_step(void)
{
    if (hold_clicks_pending < 0 || TIME_BEFORE(current_tick, hold_clicks_due))
        return;

    const struct hold_clicks_pattern *p =
        &hold_clicks_patterns[hold_clicks_pending];
    hold_clicks_pending = -1;
    if (hold_clicks_switch != hold_clicks_switches)
    {
        DEBUGF("hold clicks: switch %u, %u us due at tick %ld not played "
               "at tick %ld, switch %u came since\n",
               hold_clicks_switch / 2, p->second_us, hold_clicks_due,
               current_tick, hold_clicks_switches / 2);
        return;
    }
    DEBUGF("hold clicks: switch %u, %u us at tick %ld, due at tick %ld\n",
           hold_clicks_switch / 2, p->second_us, current_tick,
           hold_clicks_due);
    hold_clicks_pulse(p->second_us);
}

#ifdef HAVE_SLEEP_32KHZ
/* For the sleep at 32 kHz (sleep32.h), which stops the tick the
   second pulse waits on: a switch posted that the thread hasn't read yet,
   or a second pulse still to play. A pulse sounding is piezo_busy()'s. On
   the CPU, as the thread. An event unread a second on is taken as one the
   full queue dropped */
bool backlight_hold_clicks_busy(void)
{
    return hold_clicks_pending >= 0
           || (hold_clicks_read != hold_clicks_posted
               && TIME_BEFORE(current_tick, hold_clicks_posted_tick + HZ));
}
#endif
#endif /* HAVE_HOLD_CLICKS */

static bool keep_on_held(void)
{
    return keep_on_holds > 0 && keep_on_aside == 0;
}

static int backlight_timeout_normal = 5*HZ;
#if CONFIG_CHARGING
static int backlight_timeout_plugged = 5*HZ;
#endif
static int backlight_on_button_hold = 0;
static void backlight_handle_timeout(void);

#ifdef HAVE_BUTTON_LIGHT
static int buttonlight_timer;
static int buttonlight_timeout = 5*HZ;
static bool ignore_buttonlight_on = false;
static int buttonlight_ignored_timer = 0;

/* Update state of buttonlight according to timeout setting */
static void buttonlight_update_state(void)
{
    buttonlight_timer = buttonlight_timeout;

    /* Buttonlight == OFF in the setting? */
    if (buttonlight_timer < 0)
    {
        buttonlight_timer = 0; /* Disable the timeout */
        buttonlight_hw_off();
    }
    else
        buttonlight_hw_on();
}

/* external interface */

void buttonlight_on(void)
{
    if(!ignore_buttonlight_on)
    {
        queue_remove_from_head(&backlight_queue, BUTTON_LIGHT_ON);
        queue_post(&backlight_queue, BUTTON_LIGHT_ON, 0);
    }
}

void buttonlight_on_ignore(bool value, int timeout)
{
    ignore_buttonlight_on = value;
    buttonlight_ignored_timer = timeout;
}

void buttonlight_off(void)
{
    queue_post(&backlight_queue, BUTTON_LIGHT_OFF, 0);
}

void buttonlight_set_timeout(int value)
{
    buttonlight_timeout = HZ * value;
    queue_post(&backlight_queue, BUTTON_LIGHT_TMO_CHANGED, 0);
}

int buttonlight_get_current_timeout(void)
{
    return buttonlight_timeout;
}

#endif /* HAVE_BUTTON_LIGHT */

#ifdef HAVE_REMOTE_LCD
static int remote_backlight_timer;
static int remote_backlight_timeout_normal = 5*HZ;
#if CONFIG_CHARGING
static int remote_backlight_timeout_plugged = 5*HZ;
#endif
#ifdef HAS_REMOTE_BUTTON_HOLD
static int remote_backlight_on_button_hold = 0;
#endif
#endif /* HAVE_REMOTE_LCD */

#ifdef HAVE_LCD_SLEEP
#ifdef HAVE_LCD_SLEEP_SETTING
/* Keep Picture's (settings_list.c), in ticks: 0, the LCD sleeps as the light
   goes out; below 0, it stays awake (but in the Video's and the classic's
   iPod sleep, LCD_SLEEPS_ASLEEP) */
static int lcd_sleep_timeout = 10*HZ;
#else
/* Target defines needed value */
#define lcd_sleep_timeout LCD_SLEEP_TIMEOUT
#endif

#if defined(HAVE_LCD_SLEEP_SETTING) && defined(HAVE_IDLE_SLEEP) \
    && (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_PWM \
        || defined(HAVE_BACKLIGHT_HW_LIT))
/* The Video's iPod sleep is dark, its LCD asleep whatever Keep Picture says,
   as a stock iPod's: with Always it would keep the BCM powered all the hours
   of the sleep. So is the classic's, its light's fade by its PMU. The photo's
   panel sleeps only then (LCD_SLEEP_ASLEEP_ONLY) */
#define LCD_SLEEPS_ASLEEP
#endif

#if defined(HAVE_BACKLIGHT_HW_LIT) \
    && (CONFIG_BACKLIGHT_FADING != BACKLIGHT_FADING_PWM)
/* the light out, its fade over (the classic's PMU dims it out itself): the
   LCD put to sleep under it shows white */
static inline bool backlight_out(void)
{
    return !backlight_hw_lit();
}
#endif

static int lcd_sleep_timer SHAREDBSS_ATTR;

/* True, the LCD's sleep put off, while the host has the disk: asked again
   at each timeout, so Keep Picture holds again within a second of the
   session's end */
static bool lcd_sleep_put_off(void)
{
#ifdef LCD_AWAKE_IN_USB_SESSION
    if (usb_exclusive_storage())
    {
        lcd_sleep_timer = 1;
        return true;
    }
#endif
    return false;
}

static void backlight_lcd_sleep_countdown(bool start)
{
    if (!start)
    {
        /* Cancel the LCD sleep countdown */
        lcd_sleep_timer = 0;
        return;
    }

    /* Start LCD sleep countdown, as the light has gone out */
    int timeout = lcd_sleep_timeout;
    /* asleep, the Video's LCD sleeps at once, this called as its fade ends;
       the classic's within a second of its PMU's fade's end, from
       backlight_timeout_handler(), this being called as that fade begins,
       as with Keep Picture Off */
#if defined(LCD_SLEEPS_ASLEEP) \
    && (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_PWM)
    if (powermgmt_asleep())
        timeout = 0;
#endif
    if (timeout <= 0)
    {
        lcd_sleep_timer = 0;
        if (timeout == 0) /* at once: Keep Picture Off, or asleep */
        {
            /* Ensure lcd_sleep() is called from backlight_thread() */
#if (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_PWM)
            queue_post(&backlight_queue, LCD_SLEEP, 0);
#elif defined(HAVE_BACKLIGHT_HW_LIT)
            /* the classic's at the next timeout, after its PMU's fade: put
               to sleep under the fading light, the LCD shows white */
            lcd_sleep_timer = 1;
#else
            lcd_sleep();
#endif
        }
    }
    else
    {
        lcd_sleep_timer = lcd_sleep_timeout;
    }
}
#endif /* HAVE_LCD_SLEEP */

#if (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_SW_SETTING) \
    || (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_SW_HW_REG)
static int backlight_fading_type = (FADING_UP|FADING_DOWN);
static int backlight_fading_state = NOT_FADING;
#endif


/* backlight fading */
#if (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_PWM)
#define BL_PWM_INTERVAL 5  /* Cycle interval in ms */
#define BL_PWM_BITS     8
#define BL_PWM_COUNT    (1<<BL_PWM_BITS)

/* s15.16 fixed point variables. The steps 0, no fade: the light on and off
   at once, as the settings have it (settings_list.c), also before they are
   applied */
static int32_t bl_fade_in_step  = 0;
static int32_t bl_fade_out_step = 0;
static int32_t bl_dim_fraction  = 0;

static int bl_dim_target  = 0;
static int bl_dim_current = 0;
static enum {DIM_STATE_START, DIM_STATE_MAIN} bl_dim_state = DIM_STATE_START;
static bool bl_timer_active = false;

#ifdef HAVE_LCD_SLEEP
/* the light out, and not fading: fading in or out, the LCD stays awake
   under it */
static inline bool backlight_out(void)
{
    return bl_dim_target == 0 && !bl_timer_active;
}
#endif

static void backlight_isr(void)
{
    int timer_period = (TIMER_FREQ*BL_PWM_INTERVAL/1000);
    bool idle = false;

    switch (bl_dim_state)
    {
      /* New cycle */
      case DIM_STATE_START:
        bl_dim_current = bl_dim_fraction >> 16;

        if (bl_dim_current > 0 && bl_dim_current < BL_PWM_COUNT)
        {
            _backlight_on_isr();
            timer_period = (timer_period * bl_dim_current) >> BL_PWM_BITS;
            bl_dim_state = DIM_STATE_MAIN;
        }
        else
        {
            if (bl_dim_current)
                _backlight_on_isr();
            else
                _backlight_off_isr();
            if (bl_dim_current == bl_dim_target)
                idle = true;
        }
        if (bl_dim_current < bl_dim_target)
        {
            bl_dim_fraction = MIN(bl_dim_fraction + bl_fade_in_step,
                                  (BL_PWM_COUNT<<16));
        }
        else if (bl_dim_current > bl_dim_target)
        {
            bl_dim_fraction = MAX(bl_dim_fraction - bl_fade_out_step, 0);
        }
        break;

      /* Dim main screen */
      case DIM_STATE_MAIN:
        _backlight_off_isr();
        timer_period = (timer_period * (BL_PWM_COUNT - bl_dim_current))
                     >> BL_PWM_BITS;
        bl_dim_state = DIM_STATE_START;
        break ;
    }
    if (idle)
    {
#if defined(_BACKLIGHT_FADE_BOOST) || defined(_BACKLIGHT_FADE_ENABLE)
        queue_post(&backlight_queue, BACKLIGHT_FADE_FINISH, 0);
#endif
        timer_unregister();
        bl_timer_active = false;

#ifdef HAVE_LCD_SLEEP
        if (bl_dim_current == 0)
            backlight_lcd_sleep_countdown(true);
#endif
    }
    else
        timer_set_period(timer_period);
}

static void backlight_switch(void)
{
    if (bl_dim_target > (BL_PWM_COUNT/2))
    {
        _backlight_on_normal();
        bl_dim_fraction = (BL_PWM_COUNT<<16);
    }
    else
    {
        _backlight_off_normal();
        bl_dim_fraction = 0;

#ifdef HAVE_LCD_SLEEP
        backlight_lcd_sleep_countdown(true);
#endif
    }
}

static void backlight_release_timer(void)
{
#ifdef _BACKLIGHT_FADE_BOOST
    cpu_boost(false);
#endif
    timer_unregister();
    bl_timer_active = false;
    backlight_switch();
}

static void backlight_dim(int value)
{
    /* protect from extraneous calls with the same target value */
    if (value == bl_dim_target)
        return;

    bl_dim_target = value;

    if (bl_timer_active)
        return ;

    if (timer_register(0, backlight_release_timer, 2, backlight_isr
                       IF_COP(, CPU)))
    {
#ifdef _BACKLIGHT_FADE_BOOST
        /* Prevent cpu frequency changes while dimming. */
        cpu_boost(true);
#endif
        bl_timer_active = true;
    }
    else
        backlight_switch();
}

static void backlight_setup_fade_up(void)
{
    if (bl_fade_in_step > 0)
    {
#ifdef _BACKLIGHT_FADE_ENABLE
        _backlight_hw_enable(true);
#endif
        backlight_dim(BL_PWM_COUNT);
    }
    else
    {
        bl_dim_target = BL_PWM_COUNT;
        bl_dim_fraction = (BL_PWM_COUNT<<16);
        _backlight_on_normal();
    }
}

static void backlight_setup_fade_down(void)
{
    /* Start fading display if it's not dimmed yet */
    if (bl_fade_out_step > 0 && bl_dim_current > 0)
    {
        backlight_dim(0);
    }
    else
    {
        bl_dim_target = bl_dim_fraction = 0;
        _backlight_off_normal();
#ifdef HAVE_LCD_SLEEP
        backlight_lcd_sleep_countdown(true);
#endif
    }
}

void backlight_set_fade_in(int value)
{
    if (value > 0)
        bl_fade_in_step = ((BL_PWM_INTERVAL*BL_PWM_COUNT)<<16) / value;
    else
        bl_fade_in_step = 0;
}

void backlight_set_fade_out(int value)
{
    if (value > 0)
        bl_fade_out_step = ((BL_PWM_INTERVAL*BL_PWM_COUNT)<<16) / value;
    else
        bl_fade_out_step = 0;
}

#elif  (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_SW_SETTING) \
    || (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_SW_HW_REG)

void backlight_set_fade_out(bool value)
{
    if(value) /* on */
        backlight_fading_type |= FADING_DOWN;
    else
        backlight_fading_type &= FADING_UP;
}

void backlight_set_fade_in(bool value)
{
    if(value) /* on */
        backlight_fading_type |= FADING_UP;
    else
        backlight_fading_type &= FADING_DOWN;
}

static void backlight_setup_fade_up(void)
{
    if (backlight_fading_type & FADING_UP)
    {
        if (backlight_fading_state == NOT_FADING)
        {
            /* make sure the backlight is at lowest level */
            backlight_hw_on();
        }
        backlight_fading_state = FADING_UP;
    }
    else
    {
        backlight_fading_state = NOT_FADING;
        _backlight_fade_update_state(backlight_brightness);
        backlight_hw_on();
        backlight_hw_brightness(backlight_brightness);
    }
}

static void backlight_setup_fade_down(void)
{
    if (backlight_fading_type & FADING_DOWN)
    {
        backlight_fading_state = FADING_DOWN;
    }
    else
    {
        backlight_fading_state = NOT_FADING;
        _backlight_fade_update_state(MIN_BRIGHTNESS_SETTING-1);
        backlight_hw_off();
#if (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_SW_HW_REG)
        /* write the lowest brightness level to the hardware so that
         * fading up is glitch free */
        backlight_hw_brightness(MIN_BRIGHTNESS_SETTING);
#endif
#ifdef HAVE_LCD_SLEEP
        backlight_lcd_sleep_countdown(true);
#endif
    }
}
#endif /* CONFIG_BACKLIGHT_FADING */

/* each time it went off, and when: what was done in the dark goes by the one
   it is in, not by when the UI noticed */
static unsigned int backlight_off_count;
static long backlight_off_tick;

long backlight_off_since(unsigned int *count)
{
    *count = backlight_off_count;
    return backlight_off_tick;
}

#ifdef LCD_SLEEP_ASLEEP_ONLY
/* The panel off only while the iPod sleeps (powermgmt.c), and only with the
   light off: as the sleep begins (backlight_lcd_power()), and as the light
   goes off in it, after a hand lit it without waking the sleep (Hold) */
static void lcd_sleep_if_asleep(void)
{
    if (powermgmt_asleep() && !backlight_hw_lit())
        lcd_sleep();
}
#endif

#ifdef HAVE_IDLE_SLEEP
/* The light on or coming on, by the light, not by its setting: Always On,
   Backlight's or Always On When Charging's, says on whatever the iPod's
   sleep did. The last branch, by the setting, is only the Video
   simulator's (no PWM) */
static bool backlight_lit_now(void)
{
#if CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_PWM
    return bl_dim_target != 0;
#elif defined(LCD_SLEEP_ASLEEP_ONLY) || defined(HAVE_BACKLIGHT_HW_LIT)
    return backlight_hw_lit();
#else
    return is_backlight_on(true);
#endif
}
#endif

static inline void do_backlight_off(void)
{
#ifdef HAVE_CPUFREQ_TURBO
    /* Overclock only while the screen is lit: dark playback, the sleep and
       Hold in the dark as without it */
    cpu_turbo_hold(TURBO_HOLD_DARK, true);
#endif
    backlight_off_count++;
    backlight_off_tick = current_tick;
    backlight_timer = 0;
#if BACKLIGHT_FADE_IN_THREAD
    backlight_setup_fade_down();
#else
    backlight_hw_off();
    /* targets that have fading need to start the countdown when done with
     * fading */
#ifdef HAVE_LCD_SLEEP
    backlight_lcd_sleep_countdown(true);
#endif
#ifdef LCD_SLEEP_ASLEEP_ONLY
    lcd_sleep_if_asleep();
#endif
#endif
}

/* Update state of backlight according to timeout setting */
static void backlight_update_state(void)
{

    int timeout = backlight_get_current_timeout();

    /* Backlight == OFF in the setting? */
    if (UNLIKELY(timeout < 0))
    {
        do_backlight_off();
#if defined(HAVE_TRANSFLECTIVE_LCD) && defined(HAVE_LCD_SLEEP)
#ifdef LCD_SLEEP_ASLEEP_ONLY
        /* not in the iPod's sleep, as Hold switched on asks with Dark on
           Hold on: the panel stays off, and comes on as the sleep ends
           (backlight_lcd_power()) */
        if (!powermgmt_asleep())
#endif
        /* LCD must be enabled to allow "passive" operation (backlight always off) */
        lcd_awake();
#endif
#if (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_SW_SETTING) \
    || (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_SW_HW_REG)
        /* necessary step to issue fading down when the setting is selected */
        if (queue_empty(&backlight_queue))
            queue_post(&backlight_queue, SYS_TIMEOUT, 0);
#endif
    }
    else
    {
        /* lighting up: the disk will soon be wanted */
        if (!is_backlight_on(true))
            storage_wake_ahead();
        backlight_timer = timeout;

#ifdef HAVE_LCD_SLEEP
        backlight_lcd_sleep_countdown(false); /* wake up lcd */
#endif

#if BACKLIGHT_FADE_IN_THREAD
        backlight_setup_fade_up();
#else
        backlight_hw_on();
#endif
#ifdef HAVE_CPUFREQ_TURBO
        /* lit, the LCD awake (lcd_awake() in _backlight_hw_enable()) */
        cpu_turbo_hold(TURBO_HOLD_DARK, false);
#endif
    }
}

#ifdef HAVE_REMOTE_LCD
/* Update state of remote backlight according to timeout setting */
static void remote_backlight_update_state(void)
{
    int timeout = remote_backlight_get_current_timeout();
    /* Backlight == OFF in the setting? */
    if (timeout < 0)
    {
        remote_backlight_timer = 0; /* Disable the timeout */
        remote_backlight_hw_off();
    }
    else
    {
        remote_backlight_timer = timeout;
        remote_backlight_hw_on();
    }
}
#endif /* HAVE_REMOTE_LCD */

/* Whether the wait was cut short for Hold Clicks' second pulse: a timeout
   then is not the light's, nor a fade's step */
static bool backlight_queue_wait(struct queue_event *ev)
{
    int ticks = BACKLIGHT_THREAD_TIMEOUT;
#if  (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_SW_SETTING) \
    || (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_SW_HW_REG)
    if (backlight_fading_state != NOT_FADING)
        ticks = FADE_DELAY;
#endif
#ifdef HAVE_HOLD_CLICKS
    if (hold_clicks_pending >= 0)
    {
        const long left = hold_clicks_due - current_tick;
        if (left < ticks)
        {
            queue_wait_w_tmo(&backlight_queue, ev, MAX(left, 0));
            return true;
        }
    }
#endif
    queue_wait_w_tmo(&backlight_queue, ev, ticks);
    return false;
}

void backlight_thread(void)
{
    struct queue_event ev;
    bool locked = false;

    while(1)
    {
        const bool for_pulse = backlight_queue_wait(&ev);
#ifdef HAVE_HOLD_CLICKS
#ifdef HAVE_SLEEP_32KHZ
        if (ev.id == BACKLIGHT_HOLD_CLICKS)
            hold_clicks_read = (unsigned int)ev.data & ~1u; /* locked too */
#endif
        hold_clicks_step();
#endif
        if (for_pulse && ev.id == SYS_TIMEOUT)
            continue; /* the light's time counts again from here, as after
                         any event */
        switch(ev.id)
        {   /* These events must always be processed */
#ifdef _BACKLIGHT_FADE_BOOST
            case BACKLIGHT_FADE_FINISH:
                cpu_boost(false);
                break;
#endif
#ifdef _BACKLIGHT_FADE_ENABLE
            case BACKLIGHT_FADE_FINISH:
                _backlight_hw_enable((bl_dim_current|bl_dim_target) != 0);
                break;
#endif

#ifndef SIMULATOR
            /* Here for now or else the aggressive init messes up scrolling */
#ifdef HAVE_REMOTE_LCD
            case SYS_REMOTE_PLUGGED:
                lcd_remote_on();
                lcd_remote_update();
                break;

            case SYS_REMOTE_UNPLUGGED:
                lcd_remote_off();
                break;
#elif defined HAVE_REMOTE_LCD_AS_MAIN
            case SYS_REMOTE_PLUGGED:
                lcd_on();
                lcd_update();
                break;

            case SYS_REMOTE_UNPLUGGED:
                lcd_off();
                break;
#endif /* HAVE_REMOTE_LCD/ HAVE_REMOTE_LCD_AS_MAIN */
#endif /* !SIMULATOR */
            case SYS_USB_CONNECTED:
                usb_acknowledge(SYS_USB_CONNECTED_ACK, ev.data);
                break;

            case BACKLIGHT_UNLOCK:
                /* the power-off it was locked for was refused (the database
                   busy, or a charger). Locked, the light stayed as the
                   power-off left it until the next power-off or a reset.
                   SYS_POWEROFF woke the LCD, and lit the light with Show
                   Shutdown Message on, as by default. */
                if (!locked)
                    break;
                locked = false;
#ifdef HAVE_IDLE_SLEEP
                if (powermgmt_asleep())
                {
                    /* Asleep, the light goes out again whatever its
                       setting: by its timeout it stayed lit a whole one,
                       and with Always On, which has none, until the sleep
                       ended. Lit, it stays a few seconds for the refusal's
                       message; dark already, do_backlight_off() puts the LCD
                       that SYS_POWEROFF woke to sleep again, at once (the
                       classic's within a second). Either is a new time dark
                       for backlight_off_since(), counted as one even if dark
                       already: only Return to Now Playing reads it, and only
                       with music playing. */
                    if (backlight_lit_now())
                    {
                        if (backlight_timer <= 0
                            || backlight_timer > BACKLIGHT_REFUSED_ASLEEP)
                            backlight_timer = BACKLIGHT_REFUSED_ASLEEP;
                    }
                    else
                        do_backlight_off();
                    break;
                }
#endif
#if defined(HAVE_LCD_SLEEP) && !defined(LCD_SLEEP_ASLEEP_ONLY) \
    && (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_PWM \
        || defined(HAVE_BACKLIGHT_HW_LIT))
                /* Awake and dark (Show Shutdown Message off), the Video's
                   LCD controller would stay powered until the light's next
                   time: its sleep is counted down again, as the light's
                   going out does. By the light itself, out and not fading
                   out (a fade's end starts the countdown in
                   backlight_isr()), never under a lit light: lit, the LCD
                   stays awake with it and sleeps as it goes out. The
                   classic's likewise, its light out by backlight_hw_lit().
                   The photo's panel stays on awake, by design; other
                   targets are only unlocked. */
                if (backlight_out())
                    backlight_lcd_sleep_countdown(true);
#endif
                break;

#ifdef BACKLIGHT_DRIVER_CLOSE
            /* Get out of here */
            case BACKLIGHT_QUIT:
                return;
#endif
        }
        if (locked)
            continue;

        switch(ev.id)
        {   /* These events are only processed if backlight isn't locked */
#ifdef HAVE_REMOTE_LCD
            case REMOTE_BACKLIGHT_TMO_CHANGED:
            case REMOTE_BACKLIGHT_ON:
                remote_backlight_update_state();
                break;

            case REMOTE_BACKLIGHT_OFF:
                remote_backlight_timer = 0; /* Disable the timeout */
                remote_backlight_hw_off();
                break;
#endif /* HAVE_REMOTE_LCD */

            case BACKLIGHT_TMO_CHANGED:
            case BACKLIGHT_ON:
                backlight_update_state();
                break;

            case BACKLIGHT_OFF:
                do_backlight_off();
                break;

            case BACKLIGHT_KEEP_ON:
                /* the last hold let go: a light lit by its timeout goes by a
                   whole one from now. Dark or always on, it stays. Lost from
                   a full queue, the light goes by what it had left */
                if (!keep_on_held() && backlight_timer > 0)
                    backlight_update_state();
                break;
#ifdef HAVE_HOLD_CLICKS
            case BACKLIGHT_HOLD_CLICKS:
                hold_clicks_start((unsigned int)ev.data);
                break;
#endif
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
            case BACKLIGHT_BRIGHTNESS_CHANGED:
                backlight_brightness = (int)ev.data;
                backlight_hw_brightness((int)ev.data);
#if  (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_SW_SETTING) \
    || (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_SW_HW_REG)
                /* receive backlight brightness */
                _backlight_fade_update_state((int)ev.data);
#endif
                break;
#endif /* HAVE_BACKLIGHT_BRIGHTNESS */
#ifdef HAVE_LCD_SLEEP
            case LCD_SLEEP:
#if CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_PWM
                /* posted as the light went out, or by an unlock in the dark:
                   not under a light lit since, as by a press just after the
                   unlock, nor while it fades; a fade-out's end posts it
                   again (backlight_isr()) */
                if (!backlight_out())
                    break;
#endif
                if (!lcd_sleep_put_off())
                    lcd_sleep();
                break;
#endif
#ifdef LCD_SLEEP_ASLEEP_ONLY
            case LCD_POWER:
                if (ev.data)
                    lcd_awake(); /* awake, dark: readable as before */
                else
                    lcd_sleep_if_asleep();
                break;
#endif
#ifdef HAVE_BUTTON_LIGHT
            case BUTTON_LIGHT_TMO_CHANGED:
            case BUTTON_LIGHT_ON:
                buttonlight_update_state();
                break;

            case BUTTON_LIGHT_OFF:
                buttonlight_timer = 0;
                buttonlight_hw_off();
                break;
#ifdef HAVE_BUTTONLIGHT_BRIGHTNESS
            case BUTTON_LIGHT_BRIGHTNESS_CHANGED:
                buttonlight_hw_brightness((int)ev.data);
                break;
#endif /* HAVE_BUTTONLIGHT_BRIGHTNESS */
#endif /* HAVE_BUTTON_LIGHT */

            case SYS_REBOOT:
            case SYS_POWEROFF:  /* Lock backlight on poweroff so it doesn't */
                locked = true;      /* go off before power is actually cut. */
#if !defined(BOOTLOADER)
#if defined(HAVE_LCD_SLEEP) /* bugfix ipod Video, 6G crashes if screen off at shutdown */
                lcd_awake();
#endif
                if (!global_settings.show_shutdown_message)
                    break;
#endif
                /* else fall through */
#if CONFIG_CHARGING
            case SYS_CHARGER_CONNECTED:
            case SYS_CHARGER_DISCONNECTED:
#endif
                backlight_update_state();
#ifdef HAVE_REMOTE_LCD
                remote_backlight_update_state();
#endif
                break;
            case SYS_TIMEOUT:
                backlight_handle_timeout();
                break;
        }
    } /* end while */
}

static void backlight_timeout_handler(void)
{
    if(backlight_timer > 0)
    {
        /* held, it stays lit as it is; and while a finger rests on the click
           wheel, which sends nothing while it stays still: lit by its last
           reading, the light's time counts from the lift */
        if (!keep_on_held()
#ifdef HAVE_WHEEL_POSITION
            && !button_wheel_holds_light()
#endif
           )
        {
            backlight_timer -= BACKLIGHT_THREAD_TIMEOUT;
            if(backlight_timer <= 0)
            {
                do_backlight_off();
            }
        }
    }
#ifdef HAVE_LCD_SLEEP
    else if(lcd_sleep_timer > 0)
    {
        lcd_sleep_timer -= BACKLIGHT_THREAD_TIMEOUT;
#if defined(HAVE_BACKLIGHT_HW_LIT) \
    && (CONFIG_BACKLIGHT_FADING != BACKLIGHT_FADING_PWM)
        /* the classic's: never under its light, still fading out or lit
           again: tried again at the next timeout */
        if(lcd_sleep_timer <= 0 && !backlight_out())
            lcd_sleep_timer = 1;
        else
#endif
        if(lcd_sleep_timer <= 0
#if CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_PWM
           /* as at LCD_SLEEP: not under the light, which a fade's end may
              have begun this for just as it was asked on; with Always On no
              light timer holds this one back */
           && backlight_out()
#endif
           && !lcd_sleep_put_off())
        {
            lcd_sleep();
        }
    }
#endif /* HAVE_LCD_SLEEP */
#ifdef LCD_SLEEPS_ASLEEP
    /* the iPod's sleep begun in the dark, the LCD kept awake by Keep Picture
       (its time not over yet, or Always), or the Video's BCM given up and
       still powered (lcd_powered()): to sleep too, within a second. A
       light going out in the sleep puts it to sleep at once
       (backlight_lcd_sleep_countdown()), the classic's here, once its fade
       is over; locked for a power-off, this isn't reached, and the LCD it
       woke stays awake */
    if (powermgmt_asleep() && lcd_powered() && backlight_out())
    {
        lcd_sleep_timer = 0;
        if (!lcd_sleep_put_off())
            lcd_sleep();
    }
#endif
#ifdef HAVE_REMOTE_LCD
    if(remote_backlight_timer > 0)
    {
        remote_backlight_timer -= BACKLIGHT_THREAD_TIMEOUT;
        if(remote_backlight_timer <= 0)
        {
            remote_backlight_hw_off();
        }
    }
#endif /* HAVE_REMOVE_LCD */
#ifdef HAVE_BUTTON_LIGHT
    if (buttonlight_timer > 0)
    {
        buttonlight_timer -= BACKLIGHT_THREAD_TIMEOUT;
        if (buttonlight_timer <= 0)
        {
            buttonlight_hw_off();
        }
    }
    if (buttonlight_ignored_timer > 0)
    {
        buttonlight_ignored_timer -= BACKLIGHT_THREAD_TIMEOUT;
        if (buttonlight_ignored_timer <= 0)
            ignore_buttonlight_on = false;
    }
#endif /* HAVE_BUTTON_LIGHT */
    if (backlight_ignored_timer > 0)
    {
        backlight_ignored_timer -= BACKLIGHT_THREAD_TIMEOUT;
        if (backlight_ignored_timer <= 0)
            ignore_backlight_on = false;
    }
}

static void backlight_handle_timeout(void)
{
#if  (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_SW_SETTING) \
    || (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_SW_HW_REG)
    if (backlight_fading_state != NOT_FADING)
    {
        if ((_backlight_fade_step(backlight_fading_state)))
        {   /* finished fading */
#ifdef HAVE_LCD_SLEEP
            if (backlight_fading_state == FADING_DOWN)
            {   /* start sleep countdown */
                 backlight_lcd_sleep_countdown(true);
            }
#endif
            backlight_fading_state = NOT_FADING;
        }
    }
    else
#endif /* CONFIG_BACKLIGHT_FADING */
        backlight_timeout_handler();
}

void backlight_init(void)
{
    queue_init(&backlight_queue, true);

    if (backlight_hw_init())
    {
#if (CONFIG_BACKLIGHT_FADING == BACKLIGHT_FADING_PWM)
        /* If backlight is already on, don't fade in. */
        bl_dim_target = BL_PWM_COUNT;
        bl_dim_fraction = (BL_PWM_COUNT<<16);
#endif
    }
    /* Leave all lights as set by the bootloader here. The settings load will
     * call the appropriate backlight_set_*() functions, only changing light
     * status if necessary. */
#ifdef BACKLIGHT_DRIVER_CLOSE
    backlight_thread_id =
#endif
    create_thread(backlight_thread, backlight_stack,
                  sizeof(backlight_stack), 0, backlight_thread_name
                  IF_PRIO(, PRIORITY_USER_INTERFACE)
                  IF_COP(, CPU));
}

#ifdef BACKLIGHT_DRIVER_CLOSE
void backlight_close(void)
{
    unsigned int thread = backlight_thread_id;

    /* Wait for thread to exit */
    if (thread == 0)
        return;

    backlight_thread_id = 0;

    queue_post(&backlight_queue, BACKLIGHT_QUIT, 0);
    thread_wait(thread);
}
#endif /* BACKLIGHT_DRIVER_CLOSE */

/* An ON lights the light by its settings as they are then, with a whole
   timeout, so one just behind another adds nothing. The wheel posts one for
   each of its packets while it's touched and lit, or, in a touch begun dark,
   touched 300 ms without a press, and another as it steps. Folded at the head
   alone, they would pile up behind any other event not yet read, and the full
   queue would drop that one as its oldest (queue_make_room()): a brightness,
   a USB connection the thread must acknowledge, a power-off's lock or its
   unlock. Folded at the tail too, an ON is queued only behind another kind of
   event, or into an empty queue. */
static void backlight_post_on(void)
{
    queue_remove_from_head(&backlight_queue, BACKLIGHT_ON);
    queue_post_unless_last(&backlight_queue, BACKLIGHT_ON, 0);
}

void backlight_on(void)
{
    if(!ignore_backlight_on)
        backlight_post_on();
}

void backlight_on_ignore(bool value, int timeout)
{
    ignore_backlight_on = value;
    backlight_ignored_timer = timeout;
}

void backlight_off(void)
{
    queue_post(&backlight_queue, BACKLIGHT_OFF, 0);
}

void backlight_shutdown_cancelled(void)
{
    queue_post(&backlight_queue, BACKLIGHT_UNLOCK, 0);
}

void backlight_keep_on(bool keep)
{
    if (keep)
        keep_on_holds++;
    else if (keep_on_holds > 0 && --keep_on_holds == 0 && !keep_on_aside)
        queue_post(&backlight_queue, BACKLIGHT_KEEP_ON, 0);
}

void backlight_keep_on_aside(bool aside)
{
    if (aside)
        keep_on_aside++;
    else if (keep_on_aside > 0)
        keep_on_aside--;
}

int backlight_keep_on_aside_lift(void)
{
    const int aside = keep_on_aside;
    keep_on_aside = 0;
    return aside;
}

void backlight_keep_on_aside_put(int aside)
{
    keep_on_aside += aside;
}

#ifdef LCD_SLEEP_ASLEEP_ONLY
void backlight_lcd_power(bool on)
{
    queue_post(&backlight_queue, LCD_POWER, on);
}
#endif

/* returns true when the backlight is on,
 * and optionally when it's set to always off. */
bool is_backlight_on(bool ignore_always_off)
{
    int timeout = backlight_get_current_timeout();
    return (backlight_timer > 0)   /* countdown */
        || (timeout == 0) /* always on */
        || ((timeout < 0) && !ignore_always_off);
}

/* return value in ticks; 0 means always on, <0 means always off */
int backlight_get_current_timeout(void)
{
    if ((backlight_on_button_hold != 0)
#if (defined(HAVE_REMOTE_LCD_AS_MAIN) && defined(HAS_REMOTE_BUTTON_HOLD))
        && remote_button_hold()
#elif defined(HAS_BUTTON_HOLD)
        && button_hold()
#else
        && is_keys_locked()
#endif
        )
        return (backlight_on_button_hold == 2) ? 0 : -1;
        /* always on or always off */
    else
#if CONFIG_CHARGING
        if (power_input_present())
            return backlight_timeout_plugged;
        else
#endif
            return backlight_timeout_normal;
}

void backlight_set_timeout(int value)
{
    backlight_timeout_normal = HZ * value;
    queue_post(&backlight_queue, BACKLIGHT_TMO_CHANGED, 0);
}

#if CONFIG_CHARGING
void backlight_set_timeout_plugged(int value)
{
    backlight_timeout_plugged = HZ * value;
    queue_post(&backlight_queue, BACKLIGHT_TMO_CHANGED, 0);
}
#endif /* CONFIG_CHARGING */

#ifdef HAS_BUTTON_HOLD
/* Hold button change event handler. */
void backlight_hold_changed(bool hold_button)
{
#ifndef BOOTLOADER
    skin_request_update_locked(hold_button);
#endif
#ifdef HAVE_IDLE_SLEEP
    /* unlocked by a hand: wakes the sleep, at 24 MHz or at 32 kHz, whose
       wake by Hold the tick takes here too; and it lights the screen below,
       so the next press acts, not only wakes it (button.c). Not locked:
       holding Play, then sliding Hold on, is how Apple's firmware is put to
       sleep */
    if (!hold_button)
    {
        reset_poweroff_timer();
        button_wake_silence(false);
    }
#endif
    if (!hold_button || (backlight_on_button_hold > 0))
    {
        /* if unlocked or override in effect */

        /*backlight_on(); REMOVED*/
        backlight_post_on();
    }
#ifdef HAVE_HOLD_CLICKS
    /* the pattern by the thread, never here in the tick. Every switch is
       counted. With the setting On it is posted as a brightness is
       (backlight_set_brightness()): an event not yet read with only ONs
       behind it takes the new switch in its place, so switches the thread
       hasn't read keep one slot while nothing else comes between them.
       Behind any other event a new one is queued, and hold_clicks_start()
       skips the one before it: either way only the last switch plays. None
       for Hold on at boot: button_init() finds it before settings_load(), the
       setting Off until then */
    const unsigned int switches = hold_clicks_switches + 2;
    hold_clicks_switches = switches;
    if (global_settings.hold_clicks)
    {
#ifdef HAVE_SLEEP_32KHZ
        hold_clicks_posted_tick = current_tick;
        hold_clicks_posted = switches;
#endif
        queue_post_or_update(&backlight_queue, BACKLIGHT_HOLD_CLICKS,
                             (intptr_t)(switches | hold_button), BACKLIGHT_ON);
    }
#endif
}
#endif /* HAS_BUTTON_HOLD */

void backlight_set_on_button_hold(int index)
{
    if ((unsigned)index >= 3)
        /* if given a weird value, use default */
        index = 0;

    backlight_on_button_hold = index;
    queue_post(&backlight_queue, BACKLIGHT_TMO_CHANGED, 0);
}

#ifdef HAVE_LCD_SLEEP_SETTING
void lcd_set_sleep_after_backlight_off(int timeout_seconds)
{
    lcd_sleep_timeout = HZ * timeout_seconds;

    if (is_backlight_on(true))
    /* Timer will be set when bl turns off or bl set to on. */
        return;

    /* Backlight is Off */
    if (lcd_sleep_timeout < 0)
        lcd_sleep_timer = 0; /* Always: until the iPod's sleep */
    else if (lcd_sleep_timeout == 0)
        lcd_sleep_timer = 1; /* Off: at the next timeout */
    else
        lcd_sleep_timer = lcd_sleep_timeout; /* other */
}
#endif /* HAVE_LCD_SLEEP_SETTING */

#ifdef HAVE_REMOTE_LCD
void remote_backlight_on(void)
{
    queue_post(&backlight_queue, REMOTE_BACKLIGHT_ON, 0);
}

void remote_backlight_off(void)
{
    queue_post(&backlight_queue, REMOTE_BACKLIGHT_OFF, 0);
}

void remote_backlight_set_timeout(int value)
{
    remote_backlight_timeout_normal = HZ * value;
    queue_post(&backlight_queue, REMOTE_BACKLIGHT_TMO_CHANGED, 0);
}

#if CONFIG_CHARGING
void remote_backlight_set_timeout_plugged(int value)
{
    remote_backlight_timeout_plugged = HZ * value;
    queue_post(&backlight_queue, REMOTE_BACKLIGHT_TMO_CHANGED, 0);
}
#endif /* CONFIG_CHARGING */

#ifdef HAS_REMOTE_BUTTON_HOLD
/* Remote hold button change event handler. */
void remote_backlight_hold_changed(bool rc_hold_button)
{
    if (!rc_hold_button || (remote_backlight_on_button_hold > 0))
        /* if unlocked or override */
        remote_backlight_on();
}

void remote_backlight_set_on_button_hold(int index)
{
    if ((unsigned)index >= 3)
        /* if given a weird value, use default */
        index = 0;

    remote_backlight_on_button_hold = index;
    queue_post(&backlight_queue, REMOTE_BACKLIGHT_TMO_CHANGED, 0);
}
#endif /* HAS_REMOTE_BUTTON_HOLD */

/* return value in ticks; 0 means always on, <0 means always off */
int remote_backlight_get_current_timeout(void)
{
#ifdef HAS_REMOTE_BUTTON_HOLD
    if (remote_button_hold() && (remote_backlight_on_button_hold != 0))
        return (remote_backlight_on_button_hold == 2)
                                 ? 0 : -1;  /* always on or always off */
    else
#endif
#if CONFIG_CHARGING
        if (power_input_present())
            return remote_backlight_timeout_plugged;
        else
#endif
            return remote_backlight_timeout_normal;
}

/* returns true when the backlight is on, and
 * optionally  when it's set to always off */
bool is_remote_backlight_on(bool ignore_always_off)
{
    int timeout = remote_backlight_get_current_timeout();
    return (remote_backlight_timer > 0)   /* countdown */
        || (timeout == 0) /* always on */
        || ((timeout < 0) && !ignore_always_off);
}

#endif /* HAVE_REMOTE_LCD */

#ifdef HAVE_BACKLIGHT_BRIGHTNESS
/* Only the last level set matters. The wheel sets it step by step (the
   Control Center and the slider, Night Mode's brightness) and posts ONs for
   its packets in between: BR ON BR ON... The ONs fold at the tail
   (backlight_post_on()), but a BR for each step would still fill the queue
   in one long stall of the backlight thread, and the full queue drops its
   oldest event, which may be one that nothing posts again: a USB connection
   to acknowledge, a power-off's lock or its unlock. So a BR not yet read,
   with only ONs behind it, takes the new level in its place, and is read
   before those ONs rather than after them: either way the light ends as
   they leave it, at the last level. Behind any other event a BR is queued
   as before: one set after a power-off's unlock, say, must not be read in
   its lock, which ignores it. */
void backlight_set_brightness(int val)
{
    if (val < MIN_BRIGHTNESS_SETTING)
        val = MIN_BRIGHTNESS_SETTING;
    else if (val > MAX_BRIGHTNESS_SETTING)
        val = MAX_BRIGHTNESS_SETTING;

    queue_post_or_update(&backlight_queue, BACKLIGHT_BRIGHTNESS_CHANGED, val,
                         BACKLIGHT_ON);
}
#endif /* HAVE_BACKLIGHT_BRIGHTNESS */

#ifdef HAVE_BUTTONLIGHT_BRIGHTNESS
void buttonlight_set_brightness(int val)
{
    if (val < MIN_BRIGHTNESS_SETTING)
        val = MIN_BRIGHTNESS_SETTING;
    else if (val > MAX_BRIGHTNESS_SETTING)
        val = MAX_BRIGHTNESS_SETTING;

     queue_post(&backlight_queue, BUTTON_LIGHT_BRIGHTNESS_CHANGED, val);
}
#endif /* HAVE_BUTTONLIGHT_BRIGHTNESS */

#if defined(HAVE_HOLD_CLICKS) && defined(LCD_SLEEP_ASLEEP_ONLY)
/* On the thread only, before the photo's panel switching holds it up longer
   than a pattern's gap (lcd-color_nano.c): a pending second pulse played at
   its tick, at most 12 ticks on. Played after, Hold on's short gap would be
   felt as Hold off's long one */
void backlight_hold_clicks_finish(void)
{
    while (hold_clicks_pending >= 0)
    {
        const long left = hold_clicks_due - current_tick;
        if (left <= 0)
            break;
        sleep(left);
    }
    hold_clicks_step();
}
#endif

#else /* !defined(HAVE_BACKLIGHT) || !defined(BACKLIGHT_FULL_INIT)
    -- no backlight, empty dummy functions */

#if defined(HAVE_BACKLIGHT) && !defined(BACKLIGHT_FULL_INIT)
void backlight_init(void)
{
    (void)backlight_hw_init();
    backlight_hw_on();
}
#endif

void backlight_on(void) {}
void backlight_off(void) {}
void backlight_shutdown_cancelled(void) {}
void backlight_keep_on(bool keep) {(void)keep;}
void backlight_keep_on_aside(bool aside) {(void)aside;}
int backlight_keep_on_aside_lift(void) {return 0;}
void backlight_keep_on_aside_put(int aside) {(void)aside;}
void backlight_set_timeout(int value) {(void)value;}

bool is_backlight_on(bool ignore_always_off)
{
    (void)ignore_always_off;
    return true;
}
#ifdef HAVE_REMOTE_LCD
void remote_backlight_on(void) {}
void remote_backlight_off(void) {}
void remote_backlight_set_timeout(int value) {(void)value;}

bool is_remote_backlight_on(bool ignore_always_off)
{
    (void)ignore_always_off;
    return true;
}
#endif /* HAVE_REMOTE_LCD */
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
void backlight_set_brightness(int val) { (void)val; }
#endif

#ifdef HAVE_BUTTON_LIGHT
void buttonlight_on(void) {}
#ifdef HAVE_BUTTONLIGHT_BRIGHTNESS
void buttonlight_set_brightness(int val) { (void)val; }
#endif
#endif /* HAVE_BUTTON_LIGHT */

#endif /* defined(HAVE_BACKLIGHT) && defined(BACKLIGHT_FULL_INIT) */

#ifndef HAVE_BUTTON_LIGHT /* Dummy Functions */
void buttonlight_on(void) {}
void buttonlight_on_ignore(bool value, int timeout){(void)value;(void)timeout;}
void buttonlight_off(void) {}
void buttonlight_set_timeout(int value) {(void)value;}
#endif /* ndef HAVE_BUTTON_LIGHT */

#ifndef HAVE_BUTTONLIGHT_BRIGHTNESS  /* Dummy Functions */
void buttonlight_set_brightness(int val) { (void)val; }
#endif /* ndef HAVE_BUTTONLIGHT_BRIGHTNESS */
