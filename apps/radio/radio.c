/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2003 Linus Nielsen Feltzing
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
#include <stdbool.h>
#include <stdlib.h>
#include "config.h"
#include "system.h"
#include "settings.h"
#include "status.h"
#include "audio.h"
#include "general.h"
#include "radio.h"
#include "misc.h"
#include "screens.h"
#include "lang.h"
#ifdef IPOD_ACCESSORY_PROTOCOL
#include "iap.h"
#endif
#include "tuner.h"
#include "power.h"
#include "powermgmt.h"
#include "sound.h"
#include "screen_access.h"
#include "splash.h"
#include "action.h"
#include "viewport.h"
#include "skin_engine/skin_engine.h"
#include "statusbar-skinned.h"
#include "playback.h"
#include "presets.h"
#include "transition.h"
#include "wheel_policy.h"
#include "wps.h" /* for wps_state... */
#include "appevents.h"
#include "menu.h"

#if CONFIG_TUNER

static int curr_freq; /* current frequency in Hz */
static enum radio_view radio_view = RADIO_VIEW_DIAL;

static int search_dir = 0;
static int search_steps = 0; /* of the search, to stop it once round the band */
static bool tuned;           /* ever, since the start: then at tuned_tick */
static long tuned_tick;
static int radio_status = FMRADIO_OFF;
static bool in_screen = false;


static void radio_off(void);

enum radio_view radio_get_view(void)
{
    return radio_view;
}

bool radio_is_stereo(void)
{
    return tuner_get(RADIO_STEREO) && !global_settings.fm_force_mono;
}

void radio_set_current_frequency(int freq)
{
    curr_freq = freq;
}

void radio_init(void)
{
    tuner_init();
    radio_off();
#ifdef HAVE_ALBUMART
    radioart_init(false);
#endif
}

int get_radio_status(void)
{
    return radio_status;
}

bool in_radio_screen(void)
{
    return in_screen;
}

/* the band's last frequency on the region's grid: 107.9 in Australia's
   200 kHz from 87.5, below its 108.0 */
static int grid_top(const struct fm_region_data *fmr)
{
    return fmr->freq_min + (fmr->freq_max - fmr->freq_min) / fmr->freq_step
                           * fmr->freq_step;
}

/* Keep freq on the grid for the current region */
int snap_freq_to_grid(int freq)
{
    const struct fm_region_data * const fmr =
        &fm_region_data[global_settings.fm_region];

    /* Range clamp if out of range or just round to nearest */
    if (freq < fmr->freq_min)
        freq = fmr->freq_min;
    else
        freq = (freq - fmr->freq_min + fmr->freq_step/2) /
                fmr->freq_step * fmr->freq_step + fmr->freq_min;

    return MIN(freq, grid_top(fmr));
}

/* the frequency last tuned, as the status keeps it */
static int remembered_frequency(void)
{
    const struct fm_region_data * const fmr =
        &fm_region_data[global_settings.fm_region];
    return snap_freq_to_grid(global_status.last_frequency * fmr->freq_step
                             + fmr->freq_min);
}

/* before the radio's first start too, as the main menu's pane shows it */
int radio_get_current_frequency(void)
{
    if (curr_freq == 0)
        curr_freq = remembered_frequency();
    return curr_freq;
}

/* TODO: Move some more of the control functionality to firmware
         and clean up the mess */

/* secret flag for starting paused - prevents unmute */
#define FMRADIO_START_PAUSED 0x8000
void radio_start(void)
{
    bool start_paused;

    if(radio_status == FMRADIO_PLAYING)
        return;

    start_paused = radio_status & FMRADIO_START_PAUSED;
    /* clear flag before any yielding */
    radio_status &= ~FMRADIO_START_PAUSED;

    /* ensure the frequency is in range otherwise bad things happen --Bilgus */
    curr_freq = remembered_frequency();

    tuner_set(RADIO_SLEEP, 0); /* wake up the tuner */

    if(radio_status == FMRADIO_OFF)
    {
#ifdef HAVE_RADIO_REGION
        tuner_set(RADIO_REGION, global_settings.fm_region);
#endif
        tuner_set(RADIO_FORCE_MONO, global_settings.fm_force_mono);
    }

    tuner_set(RADIO_FREQUENCY, curr_freq);

#ifdef HAVE_RADIO_MUTE_TIMEOUT
    {
        unsigned long mute_timeout = current_tick + HZ;
        if (radio_status != FMRADIO_OFF)
        {
            /* paused */
            mute_timeout += HZ;
        }

        while(!tuner_get(RADIO_STEREO) && !tuner_get(RADIO_TUNED))
        {
            if(TIME_AFTER(current_tick, mute_timeout))
                 break;
            yield();
        }
    }
#endif

    /* keep radio from sounding initially */
    if(!start_paused)
        tuner_set(RADIO_MUTE, 0);

    radio_status = FMRADIO_PLAYING;
} /* radio_start */

void radio_pause(void)
{
    if(radio_status == FMRADIO_PAUSED)
        return;

    if(radio_status == FMRADIO_OFF)
    {
        radio_status |= FMRADIO_START_PAUSED;
        radio_start();
    }

    tuner_set(RADIO_MUTE, 1);

    radio_status = FMRADIO_PAUSED;
} /* radio_pause */

bool radio_play_pause(void)
{
    if (radio_status == FMRADIO_OFF)
        return false;
    /* no search runs away from the radio's screen: it ends as that closes */
    if (radio_status == FMRADIO_PLAYING)
        radio_pause();
    else
        radio_start();
    return true;
}

static void radio_off(void)
{
    tuner_set(RADIO_MUTE, 1);
    tuner_set(RADIO_SLEEP, 1); /* low power mode, if available */
    radio_status = FMRADIO_OFF;
}

void radio_stop(void)
{
    if(radio_status == FMRADIO_OFF)
        return;

    radio_off();
} /* radio_stop */

bool radio_hardware_present(void)
{
    return tuner_get(RADIO_PRESENT);
}

/* The frequency for the next start: written with the status when the disk
   is next in use, or at the power-off, not at once as the radio plays */
static void remember_frequency(void)
{
    const struct fm_region_data * const fmr =
        &fm_region_data[global_settings.fm_region];
    global_status.last_frequency = (curr_freq - fmr->freq_min)
                                   / fmr->freq_step;
    status_save(false);
}

static void note_tuning(void)
{
    tuned = true;
    tuned_tick = current_tick;
}

bool radio_tuned_within(long ticks)
{
    return search_dir != 0
           || (tuned && TIME_BEFORE(current_tick, tuned_tick + ticks));
}

void radio_tune(int freq)
{
    note_tuning();
    curr_freq = freq;
    /* in standby the tuner is off: radio_start() sets what is kept */
    if (radio_status == FMRADIO_PLAYING)
        tuner_set(RADIO_FREQUENCY, curr_freq);
    preset_set_current(preset_find(curr_freq));
    remember_frequency();
}

/* Step to the next or previous frequency */
static int step_freq(int freq, int direction)
{
    const struct fm_region_data * const fmr =
        &fm_region_data[global_settings.fm_region];

    freq += direction*fmr->freq_step;

    /* Wrap first or snapping to grid will not let us on the band extremes */
    if (freq > grid_top(fmr))
        freq = direction > 0 ? fmr->freq_min : grid_top(fmr);
    else if (freq < fmr->freq_min)
        freq = direction < 0 ? grid_top(fmr) : fmr->freq_min;
    else
        freq = snap_freq_to_grid(freq);

    return freq;
}

/* A step up or down the band, round its ends; 0: the frequency put on the
   region's grid again, as after a change of region */
void next_station(int direction)
{
    radio_tune(step_freq(radio_get_current_frequency(), direction));
}

/* Ends an in-progress search */
static void end_search(void)
{
    if (search_dir != 0 && radio_status == FMRADIO_PLAYING)
        tuner_set(RADIO_MUTE, 0);
    search_dir = 0;
}

/* the tuner's search for the next station up or down the band, which only a
   radio that plays can make */
static void start_search(int direction)
{
    if (radio_status != FMRADIO_PLAYING)
        return;
    if (search_dir == 0)
        tuner_set(RADIO_MUTE, 1);
    search_dir = direction;
    search_steps = 0;
}

/* the wheel on the dial: the region's steps, each step of the wheel as far as
   its speed takes it, as in a list; held at the band's ends */
static bool wheel_tune(int direction)
{
    const struct fm_region_data * const fmr =
        &fm_region_data[global_settings.fm_region];
    const unsigned int data = get_action_data();
    int steps = 1;
#ifdef HAVE_WHEEL_ACCELERATION
    if (wheel_data_is_wheel(data))
        steps = MAX(1, wheel_data_rows(data));
#else
    (void)data;
#endif
    int freq = radio_get_current_frequency() + direction * steps * fmr->freq_step;
    freq = snap_freq_to_grid(freq);
    if (freq == curr_freq)
        return false;
    radio_tune(freq);
    return true;
}

/* the volume, as Now Playing's wheel and the remote's buttons set it */
static void volume_by(int direction)
{
    /* the wheel's fine steps (action.c engages them on the station's text,
       as in Now Playing), six at most; a button's two of the hundred */
    int steps = 2;
#ifdef HAVE_WHEEL_ACCELERATION
    const unsigned int data = get_action_data();
    if (wheel_data_is_wheel(data))
        steps = MIN(wheel_event_steps(data), 6);
#endif
    adjust_volume(direction * steps);
    FOR_NB_SCREENS(i)
        skin_volume_changed(FM_SCREEN, i);
}

/* All of the screen again: a splash over it has gone */
static void radio_redraw_whole(void)
{
    FOR_NB_SCREENS(i)
    {
        screens[i].clear_display();
        skin_update(FM_SCREEN, i, SKIN_REFRESH_ALL);
    }
    skin_request_full_update(CUSTOM_STATUSBAR);
}

/* how long "Added to Favorites" stays */
#define FAVORITE_SPLASH_TICKS HZ
/* a held Select's repeats closer than this are the same hold */
#define FAVORITE_HOLD_TICKS (HZ/2)
static long favorite_held_until;

/* whether an action ends a search: the radio's own, as the screen takes them */
static bool stops_search(int action)
{
    switch (action)
    {
        case ACTION_FM_STOP: case ACTION_FM_EXIT: case ACTION_FM_PLAY:
        case ACTION_FM_MODE: case ACTION_FM_MENU:
        case ACTION_STD_PREV: case ACTION_STD_NEXT:
            return true;
        case ACTION_SETTINGS_INC: case ACTION_SETTINGS_INCREPEAT:
        case ACTION_SETTINGS_DEC: case ACTION_SETTINGS_DECREPEAT:
            /* where the wheel tunes */
            return radio_view == RADIO_VIEW_DIAL
                   && !(get_action_statuscode(NULL) & ACTION_REMOTE);
        default:
            return false;
    }
}

/* the station's name and text, summed, to see them change */
static unsigned rds_sum;
static unsigned rds_checksum(void)
{
    unsigned sum = 5381;
#ifdef HAVE_RDS_CAP
    char text[65];
    for (int info = RADIO_RDS_NAME; info <= RADIO_RDS_TEXT; info++)
    {
        text[0] = '\0';
        tuner_get_rds_info(info, text, sizeof text);
        for (const char *p = text; *p; p++)
            sum = sum * 33 + (unsigned char)*p;
    }
#endif
    return sum;
}

/* The radio left playing by Menu, from any screen's next get_action(), on the
   UI thread: the remote taken away turns it off, which lets the iPod sleep
   and takes its glyph and Now Playing's row to it away; and the main menu's
   pane on Radio follows the station's text. Gone with the radio. */
static void radio_outside(unsigned short id, void *data)
{
    (void)id;
    (void)data;
    if (in_screen)
        return;
    if (radio_status == FMRADIO_OFF)
    {
        remove_event(GUI_EVENT_ACTIONUPDATE, radio_outside);
        return;
    }
    if (!radio_hardware_present())
    {
        remove_event(GUI_EVENT_ACTIONUPDATE, radio_outside);
        audio_set_input_source(AUDIO_SRC_PLAYBACK, SRCF_PLAYBACK);
        preset_list_clear();
        skin_request_full_update(CUSTOM_STATUSBAR);
        return;
    }
    if (menu_selected_panel() == MENU_PANEL_RADIO)
    {
        const unsigned sum = rds_checksum();
        if (sum != rds_sum)
        {
            rds_sum = sum;
            skin_request_full_update(CUSTOM_STATUSBAR);
        }
    }
}

void radio_screen(void)
{
    bool done = false;
    int button;
    int update_type = 0;
    bool screen_freeze = false;
    bool keep_playing = false;
    long splash_until = 0; /* the favourite's splash on the screen, till then */
    int button_timeout = current_tick + (2*HZ);

    /* the remote gone on the way here (Now Playing's row, the radio left
       playing): nothing to show, nor memory to take */
    if (!radio_hardware_present())
    {
        if (radio_status != FMRADIO_OFF)
            audio_set_input_source(AUDIO_SRC_PLAYBACK, SRCF_PLAYBACK);
        return;
    }

    /* change status to "in screen" */
    push_current_activity(ACTIVITY_FM);
    in_screen = true;

    /* The music stops before the favourites, the skin and its fonts take
     * their memory: nothing is allocated while it plays. With the radio on,
     * it isn't playing. */
    if(radio_status == FMRADIO_OFF)
        audio_stop();

    if(radio_preset_count() <= 0)
        presets_load();
    /* TODO: Can this be moved somewhere else? */
    get_wps_state()->id3 = NULL;
    get_wps_state()->nid3 = NULL;

    /* the dial first, as on a stock iPod */
    radio_view = RADIO_VIEW_DIAL;

    fms_fix_displays(FMS_ENTER);

    /* turn on radio */
    /* This should be done before touching audio settings */
    while (!pcm_is_initialized())
       sleep(0);

    audio_set_input_source(AUDIO_SRC_FMRADIO,
                           (radio_status == FMRADIO_PAUSED) ?
                               SRCF_FMRADIO_PAUSED : SRCF_FMRADIO_PLAYING);

    preset_set_current(preset_find(radio_get_current_frequency()));

    /* Load/update the skin at last, when fully initialzed, so that it can
     * display the right content from the beginning */
    FOR_NB_SCREENS(i)
        skin_update(FM_SCREEN, i, SKIN_REFRESH_ALL);

    cpu_idle_mode(true);

    while(!done)
    {
        if(search_dir != 0)
        {
            const struct fm_region_data * const fmr =
                &fm_region_data[global_settings.fm_region];
            curr_freq = step_freq(curr_freq, search_dir);
            note_tuning();
            update_type = SKIN_REFRESH_ALL;

            if(tuner_set(RADIO_SCAN_FREQUENCY, curr_freq))
            {
                preset_set_current(preset_find(curr_freq));
                remember_frequency();
                end_search();
            }
            /* round the band without a station: back where it began */
            else if (++search_steps > (fmr->freq_max - fmr->freq_min)
                                      / fmr->freq_step)
            {
                tuner_set(RADIO_FREQUENCY, curr_freq);
                remember_frequency();
                end_search();
            }
            trigger_cpu_boost();
        }

        if (!update_type)
        {
            cancel_cpu_boost();
        }

        button = fms_do_button_loop(update_type>0);

        if (button != ACTION_NONE)
        {
            cpu_idle_mode(false);
            button_timeout = current_tick + (2*HZ);
            /* the radio's own keys stop the search, as the wheel does where
               it tunes; not a remote's release after its held seek, a
               redraw or an event */
            if (search_dir != 0 && stops_search(button))
            {
                end_search();
                tuner_set(RADIO_FREQUENCY, curr_freq);
                remember_frequency();
                update_type = SKIN_REFRESH_ALL;
            }
        }
        switch(button)
        {
            /* held Play: the radio off, and out */
            case ACTION_FM_STOP:
                done = true;
                update_type = SKIN_REFRESH_NON_STATIC;
                break;

            /* Menu: out, the radio playing on */
            case ACTION_FM_EXIT:
                keep_playing = true;
                done = true;
                transition_begin(TRANSITION_BACK);
                break;

            /* ⏮/⏭: the favourites in turn, or the tuner's search without any;
               held, its search */
            case ACTION_STD_PREV:
            case ACTION_STD_NEXT:
            {
                const int dir = button == ACTION_STD_PREV ? -1 : 1;
                if (!preset_next(dir))
                    start_search(dir);
                update_type = SKIN_REFRESH_ALL;
                break;
            }

            case ACTION_STD_PREVREPEAT:
            case ACTION_STD_NEXTREPEAT:
                if (search_dir == 0)
                    start_search(button == ACTION_STD_PREVREPEAT ? -1 : 1);
                update_type = SKIN_REFRESH_ALL;
                break;

            /* the wheel: the dial's tuning, the volume on the station's text;
               a remote's volume buttons always the volume */
            case ACTION_SETTINGS_INC:
            case ACTION_SETTINGS_INCREPEAT:
            case ACTION_SETTINGS_DEC:
            case ACTION_SETTINGS_DECREPEAT:
            {
                const int dir = (button == ACTION_SETTINGS_INC
                                 || button == ACTION_SETTINGS_INCREPEAT) ? 1 : -1;
                if (radio_view == RADIO_VIEW_DIAL
                    && !(get_action_statuscode(NULL) & ACTION_REMOTE))
                {
                    if (wheel_tune(dir))
                        update_type = SKIN_REFRESH_ALL;
                }
                else
                    volume_by(dir);
                break;
            }

            /* Play: standby, the tuner off */
            case ACTION_FM_PLAY:
                if (radio_status == FMRADIO_PLAYING)
                {
                    end_search();
                    radio_pause();
                }
                else
                    radio_start();
                update_type = SKIN_REFRESH_ALL;
                break;

            /* Select: the dial or the station's text */
            case ACTION_FM_MODE:
                radio_view = radio_view == RADIO_VIEW_DIAL ?
                             RADIO_VIEW_RDS : RADIO_VIEW_DIAL;
                update_type = SKIN_REFRESH_ALL;
                break;

            /* held Select: the station in the favourites or out of them,
               once a hold: a remote's Select repeats it while held */
            case ACTION_FM_MENU:
            {
                const bool again = TIME_BEFORE(current_tick, favorite_held_until);
                favorite_held_until = current_tick + FAVORITE_HOLD_TICKS;
                if (again)
                    break;
                const int added = preset_toggle();
                if (added >= 0)
                {
                    FOR_NB_SCREENS(i)
                        skin_update(FM_SCREEN, i, SKIN_REFRESH_ALL);
                    splash(0, added ? ID2P(LANG_FM_ADDED_TO_FAVORITES) :
                                      ID2P(LANG_FM_REMOVED_FROM_FAVORITES));
                    splash_until = current_tick + FAVORITE_SPLASH_TICKS;
                }
                break;
            }

            case SYS_USB_CONNECTED:
                {
                    default_event_handler(SYS_USB_CONNECTED);
                    screen_freeze = true; /* Cosmetic: makes sure the
                                             radio screen doesn't redraw */
                    done = true;
                }
                break;

            case ACTION_NONE:
                update_type = SKIN_REFRESH_NON_STATIC;
                break;
             /* this case is used by the softlock feature
              * it requests a full update here */
            case ACTION_REDRAW:
                skin_request_full_update(FM_SCREEN);
                skin_request_full_update(CUSTOM_STATUSBAR); /* if SBS is used */
                break;

            /* the favourites written before a power-off, or the sleep's
               flush (only in standby: the radio isn't heard); not on a
               battery the firmware writes nothing on */
            case SYS_SLEEP_FLUSH:
            case SYS_POWEROFF:
            case SYS_REBOOT:
                if (battery_level_safe())
                    presets_save();
                default_event_handler(button);
                break;

            default:
                default_event_handler(button);
                break;
        } /*switch(button)*/

        if (!done && !radio_hardware_present())
        {
            /* the remote gone: no radio */
            keep_playing = false;
            done = true;
        }

        if(!screen_freeze && !done)
        {
            if (splash_until && (update_type == (int)SKIN_REFRESH_ALL
                                 || TIME_AFTER(current_tick, splash_until)))
            {
                splash_until = 0;
                radio_redraw_whole();
            }
            else if (update_type)
            {
                FOR_NB_SCREENS(i)
                    skin_update(FM_SCREEN, i, update_type);
                if (update_type == (int)SKIN_REFRESH_ALL)
                    skin_request_full_update(CUSTOM_STATUSBAR);
            }
        }
        update_type = 0;

        if (TIME_AFTER(current_tick, button_timeout))
        {
            cpu_idle_mode(true);
        }
    } /*while(!done)*/

    /* the favourites as they are now, on the way out */
    presets_save();
    if (!tuner_get(RADIO_PRESENT))
        preset_list_clear();

#ifndef SIMULATOR
    sound_settings_apply();
#endif /* SIMULATOR */

    if(keep_playing)
    {
/* Catch FMRADIO_PLAYING status for the sim. */
#ifndef SIMULATOR
        end_search();
#endif /* SIMULATOR */
        rds_sum = rds_checksum();
        add_event(GUI_EVENT_ACTIONUPDATE, radio_outside);
    }
    else
    {
        search_dir = 0;
        audio_set_input_source(AUDIO_SRC_PLAYBACK, SRCF_PLAYBACK);
    }

    cpu_idle_mode(false);
    fms_fix_displays(FMS_EXIT);
    pop_current_activity();
    in_screen = false;
} /* radio_screen */

void toggle_mono_mode(bool mono)
{
    if(radio_status != FMRADIO_OFF)
        tuner_set(RADIO_FORCE_MONO, mono);
}

void set_radio_region(int region)
{
#ifdef HAVE_RADIO_REGION
    if(radio_status != FMRADIO_OFF)
        tuner_set(RADIO_REGION, region);
#else
    (void)region;
#endif
    next_station(0);
}

#endif
