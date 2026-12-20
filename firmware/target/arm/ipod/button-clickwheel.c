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
 * iPod driver based on code from the ipodlinux project - http://ipodlinux.org
 * Adapted for Rockbox in December 2005
 * Original file: linux/arch/armnommu/mach-ipod/keyboard.c
 * Copyright (c) 2003-2005 Bernard Leach (leachbj@bouncycastle.org)
 *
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
#include <limits.h>
#include "config.h"
#include "cpu.h"
#include "system.h"
#include "button.h"
#include "kernel.h"
#include "backlight.h"
#include "serial.h"
#include "power.h"
#include "powermgmt.h"
#include "wheel_policy.h"
#ifdef HAVE_SLEEP_32KHZ
#include "sleep32.h"
#endif
#ifdef IPOD_NANO2G
#include "pmu-target.h"
#endif
#if defined(IPOD_6G) || defined(IPOD_NANO3G) || defined(IPOD_NANO4G)
#include "pmu-target.h"
#include "clocking-s5l8702.h"
#endif
#ifdef HAVE_MIKEY_REMOTE
#include "mikey-target.h"    /* inline earphone remote */
#endif

#ifdef CPU_PP
#define CLICKWHEEL_DATA   (*(volatile unsigned long*)(0x7000c140))
#elif CONFIG_CPU==S5L8701 || CONFIG_CPU==S5L8702 || CONFIG_CPU==S5L8720
#define CLICKWHEEL_DATA   WHEELRX
#else
#error CPU architecture not supported!
#endif

#define WHEELCLICKS_PER_ROTATION     96 /* wheelclicks per full rotation */

/* This amount of clicks is needed for at least scrolling 1 item. Choose small values 
 * to have high sensitivity but few precision, choose large values to have less 
 * sensitivity and good precision. */
#if defined(IPOD_NANO) || defined(IPOD_NANO2G)
#define WHEEL_SENSITIVITY 6 /* iPod nano has smaller wheel, lower sensitivity needed */
#else
#define WHEEL_SENSITIVITY 4 /* default sensitivity */
#endif
/* Settings > Wheel Sensitivity, its default by the model
   (wheel_policy.h's WHEEL_SENSITIVITY_DEFAULT): Low, a step half as far
   again, 6 of the 96 places (16 a turn, the nano's own), and the dead zone
   at a touch's start (wheel_policy.c); Medium, WHEEL_SENSITIVITY's step, 24
   a turn, and the dead zone; High, that step and no dead zone, the wheel as
   it was */
#define WHEEL_STEP_LOW (WHEEL_SENSITIVITY * 3 / 2)

/* Over WHEEL_ACCEL_START, a turn a second, each WHEEL_STAGE_USEC of it doubles
   the rows a step goes, as far as a list lets it (wheel_policy.c). 0.4 s, the
   RockWheel Photo port's, chosen by the owner on the Video; RockWheel had
   0.3 s before. Apple's patent (US 7,312,785) gives no time */
#define WHEEL_STAGE_USEC 400000

/* What the wheel's turns make (wheel_policy.c): its state, written only here,
   in the interrupt, and as Hold switches the sensor off */
static struct wheel_state wheel = WHEEL_STATE_INIT;
/* its step and dead zone by Wheel Sensitivity, High until the settings are
   applied (button_wheel_sensitivity()) */
static struct wheel_config wheel_config = {
    .clicks      = WHEELCLICKS_PER_ROTATION,
    .sensitivity = WHEEL_SENSITIVITY,
    .accel_start = WHEEL_ACCEL_START,
    .stage_usec  = WHEEL_STAGE_USEC,
};

/* Wheel Sensitivity, written by the UI and taken by the interrupt at its next
   reading, where the turn so far is dropped and that reading is a touch's
   first: a step's remainder and the carry are in the old step's places */
static volatile int wheel_sensitivity_wanted = WHEEL_SENSITIVITY_HIGH;
static int wheel_sensitivity = WHEEL_SENSITIVITY_HIGH; /* the interrupt's */

void button_wheel_sensitivity(int sensitivity)
{
    wheel_sensitivity_wanted = sensitivity;
}

int button_wheel_get_sensitivity(void)
{
    return wheel_sensitivity_wanted;
}

/* Variable to use for setting button status in interrupt handler */
static int int_btn = BUTTON_NONE;
#ifdef HAVE_WHEEL_POSITION
    static int wheel_position = -1;
    static bool send_events = true;
#endif

#if CONFIG_CPU==S5L8701 || CONFIG_CPU==S5L8702 || CONFIG_CPU==S5L8720
static struct semaphore button_init_wakeup;
#endif

#ifdef CPU_PP
static void opto_i2c_init(void)
{
    DEV_EN |= DEV_OPTO;
    DEV_RS |= DEV_OPTO;
    udelay(5);
    DEV_RS &= ~DEV_OPTO; /* finish reset */
    DEV_INIT1 |= INIT_BUTTONS; /* enable buttons (needed for "hold"-detection) */

    outl(0xc00a1f00, 0x7000c100);
    outl(0x01000000, 0x7000c104);
}
#endif

/* With the screen dark, a touch lights it once the wheel has gone a step, or
   once the finger has stayed a moment without pressing a button: Play and
   ⏮/⏭, which work without looking, are pressed on the ring itself, and their
   touch lit the screen before the press came, or as ⏭ was held. A button that
   lights it does so itself (button_tick). Staying lights it once in a touch:
   a finger whose readings found the light on, or that lit it, and that is
   still on the wheel as the light goes out, past WHEEL_REST_LIGHT_TICKS or
   turned off (the iPod's sleep, a plugin), keeps it out until it turns a
   step or is lifted and put back. On the classic the light went out under a
   still finger and came on again at once: a reading of the finger came just
   after */
#define TOUCH_LIGHT_USEC 300000
static unsigned long touch_since_usec;
static bool touch_play; /* a button was pressed in this touch */
static bool touch_lit;  /* a reading found the light on, or lit it */

/* A finger on the wheel holds the light lit (button_wheel_holds_light()),
   and the light's time counts from its lift. The controller sends no reading
   while the finger stays still, so the finger is there as the last reading
   said; a lift that was lost would hold the light for ever, so only this long
   after the last reading of a finger, well past a thumb's rest while the
   screen is read. Then the light goes out by its time, and stays out as
   above */
#define WHEEL_REST_LIGHT_TICKS (5 * 60 * HZ)
static uint32_t touch_tick; /* the last reading of a finger */

#ifdef HAVE_SLEEP_32KHZ
/* The sleep at 32 kHz woke by the wheel, whose packet was lost
   (sleep32.h): the next packet to stand in for it, after the query found
   nothing held or wasn't made, a packet having come (a touch keeps the
   first press's rule), or had no answer (a touch ends it too); and what
   that packet was, for the sleep's line */
enum { WAKE_NEXT_NONE, WAKE_NEXT_LIFT_ENDS, WAKE_NEXT_ANY_ENDS };
static volatile unsigned char wake_next;
static volatile unsigned char wake_how = SLEEP32_NEXT_NONE;

#ifdef CPU_PP
/* The wheel's controller asked which buttons are held, as Apple's firmware
   asks after its sleep at 32 kHz (its 0x283ea0, 0x283fa0) and the
   bootloader at its start (opto_keypad_read()): 0x8000023a sent, the line
   B7 given to the receiver and B4 low meanwhile, and the answer the same
   word with the buttons in bits 16-20. Each wait up to 1.5 ms and up to 5
   tries, as Apple's. The word that came is read once. A packet that comes
   instead is left to its interrupt, as the next, and nothing more asked; a
   bad word is dropped. An answer that comes after the last wait reaches
   the interrupt, which takes its buttons as a packet's
   (ipod_4g_button_read()). The buttons, OPTO_NO_ANSWER or OPTO_PACKET.
   With interrupts off: up to 15 ms */
#define OPTO_QUERY       0x8000023a
#define OPTO_QUERY_TRIES 5
#define OPTO_WAIT_USEC   1500
#define OPTO_NO_ANSWER   (-1)
#define OPTO_PACKET      (-2)

/* the buttons an answer has held, the packet's bits 8-12 in its 16-20 */
static int opto_answer_buttons(unsigned long status)
{
    int btn = BUTTON_NONE;
    if (status & 0x00010000)
        btn |= BUTTON_SELECT;
    if (status & 0x00020000)
        btn |= BUTTON_RIGHT;
    if (status & 0x00040000)
        btn |= BUTTON_LEFT;
    if (status & 0x00080000)
        btn |= BUTTON_PLAY;
    if (status & 0x00100000)
        btn |= BUTTON_MENU;
    return btn;
}

/* a whole packet in the receiver, not yet read */
static bool opto_packet_waiting(void)
{
    return (inl(0x7000c104) & 0x04000000)
           && (CLICKWHEEL_DATA & 0x800000ff) == 0x8000001a;
}

static void opto_send(unsigned long word)
{
    GPIO_CLEAR_BITWISE(GPIOB_ENABLE, 0x80);
    outl(inl(0x7000c104) | 0x0c000000, 0x7000c104);
    outl(word, 0x7000c120);
    outl(inl(0x7000c100) | 0x80000000, 0x7000c100);
    GPIO_CLEAR_BITWISE(GPIOB_OUTPUT_VAL, 0x10);
    GPIO_SET_BITWISE(GPIOB_OUTPUT_EN, 0x10);
    const unsigned long start = USEC_TIMER;
    while ((inl(0x7000c104) & 0x80000000)
           && USEC_TIMER - start < OPTO_WAIT_USEC)
        ; /* sent */
    outl(inl(0x7000c100) & ~0x80000000, 0x7000c100);
    GPIO_SET_BITWISE(GPIOB_ENABLE, 0x80);
    GPIO_SET_BITWISE(GPIOB_OUTPUT_VAL, 0x10);
    GPIO_CLEAR_BITWISE(GPIOB_OUTPUT_EN, 0x10);
    outl(inl(0x7000c104) | 0x0c000000, 0x7000c104);
    outl(inl(0x7000c100) | 0x60000000, 0x7000c100);
}

static int opto_query(unsigned char *tries)
{
    for (int t = 1; t <= OPTO_QUERY_TRIES; t++)
    {
        *tries = t;
        opto_send(OPTO_QUERY);
        const unsigned long start = USEC_TIMER;
        while (!(inl(0x7000c104) & 0x04000000)
               && USEC_TIMER - start < OPTO_WAIT_USEC)
            ; /* answered */
        /* only a word that came now: the register keeps the last */
        const bool came = inl(0x7000c104) & 0x04000000;
        const unsigned long status = came ? CLICKWHEEL_DATA : 0;
        if (came && (status & 0x800000ff) == 0x8000001a)
            return OPTO_PACKET;
        outl(inl(0x7000c100) | 0x60000000, 0x7000c100);
        outl(inl(0x7000c104) | 0x0c000000, 0x7000c104);
        if (came && (status & 0x8000ffff) == OPTO_QUERY)
            return opto_answer_buttons(status);
    }
    return OPTO_NO_ANSWER;
}

void button_wheel_woke(struct sleep32_press *p)
{
    p->query = SLEEP32_QUERY_PACKET;
    p->held = 0;
    p->tries = 0;
    p->usec = 0;
    /* a finger whose press came before the sleep, as Play held for it,
       still on the ring by the readings, no lift seen: the lost packet was
       its own as it rested, slid or lifted, which wakes nothing, as at
       24 MHz (ipod_4g_button_read()), unless the query finds it pressing
       a button now. No rule for the next packet then: its lift lights
       nothing */
    const bool kept = wheel.touched && touch_play;
    wake_how = kept ? SLEEP32_NEXT_KEPT : SLEEP32_NEXT_PENDING;
    /* the next packet, once interrupts are on, after nothing held: a
       touch keeps the rule, till it lights the screen itself */
    wake_next = kept ? WAKE_NEXT_NONE : WAKE_NEXT_LIFT_ENDS;
    /* a whole packet came as it woke: the controller not asked, which
       would drop it. A part of one dropped, the receiver reset as Apple's
       firmware resets it here (its 0x27ea44) */
    if (opto_packet_waiting())
        return;
    outl(inl(0x7000c100) & ~0x60000000, 0x7000c100);
    outl(inl(0x7000c104) | 0x04000000, 0x7000c104);
    outl(inl(0x7000c100) | 0x60000000, 0x7000c100);

    const unsigned long start = USEC_TIMER;
    const int held = opto_query(&p->tries);
    const unsigned long usec = USEC_TIMER - start;
    p->usec = MIN(usec, 0xffffUL);
    if (held == OPTO_PACKET)
        return;
    /* the receiver as ipod_4g_button_int() leaves it after a packet */
    outl(inl(0x7000c104) | 0x0c000000, 0x7000c104);
    outl(0x400a1f00, 0x7000c100);
    if (held > 0)
    {
        /* pressed now, as the tick will take it: it only wakes, and its
           release, which the next packet gives, ends that (button.c) */
        int_btn = held;
        p->query = SLEEP32_QUERY_HELD;
        p->held = held;
        wake_next = WAKE_NEXT_NONE;
        wake_how = SLEEP32_NEXT_NONE;
    }
    else if (held == 0)
        p->query = SLEEP32_QUERY_NOTHING;
    else
    {
        /* the press may have been lost: a touch ends the rule too */
        p->query = SLEEP32_QUERY_SILENT;
        if (!kept)
            wake_next = WAKE_NEXT_ANY_ENDS;
    }
}
#else /* !CPU_PP */
/* The S5L8702's query after a wake by the wheel (button_wheel_woke()),
   sent as the receiver is set up again, its answer by the interrupt: where
   its outcome goes until the answer or a packet comes, within
   SLEEP32_WHEEL_ANSWER_USEC of when it was sent, which the sleep waits out
   (sleep32.h). An answer later than that is taken as a packet's buttons, as
   the PP's after its last wait */
static struct sleep32_press *wake_press;
static unsigned long wake_query_usec;

/* the query's outcome still wanted: not after its time, when, as after
   the PP's last try, the press may have been lost, and a touch ends the
   rule for the next packet too */
static struct sleep32_press *wake_press_now(void)
{
    if (wake_press
        && USEC_TIMER - wake_query_usec >= SLEEP32_WHEEL_ANSWER_USEC)
    {
        if (wake_next == WAKE_NEXT_LIFT_ENDS)
            wake_next = WAKE_NEXT_ANY_ENDS;
        wake_press = NULL;
    }
    return wake_press;
}
#endif /* CPU_PP */

int button_wheel_next(void)
{
    return wake_how;
}
#endif

static inline int ipod_4g_button_read(void)
{
    int whl = -1;
    int btn = BUTTON_NONE;

#ifdef CPU_PP    
    if ((inl(0x7000c104) & 0x04000000) != 0) 
    {
#endif
        unsigned status = CLICKWHEEL_DATA;

        if ((status & 0x800000ff) == 0x8000001a) 
        {
            struct wheel_input in = { .packet = status };
            struct wheel_event ev;

            if (status & 0x00000100)
                btn |= BUTTON_SELECT;
            if (status & 0x00000200)
                btn |= BUTTON_RIGHT;
            if (status & 0x00000400)
                btn |= BUTTON_LEFT;
            if (status & 0x00000800)
                btn |= BUTTON_PLAY;
            if (status & 0x00001000)
                btn |= BUTTON_MENU;
#ifdef HAVE_SLEEP_32KHZ
#ifndef CPU_PP
            if (wake_press_now())
            {
                /* before the query's answer: the next packet, and the
                   answer, if it comes, a packet's buttons */
                wake_press->query = SLEEP32_QUERY_PACKET;
                wake_press = NULL;
            }
#endif
            if (wake_next != WAKE_NEXT_NONE)
            {
                /* the first after the wake, the query having read no
                   button or not asked: one with a button is the wake's
                   press, which only wakes it (button.c) */
                const bool touched = wheel_packet_touched(status);
                const bool any_ends = wake_next == WAKE_NEXT_ANY_ENDS;
                wake_next = WAKE_NEXT_NONE;
                if (btn)
                    wake_how = SLEEP32_NEXT_PRESS;
                else if (!touched || any_ends)
                {
                    /* a lift's: after a quick press of Select with the
                       thumb off the ring, which lights the screen at 24 MHz
                       whatever Wake Screen is, or a quick tap's; or, with
                       no answer, the release of a press on the ring. That
                       press, lost, was the one that only wakes it: the next
                       acts, as at 24 MHz, which sees it. A quick tap's lift
                       reads the same, so after a tap the next press acts
                       too, where at 24 MHz, a tap being no press, it would
                       only wake */
                    backlight_on();
                    button_wake_silence(false);
                    wake_how = touched ? SLEEP32_NEXT_TOUCH_END
                                       : SLEEP32_NEXT_LIFT;
                }
                else
                    /* a finger on the ring, nothing held: the press it
                       makes next only wakes it, as on Apple's firmware,
                       unless it lights the screen first (below) */
                    wake_how = SLEEP32_NEXT_TOUCH;
            }
            else if (btn && wake_how == SLEEP32_NEXT_KEPT)
                /* after a finger kept on the ring, a press, which the tick
                   takes as the wake's and a use: the sleep's line says so */
                wake_how = SLEEP32_NEXT_PRESS;
#endif
            if (wheel_packet_touched(status))
            {
                unsigned long usec = USEC_TIMER;
                const bool lit = is_backlight_on(false);
                
                /* Highest wheel = 0x5F, clockwise increases */
                whl = wheel_packet_position(status);
                
                if (!wheel.touched)
                {
                    touch_since_usec = usec;
                    touch_play = false;
                    touch_lit = false;
                }
                if (btn)
                    touch_play = true;
                touch_tick = current_tick;
#ifdef HAVE_IDLE_SLEEP
                /* asleep, the readings of a finger whose press in this touch
                   came first light nothing, as they wake nothing (below):
                   not even by Always On, which says lit whatever the sleep
                   did. The press lit it, by the tick */
                const bool kept = touch_play && powermgmt_asleep();
#else
                const bool kept = false;
#endif
                /* switch on backlight (again), reset power-off timer; on Now
                   Playing, as Wake Screen may have it, not with the volume */
                if ((lit && !kept)
                    || (!touch_lit && !touch_play && !button_dark_wheel()
                        && TIME_AFTER(usec, touch_since_usec + TOUCH_LIGHT_USEC)))
                {
#ifdef HAVE_IDLE_SLEEP
                    /* a light of this touch, no press in it before: the
                       next press acts, though on Apple's firmware it would
                       only wake (button.c). Dark till now, it lights by
                       TOUCH_LIGHT_USEC, or at once with Always On, which the
                       sleep keeps dark too, also for a still finger that lit
                       it before a sleep by idle or the Sleep Timer; lit
                       already, the next acts as well. Not with Backlight
                       Off, which lights nothing.
                       After a press in this touch, the wake's, the rule is
                       as the press left it (touch_play) */
                    if (!touch_play && (!lit || is_backlight_on(true)))
                        button_wake_silence(false);
#endif
                    backlight_on();
                    touch_lit = true;
                }
                /* a use, which wakes the iPod's sleep; not the readings of a
                   finger whose press in this touch came before it, as Play
                   held for it, while it rests on the ring or slides off as
                   it lifts: the light would stay dark, and the iPod awake.
                   Its turn is one (below), and a press the tick's */
                if (!kept)
                    reset_poweroff_timer();

                in.usec = usec;
                in.fine = button_wheel_is_fine();
                in.queue_empty = button_queue_empty();
                in.queue_clears = button_queue_clears();
#ifdef HAVE_WHEEL_POSITION
                in.send_events = send_events;
#else
                in.send_events = true;
#endif
            }
            /* the steps it went, the stages and what the queue had no
               room for (wheel_policy.c); and a finger lifted */
            in.tick = current_tick;
            in.press_quiet = button_wheel_is_press_quiet();
            if (wheel_sensitivity_wanted != wheel_sensitivity)
            {
                /* another sensitivity, from where the finger is */
                wheel_sensitivity = wheel_sensitivity_wanted;
                wheel_config.sensitivity =
                    wheel_sensitivity == WHEEL_SENSITIVITY_LOW ? WHEEL_STEP_LOW
                                                               : WHEEL_SENSITIVITY;
                wheel_config.dead_zone = wheel_sensitivity != WHEEL_SENSITIVITY_HIGH;
                wheel.old      = -1;
                wheel.delta    = 0;
                wheel.carry    = 0;
                wheel.velocity = 0;
                wheel.stage    = 0;
                wheel.last_dir = 0;
            }
            wheel_read(&wheel, &wheel_config, &in, &ev);

            if (ev.direction)
            {
#ifdef HAVE_IDLE_SLEEP
                /* a turn acts at once after a sleep, and the press after
                   it too (button.c); it wakes the sleep whoever's finger */
                button_wake_silence(false);
                reset_poweroff_timer();
#endif
                /* turned: it's to be seen */
                if (!button_dark_wheel() || is_backlight_on(false))
                {
                    backlight_on();
                    touch_lit = true;
                }
                if (ev.post)
                    button_queue_post((ev.direction > 0 ? BUTTON_SCROLL_FWD
                                                        : BUTTON_SCROLL_BACK)
                                      | (ev.repeat ? BUTTON_REPEAT : 0),
                                      wheel_data_make(ev.steps, ev.stage));
            }
        }
        else if ((status & 0x800000ff) != 0x8000003a &&
                 status != 0xFFFFFFFF)
        {
            udelay(2000);
            outl(inl(0x7000c100) & ~0x60000000, 0x7000c100);
            outl(inl(0x7000c104) | 0x04000000, 0x7000c104);
            outl(inl(0x7000c100) | 0x60000000, 0x7000c100);
        }
#if defined(HAVE_SLEEP_32KHZ) && defined(CPU_PP)
        else if ((status & 0x8000ffff) == OPTO_QUERY)
            /* a late answer to the query after the sleep at 32 kHz
               (button_wheel_woke()): the buttons held when it was made,
               taken as a packet's. The controller sends in order, so a
               release after it comes as the next packet */
            btn = opto_answer_buttons(status);
#endif
#if CONFIG_CPU==S5L8701 || CONFIG_CPU==S5L8702 || CONFIG_CPU==S5L8720
        else if ((status & 0x8000FFFF) == 0x8000023A)
        {
            if (status & 0x00010000)
                btn |= BUTTON_SELECT;
            if (status & 0x00020000)
                btn |= BUTTON_RIGHT;
            if (status & 0x00040000)
                btn |= BUTTON_LEFT;
            if (status & 0x00080000)
                btn |= BUTTON_PLAY;
            if (status & 0x00100000)
                btn |= BUTTON_MENU;
#ifdef HAVE_SLEEP_32KHZ
            if (wake_press_now())
            {
                /* the answer to the query after a wake by the wheel
                   (button_wheel_woke()), in its time: a button held is
                   the wake's press, which only wakes it, its release the
                   next packet; nothing held, the next packet stands in */
                wake_press->usec = USEC_TIMER - wake_query_usec;
                wake_press->held = btn;
                if (btn)
                {
                    wake_press->query = SLEEP32_QUERY_HELD;
                    wake_next = WAKE_NEXT_NONE;
                    wake_how = SLEEP32_NEXT_NONE;
                }
                else
                    wake_press->query = SLEEP32_QUERY_NOTHING;
                wake_press = NULL;
            }
#endif
            semaphore_release(&button_init_wakeup);
        }
#endif

#ifdef CPU_PP    
    }
#endif

#ifdef HAVE_WHEEL_POSITION
    /* Save the new absolute wheel position */
    wheel_position = whl;
#endif
    return btn;
}

const struct wheel_state *button_wheel_state(void)
{
    return &wheel;
}

#ifdef HAVE_WHEEL_POSITION
int wheel_status(void)
{
    return wheel_position;
}
 
void wheel_send_events(bool send)
{
    send_events = send;
}

bool wheel_sends_events(void)
{
    return send_events;
}

long button_wheel_untouched_ticks(void)
{
    /* the sensor is off, and no reading would say it's let go */
    if (button_hold())
        return LONG_MAX;
    return wheel.touched ? 0 : (long)((uint32_t)current_tick - wheel.untouch_tick);
}

bool button_wheel_holds_light(void)
{
    /* the sensor off, as above: Hold lifts the finger (button_read_device()) */
    if (button_hold())
        return false;
    return wheel.touched
           && (uint32_t)current_tick - touch_tick < WHEEL_REST_LIGHT_TICKS;
}
#endif

#ifdef CPU_PP
void ipod_4g_button_int(void)
{
    CPU_HI_INT_DIS = I2C_MASK;

    /* The following delay was 250 in the ipodlinux source, but 50 seems to 
       work fine - tested on Nano, Color/Photo and Video. */
    udelay(50);

    int_btn = ipod_4g_button_read();
    
    outl(inl(0x7000c104) | 0x0c000000, 0x7000c104);
    outl(0x400a1f00, 0x7000c100);

    CPU_HI_INT_EN = I2C_MASK;
}

#ifdef HAVE_HANG_CATCHER
#include "hang.h"
/* The HANG screen's (panic.c), interrupts off: a packet the controller
   latched, read and the controller armed again as ipod_4g_button_int() and
   ipod_4g_button_read() do it, nothing else of theirs done. Hold first, as
   button_read_device() takes it, which the tick no longer calls: locked, the
   wheel's sensor is off and nothing of it is read; a change of Hold is a
   press, as it lights a stock iPod; unlocked, the sensor is on again. */
bool button_crash_pressed(void)
{
    static int hold_was = -1; /* the first call: as the hang left it */
    const bool hold = button_hold();
    if (hold != hold_was)
    {
        const bool first = hold_was < 0;
        hold_was = hold;
        if (hold)
            DEV_EN &= ~DEV_OPTO;
        else if (!first || !(DEV_EN & DEV_OPTO))
            opto_i2c_init(); /* the sensor on, as an unlock turns it on */
        if (!first)
            return true;
    }
    if (hold)
        return false;
    if (!(inl(0x7000c104) & 0x04000000))
        return false;
    udelay(50);
    const unsigned status = CLICKWHEEL_DATA;
    const bool valid = (status & 0x800000ff) == 0x8000001a;
    if (!valid && (status & 0x800000ff) != 0x8000003a && status != 0xFFFFFFFF)
    {
        udelay(2000);
        outl(inl(0x7000c100) & ~0x60000000, 0x7000c100);
        outl(inl(0x7000c104) | 0x04000000, 0x7000c104);
        outl(inl(0x7000c100) | 0x60000000, 0x7000c100);
    }
    outl(inl(0x7000c104) | 0x0c000000, 0x7000c104);
    outl(0x400a1f00, 0x7000c100);
    return valid && ((status & 0x00001f00) || wheel_packet_touched(status));
}
#endif

void button_init_device(void)
{
    opto_i2c_init();

    /* fixes first button press being ignored */
#if defined(IPOD_4G) || defined(IPOD_COLOR)
    outl(inl(0x7000c100) & ~0x60000000, 0x7000c100);
    outl(inl(0x7000c104) | 0x04000000, 0x7000c104);
    outl(inl(0x7000c100) | 0x60000000, 0x7000c100);
#endif
    /* hold button - enable as input */
    GPIOA_ENABLE |= 0x20;
    GPIOA_OUTPUT_EN &= ~0x20; 
    
    /* unmask interrupt */
    CPU_INT_EN = HI_MASK;
    CPU_HI_INT_EN = I2C_MASK;
}

bool button_hold(void)
{
    return (GPIOA_INPUT_VAL & 0x20)?false:true;
}

bool headphones_inserted(void)
{
    return (GPIOA_INPUT_VAL & 0x80)?true:false;
}
#else
void INT_WHEEL(void)
{
    int clickwheel_events = WHEELINT;

    /* Clear interrupts */
    if (clickwheel_events & 4) WHEELINT = 4;
    if (clickwheel_events & 2) WHEELINT = 2;
    if (clickwheel_events & 1) WHEELINT = 1;

    int_btn = ipod_4g_button_read();
}

static void s5l_clickwheel_init(void)
{
#if CONFIG_CPU==S5L8701
    PWRCONEXT &= ~1;
    PCON15 = (PCON15 & ~0xFFFF0000) | 0x22220000;
    PUNK15 = 0xF0;
    WHEEL08 = 0x3A980;
    WHEEL00 = 0x280000;
    WHEEL10 = 3;
    PCON10 = (PCON10 & ~0xFF0) | 0x10;
    PDAT10 |= 2;
    WHEELTX = 0x8000023A;
    WHEEL04 |= 1;
    PDAT10 &= ~2;
#elif CONFIG_CPU==S5L8702 || CONFIG_CPU==S5L8720
    clockgate_enable(CLOCKGATE_CWHEEL, true);
    PCON14 = (PCON14 & ~0x00ffff00) | 0x00222200;
    WHEEL00 = 0; /* stop s5l8702 controller */
    WHEELINT = 7;
    WHEEL10 = 1;
    WHEEL00 = 0x380000;
    WHEEL08 = 0x20000;
    WHEELTX = 0x8000023A;
    WHEEL04 |= 1;
#endif
}

#ifdef HAVE_SLEEP_32KHZ
void button_wheel_restart(void)
{
    wake_press = NULL; /* an earlier wake's query long over */
    s5l_clickwheel_init();
}

void button_wheel_woke(struct sleep32_press *p)
{
    /* no answer till it comes; one try, its time the answer's */
    p->query = SLEEP32_QUERY_SILENT;
    p->held = 0;
    p->tries = 1;
    p->usec = 0;
    /* a finger whose press came before the sleep still on the ring, no
       lift seen: the press that woke it may be that press's release, which
       wakes nothing at 54 MHz, as the PP's (above) */
    const bool kept = wheel.touched && touch_play;
    wake_how = kept ? SLEEP32_NEXT_KEPT : SLEEP32_NEXT_PENDING;
    wake_next = kept ? WAKE_NEXT_NONE : WAKE_NEXT_LIFT_ENDS;
    wake_press = p;
    wake_query_usec = USEC_TIMER;
    /* the receiver, which had no clock, set up again as Hold's release
       sets it up, which sends the query, as Apple's firmware asks after
       its sleep */
    s5l_clickwheel_init();
}
#endif

void button_init_device(void)
{
    semaphore_init(&button_init_wakeup, 1, 0);
#if CONFIG_CPU==S5L8701
    INTMSK |= (1<<26);
#endif
    s5l_clickwheel_init();
    semaphore_wait(&button_init_wakeup, HZ / 10);
#ifdef HAVE_MIKEY_REMOTE
    mikey_init();    /* start inline earphone remote polling */
#endif
}

bool button_hold(void)
{
#if CONFIG_CPU==S5L8701
    bool value = (PDAT14 & (1 << 6)) == 0;
    if (value)
        PCON15 = PCON15 & ~0xffff0000;
    else PCON15 = (PCON15 & ~0xffff0000) | 0x22220000;
    return value;
#elif CONFIG_CPU==S5L8702 || CONFIG_CPU==S5L8720
    return pmu_holdswitch_locked();
#endif
}

bool headphones_inserted(void)
{
#if CONFIG_CPU==S5L8701
    return ((PDAT14 & (1 << 5)) != 0);
#elif CONFIG_CPU==S5L8702 || CONFIG_CPU==S5L8720
#ifdef IPOD_NANO3G
    /* GPIO 7.0, high with headphones in (measured) */
    return (PDAT(7) & (1 << 0)) != 0;
#else
    return ((PDAT10 & (1 << 6)) != 0);
#endif
#endif
}
#endif

/*
 * Get button pressed from hardware
 */
int button_read_device(void)
{
    static bool hold_button = false;
    bool hold_button_old;

    /* normal buttons */
    hold_button_old = hold_button;
    hold_button = button_hold();

    if (hold_button != hold_button_old)
    {
#ifndef BOOTLOADER
        backlight_hold_changed(hold_button);
#endif
        
        if (hold_button)
        {
            /* what was held as it locked isn't any more: with the sensor off,
               nothing would tell it let go, and it was held on, to repeat or
               power off */
            int_btn = BUTTON_NONE;
            /* nor the finger on the wheel: the first touch after Hold was taken
               as the same one, the screen lit at once and a step made from
               where the finger had been. The tick and the wheel's interrupt
               don't come in on each other */
            if (wheel.touched)
                wheel_lift(&wheel, current_tick);
#ifdef HAVE_SLEEP_32KHZ
            wake_next = WAKE_NEXT_NONE; /* no packet comes now */
#ifndef CPU_PP
            wake_press = NULL;          /* nor the query's answer */
#endif
#endif
#ifdef CPU_PP
            /* lock -> disable wheel sensor */
            DEV_EN &= ~DEV_OPTO;
#elif CONFIG_CPU==S5L8701
            /*pmu_ldo_power_off(1);*/ /* disable clickwheel power supply */
            WHEEL00 = 0;
            WHEEL10 = 0;
            PWRCONEXT |= 1;
#elif CONFIG_CPU==S5L8702 || CONFIG_CPU==S5L8720
            WHEEL00 = 0;
            PCON14 = (PCON14 & ~0x00ffff00) | 0x000e0e00;
            clockgate_enable(CLOCKGATE_CWHEEL, false);
#endif
        }
        else
        {
#ifdef CPU_PP
            /* unlock -> enable wheel sensor */
            DEV_EN |= DEV_OPTO;
            opto_i2c_init();
#elif CONFIG_CPU==S5L8701
            /*pmu_ldo_power_on(1);*/ /* enable clickwheel power supply */
            s5l_clickwheel_init();
#elif CONFIG_CPU==S5L8702 || CONFIG_CPU==S5L8720
            s5l_clickwheel_init();
#endif
        }
    }

    /* The int_btn variable is set in the button interrupt handler */
    int btn = int_btn;
#ifdef IPOD_ACCESSORY_PROTOCOL
    btn |= remote_control_rx();
#endif
#ifdef HAVE_MIKEY_REMOTE
    /* not gated by the hold switch, matching the OF: the inline remote
     * keeps working while the device is locked */
    btn |= mikey_button_read();
#endif
    return btn;
}
