/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 Jerome Kuptz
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

#include "system.h"
#include "file.h"
#include "lcd.h"
#include "font.h"
#include "backlight.h"
#include "action.h"
#include "kernel.h"
#include "filetypes.h"
#include "settings.h"
#include "skin_engine/skin_engine.h"
#include "audio.h"
#include "usb.h"
#include "status.h"
#include "storage.h"
#include "screens.h"
#include "playlist.h"
#include "buffering.h"
#include "icons.h"
#include "lang.h"
#include "bookmark.h"
#include "misc.h"
#include "sound.h"
#include "onplay.h"
#include "abrepeat.h"
#include "playback.h"
#include "splash.h"
#include "cuesheet.h"
#include "chapters.h"
#include "wheel_policy.h"
#include "ata_idle_notify.h"
#include "root_menu.h"
#include "backdrop.h"
#include "quickscreen.h"
#include "shortcuts.h"
#include "pitchscreen.h"
#include "tdspeed.h"
#include "line.h"
#include "appevents.h"
#include "viewport.h"
#include "pcmbuf.h"
#include "option_select.h"
#include "playlist_viewer.h"
#include "wps.h"
#include "transition.h"
#include "statusbar-skinned.h"
#include "skin_engine/wps_internals.h"
#include "open_plugin.h"
#include "lyrics.h"
#include "night_mode.h"
#include "skin_engine/cover_palette.h"
#include "skin_engine/rating_lamp.h"
#ifdef HAVE_TAGCACHE
#include "tagcache.h"
#endif

#ifdef USB_ENABLE_AUDIO
#include "usbstack/usb_audio.h"
#endif

#define FF_REWIND_MAX_PERCENT 3 /* cap ff/rewind step size at max % of file */
                                /* 3% of 30min file == 54s step size */
#define MIN_FF_REWIND_STEP 500

static struct wps_state wps_state;

/* initial setup of wps_data  */
static void wps_state_init(void);
static void track_info_callback(unsigned short id, void *param);

#define WPS_DEFAULTCFG WPS_DIR "/rockbox_default.wps"
#ifdef HAVE_REMOTE_LCD
#define RWPS_DEFAULTCFG WPS_DIR "/rockbox_default.rwps"
#define DEFAULT_WPS(screen) ((screen) == SCREEN_MAIN ? \
                            WPS_DEFAULTCFG:RWPS_DEFAULTCFG)
#else
#define DEFAULT_WPS(screen) (WPS_DEFAULTCFG)
#endif

char* wps_default_skin(enum screen_type screen)
{
    static char *skin_buf[NB_SCREENS] = {
#if LCD_DEPTH > 1
            "%X(d)\n"
#endif
            "%s%?it<%?in<%in. |>%it|%fn>\n"
            "%s%?ia<%ia|%?d(2)<%d(2)|%(root%)>>\n"
            "%s%?id<%id|%?d(1)<%d(1)|%(root%)>> %?iy<%(%iy%)|>\n\n"
            "%al%pc/%pt%ar[%pp:%pe]\n"
            "%fbkBit %?fv<avg|> %?iv<%(id3v%iv%)|%(no id3%)>\n"
            "%pb\n%pm\n",
#ifdef HAVE_REMOTE_LCD
#if LCD_REMOTE_DEPTH > 1
            "%X(d)\n"
#endif
            "%s%?ia<%ia|%?d(2)<%d(2)|%(root%)>>\n"
            "%s%?it<%?in<%in. |>%it|%fn>\n"
            "%al%pc/%pt%ar[%pp:%pe]\n"
            "%fbkBit %?fv<avg|> %?iv<%(id3v%iv%)|%(no id3%)>\n"
            "%pb\n",
#endif
        };
    return skin_buf[screen];
}

static void update_non_static(void)
{
    FOR_NB_SCREENS(i)
        skin_update(WPS, i, SKIN_REFRESH_NON_STATIC);
}

void wps_do_action(enum wps_do_action_type action, bool updatewps)
{
    if (action == WPS_PLAYPAUSE) /* toggle the status */
    {
        struct wps_state *state = get_wps_state();
        /* from the audio's own: a pause made outside Now Playing (headphones
           out, an accessory, Cover Flow) left the flag behind, and the next
           press paused what was paused */
        state->paused = (audio_status() & AUDIO_STATUS_PAUSE) != 0;
        if (state->paused)
            action = WPS_PLAY;

        state->paused = !state->paused;
    }

    if (action == WPS_PLAY) /* unpause_action */
    {
        audio_resume();
    }
    else /* WPS_PAUSE pause_action */
    {
        audio_pause();

        if (global_settings.pause_rewind) {
            unsigned long elapsed = audio_current_track()->elapsed;
            long newpos = elapsed - (global_settings.pause_rewind * 1000);

            audio_pre_ff_rewind();
            audio_ff_rewind(newpos > 0 ? newpos : 0);
        }
        if (action == WPS_PLAYPAUSE)
        {
            settings_save();
    #if !defined(HAVE_SW_POWEROFF)
            call_storage_idle_notifys(true);   /* make sure resume info is saved */
    #endif
        }
    }

    /* Bugfix only do a skin refresh if in one of the below screens */
    enum current_activity act = get_current_activity();

    bool refresh = (act == ACTIVITY_FM ||
                    act == ACTIVITY_WPS ||
                    act == ACTIVITY_RECORDING);

    if (updatewps && refresh)
        update_non_static();
}

#ifdef HAVE_TOUCHSCREEN
static int skintouch_to_wps(void)
{
    int offset = 0;
    struct gui_wps *gwps = skin_get_gwps(WPS, SCREEN_MAIN);

    struct gesture_event gevent;
    if (global_settings.touch_enable_flick_shortcuts &&
        action_gesture_get_event(&gevent))
    {
        switch (gesture_flick_get(&gevent))
        {
        case GESTURE_FLICK_TOP:
            return ACTION_WPS_QUICKSCREEN;
        case GESTURE_FLICK_LEFT:
            return ACTION_WPS_BROWSE;
        case GESTURE_FLICK_RIGHT:
            return ACTION_WPS_VIEW_PLAYLIST;
        case GESTURE_FLICK_BOTTOM:
            return ACTION_WPS_CONTEXT;
        default:
            break;
        }
    }

    int button = skin_get_touchaction(gwps, &offset);
    switch (button)
    {
        case ACTION_STD_PREV:
            return ACTION_WPS_SKIPPREV;
        case ACTION_STD_PREVREPEAT:
            return ACTION_WPS_SEEKBACK;
        case ACTION_STD_NEXT:
            return ACTION_WPS_SKIPNEXT;
        case ACTION_STD_NEXTREPEAT:
            return ACTION_WPS_SEEKFWD;
        case ACTION_STD_MENU:
            return ACTION_WPS_MENU;
        case ACTION_STD_CONTEXT:
            return ACTION_WPS_CONTEXT;
        case ACTION_STD_QUICKSCREEN:
            return ACTION_WPS_QUICKSCREEN;
#ifdef HAVE_HOTKEY
        case ACTION_STD_HOTKEY:
            return ACTION_WPS_HOTKEY;
#endif
    }
    return button;
}
#endif /* HAVE_TOUCHSCREEN */

static void draw_lyrics(void);

static bool ffwd_rew(int button, bool seek_from_end)
{
    unsigned int step = 0;     /* current ff/rewind step */
    unsigned int max_step = 0; /* maximum ff/rewind step */
    int ff_rewind_count = 0;   /* current ff/rewind count (in ticks) */
    int direction = -1;         /* forward=1 or backward=-1 */
    bool exit = false;
    bool usb = false;
    bool ff_rewind = false;
    const long ff_rw_accel = (global_settings.ff_rewind_accel + 3);
    struct wps_state *gstate = get_wps_state();
    struct mp3entry *old_id3 = gstate->id3;

    if (button == ACTION_NONE)
    {
        status_set_ffmode(0);
        return usb;
    }
    while (!exit)
    {
        struct mp3entry *id3 = gstate->id3;
        if (id3 != old_id3)
        {
            ff_rewind = false;
            ff_rewind_count = 0;
            old_id3 = id3;
        }
        if (id3 && seek_from_end)
            id3->elapsed = id3->length;

        switch ( button )
        {
            case ACTION_WPS_SEEKFWD:
                 direction = 1;
                 /* Fallthrough */
            case ACTION_WPS_SEEKBACK:
                if (ff_rewind)
                {
                    if (direction == 1)
                    {
                        /* fast forwarding, calc max step relative to end */
                        max_step = (id3->length -
                                    (id3->elapsed +
                                     ff_rewind_count)) *
                                     FF_REWIND_MAX_PERCENT / 100;
                    }
                    else
                    {
                        /* rewinding, calc max step relative to start */
                        max_step = (id3->elapsed + ff_rewind_count) *
                                   FF_REWIND_MAX_PERCENT / 100;
                    }

                    max_step = MAX(max_step, MIN_FF_REWIND_STEP);

                    if (step > max_step)
                        step = max_step;

                    ff_rewind_count += step * direction;

                    /* smooth seeking by multiplying step by: 1 + (2 ^ -accel) */
                    step += step >> ff_rw_accel;
                }
                else
                {
                    if ((audio_status() & AUDIO_STATUS_PLAY) && id3 && id3->length )
                    {
                        audio_pre_ff_rewind();
                        if (direction > 0)
                            status_set_ffmode(STATUS_FASTFORWARD);
                        else
                            status_set_ffmode(STATUS_FASTBACKWARD);

                        ff_rewind = true;

                        step = 1000 * global_settings.ff_rewind_min_step;
                    }
                    else
                        break;
                }

                if (direction > 0) {
                    if ((id3->elapsed + ff_rewind_count) > id3->length)
                        ff_rewind_count = id3->length - id3->elapsed;
                }
                else {
                    if ((int)(id3->elapsed + ff_rewind_count) < 0)
                        ff_rewind_count = -id3->elapsed;
                }

                /* set the wps state ff_rewind_count so the progess info
                   displays corectly */
                gstate->ff_rewind_count = ff_rewind_count;

                FOR_NB_SCREENS(i)
                {
                    skin_update(WPS, i,
                                SKIN_REFRESH_PLAYER_PROGRESS |
                                SKIN_REFRESH_DYNAMIC);
                }
                /* the lyrics stay, at the place seeked to: the theme's
                   view of a seek drew over them, and nothing drew them
                   again */
                if (gstate->display_mode == WPS_MODE_LYRICS)
                    draw_lyrics();

                break;

            case ACTION_WPS_STOPSEEK:
                id3->elapsed = id3->elapsed + ff_rewind_count;
                audio_ff_rewind(id3->elapsed);
                gstate->ff_rewind_count = 0;
                ff_rewind = false;
                /* the theme's view of a seek is gone with a full update,
                   which draws the lyrics again */
                if (gstate->display_mode == WPS_MODE_LYRICS)
                    skin_request_full_update(WPS);
                status_set_ffmode(0);
                exit = true;
                break;

            default:
                if(default_event_handler(button) == SYS_USB_CONNECTED) {
                    status_set_ffmode(0);
                    usb = true;
                    exit = true;
                }
                break;
        }
        if (!exit)
        {
            button = get_action(CONTEXT_WPS|ALLOW_SOFTLOCK,TIMEOUT_BLOCK);
#ifdef HAVE_TOUCHSCREEN
            if (button == ACTION_TOUCHSCREEN)
                button = skintouch_to_wps();
#endif
            if (button != ACTION_WPS_SEEKFWD
                && button != ACTION_WPS_SEEKBACK
                && button != 0 && !IS_SYSEVENT(button))
                button = ACTION_WPS_STOPSEEK;
        }
    }
    return usb;
}

static void gwps_caption_backlight(struct wps_state *state)
{
#if defined(HAVE_BACKLIGHT) || defined(HAVE_REMOTE_LCD)
    if (state->id3)
    {
#ifdef HAVE_BACKLIGHT
        if (global_settings.caption_backlight)
        {
            /* turn on backlight n seconds before track ends, and turn it off n
               seconds into the new track. n == backlight_timeout, or 5s */
            int n = global_settings.backlight_timeout * 1000;

            if ( n < 1000 )
                n = 5000; /* use 5s if backlight is always on or off */

            if (((state->id3->elapsed < 1000) ||
                 ((state->id3->length - state->id3->elapsed) < (unsigned)n)) &&
                (state->paused == false))
                backlight_on();
        }
#endif
#ifdef HAVE_REMOTE_LCD
        if (global_settings.remote_caption_backlight)
        {
            /* turn on remote backlight n seconds before track ends, and turn it
               off n seconds into the new track. n == remote_backlight_timeout,
               or 5s */
            int n = global_settings.remote_backlight_timeout * 1000;

            if ( n < 1000 )
                n = 5000; /* use 5s if backlight is always on or off */

            if (((state->id3->elapsed < 1000) ||
                 ((state->id3->length - state->id3->elapsed) < (unsigned)n)) &&
                (state->paused == false))
                remote_backlight_on();
        }
#endif
    }
#else
    (void) state;
#endif /* def HAVE_BACKLIGHT || def HAVE_REMOTE_LCD */
}

static void change_dir(int direction)
{
    if (global_settings.prevent_skip)
        return;

    if (direction < 0)
        audio_prev_dir();
    else if (direction > 0)
        audio_next_dir();
    /* prevent the next dir to immediatly start being ffw'd */
    action_wait_for_release();
}

static void prev_track(unsigned long skip_thresh)
{
    struct wps_state *state = get_wps_state();
    if (state->id3->elapsed < skip_thresh)
    {
        audio_prev();
        return;
    }
    else
    {
        if (state->id3->cuesheet)
        {
            curr_cuesheet_skip(state->id3->cuesheet, -1, state->id3->elapsed);
            return;
        }
        /* in the scrubber a song's buttons are the track's, as they were */
        if (state->display_mode != WPS_MODE_SCRUB
            && chapters_skip(state->id3, -1))
            return;

        audio_pre_ff_rewind();
        audio_ff_rewind(0);
    }
}

static void next_track(void)
{
    struct wps_state *state = get_wps_state();
    /* take care of if we're playing a cuesheet */
    if (state->id3->cuesheet)
    {
        if (curr_cuesheet_skip(state->id3->cuesheet, 1, state->id3->elapsed))
        {
            /* if the result was false, then we really want
               to skip to the next track */
            return;
        }
    }
    if (state->display_mode != WPS_MODE_SCRUB
        && chapters_skip(state->id3, 1))
        return;

    audio_next();
}

static void play_hop(int direction)
{
    struct wps_state *state = get_wps_state();
    struct cuesheet *cue = state->id3->cuesheet;
    long step = global_settings.skip_length*1000;
    long elapsed = state->id3->elapsed;
    long remaining = state->id3->length - elapsed;

    /* if cuesheet is active, then we want the current tracks end instead of
     * the total end */
    if (cue && (cue->curr_track_idx+1 < cue->track_count))
    {
        int next = cue->curr_track_idx+1;
        struct cue_track_info *t = &cue->tracks[next];
        remaining = t->offset - elapsed;
    }

    if (step < 0)
    {
        if (direction < 0)
        {
            prev_track(DEFAULT_SKIP_THRESH);
            return;
        }
        else if (remaining < DEFAULT_SKIP_THRESH*2)
        {
            next_track();
            return;
        }
        else
            elapsed += (remaining - DEFAULT_SKIP_THRESH*2);
    }
    else if (!global_settings.prevent_skip &&
           (!step ||
            (direction > 0 && step >= remaining) ||
            (direction < 0 && elapsed < DEFAULT_SKIP_THRESH)))
    {   /* Do normal track skipping */
        if (direction > 0)
            next_track();
        else if (direction < 0)
        {
            if (step > 0 && global_settings.rewind_across_tracks && elapsed < DEFAULT_SKIP_THRESH && playlist_check(-1))
            {
                bool audio_paused = (audio_status() & AUDIO_STATUS_PAUSE)?true:false;
                if (!audio_paused)
                    audio_pause();
                audio_prev();
                audio_ff_rewind(-step);
                if (!audio_paused)
                    audio_resume();
                return;
            }

            prev_track(DEFAULT_SKIP_THRESH);
        }
        return;
    }
    else if (direction == 1 && step >= remaining)
    {
        system_sound_play(SOUND_TRACK_NO_MORE);
        return;
    }
    else if (direction == -1 && elapsed < step)
    {
        elapsed = 0;
    }
    else
    {
        elapsed += step * direction;
    }
    audio_pre_ff_rewind();
    audio_ff_rewind(elapsed);
}

#if defined(HAVE_LCD_ENABLE) || defined(HAVE_LCD_SLEEP)
/*
 * If the user is unable to see the wps, because the display is deactivated,
 * we suppress updates until the wps is activated again (the lcd driver will
 * call this hook to issue an instant update)
 * */
static void wps_lcd_activation_hook(unsigned short id, void *param)
{
    (void)id;
    (void)param;
    skin_request_full_update(WPS);
    /* force timeout in wps main loop, so that the update is instantly */
    button_queue_post(BUTTON_NONE, 0);
}
#endif

/* The scrubber and rating views fall back to the normal view after this
   long without use, as on a stock iPod */
#define WPS_MODE_TIMEOUT (5*HZ)
/* A scrub is applied once the wheel has been still for this long */
#define SCRUB_SEEK_DELAY (HZ/3)

static long mode_last_used;
static long scrub_last_turn;
static bool scrub_pending = false;
#ifdef HAVE_PITCHCONTROL
/* The speed the wheel is on in the speed view, its place among the kind's, or
   -1: set, heard and saved as the view is left by Select, by its timeout or
   with Now Playing, not as the wheel turns, which has the track decoded
   again from where it is at each change. */
static int speed_choice = -1;
static int speed_choice_kind;
/* Music's Pitch in the same view, opened from Now Playing's menu: the value
   the wheel moved it to, -1 until it does, the view showing the setting then.
   Heard once the wheel has been still for PITCH_HEARD_DELAY, as each change
   has the track decoded again from where it is; saved as the view is left.
   pitch_view_asked: the menu's row chosen, the view to open as the menu
   returns to Now Playing (pitch_view_open()); cleared as the menu opens and as
   Now Playing does, so that a return the row didn't lead to doesn't open it */
static int pitch_choice = -1;
static bool pitch_unheard, pitch_unsaved, pitch_view_asked;
static long pitch_last_turn;
#define PITCH_HEARD_DELAY (HZ/3)
#endif
/* the wheel scrubbed in this scrubber view, or changed the rating in this
   rating view */
static bool mode_moved = false;
static bool mode_track_changed = false; /* set from the playback thread */

/* the skin's viewport the lyrics are drawn in, from the WPS code as skins
   can't wrap text */
static struct viewport *lyrics_viewport(void)
{
    struct wps_data *data = skin_get_gwps(WPS, SCREEN_MAIN)->data;
    struct skin_viewport *svp = skin_find_item("lyrics", SKIN_FIND_VP, data);
    return svp ? &svp->vp : NULL;
}

static void draw_lyrics(void)
{
    struct viewport *vp = lyrics_viewport();
    struct wps_state *state = get_wps_state();
    struct mp3entry *id3 = state->id3;
    if (id3) /* synced: where the song is now, or is seeked to */
        lyrics_follow(MAX(0, (long)id3->elapsed + state->ff_rewind_count));
    if (vp)
        lyrics_draw(&screens[SCREEN_MAIN], vp);
}

/* the track's kind, 0 music, 1 podcast, 2 audiobook, as playback plays it
   (audio_track_kind()): so that a podcast it plays at its speed never has
   Pitch's mark, row or view */
static int track_kind(const struct mp3entry *id3)
{
#ifdef HAVE_PITCHCONTROL
    return audio_track_kind(id3);
#elif defined(HAVE_TAGCACHE)
    return id3 ? tagcache_id3_kind(id3) : 0;
#else
    (void)id3;
    return 0;
#endif
}

static void set_display_mode(enum wps_display_mode mode);

#ifdef HAVE_PITCHCONTROL
/* the skin's viewport the speeds are drawn in */
static struct viewport *speed_viewport(void)
{
    struct wps_data *data = skin_get_gwps(WPS, SCREEN_MAIN)->data;
    struct skin_viewport *svp = skin_find_item("speed", SKIN_FIND_VP, data);
    return svp ? &svp->vp : NULL;
}

#define SPEED_ROW_GAP 1 /* between "Speed" and the row */
#define SPEED_BAR_PAD 3 /* of a speed's place left clear either side of the bar */
/* Pitch's places: its value in the middle, two either side, or one where
   their names don't fit; a name's room either side of it on the bar, and
   between two beside it */
#define PITCH_CELLS 5
#define PITCH_NAME_PAD 6
#define PITCH_NAME_GAP 6

/* the Pitch the view shows: the wheel's, or the one set */
static int pitch_shown(void)
{
    return pitch_choice >= 0 ? pitch_choice : music_pitch_percent();
}

/* Pitch's places in the viewport's width, in its font: as many as fit, the
   value's in the middle wide enough for the name of Normal on the bar, those
   beside it for the widest of 200% and that name with room between them */
static void pitch_cells(struct screen *display, int width, int *count,
                        int *middle, int *side)
{
    char value[8];
    int name_w, number_w;
    display->getstringsize(music_pitch_name(100, value, sizeof(value)), &name_w, NULL);
    display->getstringsize(music_pitch_name(MUSIC_PITCH_MAX, value, sizeof(value)),
                           &number_w, NULL);
    const int bar_w = name_w + 2 * (SPEED_BAR_PAD + PITCH_NAME_PAD);
    const int side_w = MAX(name_w, number_w) + PITCH_NAME_GAP;
    for (*count = PITCH_CELLS; ; *count -= 2)
    {
        *middle = MAX(width / *count, bar_w);
        *side = (width - *middle) / (*count - 1);
        if (*side >= side_w || *count == 3)
            return;
    }
}

/* "Speed" over the speeds of the track's kind in a row, the one the wheel is on, or
   the one set, on the selection's bar (the text's colour in the cover's colours); left
   to right in any language. For music "Pitch" over its value and its neighbours, the
   value on the bar in the middle and the row moving under it a step a wheel's step,
   none past either end: of 151 values the eye stays on the one that changes; two
   either side, or one where their names don't fit (pitch_cells()). */
static void draw_speed(void)
{
    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *vp = speed_viewport();
    const int kind = track_kind(get_wps_state()->id3);
    const bool pitch = !kind;
    int count = pitch ? PITCH_CELLS : speech_speed_count(kind);
    if (!vp || !count)
        return;
    struct viewport *last_vp = display->set_viewport_ex(vp,
                                                        VP_FLAG_VP_SET_CLEAN);
    int cell = vp->width / count, middle = cell;
    if (pitch)
        pitch_cells(display, vp->width, &count, &middle, &cell);
    const int chosen = pitch ? count / 2
                     : speed_choice >= 0 && speed_choice_kind == kind ?
                       speed_choice : *speech_speed_setting(kind);
    const int pitch_middle = pitch ? pitch_shown() : 0;
    const unsigned fg = display->get_foreground();
    const int text_h = font_get(vp->font)->height;
    const int row_y = text_h + SPEED_ROW_GAP, row_h = vp->height - row_y;
    const int left = (vp->width - cell * (count - 1) - middle) / 2;
    const char *name = str(pitch ? LANG_MUSIC_PITCH : LANG_SPEED);
    char value[8];
    unsigned ground = vp->bg_pattern;
    bool tinted = false;
    int w;

    /* a plain background: the backdrop has the empty progress bar here */
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    const struct cover_palette *palette = cover_palette_get();
    tinted = palette && palette->whole_screen;
    if (tinted)
        ground = palette->background;
    if (!cover_palette_clear(display, vp))
#endif
    {
        display->set_foreground(ground);
        display->fillrect(0, 0, vp->width, vp->height);
    }
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_FG);
    display->getstringsize(name, &w, NULL);
    display->putsxy((vp->width - w) / 2, 0, name);
    for (int i = 0; i < count; i++)
    {
        /* the chosen one's place as wide as middle */
        const int x = left + i * cell + (i > chosen ? middle - cell : 0);
        const int cell_w = i == chosen ? middle : cell;
        const int percent = pitch_middle + i - chosen;
        if (pitch && (percent < MUSIC_PITCH_MIN || percent > MUSIC_PITCH_MAX))
            continue;
        unsigned ink = fg;
        if (i == chosen && tinted)
        {
            display->fillrect(x + SPEED_BAR_PAD, row_y,
                              cell_w - 2 * SPEED_BAR_PAD, row_h);
            ink = ground;
        }
        else if (i == chosen)
            ink = line_selection_bar(display, x + SPEED_BAR_PAD, row_y,
                                     cell_w - 2 * SPEED_BAR_PAD, row_h);
        name = pitch ? music_pitch_name(percent, value, sizeof(value))
                     : speech_speed_name(speech_speed_percent(kind, i), true);
        display->getstringsize(name, &w, NULL);
        display->set_foreground(ink);
        display->set_drawmode(DRMODE_FG);
        const int text_x = x + (cell_w - w) / 2;
        display->putsxy(VP_IS_RTL(vp) ? vp->width - w - text_x : text_x,
                        row_y + (row_h - text_h) / 2, name);
    }
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
    display->update_viewport();
    display->set_viewport_ex(last_vp, VP_FLAG_VP_SET_CLEAN);
}

/* the Pitch the wheel is on, heard if it's another */
static void pitch_hear(void)
{
    pitch_unheard = false;
    if (pitch_choice < 0 || pitch_choice == global_settings.music_pitch)
        return;
    global_settings.music_pitch = pitch_choice;
    pitch_unsaved = true;
    audio_rate_changed(0);
}

/* the speed the wheel chose: set, heard and saved, if it's another; the
   Pitch heard, if it isn't yet, and saved */
static void speed_apply(void)
{
    if (pitch_unheard)
        pitch_hear();
    pitch_choice = -1;
    if (pitch_unsaved)
    {
        pitch_unsaved = false;
        settings_save();
    }
    const int choice = speed_choice;
    int *speed = choice >= 0 ? speech_speed_setting(speed_choice_kind) : NULL;
    speed_choice = -1;
    if (!speed || *speed == choice)
        return;
    *speed = choice;
    audio_rate_changed(speed_choice_kind);
    settings_save();
}

void wps_pitch_view_ask(void)
{
    pitch_view_asked = true;
}

bool wps_pitch_view_available(void)
{
    return !track_kind(get_wps_state()->id3) && speed_viewport();
}

/* Pitch's view, asked for by Now Playing's menu as it closed */
static void pitch_view_open(void)
{
    if (!pitch_view_asked)
        return;
    pitch_view_asked = false;
    if (!wps_pitch_view_available())
        return;
    set_display_mode(WPS_MODE_SPEED);
}
#endif /* HAVE_PITCHCONTROL */

/* Whatever drew the skin afresh: the WPS's full updates, and those the skin
   made itself, as when the cover's colours changed at a pause's update. Drawn
   after the full updates the WPS saw alone, the lyrics were gone after the
   others, the backdrop's empty bar in their place until the wheel turned. */
void wps_view_redraw(void)
{
    if (get_wps_state()->display_mode == WPS_MODE_LYRICS)
        draw_lyrics();
#ifdef HAVE_PITCHCONTROL
    else if (get_wps_state()->display_mode == WPS_MODE_SPEED)
        draw_speed();
#endif
}

static bool display_mode_available(enum wps_display_mode mode)
{
    struct mp3entry *id3 = get_wps_state()->id3;
    switch (mode)
    {
        case WPS_MODE_SCRUB:
            return id3 && id3->length;
        case WPS_MODE_RATING:
#ifdef HAVE_TAGCACHE
            /* an episode has no stars */
            return id3 && id3->tagcache_idx && global_settings.runtimedb
                   && track_kind(id3) != 1;
#else
            return false;
#endif
        case WPS_MODE_ALBUMART:
#ifdef HAVE_ALBUMART
        {
            /* needs a skin with a second, full screen album art */
            struct wps_data *data = skin_get_gwps(WPS, SCREEN_MAIN)->data;
            return data->playback_aa_slot2 >= 0
                && skin_art_available(playback_current_aa_hid(data->playback_aa_slot2));
        }
#else
            return false;
#endif
        case WPS_MODE_LYRICS:
        {
            /* (re)loads them for the current track */
            struct viewport *vp = lyrics_viewport();
            return vp && lyrics_load(id3, vp);
        }
        case WPS_MODE_SPEED:
#ifdef HAVE_PITCHCONTROL
            /* a podcast's or an audiobook's, in a skin with a place for it */
            return track_kind(id3) && dsp_timestretch_available()
                   && speed_viewport();
#else
            return false;
#endif
        default:
            return true;
    }
}

static void scrub_apply(void)
{
    struct wps_state *state = get_wps_state();
    if (!scrub_pending)
        return;
    scrub_pending = false;
    /* a scrub of the track before goes nowhere: back from near its end, it
       took the new one below 0 and skipped it */
    if (state->id3 && state->ff_rewind_count && !mode_track_changed)
    {
        long pos = MAX((long)state->id3->elapsed + state->ff_rewind_count, 0);
        audio_pre_ff_rewind();
        audio_ff_rewind(pos);
        /* the target, held as the position until the seek is taken up
           (audio_pcmbuf_position_callback()): set before the post, the
           sound's position could replace it in between */
        state->id3->elapsed = pos;
    }
    state->ff_rewind_count = 0;
}

static void set_display_mode(enum wps_display_mode mode)
{
    scrub_apply();
#ifdef HAVE_PITCHCONTROL
    speed_apply();
#endif
    mode_moved = false;
    get_wps_state()->display_mode = mode;
    mode_last_used = current_tick;
    skin_request_full_update(WPS);
}

/* in the stock iPod's order: the scrubber, the rating, the large cover, the
   lyrics; a podcast's or an audiobook's speeds after the scrubber */
static void next_display_mode(void)
{
    static const enum wps_display_mode order[WPS_MODE_COUNT] = {
        WPS_MODE_VOLUME, WPS_MODE_SCRUB, WPS_MODE_SPEED, WPS_MODE_RATING,
        WPS_MODE_ALBUMART, WPS_MODE_LYRICS,
    };
    int i = 0;
    while (order[i] != get_wps_state()->display_mode)
        i++;
    do
        i = (i + 1) % WPS_MODE_COUNT;
    while (!display_mode_available(order[i]));
    set_display_mode(order[i]);
}

/* After a track change, before the wheel or a tick uses the views */
static void follow_track_change(void)
{
    struct wps_state *state = get_wps_state();
    if (!mode_track_changed)
        return;
    /* the scrubber, rating and speed views were for the old track, as was a
       pending scrub; the album art and lyrics views stay, the skin shows
       the normal view for a track without them */
    mode_track_changed = false;
    scrub_pending = false;
    state->ff_rewind_count = 0;
#ifdef HAVE_PITCHCONTROL
    /* a speed chosen and not yet set goes with a track of another kind; one of
       the same kind has it as the view closes */
    if (track_kind(state->id3) != speed_choice_kind)
        speed_choice = -1;
#endif
    if (state->display_mode == WPS_MODE_SCRUB
        || state->display_mode == WPS_MODE_RATING
        || state->display_mode == WPS_MODE_SPEED)
        set_display_mode(WPS_MODE_VOLUME);
    else if (state->display_mode == WPS_MODE_LYRICS)
        set_display_mode(display_mode_available(WPS_MODE_LYRICS) ?
                         WPS_MODE_LYRICS : WPS_MODE_VOLUME);
}

/* The wheel in the scrubber, lyrics, rating and speed views */
bool wps_wheel_is_volume(void)
{
    const int mode = get_wps_state()->display_mode;
    return mode != WPS_MODE_SCRUB && mode != WPS_MODE_LYRICS
        && mode != WPS_MODE_RATING && mode != WPS_MODE_SPEED;
}

/* The wheel's steps of the press, those the UI was too busy to take included:
   a volume's and a scrub's step each, without its acceleration */
static int wheel_steps(void)
{
#ifdef HAVE_WHEEL_ACCELERATION
    return wheel_event_steps(get_action_data());
#else
    return 1;
#endif
}

/* a podcast's or an audiobook's steps: the wheel's in the scrubber, the
   buttons' there, and the buttons' in a book that is one file */
#define SPEECH_WHEEL_MS   5000
#define SPEECH_BACK_MS    15000
#define SPEECH_FORWARD_MS 30000
#define BOOK_HOP_MS       30000

/* Previous or Next in a podcast or an audiobook: -15 s / +30 s in the scrubber;
   in a book that is its playlist's only track a chapter, or 30 s either way
   where it has none to go to. False where it skips. */
static bool speech_hop(int direction)
{
    struct wps_state *state = get_wps_state();
    follow_track_change();
    struct mp3entry *id3 = state->id3;
    const int kind = track_kind(id3);
    long ms;
    if (!kind || !id3->length)
        return false;
    if (state->display_mode == WPS_MODE_SCRUB)
        ms = direction < 0 ? -SPEECH_BACK_MS : SPEECH_FORWARD_MS;
    else if (kind == 2 && playlist_amount() == 1)
    {
        if (chapters_skip(id3, direction))
            return true;
        ms = direction * BOOK_HOP_MS;
    }
    else
        return false;
    long pos = (long)id3->elapsed + state->ff_rewind_count + ms;
    pos = MAX(0, MIN(pos, (long)id3->length - 1000));
    state->ff_rewind_count = pos - (long)id3->elapsed;
    scrub_pending = state->ff_rewind_count != 0;
    scrub_apply();
    if (state->display_mode == WPS_MODE_SCRUB)
    {
        mode_moved = true;
        mode_last_used = current_tick;
    }
    FOR_NB_SCREENS(i)
        skin_update(WPS, i, SKIN_REFRESH_PLAYER_PROGRESS | SKIN_REFRESH_DYNAMIC);
    return true;
}

static void display_mode_turn(int direction)
{
    struct wps_state *state = get_wps_state();
    /* a turn right after a track change rated or scrubbed the new one */
    follow_track_change();
    struct mp3entry *id3 = state->id3;
    mode_last_used = current_tick;

    if (state->display_mode == WPS_MODE_LYRICS)
    {
        int ticks = 1;
#ifdef HAVE_WHEEL_ACCELERATION
        ticks = MAX(1, wheel_data_rows(get_action_data()));
#endif
        if (lyrics_scroll(direction * ticks))
            draw_lyrics();
        return;
    }
    else if (state->display_mode == WPS_MODE_SCRUB)
    {
        /* a hundredth of the track a wheel step, a few turns for all of it;
           no acceleration, which made a spot hard to aim at. Five seconds
           in a podcast or an audiobook, where a hundredth is half a minute */
        long step = track_kind(id3) ? SPEECH_WHEEL_MS
                                    : MAX(id3->length / 100, 1000);
        long pos = id3->elapsed + state->ff_rewind_count
                   + direction * step * wheel_steps();
        pos = MAX(0, MIN(pos, (long)id3->length - 1000));
        state->ff_rewind_count = pos - id3->elapsed;
        scrub_pending = true;
        mode_moved = true;
        scrub_last_turn = current_tick;
    }
#ifdef HAVE_PITCHCONTROL
    else if (state->display_mode == WPS_MODE_SPEED && !track_kind(id3))
    {
        /* Pitch by 1 % a step, by the wheel's stages as a list's rows go:
           heard once the wheel rests */
        int rows = 1;
#ifdef HAVE_WHEEL_ACCELERATION
        rows = MAX(1, wheel_data_rows(get_action_data()));
#endif
        const int from = pitch_shown();
        const int value = MAX(MUSIC_PITCH_MIN, MIN(from + direction * rows,
                                                   MUSIC_PITCH_MAX));
        mode_moved = true;
        if (value != from)
        {
            pitch_choice = value;
            pitch_unheard = true;
            pitch_last_turn = current_tick;
            draw_speed();
        }
    }
    else if (state->display_mode == WPS_MODE_SPEED)
    {
        /* a speed a wheel step: chosen, and set as the view is left */
        const int kind = track_kind(id3);
        const int *speed = speech_speed_setting(kind);
        if (!speed)
            return;
        const int from = speed_choice >= 0 && speed_choice_kind == kind ?
                         speed_choice : *speed;
        const int value = MAX(0, MIN(from + direction * wheel_steps(),
                                     speech_speed_count(kind) - 1));
        mode_moved = true;
        if (value != from)
        {
            speed_choice = value;
            speed_choice_kind = kind;
            draw_speed();
        }
    }
#endif
#ifdef HAVE_TAGCACHE
    else if (state->display_mode == WPS_MODE_RATING)
    {
        /* on the 0..10 database scale, from what it has there, as its own
           may be of when it was buffered: by half stars with Half Stars on;
           else by whole ones, a half (from the Mac) going to the star above
           or below it */
        const int rating = tagcache_track_rating(id3);
        int next = global_settings.half_stars ? rating + direction
                   : direction > 0 ? (rating / 2 + 1) * 2
                   : ((rating + 1) / 2 - 1) * 2;
        next = MAX(0, MIN(next, 10));
        id3->rating = next;
        /* not again at none or five: each change has the smart playlists by
           ratings worked out again */
        if (next != rating)
        {
            mode_moved = true;
            tagcache_update_numeric(id3->tagcache_idx - 1, tag_rating,
                                    id3->rating);
        }
    }
#endif

    FOR_NB_SCREENS(i)
        skin_update(WPS, i, SKIN_REFRESH_PLAYER_PROGRESS | SKIN_REFRESH_DYNAMIC);
}

#ifdef HAVE_ALBUMART
/* A cover can turn up after its track by ways that send no event, like a
   second try once the buffer had room, and the skin draws it only on a full
   update: redraw when the current track's cover handles change */
static void check_album_art(void)
{
    static int drawn[2] = { -1, -1 };
    if (skin_art_kept_expired())
        skin_request_full_update(WPS);
    struct wps_data *data = skin_get_gwps(WPS, SCREEN_MAIN)->data;
    int slots[2] = { data->playback_aa_slot, data->playback_aa_slot2 };
    for (int i = 0; i < 2; i++)
    {
        int hid = slots[i] >= 0 ? playback_current_aa_hid(slots[i]) : -1;
        if (hid != drawn[i])
        {
            drawn[i] = hid;
            skin_request_full_update(WPS);
        }
    }
}
#endif

/* Called on every WPS loop timeout */
static void display_mode_tick(void)
{
    struct wps_state *state = get_wps_state();
#ifdef HAVE_ALBUMART
    check_album_art();
#endif
    follow_track_change();
    if (state->display_mode == WPS_MODE_LYRICS && state->id3
        && lyrics_follow(state->id3->elapsed))
    {
#ifdef HAVE_BACKLIGHT
        /* synced lyrics move on by themselves, with no touch of the wheel
           to keep the screen lit while they are followed */
#ifdef HAS_BUTTON_HOLD
        if (!button_hold())
#endif
            backlight_on();
#endif
        draw_lyrics();
    }
    if (scrub_pending && TIME_AFTER(current_tick, scrub_last_turn + SCRUB_SEEK_DELAY))
        scrub_apply();
#ifdef HAVE_PITCHCONTROL
    if (pitch_unheard && TIME_AFTER(current_tick, pitch_last_turn + PITCH_HEARD_DELAY))
        pitch_hear();
#endif
    if ((state->display_mode == WPS_MODE_SCRUB
         || state->display_mode == WPS_MODE_RATING
         || state->display_mode == WPS_MODE_SPEED)
        && TIME_AFTER(current_tick, mode_last_used + WPS_MODE_TIMEOUT))
        set_display_mode(WPS_MODE_VOLUME);
}

/* drawn: the theme given back drawn now; else only once something next draws
   it, for Cover Flow, which keeps Now Playing on the screen until its first
   frame, drawn on a screen it cleared (viewportmanager_theme_undo_unshown()) */
static void gwps_leave_wps_as(bool theme_enabled, bool drawn)
{
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    /* a theme's tone is its user's again before another screen is drawn */
    cover_palette_leave();
#endif
    scrub_apply();
#ifdef HAVE_PITCHCONTROL
    speed_apply();
#endif
    FOR_NB_SCREENS(i)
    {
        struct gui_wps *gwps = skin_get_gwps(WPS, i);
        gwps->display->scroll_stop();
        if (theme_enabled && !drawn)
            viewportmanager_theme_undo_unshown(i);
        else if (theme_enabled)
        {
#ifdef HAVE_BACKDROP_IMAGE
            skin_backdrop_show(sb_get_backdrop(i));

            /* The following is supposed to erase any traces of %VB
               viewports drawn by the WPS. May need further thought... */
            struct wps_data *sbs = skin_get_gwps(CUSTOM_STATUSBAR, i)->data;
            if (gwps->data->use_extra_framebuffer && sbs->use_extra_framebuffer)
                skin_update(CUSTOM_STATUSBAR, i, SKIN_REFRESH_ALL);
#endif
            viewportmanager_theme_undo(i, skin_has_sbs(gwps));
        }
    }

#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    /* The lists' status bar has the same icons in the same places, and doesn't draw
       them again, but these have the colours of the cover */
    const struct cover_palette *palette = cover_palette_get();
    if (theme_enabled && palette && palette->whole_screen)
        skin_request_full_update(CUSTOM_STATUSBAR);
#endif

#if defined(HAVE_LCD_ENABLE) || defined(HAVE_LCD_SLEEP)
    /* Play safe and unregister the hook */
    remove_event(LCD_EVENT_ACTIVATION, wps_lcd_activation_hook);
#endif
    /* unhandle statusbar update delay */
    sb_skin_set_update_delay(DEFAULT_UPDATE_DELAY);
#ifdef HAVE_TOUCHSCREEN
    touchscreen_set_mode(global_settings.touch_mode);
#endif
}

static void gwps_leave_wps(bool theme_enabled)
{
    gwps_leave_wps_as(theme_enabled, true);
}

static void restore_theme(void)
{
    FOR_NB_SCREENS(i)
    {
        struct gui_wps *gwps = skin_get_gwps(WPS, i);
        struct screen *display = gwps->display;
        display->scroll_stop();
        viewportmanager_theme_enable(i, skin_has_sbs(gwps), NULL);
    }
}

/*
 * display the wps on entering or restoring */
static void gwps_enter_wps(bool theme_enabled)
{
    struct gui_wps *gwps;
    struct screen *display;
    if (theme_enabled)
        restore_theme();
    FOR_NB_SCREENS(i)
    {
        gwps = skin_get_gwps(WPS, i);
        display = gwps->display;
        display->scroll_stop();
        sb_set_title_text(NULL, Icon_NOICON, i);
        /* Update the values in the first (default) viewport - in case the user
           has modified the statusbar or colour settings */
#if LCD_DEPTH > 1
        if (display->depth > 1)
        {
            struct skin_viewport *svp = skin_find_item(VP_DEFAULT_LABEL_STRING,
                                                       SKIN_FIND_VP, gwps->data);
            if (svp)
            {
                struct viewport *vp = &svp->vp;
                vp->fg_pattern = display->get_foreground();
                vp->bg_pattern = display->get_background();
            }
        }
#endif
        /* make the backdrop actually take effect */
#ifdef HAVE_BACKDROP_IMAGE
        skin_backdrop_show(gwps->data->backdrop_id);
#endif
        display->clear_display();
        skin_update(WPS, i, SKIN_REFRESH_ALL);
    }
#ifdef HAVE_TOUCHSCREEN
    gwps = skin_get_gwps(WPS, SCREEN_MAIN);
    skin_disarm_touchregions(gwps);
    if (gwps->data->touchregions < 0)
        touchscreen_set_mode(TOUCHSCREEN_BUTTON);
#endif
     /* Screen was cleared, so redraw SBS if enabled, and update screen */
    send_event(GUI_EVENT_ACTIONUPDATE, (void*)1);
}

static long do_wps_exit(long action, bool bookmark)
{
    audio_pause();
    update_non_static();
    if (bookmark)
        bookmark_autobookmark(true);
    audio_stop();

    ab_reset_markers();

    gwps_leave_wps(true);
#ifdef HAVE_RECORDING
    if (action == ACTION_WPS_REC)
        return GO_TO_RECSCREEN;
#else
    (void)action;
#endif
    if (global_settings.browse_current)
        return GO_TO_PREVIOUS_BROWSER;
    return GO_TO_PREVIOUS;
}

static long do_party_mode(long action)
{
    if (global_settings.party_mode)
    {
        switch (action)
        {
#ifdef ACTION_WPSAB_SINGLE
            case ACTION_WPSAB_SINGLE:
                if (!ab_repeat_mode_enabled())
                    break;
                /* Note: currently all targets use ACTION_WPS_BROWSE
                 * if mapped to any of below actions this will cause problems */
#endif
            case ACTION_WPS_PLAY:
            case ACTION_WPS_SEEKFWD:
            case ACTION_WPS_SEEKBACK:
            case ACTION_WPS_SKIPPREV:
            case ACTION_WPS_SKIPNEXT:
            case ACTION_WPS_ABSETB_NEXTDIR:
            case ACTION_WPS_ABSETA_PREVDIR:
            case ACTION_WPS_STOP:
                return ACTION_NONE;
                break;
            default:
                break;
        }
    }
    return action;
}

static inline int action_wpsab_single(long button)
{
/* The iPods/X5/M5 use a single button for the A-B mode markers,
   defined as ACTION_WPSAB_SINGLE in their config files. */
#ifdef ACTION_WPSAB_SINGLE
        static int wps_ab_state = 0;
        if (button == ACTION_WPSAB_SINGLE && ab_repeat_mode_enabled())
        {
            switch (wps_ab_state)
            {
                case 0: /* set the A spot */
                    button = ACTION_WPS_ABSETA_PREVDIR;
                    break;
                case 1: /* set the B spot */
                    button = ACTION_WPS_ABSETB_NEXTDIR;
                    break;
                case 2:
                    button = ACTION_WPS_ABRESET;
                    break;
            }
            wps_ab_state = (wps_ab_state+1) % 3;
        }
#endif /* def ACTION_WPSAB_SINGLE */
    return button;
}

/* The WPS can be left in two ways:
 *      a)  call a function, which draws over the wps. In this case, the wps
 *          will be still active (i.e. the below function didn't return)
 *      b)  return with a value evaluated by root_menu.c, in this case the wps
 *          is really left, and root_menu will handle the next screen
 *
 * In either way, call gwps_leave_wps(true), in order to restore the correct
 * "main screen" backdrops and statusbars
 */
long gui_wps_show(void)
{
/* NOTE: if USBAudio ever gets its own DSP channel, this block can go away! */
#if defined(USB_ENABLE_AUDIO) || defined(HAVE_HOST_USB_AUDIO)
    if (usb_audio_get_active())
    {
        splash(HZ*2, ID2P(LANG_USB_DAC_ACTIVE));
    }
#endif
    long button = 0;
    bool restore = true;
    bool exit = false;
    bool bookmark = false;
    bool update = false;
    /* Now Playing's own updates come every HZ/5 as before; between them it
       is woken for the steps of Dieter's flickering half lamp, drawn alone */
    long update_due = current_tick;
    bool lamp_wake = false;
    bool theme_enabled = true;
    long last_left = 0, last_right = 0;
    struct wps_state *state = get_wps_state();

    ab_reset_markers();
    night_mode_theme_changed(); /* one made elsewhere, as it's set up now anyway */

    wps_state_init();
    state->display_mode = WPS_MODE_VOLUME;
#ifdef HAVE_PITCHCONTROL
    pitch_view_asked = false;
#endif
    while ( 1 )
    {
        bool hotkey = false;
        bool audio_paused = (audio_status() & AUDIO_STATUS_PAUSE)?true:false;
        /* did someone else (i.e power thread) change audio pause mode? */
        if (state->paused != audio_paused) {
            state->paused = audio_paused;

            /* if another thread paused audio, we are probably in car mode,
               about to shut down. lets save the settings. */
            if (state->paused) {
                settings_save();
#if !defined(HAVE_SW_POWEROFF)
                call_storage_idle_notifys(true);
#endif
            }
        }

        if (restore)
        {
            restore = false;
#if defined(HAVE_LCD_ENABLE) || defined(HAVE_LCD_SLEEP)
            add_event(LCD_EVENT_ACTIVATION, wps_lcd_activation_hook);
#endif
        /* we remove the update delay since it's not very usable in the wps,
         * e.g. during volume changing or ffwd/rewind */
            sb_skin_set_update_delay(0);
            skin_request_full_update(WPS);
            update = true;
            gwps_enter_wps(theme_enabled);
            /* shown: the music's buffer fills ahead again, held from a song
               chosen in Cover Flow (buf_hold_fill()) */
            buf_hold_fill(0);
            theme_enabled = true;
        }
        else
        {
            gwps_caption_backlight(state);

            FOR_NB_SCREENS(i)
            {
#if defined(HAVE_LCD_ENABLE) || defined(HAVE_LCD_SLEEP)
                /* currently, all remotes are readable without backlight
                 * so still update those */
                if (lcd_active() || (i != SCREEN_MAIN))
#endif
                {
                    bool full_update = skin_do_full_update(WPS, i);
                    /* a step of Dieter's half lamp due with this update: it
                       alone first, so that this one finds it on the screen */
                    if (update && !full_update && i == SCREEN_MAIN
                        && rating_lamp_due(state->id3))
                        skin_update_lamp(WPS, SCREEN_MAIN);
                    if (update || full_update)
                    {
                        /* the lyrics or the speeds, cleared by a full one,
                           the skin draws again with wps_view_redraw() */
                        skin_update(WPS, i, full_update ?
                                     SKIN_REFRESH_ALL : SKIN_REFRESH_NON_STATIC);
                    }
                }
            }
            update = false;
        }

        if (exit)
        {
            return do_wps_exit(button, bookmark);
        }

        if (button && !IS_SYSEVENT(button) )
            storage_spin();

        if (!lamp_wake)
            update_due = current_tick + HZ/5;
        const int normal_wait = MAX(1, update_due - current_tick);
        const int timeout = rating_lamp_wait(state->id3, normal_wait);
        button = skin_wait_for_action(WPS, CONTEXT_WPS|ALLOW_SOFTLOCK, timeout);
        /* woken for the lamp: a wait it shortened, run out at its step;
           not a BUTTON_NONE posted for a full update (the screen woken, a
           track's cover), which takes the update below */
        lamp_wake = button == ACTION_NONE && timeout < normal_wait
                    && TIME_BEFORE(current_tick, update_due)
                    && rating_lamp_due(state->id3);

        /* Exit if audio has stopped playing. This happens e.g. at end of
           playlist or if using the sleep timer. */
        if (!(audio_status() & AUDIO_STATUS_PLAY))
            exit = true;
#ifdef HAVE_TOUCHSCREEN
        if (button == ACTION_TOUCHSCREEN)
            button = skintouch_to_wps();
#endif
        button = do_party_mode(button); /* block select actions in party mode */

        button = action_wpsab_single(button); /* iPods/X5/M5 */

        switch(button)
        {
#ifdef HAVE_HOTKEY
            case ACTION_WPS_HOTKEY:
            {
                hotkey = true;
                int act = HK_CTX_GET(0, global_settings.context_wps);
                if (act == HOTKEY_OFF)
                    break;
                if (get_hotkey(act)->flags & HOTKEY_FLAG_NOSBS)
                {
                    /* leave WPS without re-enabling theme */
                    theme_enabled = false;
                    gwps_leave_wps(theme_enabled);
                    onplay(state->id3->path,
                           FILE_ATTR_AUDIO, CONTEXT_WPS, hotkey, ONPLAY_NO_CUSTOMACTION);
                    /* a screen asked for there, which the root loop opens
                       over Now Playing as it is left. None of these hotkeys
                       asks for one now: Cover Flow's goes the menu's way
                       below (ACTION_WPS_CONTEXT) */
                    if (root_menu_leave_asked())
                    {
                        gwps_leave_wps(true);
                        return GO_TO_PREVIOUS;
                    }
                    if (!audio_status())
                    {
                        /* re-enable theme since we're returning to SBS */
                        gwps_leave_wps(true);
                        return GO_TO_ROOT;
                    }
                    restore = true;
                    break;
                }
            }
            /* fall through */
#endif /* def HAVE_HOTKEY */
            case ACTION_WPS_CONTEXT:
            {
                /* nothing in it, by Settings > Now Playing Menu: nothing
                   to leave Now Playing for, nor to draw again */
                if (!hotkey && onplay_wps_menu_empty())
                    break;
                /* Now Playing as it is, before leaving it draws the menus'
                   screen: the menu slides over it. For Cover Flow by its
                   hotkey, which opens over it as it is, nothing drawn */
                if (!hotkey)
                    transition_begin(TRANSITION_FORWARD);
#ifdef HAVE_PITCHCONTROL
                pitch_view_asked = false;
#endif
                gwps_leave_wps_as(true, !(hotkey
                    && HK_CTX_GET(0, global_settings.context_wps) == HOTKEY_COVER_FLOW));
                int retval = onplay(state->id3->path,
                       FILE_ATTR_AUDIO, CONTEXT_WPS, hotkey, ONPLAY_NO_CUSTOMACTION);
                /* a screen the menu asked for, which the root loop opens over
                   Now Playing as it is left (root_menu_leave_asked()) */
                if (root_menu_leave_asked())
                    return GO_TO_PREVIOUS;
                /* the theme given back undrawn for Cover Flow, which didn't
                   come after all */
                viewportmanager_theme_draw_unshown();
                /* if music is stopped in the context menu we want to exit the wps */
                if (retval == ONPLAY_MAINMENU
                    || !audio_status())
                    return GO_TO_ROOT;
                else if (retval == ONPLAY_REVEAL_FILE)
                    return GO_TO_FILEBROWSER;
                else if (retval == ONPLAY_PLAYLIST)
                    return GO_TO_PLAYLIST_VIEWER;
                else if (retval == ONPLAY_PLUGIN)
                {
                    restore_theme();
                    theme_enabled = false;
                    open_plugin_run(ID2P(LANG_ONPLAY_MENU_TITLE));
                }

                night_mode_theme_changed(); /* set up again anyway */
#ifdef HAVE_PITCHCONTROL
                pitch_view_open();
#endif
                restore = true;
            }
            break;

            /* back to wherever the WPS was entered from, as Menu does
               on a stock iPod */
            case ACTION_WPS_BROWSE:
                /* to Cover Flow, which opens over Now Playing as it is:
                   neither a slide nor the screen under it drawn */
                if (root_menu_back_to_cover_flow())
                    gwps_leave_wps_as(true, false);
                else
                {
                    transition_begin(TRANSITION_BACK);
                    gwps_leave_wps(true);
                }
                return GO_TO_PREVIOUS;
                break;

                /* play/pause */
            case ACTION_WPS_PLAY:
                wps_do_action(WPS_PLAYPAUSE, true);
                break;

            case ACTION_WPS_NEXT_MODE:
                /* after a scrub, a rating or a speed, back to the track
                   rather than on to its next view */
                if ((state->display_mode == WPS_MODE_SCRUB
                     || state->display_mode == WPS_MODE_RATING
                     || state->display_mode == WPS_MODE_SPEED) && mode_moved)
                    set_display_mode(WPS_MODE_VOLUME);
#ifdef HAVE_PITCHCONTROL
                /* Pitch's view, opened from the menu, isn't one of the
                   track's views Select goes through */
                else if (state->display_mode == WPS_MODE_SPEED
                         && !track_kind(state->id3))
                    set_display_mode(WPS_MODE_VOLUME);
#endif
                else
                    next_display_mode();
                break;

            case ACTION_WPS_VOLUP: /* fall through */
            case ACTION_WPS_VOLDOWN:
                /* the views turn by the wheel; a remote's volume buttons are
                   the volume in every view */
                if ((state->display_mode == WPS_MODE_SCRUB
                     || state->display_mode == WPS_MODE_LYRICS
                     || state->display_mode == WPS_MODE_RATING
                     || state->display_mode == WPS_MODE_SPEED)
                    && !(get_action_statuscode(NULL) & ACTION_REMOTE))
                {
                    display_mode_turn(button == ACTION_WPS_VOLUP ? 1 : -1);
                    update = false;
                    break;
                }
                /* which sets it too: once, as each write to the codec waits on
                   its bus, and the decoder takes the processor meanwhile */
                {
                    /* the wheel's fine steps, six at most, three of its whole
                       ones: after the UI stood still, a turn's steps came at
                       once, 24 dB louder in one. A button's, as the remote's,
                       two of the hundred, as before them */
                    int steps = 2;
#ifdef HAVE_WHEEL_ACCELERATION
                    if (wheel_data_is_wheel(get_action_data()))
                        steps = MIN(wheel_steps(), 6);
#endif
                    adjust_volume(button == ACTION_WPS_VOLUP ? steps : -steps);
                }

                FOR_NB_SCREENS(i)
                    skin_volume_changed(WPS, i);
                update = false;
                break;
            /* fast forward, or the next part of a cue sheet if this is straight
               after ACTION_WPS_SKIPNEXT; not the next folder, as the music isn't
               in folders of its own here, and it began the track again */
            case ACTION_WPS_SEEKFWD:
                if (current_tick -last_right < HZ
                    && state->id3->cuesheet && playlist_check(1))
                {
                    audio_next();
                }
                else
                    ffwd_rew(ACTION_WPS_SEEKFWD, false);
                last_right = last_left = 0;
                break;
            /* fast rewind
                OR prev dir if this is straight after ACTION_WPS_SKIPPREV,*/
            case ACTION_WPS_SEEKBACK:
                if (current_tick - last_left < HZ
                    && state->id3->cuesheet && playlist_check(-1))
                {
                    audio_prev();
                } else if (global_settings.rewind_across_tracks
                           && get_wps_state()->id3->elapsed < DEFAULT_SKIP_THRESH
                           && playlist_check(-1))
                {
                    if (!audio_paused)
                        audio_pause();
                    audio_prev();
                    ffwd_rew(ACTION_WPS_SEEKBACK, true);
                    if (!audio_paused)
                        audio_resume();
                }
                else
                    ffwd_rew(ACTION_WPS_SEEKBACK, false);
                last_left = last_right = 0;
                break;

                /* prev / restart */
            case ACTION_WPS_SKIPPREV:
                last_left = current_tick;
                if (speech_hop(-1))
                    break;

                /* if we're in A/B repeat mode and the current position
                   is past the A marker, jump back to the A marker... */
                if ( ab_repeat_mode_enabled() && ab_after_A_marker(state->id3->elapsed) )
                {
                    ab_jump_to_A_marker();
                    break;
                }
                else /* ...otherwise, do it normally */
                    play_hop(-1);
                break;

                /* next
                   OR if skip length set, hop by predetermined amount. */
            case ACTION_WPS_SKIPNEXT:
                last_right = current_tick;
                if (speech_hop(1))
                    break;

                /* if we're in A/B repeat mode and the current position is
                   before the A marker, jump to the A marker... */
                if ( ab_repeat_mode_enabled() )
                {
                    if ( ab_before_A_marker(state->id3->elapsed) )
                    {
                        ab_jump_to_A_marker();
                        break;
                    }
                }
                else /* ...otherwise, do it normally */
                    play_hop(1);
                break;
                /* next / prev directories */
                /* and set A-B markers if in a-b mode */
            case ACTION_WPS_ABSETB_NEXTDIR:
                if (ab_repeat_mode_enabled())
                {
                    ab_set_B_marker(state->id3->elapsed);
                    ab_jump_to_A_marker();
                }
                else
                {
                    change_dir(1);
                }
                break;
            case ACTION_WPS_ABSETA_PREVDIR:
                if (ab_repeat_mode_enabled())
                    ab_set_A_marker(state->id3->elapsed);
                else
                {
                    change_dir(-1);
                }
                break;
            /* menu key functions */
            case ACTION_WPS_MENU:
                transition_begin(TRANSITION_BACK);
                gwps_leave_wps(true);
                return GO_TO_ROOT;
                break;


#ifdef HAVE_QUICKSCREEN
            case ACTION_WPS_QUICKSCREEN:
            {
                gwps_leave_wps(true);
                bool enter_shortcuts_menu = global_settings.shortcuts_replaces_qs;
                if (!enter_shortcuts_menu)
                {
                    int ret = quickscreen_show(button);
                    if (ret == QUICKSCREEN_IN_USB)
                        return GO_TO_ROOT;
                    else if (ret == QUICKSCREEN_GOTO_SHORTCUTS_MENU)
                        enter_shortcuts_menu = true;
                    else
                        restore = true;
                }

                if (enter_shortcuts_menu) /* enter_shortcuts_menu */
                {
                    global_status.last_screen = GO_TO_SHORTCUTMENU;
                    int ret = do_shortcut_menu(NULL);
                    return (ret == GO_TO_PREVIOUS ? GO_TO_WPS : ret);
                }
            }
            break;
#endif /* HAVE_QUICKSCREEN */

                /* screen settings */

                /* pitch screen */
#ifdef HAVE_PITCHCONTROL
            case ACTION_WPS_PITCHSCREEN:
            {
                gwps_leave_wps(true);
                if (1 == gui_syncpitchscreen_run())
                    return GO_TO_ROOT;
                restore = true;
            }
            break;
#endif /* HAVE_PITCHCONTROL */

            /* reset A&B markers */
            case ACTION_WPS_ABRESET:
                if (ab_repeat_mode_enabled())
                {
                    ab_reset_markers();
                    update = true;
                }
                break;

                /* stop and exit wps */
            case ACTION_WPS_STOP:
                bookmark = true;
                exit = true;
                break;

            case ACTION_WPS_LIST_BOOKMARKS:
                gwps_leave_wps(true);
                if (bookmark_load_menu() == BOOKMARK_USB_CONNECTED)
                {
                    return GO_TO_ROOT;
                }
                restore = true;
                break;

            case ACTION_WPS_CREATE_BOOKMARK:
                gwps_leave_wps(true);
                bookmark_create_menu();
                restore = true;
                break;

            case ACTION_WPS_ID3SCREEN:
            {
                gwps_leave_wps(true);
                if (browse_id3(audio_current_track(),
                        playlist_get_display_index(),
                        playlist_amount(), NULL, 1, NULL))
                    return GO_TO_ROOT;
                restore = true;
            }
            break;
             /* this case is used by the softlock feature
              * it requests a full update here */
            case ACTION_REDRAW:
                skin_request_full_update(WPS);
                skin_request_full_update(CUSTOM_STATUSBAR); /* if SBS is used */
                /* the night's schedule has changed the theme under it */
                if (night_mode_theme_changed())
                {
                    /* nothing has left the screen, so nothing to push back */
                    restore = true;
                    theme_enabled = false;
                }
                break;
            case ACTION_NONE: /* Timeout, do a partial update */
                if (lamp_wake)
                {
                    /* a step of Dieter's half lamp, it alone */
                    skin_update_lamp(WPS, SCREEN_MAIN);
                    break;
                }
                update = true;
                ffwd_rew(button, false); /* hopefully fix the ffw/rwd bug */
                display_mode_tick();
                break;
#ifdef HAVE_RECORDING
            case ACTION_WPS_REC:
                exit = true;
                break;
#endif
            case ACTION_WPS_VIEW_PLAYLIST:
                gwps_leave_wps(true);
                return GO_TO_PLAYLIST_VIEWER;
                break;
            default:
                switch(default_event_handler(button))
                {   /* music has been stopped by the default handler */
                    case SYS_USB_CONNECTED:
                    case SYS_CALL_INCOMING:
                    case BUTTON_MULTIMEDIA_STOP:
                        gwps_leave_wps(true);
                        return GO_TO_ROOT;
                }
                update = true;
                break;
        }
    }
    return GO_TO_ROOT; /* unreachable - just to reduce compiler warnings */
}

struct wps_state *get_wps_state(void)
{
    return &wps_state;
}

/* this is called from the playback thread so NO DRAWING! */
static void track_info_callback(unsigned short id, void *param)
{
    struct wps_state *state = get_wps_state();

    if (id == PLAYBACK_EVENT_TRACK_CHANGE)
        mode_track_changed = true;
    if (id == PLAYBACK_EVENT_TRACK_CHANGE || id == PLAYBACK_EVENT_CUR_TRACK_READY)
    {
        state->id3 = ((struct track_event *)param)->id3;
        if (state->id3->cuesheet)
        {
            cue_find_current_track(state->id3->cuesheet, state->id3->elapsed);
        }
    }
#ifdef AUDIO_FAST_SKIP_PREVIEW
    else if (id == PLAYBACK_EVENT_TRACK_SKIP)
    {
        state->id3 = audio_current_track();
    }
#endif
    if (id == PLAYBACK_EVENT_NEXTTRACKID3_AVAILABLE)
        state->nid3 = audio_next_track();
    skin_request_full_update(WPS);
    /* A track that was ready ahead has its cover to show now, and the loop would see it
       only when it next wakes. Without one it's still on its way, and it's told then. */
    if (id == PLAYBACK_EVENT_TRACK_CHANGE && playback_current_has_art())
        button_queue_post(BUTTON_NONE, 0);
}

static void wps_state_init(void)
{
    struct wps_state *state = get_wps_state();
    state->paused = false;
    if(audio_status() & AUDIO_STATUS_PLAY)
    {
        state->id3 = audio_current_track();
        state->nid3 = audio_next_track();
    }
    else
    {
        state->id3 = NULL;
        state->nid3 = NULL;
    }
    /* We'll be updating due to restore initialized with true */
    skin_request_full_update(WPS);
    /* add the WPS track event callbacks */
    add_event(PLAYBACK_EVENT_TRACK_CHANGE, track_info_callback);
    add_event(PLAYBACK_EVENT_NEXTTRACKID3_AVAILABLE, track_info_callback);
    /* Use the same callback as ..._TRACK_CHANGE for when remaining handles have
       finished */
    add_event(PLAYBACK_EVENT_CUR_TRACK_READY, track_info_callback);
#ifdef AUDIO_FAST_SKIP_PREVIEW
    add_event(PLAYBACK_EVENT_TRACK_SKIP, track_info_callback);
#endif
}

