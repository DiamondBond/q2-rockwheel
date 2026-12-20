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
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "button.h"
#include "hang.h"
#ifdef HAVE_SDL
#include "SDL.h"
#if SDL_MAJOR_VERSION > 1
#include "window-sdl.h"
#endif
#endif

static struct event_queue button_queue SHAREDBSS_ATTR;
static intptr_t button_data; /* data value from last message dequeued */
/* the tick of the last input: a button's, the wheel's, whether it was
   queued or dropped, not a wake-up's or a system event's */
static volatile long input_tick;

static inline void note_input(long id)
{
    if (id != BUTTON_NONE && !(id & SYS_EVENT))
        input_tick = current_tick;
}

long button_input_tick(void)
{
    return input_tick;
}

#ifdef HAVE_ADJUSTABLE_CPU_FREQ
static bool button_boosted = false;
static long button_unboost_tick;
#define BUTTON_UNBOOST_TMO HZ

static void button_boost(bool state)
{
    if (state)
    {
        /* update the unboost time each button_boost(true) call */
        button_unboost_tick = current_tick + BUTTON_UNBOOST_TMO;

        if (!button_boosted)
        {
            button_boosted = true;
            cpu_boost(true);
        }
    }
    else if (button_boosted && TIME_AFTER(current_tick, button_unboost_tick))
    {
        button_boosted = false;
        cpu_boost(false);
    }
}

/* The boot's boost, held from init() through root_menu()'s waits, but Not
   Enough Space's wait for a press (library_no_space_show()), and handed
   here by button_unboost_at_wait(): given back as the UI next waits for a
   button, on the CPU, which every screen does once it has drawn itself (a
   list's get_action(), a plugin's, USB's screen, the setup screens, Now
   Playing). Once. Read and written by the CPU's threads only, which switch
   only where one yields. */
static bool unboost_at_wait;
/* handed so: from then on the boost is the first wait's to give back */
static bool boot_boost_handed;

void button_unboost_at_wait(void)
{
    unboost_at_wait = true;
    boot_boost_handed = true;
}

bool button_boot_boost_held(void)
{
    return !boot_boost_handed;
}

void button_unboost_now(void)
{
#if NUM_CORES > 1
    if (CURRENT_CORE != CPU)
        return;
#endif
    if (unboost_at_wait)
    {
        unboost_at_wait = false;
        cpu_boost(false);
    }
}

static void button_queue_wait(struct queue_event *evp, int timeout)
{
    button_unboost_now();
    /* Loop once after wait time if boosted in order to unboost and wait the
       full remaining time */
    do
    {
        int ticks = timeout;

        if (ticks == TIMEOUT_NOBLOCK)
            ;
        else if (ticks > 0)
        {
            if (button_boosted && ticks > BUTTON_UNBOOST_TMO)
                ticks = BUTTON_UNBOOST_TMO;

            timeout -= ticks;
        }
        else if (button_boosted) /* TIMEOUT_BLOCK (ticks < 0) */
        {
            ticks = BUTTON_UNBOOST_TMO;
        }

        queue_wait_w_tmo(&button_queue, evp, ticks);
        if (evp->id != SYS_TIMEOUT)
        {
            /* GUI boost build gets immediate kick, otherwise at least 3
               messages had to be there */
        #ifndef HAVE_GUI_BOOST
            if (queue_count(&button_queue) >= 2)
        #endif
                button_boost(true);

            break;
        }
        button_boost(false);
    }
    while (timeout);
}
#else /* ndef HAVE_ADJUSTABLE_CPU_FREQ */
#if defined(SIMULATOR) && defined(__APPLE__) && (CONFIG_PLATFORM & PLATFORM_SDL)
/* asleep between two looks at the queue, for sim_button_queue_waited() */
static volatile bool button_polled_waiting;
#define POLLED_SLEEP(ticks) \
    ({ button_polled_waiting = true; sleep(ticks); button_polled_waiting = false; })
#else
#define POLLED_SLEEP(ticks) sleep(ticks)
#endif

static inline void button_queue_wait(struct queue_event *evp, int timeout)
{
#if defined(__APPLE__) && (CONFIG_PLATFORM & PLATFORM_SDL)
    unsigned long initial_tick = current_tick;
    unsigned long curr_tick, remaining;
    while(true)
    {
        SDL_PumpEvents();
        queue_wait_w_tmo(&button_queue, evp, TIMEOUT_NOBLOCK);
        if (evp->id != SYS_TIMEOUT || timeout == TIMEOUT_NOBLOCK)
            return;
        else if (timeout == TIMEOUT_BLOCK)
            POLLED_SLEEP(HZ/60);
        else
        {
            curr_tick = current_tick;
            if (!TIME_AFTER(initial_tick + timeout, curr_tick))
                return;
            remaining = ((initial_tick + timeout) - curr_tick);
            POLLED_SLEEP(remaining < HZ/60 ? remaining : HZ/60);
        }
    }
#else
    queue_wait_w_tmo(&button_queue, evp, timeout);
#if defined(HAVE_SDL) && (SDL_MAJOR_VERSION > 1)
    sdl_window_adjust(); /* Window may have been resized */
#endif
#endif
}
#endif /* HAVE_ADJUSTABLE_CPU_FREQ */


void button_queue_post(long id, intptr_t data)
{
    note_input(id);
    queue_post(&button_queue, id, data);
}

void button_queue_post_remove_head(long id, intptr_t data)
{
    note_input(id);
    queue_remove_from_head(&button_queue, id);
    queue_post(&button_queue, id, data);
}

bool button_queue_try_post(long button, int data)
{
#ifdef HAVE_TOUCHSCREEN
    /* one can swipe over the scren very quickly,
     * for this to work we want to forget about old presses and
     * only respect the very latest ones */
    const bool force_post = true;
#else
    /* Only post events if the queue is empty,
     * to avoid afterscroll effects.
     * i.e. don't post new buttons if previous ones haven't been
     * processed yet - but always post releases */
    const bool force_post = button & BUTTON_REL;
#endif

    note_input(button);
    if (!queue_empty(&button_queue))
    {
        if (force_post)
            queue_remove_from_head(&button_queue, button);
        else
            return false;
    }

    queue_post(&button_queue, button, data);

    /* on touchscreen we posted unconditionally */
    return true;
}

/* A new press: posted, behind them, if all the queue holds is wake-ups and
   there is room; otherwise dropped, as button_queue_try_post() drops it, so
   that presses don't pile up behind a busy screen: any press, release,
   repeat, step of the wheel or system event still unread keeps it out.
   A wake-up is a BUTTON_NONE, posted only to have the screen's get_action()
   return at once, so that it does now what the poster left for it: the
   status bar's update at a change of track, a cover come for Now Playing,
   the EQ's makeup. Each stays in its place and is read before the press, so
   a press loses none of them; a press that came with a change of track used
   to be lost to them instead */
bool button_queue_post_press(long button, intptr_t data)
{
    note_input(button);
#ifdef HAVE_TOUCHSCREEN
    return button_queue_try_post(button, data);
#else
    return queue_post_behind(&button_queue, BUTTON_NONE, button, data);
#endif
}

int button_queue_count(void)
{
    return queue_count(&button_queue);
}

bool button_queue_empty(void)
{
    return queue_empty(&button_queue);
}

bool button_queue_full(void)
{
    return queue_full(&button_queue);
}

/* the event the queue gives next, left in it: BUTTON_NONE when it's empty */
long button_queue_next(void)
{
    struct queue_event ev;
    return queue_peek(&button_queue, &ev) ? ev.id : BUTTON_NONE;
}

#ifdef HAVE_EXTENDED_MESSAGING_AND_NAME
/* an event of id in the queue, not read yet */
bool button_queue_holds(long id)
{
    return queue_peek_ex(&button_queue, NULL, 0, QPEEK_FILTER1(id));
}
#endif

#ifdef SIMULATOR
/* A thread waits for a button, the queue empty: the UI ready for the next
   key, for RBSIM_SCRIPT (button-sdl.c). On macOS it looks at the queue each
   tick and sleeps between. */
bool sim_button_queue_waited(void)
{
    if (!queue_empty(&button_queue))
        return false;
#if !defined(HAVE_ADJUSTABLE_CPU_FREQ) && defined(__APPLE__) \
    && (CONFIG_PLATFORM & PLATFORM_SDL)
    if (button_polled_waiting)
        return true;
#endif
    return button_queue.queue.head != NULL;
}
#endif

/* As many times as presses were cleared from the queue: a driver that holds
   back what the queue had no room for drops that too then, as the click
   wheel's steps */
static volatile unsigned int clears;

unsigned int button_queue_clears(void)
{
    return clears;
}

void button_clear_queue(void)
{
    queue_clear(&button_queue);
    clears++;
}

/* clears anything but release and sysevents */
void button_clear_pressed(void)
{
    long button;
    clears++;
    for (int count = queue_count(&button_queue); count > 0; count--)
    {
        button = button_get(false);
        if (button & (BUTTON_REL | SYS_EVENT))
        {
            button_queue_post(button, button_data);
        }
    }
}

#ifndef BOOTLOADER
/* The UI's thread, the one of the CPU's that last waited for a button: the
   main thread from boot on, or a plugin's own until the main thread waits
   again. The one record of it: hang.c's D2 reads it, from the tick too. */
static unsigned int ui_thread;

unsigned int button_ui_thread(void)
{
    return ui_thread;
}

static inline void ui_thread_is_self(void)
{
#if NUM_CORES > 1
    if (CURRENT_CORE != CPU)
        return;
#endif
    ui_thread = thread_self();
}
#else
static inline void ui_thread_is_self(void)
{
}
#endif /* !BOOTLOADER */

long button_get_w_tmo(int ticks)
{
    struct queue_event ev;
    ui_thread_is_self();
    /* the UI's wait, polls too, is what the hang catcher's D2 times the UI's
       absences from: of the thread that waited last, the main thread or a
       plugin's own (hang.c) */
    hang_ui_wait(true);
    button_queue_wait(&ev, ticks);
    hang_ui_wait(false);

    if (ev.id == SYS_TIMEOUT)
        ev.id = BUTTON_NONE;
    else
        button_data = ev.data;

    return ev.id;
}

long button_get(bool block)
{
    return button_get_w_tmo(block ? TIMEOUT_BLOCK : TIMEOUT_NOBLOCK);
}

intptr_t button_get_data(void)
{
    return button_data;
}

void INIT_ATTR button_queue_init(void)
{
    queue_init(&button_queue, true);
    ui_thread_is_self();
}
