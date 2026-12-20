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

/*
 * Rockbox button functions
 */

#include <stdlib.h>
#include "config.h"
#include "system.h"
#include "button.h"
#include "kernel.h"
#include "thread.h"
#include "backlight.h"
#include "serial.h"
#include "power.h"
#include "powermgmt.h"
#if defined(HAVE_SDL)
#include <SDL.h>
#if (SDL_MAJOR_VERSION > 1)
#include "button-sdl.h"
#else
#include "button-target.h"
#endif
#endif /* HAVE_SDL */
#ifdef HAVE_REMOTE_LCD
#include "lcd-remote.h"
#endif
#if defined(HAVE_TRANSFLECTIVE_LCD) && defined(HAVE_LCD_SLEEP)
#include "lcd.h"       /* lcd_active() prototype */
#endif

#if defined(IPOD_ACCESSORY_PROTOCOL) && (defined(IPOD_COLOR) || defined(IPOD_4G) || defined(IPOD_MINI) || defined(IPOD_MINI2G))
#include "iap.h"
#endif

static long lastbtn;   /* Last valid button status */
static long last_read; /* Last button status, for debouncing/filtering */
static bool flipped;  /* buttons can be flipped to match the LCD flip */

#ifdef HAVE_BACKLIGHT /* Filter first keypress function pointer */
static bool (*keypress_filter_fn)(int, int);
#ifdef HAVE_REMOTE_LCD
static bool (*remote_keypress_filter_fn)(int, int);
#endif
#endif /* HAVE_BACKLIGHT */

#ifdef HAVE_SW_POWEROFF
static bool enable_sw_poweroff = true;
#endif

/* how long until repeat kicks in, in centiseconds */
#define REPEAT_START      (30*HZ/100)

/* The next two make repeat "accelerate", which is nice for lists
 * which begin to scroll a bit faster when holding until the
 * real list acceleration kicks in (this smooths acceleration).
 *
 * Note that touchscreen pointing events are not subject to this
 * acceleration and always use REPEAT_INTERVAL_TOUCH. That value
 * essentially determines the touchscreen polling rate.
 */

/* the speed repeat starts at, in centiseconds */
#define REPEAT_INTERVAL_START   (16*HZ/100)
/* speed repeat finishes at, in centiseconds */
#define REPEAT_INTERVAL_FINISH  (5*HZ/100)
/* repeat interval for touch events */
#define REPEAT_INTERVAL_TOUCH   (4*HZ/100)

#if defined(HAVE_SW_POWEROFF) && defined(HAVE_IDLE_SLEEP)
/* a Play held on this long after the sleep it asked for, which comes at about
   3 s (POWEROFF_COUNT), powers off: at about 6 s from the press */
#ifndef POWEROFF_HELD_TICKS
#define POWEROFF_HELD_TICKS     (3*HZ)
#endif

/* the power-off button held, for that sleep and power-off: never in a
   remote's multimedia code, whose low bits are the iPod's buttons' (VOL+'s
   is PLAY's, see remote_key()). The classic's headset remote holds VOL+ as
   one code for up to 5 s (mikey-6g.c). A Play held with a headset key reads
   as that key, so it doesn't count either */
static inline bool poweroff_button_held(int btn)
{
    return (btn & POWEROFF_BUTTON) && !(btn & BUTTON_MULTIMEDIA);
}
#endif

static int lastdata = 0;
static int button_read(int *data);

#ifdef HAVE_TOUCHSCREEN
static long last_touchscreen_touch;
#endif

static void button_remote_post(void)
{
#if defined(HAS_SERIAL_REMOTE) && !defined(SIMULATOR)
    /* Post events for the remote control */
    int btn = remote_control_rx();
    if(btn)
        button_queue_try_post(btn, 0);
#endif
}

#if defined(HAVE_HEADPHONE_DETECTION)
static int hp_detect_callback(struct timeout *tmo)
{
    /* Try to post only transistions */
    const long id = tmo->data ? SYS_PHONE_PLUGGED : SYS_PHONE_UNPLUGGED;
    button_queue_post_remove_head(id, 0);
#ifdef HAVE_IDLE_SLEEP
    reset_poweroff_timer(); /* a hand did it: wakes the sleep */
#endif

#if defined(IPOD_ACCESSORY_PROTOCOL) && (defined(IPOD_COLOR) || defined(IPOD_4G) || defined(IPOD_MINI) || defined(IPOD_MINI2G))
    if (id == SYS_PHONE_UNPLUGGED)
        iap_reset_state(IF_IAP_MP(1));
#endif

    return 0;
    /*misc.c:hp_unplug_change*/
}
#endif

#if defined(HAVE_LINEOUT_DETECTION)
static int lo_detect_callback(struct timeout *tmo)
{
    /* Try to post only transistions */
    const long id = tmo->data ? SYS_LINEOUT_PLUGGED : SYS_LINEOUT_UNPLUGGED;
    button_queue_post_remove_head(id, 0);

    return 0;
    /*misc.c:lo_unplug_change*/
}
#endif

static void check_audio_peripheral_state(void)
{
#if defined(HAVE_HEADPHONE_DETECTION)
    static struct timeout hp_detect_timeout; /* Debouncer for headphone plug/unplug */
    static bool phones_present = false;

    if (headphones_inserted() != phones_present)
    {
        /* Use the autoresetting oneshot to debounce the detection signal */
        phones_present = !phones_present;
        timeout_register(&hp_detect_timeout, hp_detect_callback,
                         HZ/2, phones_present);
    }
#endif
#if defined(HAVE_LINEOUT_DETECTION)
    static struct timeout lo_detect_timeout; /* Debouncer for lineout plug/unplug */
    static bool lineout_present = false;

    if (lineout_inserted() != lineout_present)
    {
        /* Use the autoresetting oneshot to debounce the detection signal */
        lineout_present = !lineout_present;
        timeout_register(&lo_detect_timeout, lo_detect_callback,
                         HZ/2, lineout_present);
    }
#endif
}

#ifdef BACKLIGHT_FILTER_EXEMPT
/* the buttons that work with the screen dark, and leave it dark; with
   dark_stock none, and every press goes on and lights it (Wake Screen's
   Original, as Apple's firmware), a remote's music key aside (remote_key()) */
static volatile int dark_exempt = BACKLIGHT_FILTER_EXEMPT;
static volatile bool dark_wheel = false;
static volatile bool dark_stock = false;
static volatile bool dark_remote_tracks = false;

void button_set_dark_controls(bool stock, bool buttons, bool wheel,
                              bool remote_tracks)
{
#ifdef BACKLIGHT_DARK_EXEMPT
    dark_exempt = buttons ? BACKLIGHT_DARK_EXEMPT : BACKLIGHT_FILTER_EXEMPT;
#endif
    dark_wheel = wheel;
    dark_stock = stock;
    dark_remote_tracks = remote_tracks;
}

bool button_dark_wheel(void)
{
    return dark_wheel;
}

/* A remote's music key acts at its first press and leaves a dark screen
   dark, whatever Wake Screen is, as on Apple's firmware:
   - a headset remote's (BUTTON_MULTIMEDIA_*, read here from the classic's
     inline remote; an accessory's are posted to the queue straight), told
     by its own bit, not its low bits: those are the iPod's buttons'
     (PLAYPAUSE's is SELECT's, VOL+'s is PLAY's);
   - a dock remote's, alone (BUTTON_RC_MUSIC, and BUTTON_RC_MUSIC_TRACK
     where ⏮/⏭ are the music's). */
static inline bool remote_key(int button)
{
    if (button & BUTTON_MULTIMEDIA)
        return true;
    const int music = BUTTON_RC_MUSIC
                      | (dark_remote_tracks ? BUTTON_RC_MUSIC_TRACK : 0);
    return button && !(button & ~music);
}

/* a press of those alone, or a remote's music key, with the screen dark,
   which doesn't light it */
static bool works_dark(int button)
{
    if (is_backlight_on(false) || !button)
        return false;
    return remote_key(button) || (!dark_stock && !(button & ~dark_exempt));
}
#endif

/* A new press that adds a button to those held, a chord's second, as Select
   with Play: posted even while the queue holds something, as the first one's
   press while the screen is drawn after it; the chord was dropped then, and
   Now Playing missed it. Any other new press is dropped while the queue holds
   anything but wake-ups (button_queue_post_press(): presses don't pile up
   behind a busy screen). Set by button_tick() for each new press */
static bool chord_press;

static void post_press(int button, int data)
{
    if (chord_press)
        button_queue_post(button, data);
    else
        button_queue_post_press(button, data);
}

#ifdef HAVE_BACKLIGHT
/* disabled function is shared between Main & Remote LCDs */
static bool filter_first_keypress_disabled(int button, int data)
{
    post_press(button, data);
    return false;
}

static bool filter_first_keypress_enabled(int button, int data)
{
#if defined(HAVE_TRANSFLECTIVE_LCD) && defined(HAVE_LCD_SLEEP)
    if ((is_backlight_on(false) && lcd_active())
#else
    if (is_backlight_on(false)
#endif
#ifdef BACKLIGHT_FILTER_EXEMPT
        /* on the iPod Video too, whose screen is of the first kind */
        || (button & dark_exempt)
        /* Stock: no first press only lights it */
        || dark_stock
        /* nor a remote's music key, ever */
        || remote_key(button)
#endif
       )
    {
        return filter_first_keypress_disabled(button, data);
    }
    return true;
}

#ifdef BACKLIGHT_FILTER_EXEMPT
/* the press leaves the screen dark: a remote's music key always; the rest
   that works dark only while a first press is filtered, as without that
   every press lights it */
static bool stays_dark(int button)
{
    return works_dark(button)
           && (remote_key(button)
               || keypress_filter_fn == filter_first_keypress_enabled);
}
#endif

#ifdef HAVE_REMOTE_LCD
static bool filter_first_remote_keypress_enabled(int button, int data)
{
    if (is_remote_backlight_on(false)
#if defined(IRIVER_H100_SERIES) || defined(IRIVER_H300_SERIES)
        || (remote_type()==REMOTETYPE_H300_NONLCD)
#endif
    )
    {
        return filter_first_keypress_disabled(button, data);
    }
    return true;
}
#endif /* def HAVE_REMOTE_LCD */
#endif /* def HAVE_BACKLIGHT */

#ifdef HAVE_IDLE_SLEEP
/* After a sleep, while the screen is still dark, the first press of the
   iPod's own buttons only wakes it, as Apple's firmware has it (its
   silencer): armed as a sleep begins, whatever Wake Screen is, that press
   posts nothing, nor its repeats, a button added to it, or their releases,
   until all are let go. It only counts as use and lights the screen, which
   no button leaves dark here: else a Play or a ⏮/⏭ that works dark would
   show nothing at all. A Play held on still asks for the sleep and the
   power-off. Once the screen is lit some other way, the next press acts:
   disarmed by Hold switched off (backlight.c), a charger plugged in or
   out (powermgmt.c), headphones plugged in with Pause on Unplug (misc.c),
   a USB cable, a computer's or a charger's (usb.c), a remote's or an
   accessory's key that lights it (button_tick()), and on the Video by a
   press or a tap the sleep at 32 kHz lost as it woke, which lights it once
   it is let go (button-clickwheel.c); one still held as it wakes comes
   here as at 24 MHz. By a touch of the wheel too, as it lights the screen,
   after resting a moment, or at once with Backlight Always On, which the
   sleep keeps dark as well (button-clickwheel.c), where Apple's firmware
   keeps the rule: a press in that touch before its light is the wake's.
   Disarmed too by a turn of the wheel, which acts at once, and by music
   playing (powermgmt.c). A wake that leaves the screen dark keeps it:
   headphones pulled out, a remote's music key, which passes as ever, a
   touch too short to light it, kept dark by Wake Screen or by Backlight
   Off. A remote's and an accessory's keys pass unless the wake's press is
   still held: Apple's silencer is in its wheel's path only. Never armed
   but by a sleep, and again as a held Play's hold ends in it
   (powermgmt.c): a dark screen without one, USB's screen, a plugin, the
   lock screen read presses as ever. */
static volatile bool wake_armed; /* the next press is the wake's */
static bool wake_held;           /* the tick's own: that press is down */

void button_wake_silence(bool on)
{
    wake_armed = on;
}

/* this press, or this repeat, goes nowhere */
static bool wake_silenced(int btn, bool repeat)
{
    if (wake_held)
        return true;
    /* a repeat of a press from before the sleep passes on; a remote's key
       too, alone or with the iPod's */
    if (!wake_armed || repeat || (btn & ~BUTTON_MAIN))
        return false;
    wake_armed = false;
    wake_held = true;
    return true;
}
#endif /* HAVE_IDLE_SLEEP */

#ifdef HAVE_BACKLIGHT
/* the light for a press that went on, past the silencer or with none armed:
   lit by a remote's key or a repeat from before the sleep, the next press
   acts too */
static void press_light_on(void)
{
    backlight_on();
#ifdef HAVE_IDLE_SLEEP
    wake_armed = false;
#endif
}
#endif

static void button_tick(void)
{
    static int count = 0;
    static int repeat_speed = REPEAT_INTERVAL_START;
#ifdef HAVE_SW_POWEROFF
    static int repeat_count = 0;
#ifdef HAVE_IDLE_SLEEP
    static bool held_to_sleep = false; /* this press asked for the sleep */
    static bool held_to_off = false;   /* and then for the power-off */
    static long held_to_sleep_tick;
#endif
#endif
    static bool repeat = false;
    static bool post = false;
#ifdef HAVE_BACKLIGHT
    static bool skip_release = false;
#ifdef HAVE_REMOTE_LCD
    static bool skip_remote_release = false;
#endif
#endif
    int diff;
    int btn;
    int data = 0;

    button_remote_post();

    btn = button_read(&data);

    check_audio_peripheral_state();

#if defined(HAVE_SW_POWEROFF) && defined(HAVE_IDLE_SLEEP)
    if (!poweroff_button_held(btn))
        held_to_sleep = held_to_off = false;
#endif

    /* Find out if a key has been released */
    diff = btn ^ lastbtn;
    if(diff && (btn & diff) == 0)
    {
#ifdef HAVE_IDLE_SLEEP
        if (wake_held)
        {
            /* the wake's press let go: the release goes nowhere either,
               nor any release once all are */
            if (!btn)
            {
                wake_held = false;
#ifdef HAVE_BACKLIGHT
                skip_release = false;
#endif
            }
        }
        else
#endif
#ifdef HAVE_BACKLIGHT
#ifdef HAVE_REMOTE_LCD
        if(diff & BUTTON_REMOTE)
            if(!skip_remote_release)
                button_queue_try_post(BUTTON_REL | diff, data);
            else
                skip_remote_release = false;
        else
#endif
            if(!skip_release)
                button_queue_try_post(BUTTON_REL | diff, data);
            else
                skip_release = false;
#else
        button_queue_try_post(BUTTON_REL | diff, data);
#endif
    }
    else
    {
        if ( btn )
        {
            /* normal keypress */
            if ( btn != lastbtn )
            {
                post = true;
                repeat = false;
                repeat_speed = REPEAT_INTERVAL_START;
            }
            else /* repeat? */
            {

#if defined(DX50) || defined(DX90)
                /*
                    Power button on these devices reports two distinct key codes, which are
                    triggerd by a short or medium duration press. Additionlly a long duration press
                    will trigger a hard reset, which is hardwired.

                    The time delta between medium and long duration press is not large enough to
                    register here as power off repeat. A hard reset is triggered before Rockbox
                    can power off.

                    To cirumvent the hard reset, Rockbox will shutdown on the first POWEROFF_BUTTON
                    repeat. POWEROFF_BUTTON is associated with the a medium duration press of the
                    power button.
                */
                if(btn & POWEROFF_BUTTON)
                {
                    sys_poweroff();
                }
#endif

                if ( repeat )
                {
                    if (!post)
                        count--;
                    if (count == 0) {
                        post = true;
                        /* yes we have repeat */
                        if (repeat_speed > REPEAT_INTERVAL_FINISH)
                            repeat_speed--;
#ifdef HAVE_TOUCHSCREEN
                        if(btn & BUTTON_TOUCHSCREEN)
                            repeat_speed = REPEAT_INTERVAL_TOUCH;
#endif

                        count = repeat_speed;

#ifdef HAVE_SW_POWEROFF
                        repeat_count++;
#ifdef HAVE_IDLE_SLEEP
                        /* asleep instead, as on Apple's firmware, once: the
                           rest of this press, its release too, goes nowhere
                           and wakes nothing. Held on as long again, it powers
                           off the orderly way, all saved, as Turn Off After
                           Sleep does; on a charger it stays asleep
                           (powermgmt.c). No power_off() as a last resort: a
                           Play held in a pocket would cut the power, nothing
                           saved. */
                        if (enable_sw_poweroff && poweroff_button_held(btn) &&
                            repeat_count > POWEROFF_COUNT && !held_to_sleep)
                        {
                            held_to_sleep = true;
                            held_to_sleep_tick = current_tick;
#ifdef HAVE_BACKLIGHT
                            skip_release = true;
#endif
                            sys_sleep();
                        }
                        else if (enable_sw_poweroff && held_to_sleep &&
                                 !held_to_off &&
                                 TIME_AFTER(current_tick, held_to_sleep_tick
                                            + POWEROFF_HELD_TICKS))
                        {
                            held_to_off = true;
                            sys_sleep_poweroff();
                        }
#else
                        /* Send a SYS_POWEROFF event if we have a device
                           which doesn't shut down easily with the OFF
                           key */

                        if (enable_sw_poweroff &&
                            (btn & POWEROFF_BUTTON
#ifdef RC_POWEROFF_BUTTON
                                    || btn == RC_POWEROFF_BUTTON
#endif
                                    ) &&
#if CONFIG_CHARGING && !defined(HAVE_POWEROFF_WHILE_CHARGING)
                                !charger_inserted() &&
#endif
                                repeat_count > POWEROFF_COUNT)
                        {
                            /* Tell the main thread that it's time to
                               power off */
                            sys_poweroff();

                            /* Safety net for players without hardware
                               poweroff */
#if (CONFIG_PLATFORM & PLATFORM_NATIVE)
                            if(repeat_count > POWEROFF_COUNT * 10)
                                power_off();
#endif
                        }
#endif /* HAVE_IDLE_SLEEP */
#endif
                    }
                }
                else
                {
                    ++count;
                    if (count > REPEAT_START
#ifdef HAVE_TOUCHSCREEN
                        /* For touch events we want to repost quickly since
                         * the coordinates can change */
                        || ((btn & BUTTON_TOUCHSCREEN) &&
                            count > REPEAT_INTERVAL_TOUCH)
#endif
                        )
                    {
                        post = true;
                        repeat = true;
#ifdef HAVE_SW_POWEROFF
                        repeat_count = 0;
#endif
                        /* initial repeat */
#ifdef HAVE_TOUCHSCREEN
                        if (btn & BUTTON_TOUCHSCREEN)
                            count = REPEAT_INTERVAL_TOUCH;
                        else
#endif
                        {
                            count = REPEAT_INTERVAL_START;
                        }
                    }
                }
            }
#if defined(HAVE_SW_POWEROFF) && defined(HAVE_IDLE_SLEEP)
            if (held_to_sleep)
                post = false;
#endif
            if ( post )
            {
#ifdef HAVE_IDLE_SLEEP
                if (wake_silenced(btn, repeat))
                {
                    /* the wake's: seen, and nothing else */
#ifdef HAVE_BACKLIGHT
                    backlight_on();
                    buttonlight_on();
#endif
                    post = false;
                }
                else
#endif
                if (repeat)
                {
                    /* Only post repeat events if the queue is empty,
                     * to avoid afterscroll effects. */
                    if (button_queue_try_post(BUTTON_REPEAT | btn, data))
                    {
#ifdef HAVE_BACKLIGHT
#ifdef HAVE_REMOTE_LCD
                        skip_remote_release = false;
#endif
                        skip_release = false;
#endif
                        post = false;
                        /* Need to post back/buttonlight_on() on repeat buttons */
#ifdef HAVE_BACKLIGHT
#ifdef HAVE_REMOTE_LCD
                        if (btn & BUTTON_REMOTE) {
                            remote_backlight_on();
                        }
                        else
#endif
                        {
#ifdef BACKLIGHT_FILTER_EXEMPT
                            /* ⏭ held to go through the track, unseen */
                            if (!stays_dark(btn))
#endif
                                press_light_on();
                            buttonlight_on();
                        }
#endif
                    }
                }
                else
                {
                    chord_press = lastbtn && !(lastbtn & ~btn);
#ifdef HAVE_BACKLIGHT
#ifdef HAVE_REMOTE_LCD
                    if (btn & BUTTON_REMOTE) {
                        skip_remote_release = remote_keypress_filter_fn(btn, data);
                        remote_backlight_on();
                    }
                    else
#endif
                    {
                        skip_release = keypress_filter_fn(btn, data);
#ifdef BACKLIGHT_FILTER_EXEMPT
                        /* what works without looking leaves the screen dark,
                           while the first press only lights it */
                        if (!stays_dark(btn))
#endif
                            press_light_on();
                        buttonlight_on();
                    }
#else /* no backlight, nothing to skip */
                    post_press(btn, data);
#endif
                    chord_press = false;
                    post = false;
                }
                reset_poweroff_timer();
            }
        }
        else
        {
            repeat = false;
            count = 0;
        }
    }
    lastbtn = btn & ~(BUTTON_REL | BUTTON_REPEAT);

    lastdata = data;
}

void button_init(void)
{
    int temp;
    /* Init used objects first */
    button_queue_init();

    /* hardware inits */
    button_init_device();

    button_read(&temp);
    lastbtn = button_read(&temp);

    reset_poweroff_timer();

    flipped = false;
#ifdef HAVE_BACKLIGHT
    set_backlight_filter_keypress(false);
#ifdef HAVE_REMOTE_LCD
    set_remote_backlight_filter_keypress(false);
#endif
#endif
#ifdef HAVE_TOUCHSCREEN
    last_touchscreen_touch = -1;
#endif
    /* Start polling last */
    tick_add_task(button_tick);
}

#ifdef BUTTON_DRIVER_CLOSE
void button_close(void)
{
    tick_remove_task(button_tick);
}
#endif /* BUTTON_DRIVER_CLOSE */

#ifdef HAVE_LCD_FLIP
/*
 * helper function to swap LEFT/RIGHT, UP/DOWN (if present)
 */
static int button_flip(int button)
{
    int newbutton = button;

    newbutton &= ~(
#if defined(BUTTON_LEFT) && defined(BUTTON_RIGHT)
        BUTTON_LEFT | BUTTON_RIGHT
#else
#warning "LEFT/RIGHT not defined!"
	 0
#endif
#if defined(BUTTON_UP) && defined(BUTTON_DOWN)
        | BUTTON_UP | BUTTON_DOWN
#endif
#if defined(BUTTON_SCROLL_BACK) && defined(BUTTON_SCROLL_FWD)
        | BUTTON_SCROLL_BACK | BUTTON_SCROLL_FWD
#endif
#if (CONFIG_KEYPAD == SANSA_C200_PAD) || (CONFIG_KEYPAD == SANSA_CLIP_PAD) ||\
    (CONFIG_KEYPAD == GIGABEAT_PAD) || (CONFIG_KEYPAD == GIGABEAT_S_PAD)
        | BUTTON_VOL_UP | BUTTON_VOL_DOWN
#endif
#if CONFIG_KEYPAD == PHILIPS_SA9200_PAD
        | BUTTON_VOL_UP | BUTTON_VOL_DOWN
        | BUTTON_NEXT | BUTTON_PREV
#endif
        );

#if defined(BUTTON_LEFT) && defined(BUTTON_RIGHT)
    if (button & BUTTON_LEFT)
        newbutton |= BUTTON_RIGHT;
    if (button & BUTTON_RIGHT)
        newbutton |= BUTTON_LEFT;
#else
#warning "LEFT/RIGHT not defined!"
#endif

#if defined(BUTTON_UP) && defined(BUTTON_DOWN)
    if (button & BUTTON_UP)
        newbutton |= BUTTON_DOWN;
    if (button & BUTTON_DOWN)
        newbutton |= BUTTON_UP;
#endif
#if defined(BUTTON_SCROLL_BACK) && defined(BUTTON_SCROLL_FWD)
    if (button & BUTTON_SCROLL_BACK)
        newbutton |= BUTTON_SCROLL_FWD;
    if (button & BUTTON_SCROLL_FWD)
        newbutton |= BUTTON_SCROLL_BACK;
#endif
#if (CONFIG_KEYPAD == SANSA_C200_PAD) || (CONFIG_KEYPAD == SANSA_CLIP_PAD) ||\
    (CONFIG_KEYPAD == GIGABEAT_PAD) || (CONFIG_KEYPAD == GIGABEAT_S_PAD)
    if (button & BUTTON_VOL_UP)
        newbutton |= BUTTON_VOL_DOWN;
    if (button & BUTTON_VOL_DOWN)
        newbutton |= BUTTON_VOL_UP;
#endif
#if CONFIG_KEYPAD == PHILIPS_SA9200_PAD
    if (button & BUTTON_VOL_UP)
        newbutton |= BUTTON_VOL_DOWN;
    if (button & BUTTON_VOL_DOWN)
        newbutton |= BUTTON_VOL_UP;
    if (button & BUTTON_NEXT)
        newbutton |= BUTTON_PREV;
    if (button & BUTTON_PREV)
        newbutton |= BUTTON_NEXT;
#endif
    return newbutton;
}

/*
 * set the flip attribute
 * better only call this when the queue is empty
 */
void button_set_flip(bool flip)
{
    if (flip != flipped) /* not the current setting */
    {
        /* avoid race condition with the button_tick() */
        int oldlevel = disable_irq_save();
        lastbtn = button_flip(lastbtn);
        flipped = flip;
        restore_irq(oldlevel);
    }
}
#endif /* HAVE_LCD_FLIP */

#ifdef HAVE_BACKLIGHT
void set_backlight_filter_keypress(bool value)
{
    if (!value)
        keypress_filter_fn = filter_first_keypress_disabled;
    else
        keypress_filter_fn = filter_first_keypress_enabled;
}
#ifdef HAVE_REMOTE_LCD
void set_remote_backlight_filter_keypress(bool value)
{
    if (!value)
        remote_keypress_filter_fn = filter_first_keypress_disabled;
    else
        remote_keypress_filter_fn = filter_first_remote_keypress_enabled;
}
#endif
#endif

/*
 * Get button pressed from hardware
 */

static int button_read(int *data)
{
#ifdef HAVE_BUTTON_DATA
    int btn = button_read_device(data);
#else
    (void) data;
    int btn = button_read_device();
#endif
    int retval;

#ifdef HAVE_LCD_FLIP
    if (btn && flipped)
        btn = button_flip(btn); /* swap upside down */
#endif /* HAVE_LCD_FLIP */

#ifdef HAVE_TOUCHSCREEN
    if (btn & BUTTON_TOUCHSCREEN)
        last_touchscreen_touch = current_tick;
#endif
    /* Filter the button status. It is only accepted if we get the same
       status twice in a row. */
#ifndef HAVE_TOUCHSCREEN
    if (btn != last_read)
        retval = lastbtn;
    else
#endif
        retval = btn;
    last_read = btn;

    return retval;
}

int button_status(void)
{
    return lastbtn;
}

#ifdef HAVE_BUTTON_DATA
int button_status_wdata(int *pdata)
{
    *pdata = lastdata;
    return lastbtn;
}
#endif

#ifdef HAVE_TOUCHSCREEN
long touchscreen_last_touch(void)
{
    return last_touchscreen_touch;
}
#endif

#ifdef HAVE_WHEEL_ACCELERATION
/* the wheel's steps half as far, as the screen in front asks for them */
static volatile bool wheel_fine = false;

void button_wheel_fine(bool fine)
{
    wheel_fine = fine;
}

bool button_wheel_is_fine(void)
{
    return wheel_fine;
}

/* no steps under a pressed button and a moment after (wheel_policy.h),
   except in a game */
static volatile bool wheel_press_quiet = true;

void button_wheel_press_quiet(bool quiet)
{
    wheel_press_quiet = quiet;
}

bool button_wheel_is_press_quiet(void)
{
    return wheel_press_quiet;
}
#endif /* HAVE_WHEEL_ACCELERATION */

#if (defined(HAVE_TOUCHPAD) || defined(HAVE_TOUCHSCREEN)) && !defined(HAS_BUTTON_HOLD)
void button_enable_touch(bool en)
{
#ifdef HAVE_TOUCHPAD
    touchpad_enable(en);
#endif
#ifdef HAVE_TOUCHSCREEN
    touchscreen_enable(en);
#endif
}
#endif

#ifdef HAVE_SW_POWEROFF
void button_set_sw_poweroff_state(bool en) {
    enable_sw_poweroff = en;
}

bool button_get_sw_poweroff_state() {
    return enable_sw_poweroff;
}
#endif
