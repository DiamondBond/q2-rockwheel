/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2006 Jonathan Gordon
 * Copyright (C) 2017 William Wilgus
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
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "config.h"
#include "lang.h"

#if !defined(BOOTLOADER)
#include "language.h"
#include "skin_engine/skin_engine.h"
#endif

#include "appevents.h"
#include "button.h"
#include "night_mode.h"
#include "action.h"
#if CONFIG_TUNER
#include "radio.h"
#endif
#include "kernel.h"
#include "core_alloc.h"

#include "splash.h"
#include "settings.h"
#include "misc.h"

#ifdef HAVE_TOUCHSCREEN
#include "statusbar-skinned.h"
#include "viewport.h"
#endif
#include "transition.h"
#include "brightness_strip.h"
#include "control_center.h"
#include "wps.h"
#include "plugin.h"
#include "playlist.h"
#include "root_menu.h"
#include "title_time.h"
#include "hang.h"

#ifdef HAVE_BACKLIGHT
#include "backlight.h"
#include "audio.h"
#if CONFIG_CHARGING
#include "power.h"
#endif
#endif /* HAVE_BACKLIGHT */

/*#define LOGF_ENABLE*/
#include "logf.h"

#define REPEAT_WINDOW_TICKS HZ/4
#define ACTION_FILTER_TICKS HZ/2 /* timeout between filtered actions SL/BL */

/* act_cur holds action state during get_action() call */
typedef struct
{
    int                            action;
    int                            button;
    int                            context;
    int                            timeout;
    const struct button_mapping   *items;
    const struct button_mapping* (*get_context_map)(int);
    bool                           is_prebutton;
} action_cur_t;

/* act_last holds action state between get_action() calls */
typedef struct
{
    int      action;
    long     tick;
    int      button;
    int      context;
    intptr_t data;

#if defined(HAVE_BACKLIGHT)
    unsigned int backlight_mask;
    long         bl_filter_tick;
#endif

#if !defined(HAS_BUTTON_HOLD)
    long         sl_filter_tick;
    unsigned int softlock_mask;
    int          unlock_combo;
    bool         keys_locked;
    bool         screen_has_lock;

#endif

    bool          repeated;
    bool          wait_for_release;

#ifndef DISABLE_ACTION_REMAP
    int     key_remap;
#endif

#ifdef HAVE_TOUCHSCREEN
    int ts_data;
    long ts_start_tick;
    struct touchevent touchevent;
    struct gesture gesture;
#endif
} action_last_t;

/* holds the action state between calls to get_action \ get_action_custom) */
static action_last_t action_last =
{
    .action           = ACTION_NONE,
    .button           = BUTTON_NONE | BUTTON_REL, /* allow the ipod wheel to
                                                     work on startup */
    .context          = CONTEXT_STD,
    .data             = 0,
    .repeated         = false,
    .tick             = 0,
    .wait_for_release = false,

#ifndef DISABLE_ACTION_REMAP
    .key_remap = 0,
#endif

#ifdef HAVE_TOUCHSCREEN
    .ts_data = 0,
    .ts_start_tick = 0,
#endif

#ifdef HAVE_BACKLIGHT
    .backlight_mask = SEL_ACTION_NONE,
    .bl_filter_tick = 0,
#endif

#ifndef HAS_BUTTON_HOLD
    .keys_locked     = false,
    .screen_has_lock = false,
    .sl_filter_tick  = 0,
    .softlock_mask   = SEL_ACTION_NONE,
    .unlock_combo    = BUTTON_NONE,
#endif
}; /* action_last_t action_last */


/******************************************************************************
** INTERNAL ACTION FUNCTIONS **************************************************
*******************************************************************************
*/

/******************************************
* has_flag compares value to a (SINGLE) flag
* returns true if set, false otherwise
*/
static inline bool has_flag(unsigned int value, unsigned int flag)
{
    return ((value & flag) == flag);
}

#if defined(HAVE_BACKLIGHT) || !defined(HAS_BUTTON_HOLD)
/* HELPER FUNCTIONS selective softlock and backlight */

/****************************************************************
* is_action_filtered, selective softlock and backlight use this
* to lookup which actions are filtered, matches are only true if
* action is found and supplied SEL_ACTION mask has the flag.
* returns false if the action isn't found or isn't enabled,
* true if the action is found and is enabled
*/
static bool is_action_filtered(int action, unsigned int mask, int context)
{
    bool match = false;

    switch (action)
    {
        case ACTION_NONE:
            break;
        /* Actions that are not mapped will not turn on the backlight */
        case ACTION_UNKNOWN:
            match = has_flag(mask, SEL_ACTION_NOUNMAPPED);
            break;
        case ACTION_WPS_PLAY:
        case ACTION_FM_PLAY:
            match = has_flag(mask, SEL_ACTION_PLAY);
            break;
        /* case ACTION_STD_PREVREPEAT:*/ /* seek not exempted outside of WPS */
        /* case ACTION_STD_NEXTREPEAT: */
        case ACTION_WPS_SEEKBACK:
        case ACTION_WPS_SEEKFWD:
        case ACTION_WPS_STOPSEEK:
            match = has_flag(mask, SEL_ACTION_SEEK);
            break;
        /* case ACTION_STD_PREV: */ /* skip/scrollwheel not */
        /* case ACTION_STD_NEXT: */ /* exempted outside of WPS */
        case ACTION_WPS_SKIPNEXT:
        case ACTION_WPS_SKIPPREV:
        case ACTION_FM_NEXT_PRESET:
        case ACTION_FM_PREV_PRESET:
            match = has_flag(mask, SEL_ACTION_SKIP);
            break;
#ifdef HAVE_VOLUME_IN_LIST
        case ACTION_LIST_VOLUP:   /* volume exempted outside of WPS */
        case ACTION_LIST_VOLDOWN: /* ( if the device supports it )*/
#endif
        case ACTION_WPS_VOLUP:
        case ACTION_WPS_VOLDOWN:
            match = has_flag(mask, SEL_ACTION_VOL);
            break;
        case ACTION_SETTINGS_INC:/*FMS*/
        case ACTION_SETTINGS_INCREPEAT:/*FMS*/
        case ACTION_SETTINGS_DEC:/*FMS*/
        case ACTION_SETTINGS_DECREPEAT:/*FMS*/
            match = (context == CONTEXT_FM) && has_flag(mask, SEL_ACTION_VOL);
            break;
        default:
            /* display action code of unfiltered actions */
            logf ("unfiltered actions: context: %d action: %d, last btn: %d, \
                  mask: %d", context, action, action_last.button, mask);
            break;
    }/*switch*/

    return match;
}

/*******************************************************************************
* is_action_discarded:
* Most every action takes two rounds through get_action_worker,
* once for the keypress and once for the key release,
* actions with pre_button codes take even more, some actions however, only
* take once; actions defined with only a button and no release/repeat event,
* these actions should be acted upon immediately except when we have
* selective backlighting/softlock enabled and in this case we only act upon
* them immediately if there is no chance they have another event tied to them
* determined using !is_prebutton or if action is completed
* returns true if event was discarded and false if it was kept
*/
static bool is_action_discarded(action_cur_t *cur, bool filtered, long *tick)
{
    bool ret = true;
    bool completed = (cur->button & (BUTTON_REPEAT | BUTTON_REL)) != 0;

#ifdef HAVE_SCROLLWHEEL
    /* Scrollwheel doesn't generate release events  */
    completed |= (cur->button & (BUTTON_SCROLL_BACK | BUTTON_SCROLL_FWD)) != 0;
#endif

    /*directly after a match a key release event may trigger another*/
    if (filtered && cur->action != ACTION_UNKNOWN)
    {
        *tick = current_tick + ACTION_FILTER_TICKS;
    }
    /* has button been released/repeat or is this the only action it could be */
    if (completed || !cur->is_prebutton)
    {
        /* if the action is not filtered and this isn't just a
        * key release event then return false
        * keeping action, and reset tick
        */
        if (!filtered && *tick < current_tick)
        {
            *tick = 0;
             ret  = false;
        }
    }

    return ret;
}

/*******************************************************
* action_handle_backlight is used to both delay
* and activate the backlight if HAVE_BACKLIGHT
* and SEL_ACTION_ENABLED; backlight state is
* set true/false and ignore_next sets the backlight
* driver to ignore backlight_on commands from
* other modules for a finite duration;
* Ignore is set each time the action system
* handles the backlight as a precaution since, if
* the action system was not triggered the device would
* appear unresponsive to the user.
* If a backlight_on event hasn't been handled in the
* ignore duration it will timeout and the next call
* to backlight_on will trigger as normal
*/
static void action_handle_backlight(bool backlight, bool ignore_next)
{
#if !defined(HAVE_BACKLIGHT)
    (void) backlight;
    (void) ignore_next;
    return;
#else /* HAVE_BACKLIGHT */
    if (backlight)
    {
        backlight_on_ignore(false, 0);
        backlight_on();
    }

    backlight_on_ignore(ignore_next, 5*HZ);/*must be set everytime we handle bl*/

#ifdef HAVE_BUTTON_LIGHT
    if (backlight)
    {
        buttonlight_on_ignore(false, 0);
        buttonlight_on();
    }

    buttonlight_on_ignore(ignore_next, 5*HZ);/* as a precautionary fallback */
#endif /* HAVE_BUTTON_LIGHT */

#endif/* HAVE_BACKLIGHT */
}

#endif /*defined(HAVE_BACKLIGHT) || !defined(HAS_BUTTON_HOLD) HELPER FUNCTIONS*/

/******************************************************************
* action_poll_button filters button presses for get_action_worker;
* if button_get_w_tmo returns...
* BUTTON_NONE, SYS_EVENTS, MULTIMEDIA BUTTONS, ACTION_REDRAW
* they are allowed to pass immediately through to handler.
* if waiting for button release ACTION_NONE is returned until
* button is released/repeated.
*/
static bool waiting;

/* A new press that isn't a chord on the buttons held before: they went up
   with no release reaching here, as a Play held into the sleep, whose
   release button_tick() skips, after its hold had changed the screen (from
   a menu or a browser it opens Now Playing, in a list it goes back). It is
   the next press, that button again or another, not their rest, which the
   context change below would eat with the release that never comes.
   button_tick() posts a new press only as a button comes down, with all
   that are down: while those stay down, it has them and one or more. That
   chord, a repeat or a release is their rest, eaten as ever */
static inline bool let_go_unseen(int last_button, int button)
{
    const int held = last_button & ~(BUTTON_REL | BUTTON_REPEAT);
    return held != 0 && (button & (BUTTON_REL | BUTTON_REPEAT)) == 0
           && ((button & held) != held || button == held);
}

static inline bool action_poll_button(action_last_t *last, action_cur_t *cur)
{
    bool ret = true;
    int *button = &cur->button;

    waiting = true;
    *button = button_get_w_tmo(cur->timeout);
    waiting = false;

   /* ********************************************************
    * Can return button immediately, sys_event & multimedia
    * button presses don't use the action system, Data from
    * sys events can be pulled with button_get_data.
    * BUTTON_REDRAW should result in a screen refresh
    */
    if (*button == BUTTON_NONE || (*button & (SYS_EVENT|BUTTON_MULTIMEDIA)) != 0)
    {
        return true;
    }
    else if (*button == BUTTON_REDRAW)
    {   /* screen refresh */
        *button = ACTION_REDRAW;
        return true;
    }
   /* *************************************************
    * If waiting for release, Don't send any buttons
    * through until we see the release event
    */
    if (last->wait_for_release)
    {
        if (has_flag(*button, BUTTON_REL))
        { /* remember the button for button eating on context change */
            last->wait_for_release = false;
            last->button = *button;
        }

        *button = ACTION_NONE;
    }
#ifdef HAVE_SCROLLWHEEL
   /* *********************************************
    * Scrollwheel doesn't generate release events
    * so it can't satisfy the context change check below
    * further processing needed
    */
    else if ((last->button & (BUTTON_SCROLL_BACK | BUTTON_SCROLL_FWD)) != 0
        || (*button & (BUTTON_SCROLL_BACK | BUTTON_SCROLL_FWD)) != 0)
    {
        ret = false;
    }
#endif
   /* *************************************************************
    * On Context Changed eat all buttons until the previous button
    * was |BUTTON_REL (also eat the |BUTTON_REL button), but not a
    * new press that shows that button went up (let_go_unseen())
    */
    else if ((cur->context != last->context) && ((last->button & BUTTON_REL) == 0)
             && !let_go_unseen(last->button, *button))
    {
        if (has_flag(*button, BUTTON_REL))
        {
            last->button = *button;
            last->action = ACTION_NONE;
        }

        *button = ACTION_NONE; /* "safest" return value */
    }
   /* ****************************
    * regular button press,
    * further processing needed
    */
    else
    {
        ret = false;
    }

    /* current context might contain ALLOW_SOFTLOCK save prior to stripping it */
    if (!ret)
    {
        last->context = cur->context;
    }

    return ret;
}

/*********************************************
* update_screen_has_lock sets screen_has_lock
* if passed context contains ALLOW_SOFTLOCK
* and removes ALLOW_SOFTLOCK from the passed
* context flag
*/
static inline void update_screen_has_lock(action_last_t *last, action_cur_t *cur)
{
#if defined(HAS_BUTTON_HOLD)
    (void) last;
    (void) cur;
    return;
#else
    last->screen_has_lock = has_flag(cur->context, ALLOW_SOFTLOCK);
    cur->context &= ~ALLOW_SOFTLOCK;
#endif
}

/***********************************************
* handles touch event processing
*/
static inline bool get_action_touchscreen(action_last_t *last, action_cur_t *cur)
{
#if !defined(HAVE_TOUCHSCREEN)
    (void) last;
    (void) cur;
    return false;
#else
    if (has_flag(cur->button, BUTTON_TOUCHSCREEN))
    {
        intptr_t data = button_get_data();
        long now = current_tick;
        last->repeated = false;

        if (has_flag(last->button, BUTTON_TOUCHSCREEN) &&
            !has_flag(last->button, BUTTON_REL))
        {
            /* Only update the coordinates if this is not a release event.
             * For release events, we reuse the previous event coordinates. */
            if (!has_flag(cur->button, BUTTON_REL))
                last->ts_data = data;

            if (has_flag(cur->button, BUTTON_REPEAT))
                last->repeated = true;
        }
        else
        {
            /* Ignore isolated release events. No good can come of this. */
            if (has_flag(cur->button, BUTTON_REL))
                return false;

            last->ts_data = data;
            last->ts_start_tick = now;
        }

        last->button = cur->button;
        last->tick = now;
        cur->action = ACTION_TOUCHSCREEN;

        /* Update touchevent data */
        if (has_flag(last->button, BUTTON_REL))
            last->touchevent.type = TOUCHEVENT_RELEASE;
        else if (has_flag(last->button, BUTTON_REPEAT))
            last->touchevent.type = TOUCHEVENT_CONTACT;
        else
            last->touchevent.type = TOUCHEVENT_PRESS;

        last->touchevent.x = (last->ts_data >> 16) & 0xffff;
        last->touchevent.y = last->ts_data & 0xffff;
        last->touchevent.tick = last->tick;

        /* Update gesture state */
        gesture_process(&last->gesture, &last->touchevent);

        return true;
    }
    else
    {
        last->touchevent.type = TOUCHEVENT_NONE;
    }

    return false;
#endif
}

/******************************************************************************
* button_flip_horizontally, passed button is horizontally inverted to support
* RTL language if the given language and context combination require it
* Affected contexts: CONTEXT_STD, CONTEXT_TREE, CONTEXT_LIST, CONTEXT_MAINMENU
* Affected buttons with rtl language:
* BUTTON_LEFT, BUTTON_RIGHT,
* Affected buttons with rtl language and !simulator:
* BUTTON_SCROLL_BACK, BUTTON_SCROLL_FWD, BUTTON_MINUS, BUTTON_PLUS
*/
static inline void button_flip_horizontally(int context, int *button)
{

#if defined(BOOTLOADER)
    (void) context;
    (void) *button;
    return;
#else
    int newbutton = *button;
    if (!(lang_is_rtl() && ((context == CONTEXT_STD) ||
        (context == CONTEXT_TREE) || (context == CONTEXT_LIST) ||
        (context == CONTEXT_MAINMENU))))
    {
        return;
    }

#if defined(BUTTON_LEFT) && defined(BUTTON_RIGHT)
    newbutton &= ~(BUTTON_LEFT | BUTTON_RIGHT);
    if (has_flag(*button, BUTTON_LEFT))
    {
        newbutton |= BUTTON_RIGHT;
    }

    if (has_flag(*button, BUTTON_RIGHT))
    {
        newbutton |= BUTTON_LEFT;
    }
#elif !defined(NO_BUTTON_LR)
#warning "BUTTON_LEFT / BUTTON_RIGHT not defined!"
#endif

#ifndef SIMULATOR
    /* not an iPod's: round, its clockwise goes down a list whatever the
       language, as on a stock one; flipped, it went up in Arabic and Hebrew
       and still raised the volume */
#if defined(HAVE_SCROLLWHEEL) && !defined(IPOD_ARCH)
    newbutton &= ~(BUTTON_SCROLL_BACK | BUTTON_SCROLL_FWD);
    if (has_flag(*button, BUTTON_SCROLL_BACK))
    {
        newbutton |= BUTTON_SCROLL_FWD;
    }

    if (has_flag(*button, BUTTON_SCROLL_FWD))
    {
        newbutton |= BUTTON_SCROLL_BACK;
    }
#endif

#if defined(BUTTON_MINUS) && defined(BUTTON_PLUS)
    newbutton &= ~(BUTTON_MINUS | BUTTON_PLUS);
    if (has_flag(*button, BUTTON_MINUS))
    {
        newbutton |= BUTTON_PLUS;
    }

    if (has_flag(*button, BUTTON_PLUS))
    {
        newbutton |= BUTTON_MINUS;
    }
#endif
#endif /* !SIMULATOR */

    *button = newbutton;
#endif /* !BOOTLOADER */
} /* button_flip_horizontally */

/**********************************************************************
* action_code_worker is the worker function for action_code_lookup.
* returns ACTION_UNKNOWN or the requested return value from the list.
* BE AWARE IF YOUR DESIRED ACTION IS IN A LOWER 'CHAINED' CONTEXT::
* *** is_prebutton can miss pre_buttons
* ** An action without pre_button_code (pre_button_code = BUTTON_NONE)
* *  will be returned from the higher context
*/
static inline int action_code_worker(action_last_t *last,
                                     action_cur_t  *cur,
                                              int  *end  )
{
    int ret = ACTION_UNKNOWN;
    int i = *end;
    unsigned int found = 0;
    while (cur->items[i].button_code != BUTTON_NONE)
    {
        if (cur->items[i].button_code == cur->button)
        {
            /********************************************************
            * { Action Code,   Button code,    Prereq button code }
            * CAVEAT: This will allways return the action without
            * pre_button_code (pre_button_code = BUTTON_NONE)
            * if it is found before 'falling through'
            * to a lower 'chained' context.
            *
            * Example: button = UP|REL, last_button = UP;
            *  while looking in CONTEXT_WPS there is an action defined
            *  {ACTION_FOO, BUTTON_UP|BUTTON_REL, BUTTON_NONE}
            *  then ACTION_FOO in CONTEXT_WPS will be returned
            *  EVEN THOUGH you are expecting a fully matched
            *  ACTION_BAR from CONTEXT_STD
            *  {ACTION_BAR, BUTTON_UP|BUTTON_REL, BUTTON_UP}
            */
            if (cur->items[i].pre_button_code == last->button)
            {   /* Always allow an exact match */
                found++;
                *end = i;
            }
            else if (!found && cur->items[i].pre_button_code == BUTTON_NONE)
            {   /* Only allow Loose match if exact match wasn't found */
                found++;
                *end = i;
            }
        }
        else if (has_flag(cur->items[i].pre_button_code, cur->button))
        { /* This could be another action depending on next button press */
            cur->is_prebutton = true;
            if (found > 1) /* There is already an exact match */
            {
                break;
            }
        }
        i++;
    }

    if (!found)
    {
        *end = i;
    }
    else
    {
        ret = cur->items[*end].action_code;
    }

    return ret;
}

/***************************************************************************
* get_next_context returns the next CONTEXT to be searched for action_code
* by action_code_lookup(); if needed it first continues incrementing till
* the end of current context map is reached; If there is another
* 'chained' context below the current context this new context is returned
* if there is not a 'chained' context to return, CONTEXT_STD is returned;
*/
static inline int get_next_context(const struct button_mapping *items, int i)
{
    while (items[i].button_code != BUTTON_NONE)
    {
        i++;
    }

    return (items[i].action_code == ACTION_NONE ) ?
            CONTEXT_STD : items[i].action_code;
}

/************************************************************************
* action_code_lookup passes current button, last button and is_prebutton
* to action_code_worker() which uses the current button map to
* lookup action_code.
* BE AWARE IF YOUR DESIRED ACTION IS IN A LOWER 'CHAINED' CONTEXT::
* *** is_prebutton can miss pre_buttons
* ** An action without pre_button_code (pre_button_code = BUTTON_NONE)
* *  will be returned from the higher context see action_code_worker()
*  for a more in-depth explanation
* places action into current_action
*/

static inline void action_code_lookup(action_last_t *last, action_cur_t *cur)
{
    int  action, i;
    int  context = cur->context;
    cur->is_prebutton = false;

#if !defined(HAS_BUTTON_HOLD) && !defined(BOOTLOADER)
    /* This only applies to the first context, to allow locked contexts to
     * specify a fall through to their non-locked version */
    if (is_keys_locked())
        context |= CONTEXT_LOCKED;
#endif

#ifndef DISABLE_ACTION_REMAP
        /* attempt to look up the button in user supplied remap */
        if(last->key_remap && (context & CONTEXT_PLUGIN) == 0)
        {
            if ((cur->button & BUTTON_REMOTE) != 0)
            {
                context |= CONTEXT_REMOTE;
            }
            cur->items = core_get_data(last->key_remap);
            i = 0;
            action = ACTION_UNKNOWN;
            /* check the lut at the beginning for the desired context */
            while (cur->items[i].button_code != BUTTON_NONE)
            {
                if (cur->items[i].action_code == CORE_CONTEXT_REMAP(context))
                {
                    i = cur->items[i].button_code;
                    action = action_code_worker(last, cur, &i);
                    if (action != ACTION_UNKNOWN)
                    {
                        cur->action = action;
                        return;
                    }
                }
                i++;
            }
        }
#endif

    i = 0;
    action  = ACTION_NONE;
    /* attempt to look up the button in the in-built keymaps */
    for(;;)
    {
        /* logf("context = %x",context); */
#if (BUTTON_REMOTE != 0)
        if ((cur->button & BUTTON_REMOTE) != 0)
        {
            context |= CONTEXT_REMOTE;
        }
#endif

        if ((context & CONTEXT_PLUGIN) && cur->get_context_map)
        {
            cur->items = cur->get_context_map(context);
        }
        else
        {
            cur->items = get_context_mapping(context);
        }

        if (cur->items != NULL)
        {
            action = action_code_worker(last, cur, &i);

            if (action == ACTION_UNKNOWN)
            {
                context = get_next_context(cur->items, i);

                if (context != (int)CONTEXT_STOPSEARCHING)
                {
                    i = 0;
                    continue;
                }
            }
        }
        /* No more items, action was found, or STOPSEARCHING was specified */
        break;
    }
    cur->action = action;
}

#ifndef HAS_BUTTON_HOLD
/*************************************
* do_key_lock (dis)/enables softlock
* based on lock flag, last button and
* buttons still in queue are purged
* if HAVE_TOUCHSCREEN then depending
* on user selection it will be locked
* or unlocked as well
*/
static inline void do_key_lock(bool lock)
{
    action_last.keys_locked = lock;
    action_last.button = BUTTON_NONE;
    button_clear_queue();
#if defined(HAVE_TOUCHPAD) || defined(HAVE_TOUCHSCREEN)
 /* disable touch device on keylock if std behavior or selected disable touch */
    if (!has_flag(action_last.softlock_mask, SEL_ACTION_ENABLED) ||
         has_flag(action_last.softlock_mask, SEL_ACTION_NOTOUCH))
    {
        button_enable_touch(!lock);
    }
#endif
}

/**********************************************
* do_auto_softlock when user selects autolock
* unlock_combo stored for later unlock
* activates autolock on backlight timeout
* toggles autolock on / off by
* ACTION_STD_KEYLOCK presses;
*/
static inline int do_auto_softlock(action_last_t *last, action_cur_t *cur)
{

#if !defined(HAVE_BACKLIGHT)
    (void) last;
    return cur->action;
#else
    int  action     = cur->action;
    bool is_timeout = false;
    int  timeout;
    if (has_flag(last->softlock_mask, SEL_ACTION_ALOCK_OK))
    {
        timeout = backlight_get_current_timeout();
        is_timeout = (timeout > 0 && (current_tick > action_last.tick + timeout));
    }

    if (is_timeout)
    {
        do_key_lock(true);

#if defined(HAVE_TOUCHPAD) || defined(HAVE_TOUCHSCREEN)
        /* if the touchpad is supposed to be off and the current buttonpress
         * is from the touchpad, nullify both button and action. */
        if (!has_flag(action_last.softlock_mask, SEL_ACTION_ENABLED) ||
            has_flag(action_last.softlock_mask, SEL_ACTION_NOTOUCH))
        {
#if defined(HAVE_TOUCHPAD)
            cur->button = touchpad_filter(cur->button);
#endif
#if defined(HAVE_TOUCHSCREEN)
            const int touch_fakebuttons =
                BUTTON_TOPLEFT    | BUTTON_TOPMIDDLE    | BUTTON_TOPRIGHT    |
                BUTTON_MIDLEFT    | BUTTON_CENTER       | BUTTON_MIDRIGHT    |
                BUTTON_BOTTOMLEFT | BUTTON_BOTTOMMIDDLE | BUTTON_BOTTOMRIGHT;
            if (has_flag(cur->button, BUTTON_TOUCHSCREEN))
                cur->button = BUTTON_NONE;
            else
                cur->button &= ~touch_fakebuttons;
#endif
            if (cur->button == BUTTON_NONE)
            {
                action = ACTION_NONE;
            }
        }
#endif
    }
    else if (action == ACTION_STD_KEYLOCK)
    {
        if (!has_flag(last->softlock_mask, SEL_ACTION_ALWAYSAUTOLOCK)) // normal operation, clear/arm autolock
        {
            last->unlock_combo = cur->button;/* set unlock combo to allow unlock */
            last->softlock_mask ^= SEL_ACTION_ALOCK_OK;
            action_handle_backlight(true, false);
                /* If we don't wait for a moment for the backlight queue
                 *  to process, the user will never see the message */
            if (!is_backlight_on(false))
            {
                sleep(HZ/2);
            }

            if (has_flag(last->softlock_mask, SEL_ACTION_ALOCK_OK))
            {
                splash(HZ/2, ID2P(LANG_ACTION_AUTOLOCK_ON));
                action = ACTION_REDRAW;
            }
            else
            {
                splash(HZ/2, ID2P(LANG_ACTION_AUTOLOCK_OFF));
            }
        } else if (!has_flag(last->softlock_mask, SEL_ACTION_ALOCK_OK)) // always autolock, but not currently armed
        {
            last->unlock_combo = cur->button;/* set unlock combo to allow unlock */
            last->softlock_mask ^= SEL_ACTION_ALOCK_OK;
        }
    }

    return action;
#endif /* HAVE_BACKLIGHT */
}

#endif /* HAS_BUTTON_HOLD */

/*****************************************************
* do_softlock Handles softlock once action is known
* selective softlock allows user selected actions to
* bypass a currently locked state, special lock state
* autolock is handled here as well if HAVE_BACKLIGHT
*/
static inline void do_softlock(action_last_t *last, action_cur_t *cur)
{
#if defined(HAS_BUTTON_HOLD)
    (void) last;
    (void) cur;
    return;
#else
    int  action = cur->action;

    /* check to make sure we don't get stuck without a way to unlock - if locked,
     * we can still use unlock_combo to unlock */
    if (!last->screen_has_lock && !last->keys_locked)
    {
        /* no need to check softlock return immediately */
        return;
    }

    bool filtered = true;
    bool notify_user = false;
    bool sl_activate = true; /* standard softlock behavior */

    if ((!last->keys_locked) && has_flag(last->softlock_mask, SEL_ACTION_AUTOLOCK))
    {
        action = do_auto_softlock(last, cur);
    }

    /* Lock/Unlock toggled by ACTION_STD_KEYLOCK presses*/
    if ((action == ACTION_STD_KEYLOCK)
         || (last->keys_locked && last->unlock_combo == cur->button))
    {
#ifdef HAVE_BACKLIGHT
	// if backlight is off and keys are unlocked, do nothing and exit.
	// The backlight should come on without locking keypad.
	if ((!last->keys_locked) && (!is_backlight_on(false)))
	{
	    return;
	}
#endif
        last->unlock_combo = cur->button;
        do_key_lock(!last->keys_locked);
        notify_user = true;
    }
#if (BUTTON_REMOTE != 0)/* Allow remote actions through */
    else if (has_flag(cur->button, BUTTON_REMOTE))
    {
        return;
    }
#endif

    else if (last->keys_locked && action != ACTION_REDRAW)
    {
        if (has_flag(last->softlock_mask, SEL_ACTION_ENABLED))
        {
            filtered = is_action_filtered(action, last->softlock_mask, cur->context);

            sl_activate = !is_action_discarded(cur, filtered, &last->sl_filter_tick);
        }

        if (sl_activate)
        { /*All non-std softlock options are set to 0 if advanced sl is disabled*/
            if (!has_flag(last->softlock_mask, SEL_ACTION_NONOTIFY))
            {   /* always true on standard softlock behavior*/
                notify_user = has_flag(cur->button, BUTTON_REL);
                action = ACTION_REDRAW;
            }
            else
                action = ACTION_NONE;
        }
        else if (!filtered)
        { /* catch blocked actions on fast repeated presses */
            action = ACTION_NONE;
        }
     }/* keys_locked */

#ifdef BUTTON_POWER /*always notify if power button pressed while keys locked*/
    notify_user |= (has_flag(cur->button, BUTTON_POWER|BUTTON_REL)
                    && last->keys_locked);
#endif

    if (notify_user)
    {
#ifndef BOOTLOADER
        skin_request_update_locked(last->keys_locked);
#endif
        action_handle_backlight(true, false);

        if (!has_flag(last->softlock_mask, SEL_ACTION_ALLNONOTIFY))
        {
#ifdef HAVE_BACKLIGHT
           /* If we don't wait for a moment for the backlight queue to process,
            * the user will never see the message
            */
            if (!is_backlight_on(false))
                sleep(HZ/2);
#endif
            if (last->keys_locked)
            {
                splash(HZ/2, ID2P(LANG_KEYLOCK_ON));
            }
            else
            {
                splash(HZ/2, ID2P(LANG_KEYLOCK_OFF));
            }
        }

        action       = ACTION_REDRAW;
        last->button = BUTTON_NONE;
        button_clear_queue();
    }

    cur->action = action;
#endif/*!HAS_BUTTON_HOLD*/
}

/**********************************************************************
* update_action_last copies the current action values into action_last
* saving the current state & allowing get_action_worker() to return
* while waiting for the next button press; Since some actions take
* multiple buttons, this allows those actions to be looked up and
* returned in a non-blocking way;
* Returns action, checks\sets repeated, plays keyclick (if applicable)
*/
static inline int update_action_last(action_last_t *last, action_cur_t *cur)
{
    int  action = cur->action;

    logf ("action system: context: %d last context: %d, action: %d, \
           last action: %d, button %d, last btn: %d, last repeated: %d, \
           last_data: %d", cur->context, last->context, cur->action,
           last->action, cur->button, last->button, last->repeated, last->data);

    if (action == last->action)
    {
        last->repeated = (current_tick < last->tick + REPEAT_WINDOW_TICKS);
    }
    else
    {
        last->repeated = false;
    }

    last->action = action;
    last->button = cur->button;
    last->data   = button_get_data();
    last->tick   = current_tick;

    /* Produce keyclick */
    keyclick_click(false, action);

    return action;
}

/********************************************************
* init_act_cur initializes passed struct action_cur_t
* with context, timeout,and get_context_map.
* other values set to default
* if get_context_map is NULL standard
* context mapping will be used
*/
static void init_act_cur(action_cur_t *cur,
                         int  context, int  timeout,
                         const struct button_mapping* (*get_context_map)(int))
{
    cur->action              = ACTION_UNKNOWN;
    cur->button              = BUTTON_NONE;
    cur->context             = context;
    cur->is_prebutton        = false;
    cur->items               = NULL;
    cur->timeout             = timeout;
    cur->get_context_map = get_context_map;
}

/*******************************************************
* do_backlight allows exemptions to the backlight on
* user selected actions; Actions need to be looked up
* before the decision to turn on backlight is made,
* if selective backlighting is enabled then
* filter first keypress events may need
* to be taken into account as well
* IF SEL_ACTION_ENABLED then:
* Returns action or is FFKeypress is enabled,
* ACTION_NONE on first keypress
* delays backlight_on until action is known
* handles backlight_on if needed
*/
static inline int do_backlight(action_last_t *last, action_cur_t *cur, int action)
{

#if !defined(HAVE_BACKLIGHT)
    (void) last;
    (void) cur;
    return action;
#else
    if (!has_flag(last->backlight_mask, SEL_ACTION_ENABLED)
        || (action & (SYS_EVENT|BUTTON_MULTIMEDIA)) != 0
        || action == ACTION_REDRAW)
    {
        return action;
    }

    bool filtered;
    bool bl_activate = false;
    bool bl_is_off = !is_backlight_on(false);

#if CONFIG_CHARGING /* disable if on external power */
    bl_is_off &= !(has_flag(last->backlight_mask, SEL_ACTION_NOEXT)
                     && power_input_present());
#endif
    /* skip if backlight on | incorrect context | SEL_ACTION_NOEXT + ext pwr */
    if (bl_is_off && (cur->context == CONTEXT_FM || cur->context == CONTEXT_WPS ||
       cur->context == CONTEXT_MAINMENU))
    {
        filtered = is_action_filtered(action, last->backlight_mask, cur->context);
        bl_activate = !is_action_discarded(cur, filtered, &last->bl_filter_tick);
    }
    else /* standard backlight behaviour */
    {
        bl_activate = true;
    }

    if (action != ACTION_NONE && bl_activate)
    {
        action_handle_backlight(true, true);
        /* Handle first keypress enables backlight only */
        if (has_flag(last->backlight_mask, SEL_ACTION_FFKEYPRESS) && bl_is_off)
        {
            action       = ACTION_NONE;
            last->button = BUTTON_NONE;
        }
    }
    else
    {
        action_handle_backlight(false, true);/* set ignore next true */
    }

    return action;
#endif /* !HAVE_BACKLIGHT */
}

/********************************************************************
* get_action_worker() searches the button list of the passed context
* for the just pressed button. If there is a match it returns the
* value from the list. If there is no match, the last item in the
* list "points" to the next context in a chain so the "chain" is
* followed until the button is found. ACTION_NONE int the button
* list will get CONTEXT_STD which is always the last list checked.
*
* BE AWARE IF YOUR DESIRED ACTION IS IN A LOWER 'CHAINED' CONTEXT::
* *** is_prebutton can miss pre_buttons
* ** An action without pre_button_code (pre_button_code = BUTTON_NONE)
* *  will be returned from the higher context see action_code_worker()
*  for a more in-depth explanation
*
*   Timeout can be: TIMEOUT_NOBLOCK to return immediatly
*                   TIMEOUT_BLOCK   to wait for a button press
*                   Any number >0   to wait that many ticks for a press
*/
/* only asked whether Menu is down, as while a list loads */
static bool asking_abort;

/* Return to Now Playing: the screen gone dark while music plays, at once or
   once it has been dark 10 or 30 s, takes the menus and the lists there, once
   each time it goes dark, so that what's done in the dark is the music's (Wake
   Screen). Only the screens that go to Now Playing on ACTION_TREE_WPS; not a
   plugin, a setting's values, nor a keyboard. */
static bool dark_returned;      /* this time it went dark */
static unsigned int dark_count; /* the time it went dark that was gone by */

static bool dark_return_due(int context)
{
#ifdef HAVE_BACKLIGHT
    static const long after[] = {
        [RETURN_WPS_AT_OFF] = 0, [RETURN_WPS_OFF_10] = 10 * HZ,
        [RETURN_WPS_OFF_30] = 30 * HZ,
    };
    /* by the time it went off, as noted by the backlight itself: one lit and
       gone dark again between two calls here is another */
    unsigned int count;
    const long since = backlight_off_since(&count);
    if (is_backlight_on(false))
        return false;
    if (count != dark_count)
    {
        dark_count = count;
        dark_returned = false;
    }
    const int when = global_settings.return_to_wps;
    if (dark_returned || when <= RETURN_WPS_NO || when > RETURN_WPS_OFF_30
        || TIME_BEFORE(current_tick, since + after[when])
        || (audio_status() & (AUDIO_STATUS_PLAY | AUDIO_STATUS_PAUSE))
           != AUDIO_STATUS_PLAY
        || wake_screen_is_typing())
        return false;
    /* only where ACTION_TREE_WPS goes to Now Playing: the menus in their
       context, the browsers in theirs, not the plain lists of Settings (About,
       the EQ's) nor the playlist viewer, where a song being moved was let go */
    context &= ~ALLOW_SOFTLOCK;
#ifdef HAVE_CONTROL_CENTER
    /* nor in the Control Center, whose menus are over another screen */
    if (control_center_shows())
        return false;
#endif
    const enum current_activity activity = get_current_activity();
    const bool menus = context == CONTEXT_MAINMENU
        && (activity == ACTIVITY_MAINMENU || activity == ACTIVITY_SETTINGS);
    const bool browsers = context == CONTEXT_TREE
        && (activity == ACTIVITY_FILEBROWSER
            || activity == ACTIVITY_DATABASEBROWSER
            || activity == ACTIVITY_PLAYLISTBROWSER);
    if (!menus && !browsers)
        return false;
    dark_returned = true;
    return true;
#else
    (void)context;
    return false;
#endif
}

long action_last_tick(void)
{
    return action_last.tick;
}

int action_last_action(void)
{
    return action_last.action;
}

bool action_waiting(void)
{
    return waiting;
}

/* Clears the click callback as keyclick_click() would: lists set it before
   each call, some to themselves on a stack frame this action may end. */
static int no_click(int action)
{
    keyclick_set_callback(NULL, NULL);
    return action;
}

#ifdef SIMULATOR
#include <stdlib.h>
/* The simulator only, for a picture of a message over any screen:
   RBSIM_SPLASH="<seconds>:<text>" shows the text, a \n in it starting a new
   line, for three seconds once the simulator has run that long; a text
   that starts with % as a progress of three steps, a second each */
static bool sim_splash_poll(void)
{
    static bool shown;
    const char *s = shown ? NULL : getenv("RBSIM_SPLASH");
    if (!s || TIME_BEFORE(current_tick, atoi(s) * HZ))
        return false;
    shown = true;
    char text[128];
    size_t n = 0;
    for (s = strchr(s, ':'); s && *++s && n < sizeof(text) - 1; n++)
    {
        if (s[0] == '\\' && s[1] == 'n')
        {
            text[n] = '\n';
            s++;
        }
        else
            text[n] = *s;
    }
    text[n] = '\0';
    if (text[0] != '%')
        splashf(3 * HZ, "%s", text);
    else
        for (int i = 1; i <= 3; i++)
        {
            splash_progress(i, 3, "%s", text + 1);
            sleep(HZ);
        }
    return true;
}
#endif

/* a screen whose wheel is the volume's, as Volume Limit's
   (action_volume_screen()) */
static bool volume_screen = false;

void action_volume_screen(bool on)
{
    volume_screen = on;
}

/* A remote's volume buttons set the volume on any screen whose map has no
   use for them: Now Playing's, the radio's and the quick screen's have. Two
   of the hundred steps a press or a repeat, as in Now Playing. On a lit
   screen whose wheel is the volume's, its own, as ACTION_SETTINGS_INC and
   _DEC */
static inline void remote_volume(action_cur_t *cur)
{
#if defined(BUTTON_RC_VOL_UP) && defined(BUTTON_RC_VOL_DOWN)
    const int button = cur->button & ~BUTTON_REPEAT;
    if (cur->action != ACTION_UNKNOWN
        || (button != BUTTON_RC_VOL_UP && button != BUTTON_RC_VOL_DOWN))
        return;
    /* the screen's while it's lit: dark, as a remote is used without
       looking, the volume, as elsewhere (a limit heard then would close as
       the screen is dark, the press lost) */
    if (volume_screen && is_backlight_on(false))
    {
        const bool repeat = cur->button & BUTTON_REPEAT;
        cur->action = button == BUTTON_RC_VOL_UP
            ? (repeat ? ACTION_SETTINGS_INCREPEAT : ACTION_SETTINGS_INC)
            : (repeat ? ACTION_SETTINGS_DECREPEAT : ACTION_SETTINGS_DEC);
        return;
    }
    adjust_volume(button == BUTTON_RC_VOL_UP ? 2 : -2);
    cur->action = ACTION_NONE;
#else
    (void)cur;
#endif
}

#ifdef HAVE_CONTROL_CENTER
/* Whether the core's map of a context, or one it goes on to, has a press of
   this for an action (not for ACTION_NONE, which says it does nothing
   there), whatever the button before. Not a plugin's map, which may give
   another list on each call (pluginlib's): that is asked once a press, by
   action_code_lookup() */
static bool press_taken(int context, int button)
{
    context &= ~ALLOW_SOFTLOCK;
    /* a chain goes through a few contexts at most */
    for (int depth = 0; depth < 8 && context != (int)CONTEXT_STOPSEARCHING
                        && !(context & CONTEXT_PLUGIN); depth++)
    {
        const struct button_mapping *items = get_context_mapping(context);
        if (!items)
            return false;
        int i = 0;
        for (; items[i].button_code != BUTTON_NONE; i++)
        {
            if (items[i].button_code == button)
                return items[i].action_code != ACTION_NONE;
        }
        context = items[i].action_code == ACTION_NONE ? CONTEXT_STD
                                                      : items[i].action_code;
    }
    return false;
}

static bool is_action(int action)
{
    return action != ACTION_UNKNOWN && action != ACTION_NONE;
}

/* Select and Menu pressed together: the Control Center, as the press of the
   second, once it was looked up as ever. Not in a game, whose buttons are
   all its own, nor where the screen takes the two together (pluginlib's
   plugins quit with them), nor where Select's press or Menu's acts at once,
   as the keyboard's, a yes/no's and the clock's: the first would have acted
   before the second came. Its press's own lookup tells, the button before;
   the core's maps, read at each chord, tell for both. Nor within a long
   operation, as it looks for Menu between its steps: a list that loads
   (action_userabort(), action_userabort_busy()), a copy's or Cover Flow's
   progress (get_action_busy()), and the library's steps, the boot's, Updating
   Library's and the free space's count (root_menu_playlist_ready()), whose
   loops pass system events on. Its screen isn't there to come back to, and
   page 2 would change settings under it. Nor while a slide is to come, nor
   on the Brightness slider, nor in the Control Center itself. Elsewhere
   Select and Menu act as they are let go, and the press of either alone
   goes on as ever, at once */
static bool control_center_chord(const action_last_t *last, const action_cur_t *cur)
{
    if (cur->button != (BUTTON_SELECT | BUTTON_MENU) || is_action(cur->action)
        || asking_abort || !root_menu_playlist_ready()
        || transition_active() || plugin_is_game()
        || control_center_shows()
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
        || brightness_slider_shows()
#endif
        )
        return false;
    if ((last->button == BUTTON_SELECT || last->button == BUTTON_MENU)
        && is_action(last->action))
        return false;
    return !press_taken(cur->context, BUTTON_SELECT)
        && !press_taken(cur->context, BUTTON_MENU);
}

/* The Control Center, from the chord (held, its buttons); gone, every
   button up: as if none had been pressed. Its lists read their keys with
   get_action() inside it: the chord's press not one still held for them */
static int control_center(action_last_t *last, action_cur_t *cur, int held)
{
    last->button = BUTTON_NONE | BUTTON_REL;
    last->wait_for_release = false;
    const int ret = control_center_run(held, cur->context);
    last->action = ACTION_NONE;
    last->button = BUTTON_NONE | BUTTON_REL;
    last->context = cur->context;
    last->wait_for_release = false;
    last->repeated = false;
    last->tick = current_tick;
    return no_click(ret);
}
#endif



static int get_action_worker(action_last_t *last, action_cur_t *cur)
{
    /* a USB session's screen that ran inside the Control Center: its
       SYS_USB_CONNECTED read by the screen under it by now */
    usb_session_inside_done();
    send_event(GUI_EVENT_ACTIONUPDATE, NULL);
    /* the screen is drawn, the theme's part too: from the last to it. Not when
       a list that loads asks whether to stop, which may show a splash: the
       screen isn't there yet */
    if (!asking_abort)
        transition_run();

    if (night_mode_poll(cur->context))
        return no_click(ACTION_REDRAW);
#ifdef SIMULATOR
    if (!asking_abort && sim_splash_poll())
        return no_click(ACTION_REDRAW);
#endif

    wake_screen_context(cur->context);
#ifdef HAVE_WHEEL_ACCELERATION
    /* the wheel's steps half as far where they're the volume's, a step of its
       hundred each: Now Playing's, the radio's on the station's text, and a
       screen that asks for them with action_volume_screen(), as Volume
       Limit's; elsewhere as ever, in the screens opened from Now Playing too,
       as each takes its actions */
    const int fine_context = cur->context & ~ALLOW_SOFTLOCK;
    button_wheel_fine(((fine_context == CONTEXT_WPS && wps_wheel_is_volume())
#if CONFIG_TUNER
                       || (fine_context == CONTEXT_FM
                           && radio_get_view() == RADIO_VIEW_RDS)
#endif
                       || volume_screen) && !plugin_is_running());
#endif

    if (dark_return_due(cur->context))
        return no_click(ACTION_TREE_WPS);

    /* the work after USB, its event lost before a screen read it: posted
       again, for this screen to read as it would have. Not within a long
       operation's look for Menu (action_userabort(),
       action_userabort_busy()), which would run the work in the middle of
       it, as a playlist's songs being added */
    if (!asking_abort)
    {
        usb_after_poll();
        /* The list to resume, owed since the boot (playlist_preload_later()),
           read as the main menu waits for its keys, once drawn: not within a
           long operation's look for Menu, a plugin, a slide, nor the boot's
           steps; nor with a key in the last quarter second, the next one
           likely; given up as one comes */
        if (get_current_activity() == ACTIVITY_MAINMENU
            && (cur->context & ~ALLOW_SOFTLOCK) == CONTEXT_MAINMENU
            && !plugin_is_running() && !transition_active()
            && root_menu_playlist_ready()
            && !TIME_BEFORE(current_tick, action_last.tick + HZ / 4))
            playlist_preload_idle();
    }
    /*if button = none/special; returns immediately*/
    if (action_poll_button(last, cur))
    {
        if (cur->button == SYS_USB_AFTER)
            usb_after_read();
        return no_click(cur->button);
    }

    update_screen_has_lock(last, cur);
    /* a key on any screen brings its name back in the title (Time in Title) */
    title_time_key(cur->button);

    if (get_action_touchscreen(last, cur))
    {
        do_softlock(last, cur);
        return no_click(cur->action);
    }

    button_flip_horizontally(cur->context, &cur->button);

    action_code_lookup(last, cur);

    do_softlock(last, cur);

#ifdef HAVE_CONTROL_CENTER
    if (control_center_chord(last, cur))
        return control_center(last, cur, cur->button);
#endif

    remote_volume(cur);

    return update_action_last(last, cur);
}
/*
*******************************************************************************
* END INTERNAL ACTION FUNCTIONS ***********************************************
*******************************************************************************/

/******************************************************************************
* EXPORTED ACTION FUNCTIONS ***************************************************
*******************************************************************************
*/
#ifdef HAVE_TOUCHSCREEN
int action_get_touch_event(struct touchevent *ev)
{
    if (ev)
        *ev = action_last.touchevent;

    return action_last.touchevent.type;
}

void action_gesture_reset(void)
{
    gesture_reset(&action_last.gesture);
}

bool action_gesture_get_event_in_vp(struct gesture_event *gevt,
                                    const struct viewport *vp)
{
    return gesture_get_event_in_vp(&action_last.gesture, gevt, vp);
}

bool action_gesture_is_valid(void)
{
    return gesture_is_valid(&action_last.gesture);
}

bool action_gesture_is_pressed(void)
{
    return gesture_is_pressed(&action_last.gesture);
}

/* return BUTTON_NONE               on error
 *        BUTTON_REPEAT             if repeated press
 *        BUTTON_REPEAT|BUTTON_REL  if release after repeated press
 *        BUTTON_REL                if it's a short press = release after press
 *        BUTTON_TOUCHSCREEN        if press
 * DEPRECATED, do not use it anymore.
 */
int action_get_touchscreen_press(short *x, short *y)
{
    /* historical default value */
    const long long_press_time = 30 * HZ / 100;

    int ret;
    struct touchevent ev;
    switch (action_get_touch_event(&ev))
    {
    case TOUCHEVENT_PRESS:
    case TOUCHEVENT_CONTACT:
        if (TIME_AFTER(ev.tick, action_last.ts_start_tick + long_press_time))
            ret = BUTTON_REPEAT;
        else
            ret = BUTTON_TOUCHSCREEN;
        break;

    case TOUCHEVENT_RELEASE:
        if (TIME_AFTER(ev.tick, action_last.ts_start_tick + long_press_time))
            ret = BUTTON_REPEAT|BUTTON_REL;
        else
            ret = BUTTON_REL;
        break;

    default:
        ret = BUTTON_NONE;
        break;
    }

    if (ret != BUTTON_NONE) {
        *x = ev.x;
        *y = ev.y;
    }

    return ret;
}

/* DEPRECATED, do not use it anymore. */
int action_get_touchscreen_press_in_vp(short *x1, short *y1, struct viewport *vp)
{
    short x, y;
    int ret;

    ret = action_get_touchscreen_press(&x, &y);

    if (ret != BUTTON_NONE && viewport_point_within_vp(vp, x, y))
    {
        *x1 = x - vp->x;
        *y1 = y - vp->y;
        return ret;
    }

    if (has_flag(ret, BUTTON_TOUCHSCREEN))
    {
        return ACTION_UNKNOWN;
    }

    return BUTTON_NONE;
}
#endif

bool action_userabort(int timeout)
{
    asking_abort = true;
    int  action = get_custom_action(CONTEXT_STD, timeout, NULL);
    asking_abort = false;
    bool ret    = (action == ACTION_STD_CANCEL);
    if (!ret)
    {
        default_event_handler(action);
    }

    return ret;
}

int get_action_busy(int context, int timeout)
{
    const bool was = asking_abort;
    asking_abort = true;
    const int action = get_action(context, timeout);
    asking_abort = was;
    return action;
}

bool action_userabort_busy(void)
{
    if (event_waits_for_operation(button_queue_next()))
    {
        /* The operation stopped as by Menu, the events left queued for the
           screen after it to answer at once:
           - with a power-off or a reboot queued, behind the unread event
             too: its forced cut comes 20 s on whatever is left undone
             (sys_shutdown_common()), as Updating Library's search stops for
             one (tagtree.c boot_screen_go_on());
           - with the queue half full: the releases and the wake-ups still go
             in behind the unread event, and a full queue would drop that
             event first (queue_make_room()), a USB connection's leaving the
             handover waiting for good. */
        if (button_queue_holds(SYS_POWEROFF) || button_queue_holds(SYS_REBOOT)
            || button_queue_count() >= QUEUE_LENGTH / 2)
            return true;
        /* the look, for the hang catcher, as the read it stands for
           (button_get_w_tmo()): the operation looks as it goes on, until the
           screen after it reads the queue; one stuck stops looking, and is
           caught as it was when it read */
        hang_ui_alive();
        return false;
    }
    asking_abort = true;
    const int action = get_custom_action(CONTEXT_STD, TIMEOUT_NOBLOCK, NULL);
    asking_abort = false;
    if (action == ACTION_STD_CANCEL)
        return true;
    /* A waiting event read anyway: one posted between the look and this
       read, into a queue the look found empty, or one behind a key that a
       full queue dropped meanwhile. Put back, behind the rest, for the
       screen after the operation */
    if (event_waits_for_operation(action))
        button_queue_post(action, button_get_data());
    else
        default_event_handler(action);
    return false;
}

void action_wait_for_release(void)
{
    if (!(action_last.button & BUTTON_REL))
        action_last.wait_for_release = true;
    button_clear_pressed();
}

int get_action(int context, int timeout)
{
    action_cur_t current;
    init_act_cur(&current, context, timeout, NULL);

    int action = get_action_worker(&action_last, &current);

#ifdef HAVE_TOUCHSCREEN
    if (action == ACTION_TOUCHSCREEN)
    {
        action = sb_touch_to_button(context);
    }
#endif

    action = do_backlight(&action_last, &current, action);

    return action;
}

int action_set_keymap(struct button_mapping* core_keymap, int count)
{
#ifdef DISABLE_ACTION_REMAP
    (void)core_keymap;
    (void)count;
    return -1;
#else
    if (count <= 0 || core_keymap == NULL)
        return action_set_keymap_handle(0, 0);

    size_t keyremap_buf_size = count * sizeof(struct button_mapping);
    int handle = core_alloc(keyremap_buf_size);
    if (handle < 0)
        return -6;

    memcpy(core_get_data(handle), core_keymap, keyremap_buf_size);
    return action_set_keymap_handle(handle, count);
#endif
}

int action_set_keymap_handle(int handle, int count)
{
#ifdef DISABLE_ACTION_REMAP
    (void)core_keymap;
    (void)count;
    return -1;
#else
    /* free an existing remap */
    action_last.key_remap = core_free(action_last.key_remap);

    /* if clearing the remap, we're done */
    if (count <= 0 || handle <= 0)
        return 0;

    /* validate the keymap */
    struct button_mapping* core_keymap = core_get_data(handle);
    struct button_mapping* entry = &core_keymap[count - 1];
    if (entry->action_code != (int) CONTEXT_STOPSEARCHING ||
        entry->button_code != BUTTON_NONE) /* check for sentinel at end*/
    {
        /* missing sentinel entry */
        return -1;
    }

    /* check the lut at the beginning for invalid offsets */
    for (int i = 0; i < count; ++i)
    {
        entry = &core_keymap[i];
        if (entry->action_code == (int)CONTEXT_STOPSEARCHING)
            break;

        if ((entry->action_code & CONTEXT_REMAPPED) == CONTEXT_REMAPPED)
        {
            int firstbtn = entry->button_code;
            int endpos = firstbtn + entry->pre_button_code;
            if (firstbtn > count || firstbtn < i || endpos > count)
            {
                /* offset out of bounds */
                return -2;
            }

            if (core_keymap[endpos].button_code != BUTTON_NONE)
            {
                /* stop sentinel is not at end of action lut */
                return -3;
            }
        }
        else
        {
            /* something other than a context remap in the lut */
            return -4;
        }

        if (i+1 >= count)
        {
            /* no sentinel in the lut */
            return -5;
        }
    }

    /* success */
    action_last.key_remap = handle;
    return count;
#endif
}

int get_custom_action(int context,int timeout,
                      const struct button_mapping* (*get_context_map)(int))
{
    action_cur_t current;
    init_act_cur(&current, context, timeout, get_context_map);

    int action = get_action_worker(&action_last, &current);

    action = do_backlight(&action_last, &current, action);

    return action;
}

intptr_t get_action_data(void)
{
    return action_last.data;
}

int get_action_statuscode(int *button)
{
    int ret = 0;
    if (button)
    {
        *button = action_last.button;
    }

    /* any of the remote's buttons: on the iPod BUTTON_REMOTE is a mask of
       several, which has_flag() would need all of */
    if (action_last.button & BUTTON_REMOTE)
    {
        ret |= ACTION_REMOTE;
    }

    if (action_last.repeated)
    {
        ret |= ACTION_REPEAT;
    }

    return ret;
}

#ifdef HAVE_BACKLIGHT
/* Enable selected actions to leave the backlight off */
void set_selective_backlight_actions(bool selective, unsigned int mask,
                                                              bool filter_fkp)
{
    action_handle_backlight(true, selective);
    if (selective) /* we will handle filter_first_keypress here so turn it off*/
    {
        set_backlight_filter_keypress(false);/* turnoff ffkp in button.c */
        action_last.backlight_mask = mask | SEL_ACTION_ENABLED;
        if (filter_fkp)
        {
            action_last.backlight_mask |= SEL_ACTION_FFKEYPRESS;
        }
    }
    else
    {
        set_backlight_filter_keypress(filter_fkp);
        action_last.backlight_mask = SEL_ACTION_NONE;
    }
}
#endif /* HAVE_BACKLIGHT */

#ifndef HAS_BUTTON_HOLD
bool is_keys_locked(void)
{
    return (action_last.keys_locked);
}

/* Enable selected actions to bypass a locked state */
void set_selective_softlock_actions(bool selective, unsigned int mask)
{
    action_last.keys_locked = false;
#if defined(HAVE_TOUCHPAD) || defined(HAVE_TOUCHSCREEN)
    button_enable_touch(true);
#endif
    if (selective)
    {
        action_last.softlock_mask = mask | SEL_ACTION_ENABLED;
    }
    else
    {
        action_last.softlock_mask = SEL_ACTION_NONE;
    }
}

/* look for an action in the given context, return button which triggers it.
 * (note: pre_button isn't taken into account here) */
static int find_button_for_action(int context, int action)
{
    const struct button_mapping *items;
    int i;

    do
    {
        items = get_context_mapping(context);
        if (items == NULL)
            break;

        for (i = 0; items[i].button_code != BUTTON_NONE; ++i)
        {
            if (items[i].action_code == action)
                return items[i].button_code;
        }

        /* get chained context, if none it will be CONTEXT_STOPSEARCHING */
        context = items[i].action_code;
    } while (context != (int)CONTEXT_STOPSEARCHING);

    return BUTTON_NONE;
}

void action_autosoftlock_init(void)
{
    /* search in WPS and STD contexts for the keylock button combo */
    static const int contexts[2] = { CONTEXT_WPS, CONTEXT_STD };

    for (int i = 0; i < 2; ++i)
    {
        int button = find_button_for_action(contexts[i], ACTION_STD_KEYLOCK);
        if (button != BUTTON_NONE)
        {
            action_last.unlock_combo = button;
            break;
        }
    }

    /* if we have autolock and alwaysautolock, go ahead and arm it */
    if (has_flag(action_last.softlock_mask, SEL_ACTION_AUTOLOCK) &&
        has_flag(action_last.softlock_mask, SEL_ACTION_ALWAYSAUTOLOCK) &&
        (action_last.unlock_combo != BUTTON_NONE))
    {
        action_last.softlock_mask = action_last.softlock_mask | SEL_ACTION_ALOCK_OK;
    }

    return;
}
#endif /* !HAS_BUTTON_HOLD */

/*
*******************************************************************************
* END EXPORTED ACTION FUNCTIONS ***********************************************
*******************************************************************************/
