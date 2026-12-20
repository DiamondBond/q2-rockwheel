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
#include "power.h"
#include "powermgmt.h"
#include "timefuncs.h"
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
#include "list.h"
#include "ui_theme.h"
#include "night_mode.h"
#include "skin_engine/cover_palette.h"
#include "skin_engine/rating_lamp.h"
#include "after_album.h"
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
                   again; so does Album Notes' text */
                if (wps_text_page(gstate->display_mode))
                    draw_lyrics();

                break;

            case ACTION_WPS_STOPSEEK:
                id3->elapsed = id3->elapsed + ff_rewind_count;
                audio_ff_rewind(id3->elapsed);
                gstate->ff_rewind_count = 0;
                ff_rewind = false;
                /* the theme's view of a seek is gone with a full update,
                   which draws the lyrics again */
                if (wps_text_page(gstate->display_mode))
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
/* Music's Pitch in the same view, opened from Now Playing's menu, or with
   Pitch in Now Playing in the Select cycle: the value the wheel moved it to,
   -1 until it does, the view showing the setting then.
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

/* when the wheel last moved the lyrics, for a thumb that fades from then;
   and when that thumb's next step is due, 0 for none to come. Only the
   fading thumb (lyrics_bar_fades()) has steps: 0 in any other theme or
   look, where nothing would clear it and Now Playing woke at every tick */
static long lyrics_moved;
static long lyrics_thumb_due;

/* the skin's viewport "lyricsbar" for the scrollbar beside the lyrics, NULL
   for none; fades: its thumb a stock classic's that fades
   (UI_METRIC_SCROLLBAR_FADE, Classic (7G)'s with its own Scrollbar) */
static struct skin_viewport *lyrics_bar_vp(bool *fades)
{
    struct wps_data *data = skin_get_gwps(WPS, SCREEN_MAIN)->data;
    struct skin_viewport *svp = skin_find_item("lyricsbar", SKIN_FIND_VP, data);
#ifdef HAVE_LCD_COLOR
    *fades = svp && ui_metric(UI_METRIC_SCROLLBAR_FADE);
#else
    *fades = false;
#endif
    return svp;
}

static bool lyrics_bar_fades(void)
{
    bool fades;
    lyrics_bar_vp(&fades);
    return fades;
}

/* the theme's scrollbar beside them, as a list's, in the skin's viewport
   "lyricsbar" if it has one, when they don't all fit: Classic (5G)'s bar;
   or a stock classic's thumb, as a list's that fades (UI_METRIC_SCROLLBAR_
   FADE, Classic (7G)'s), on the viewport cleared, once the wheel moves
   them. Clean, as lyrics_draw() leaves its own */
static void draw_lyrics_bar(void)
{
    bool fades;
    struct skin_viewport *svp = lyrics_bar_vp(&fades);
    int count, first, last;
    struct screen *display = &screens[SCREEN_MAIN];
#ifdef HAVE_LCD_COLOR
    if (fades)
    {
        struct viewport *last_vp = display->set_viewport_ex(&svp->vp,
                                                            VP_FLAG_VP_SET_CLEAN);
        display->clear_viewport();
        long wait = -1;
        if (lyrics_thumb_due && lyrics_shown(&count, &first, &last))
            wait = list_fade_thumb(&svp->vp, count, first, last, lyrics_moved);
        lyrics_thumb_due = wait >= 0 ? current_tick + wait : 0;
        display->update_viewport();
        display->set_viewport_ex(last_vp, VP_FLAG_VP_SET_CLEAN);
        return;
    }
#else
    (void)fades;
#endif
    /* a bar that doesn't fade has no steps to come */
    lyrics_thumb_due = 0;
    if (!svp || !lyrics_shown(&count, &first, &last))
        return;
    struct viewport *last_vp = display->set_viewport_ex(&svp->vp,
                                                        VP_FLAG_VP_SET_CLEAN);
    list_draw_scrollbar_in(display, &svp->vp, false, count, first, last);
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    /* in the cover's colours as the rest; the bar covers its viewport */
    if (!ui_theme_current()->cover_tone)
        cover_palette_tint_viewport(display);
#endif
    display->update_viewport();
    display->set_viewport_ex(last_vp, VP_FLAG_VP_SET_CLEAN);
}

/* the theme's header over them, as the skin places it (Classic (7G)'s) */
static void draw_lyrics_head(struct screen *display, int y)
{
#ifdef HAVE_ALBUMART
    struct viewport *vp = lyrics_viewport();
    if (vp)
        skin_lyrics_head_draw(display, vp, y);
#else
    (void)display;
    (void)y;
#endif
}

/* the pixels it takes above the text, 0 for none */
static int lyrics_head(void)
{
#ifdef HAVE_ALBUMART
    return skin_lyrics_head();
#else
    return 0;
#endif
}

static void draw_lyrics(void)
{
    struct viewport *vp = lyrics_viewport();
    struct wps_state *state = get_wps_state();
    struct mp3entry *id3 = state->id3;
    if (id3) /* synced: where the song is now, or is seeked to */
        lyrics_follow(MAX(0, (long)id3->elapsed + state->ff_rewind_count));
    if (vp)
    {
        lyrics_draw(&screens[SCREEN_MAIN], vp, draw_lyrics_head);
        draw_lyrics_bar();
    }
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
/* the first of the skin's viewports of its speed view, labelled "speed":
   whether it has one */
static struct viewport *speed_viewport(void)
{
    struct wps_data *data = skin_get_gwps(WPS, SCREEN_MAIN)->data;
    struct skin_viewport *svp = skin_find_item("speed", SKIN_FIND_VP, data);
    return svp ? &svp->vp : NULL;
}

/* the Pitch the view shows: the wheel's, or the one set */
static int pitch_shown(void)
{
    return pitch_choice >= 0 ? pitch_choice : music_pitch_percent();
}

/* The speed view, which the skin draws as its volume's (%kb, %kK, %kv): the
   places on its scale, the first 0, of the value the wheel has it at, of
   Normal and of the last. Music's Pitch MUSIC_PITCH_MIN to MUSIC_PITCH_MAX
   by 1 %, or the speeds of the track's kind. False outside the view */
bool wps_speed_view_place(int *at, int *normal, int *last)
{
    struct wps_state *state = get_wps_state();
    if (state->display_mode != WPS_MODE_SPEED)
        return false;
    const int kind = track_kind(state->id3);
    if (!kind)
    {
        *at = pitch_shown() - MUSIC_PITCH_MIN;
        *normal = 100 - MUSIC_PITCH_MIN;
        *last = MUSIC_PITCH_MAX - MUSIC_PITCH_MIN;
        return true;
    }
    const int count = speech_speed_count(kind);
    const int *speed = speech_speed_setting(kind);
    if (count < 2 || !speed)
        return false;
    *at = speed_choice >= 0 && speed_choice_kind == kind ? speed_choice : *speed;
    *normal = 0;
    while (*normal < count - 1 && speech_speed_percent(kind, *normal) < 100)
        (*normal)++;
    *last = count - 1;
    return true;
}

/* its value: "Normal", "85%", "1.5×" */
const char *wps_speed_view_text(char *buf, size_t size)
{
    int at, normal, last;
    if (!wps_speed_view_place(&at, &normal, &last))
        return NULL;
    const int kind = track_kind(get_wps_state()->id3);
    if (!kind)
        return music_pitch_name(MUSIC_PITCH_MIN + at, buf, size);
    return speech_speed_name(speech_speed_percent(kind, at), false);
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
    if (wps_text_page(get_wps_state()->display_mode))
        draw_lyrics();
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
            return vp && lyrics_load(id3, vp, lyrics_head(),
                                     LYRICS_PAGE_LYRICS);
        }
        case WPS_MODE_NOTES:
        {
            /* Album Notes, on: a song's, in the lyrics' view, which reads
               them now for the current track; nothing read while it's off.
               A podcast's or an audiobook's notes are its lyrics' page */
            if (!global_settings.album_notes || !id3 || track_kind(id3))
                return false;
            struct viewport *vp = lyrics_viewport();
            return vp && lyrics_load(id3, vp, lyrics_head(),
                                     LYRICS_PAGE_NOTES);
        }
        case WPS_MODE_SPEED:
#ifdef HAVE_PITCHCONTROL
            /* a podcast's or an audiobook's speed, and with Pitch in Now
               Playing music's Pitch, in a skin with a place for it */
            if (!id3 || !speed_viewport())
                return false;
            return track_kind(id3) ? dsp_timestretch_available()
                                   : global_settings.music_pitch_view;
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

/* the skin's volume view due, as its %mv has it */
static bool volume_view_due(void)
{
    const struct wps_data *data = skin_get_gwps(WPS, SCREEN_MAIN)->data;
    return data->volume_view_ticks && global_status.last_volume_change
        && TIME_BEFORE(current_tick, global_status.last_volume_change
                                     + data->volume_view_ticks);
}

/* What shows now slides away as the view drawn next comes, in a theme
   whose views slide as a stock iPod's (UI_METRIC_NP_SLIDE): all under the
   title bar to or from the large cover or the lyrics, else the bar's strip.
   Not while the display sleeps, nor in place of a slide begun already: the
   idle clock's, Now Playing covering it as an action (Select, the wheel)
   leaves it */
static void view_slide(enum wps_display_mode from, enum wps_display_mode to)
{
    if (!ui_metric(UI_METRIC_NP_SLIDE) || transition_pending())
        return;
#if defined(HAVE_LCD_ENABLE) || defined(HAVE_LCD_SLEEP)
    if (!lcd_active())
        return;
#endif
    const bool page = from == WPS_MODE_ALBUMART || wps_text_page(from)
                      || to == WPS_MODE_ALBUMART || wps_text_page(to);
    transition_begin_view(ui_metric(page ? UI_METRIC_NP_PAGE_TOP
                                         : UI_METRIC_NP_STRIP_TOP), !page);
}

/* a view chosen by Select, or the normal one again after a while */
static void change_display_mode(enum wps_display_mode mode)
{
    const enum wps_display_mode from = get_wps_state()->display_mode;
    if (mode != from)
        view_slide(from, mode);
    set_display_mode(mode);
}

/* the idle clock shows (idle_clock_follow() below), Now Playing's main
   screen left to it */
static bool clock_shown;

/* how long Now Playing may wait for a key, no longer than wait: to the
   tick the volume's view in the normal view is gone at, in a theme whose
   views are a stock iPod's (UI_METRIC_NP_SLIDE), Now Playing then drawn
   again without it at once, as the view came (the skin's %mv); in the
   others its next update takes it away. To the lyrics' thumb's next step,
   but while the clock shows, which leaves the thumb as it is
   (display_mode_tick() skipped) */
static int view_wait(int wait)
{
    if (ui_metric(UI_METRIC_NP_SLIDE)
        && get_wps_state()->display_mode == WPS_MODE_VOLUME
        && volume_view_due())
    {
        const long gone = global_status.last_volume_change
                          + skin_get_gwps(WPS, SCREEN_MAIN)->data->volume_view_ticks;
        wait = MIN(wait, MAX(1, gone - current_tick));
    }
    if (lyrics_thumb_due && !clock_shown
        && wps_text_page(get_wps_state()->display_mode))
        wait = MIN(wait, MAX(1, lyrics_thumb_due - current_tick));
    return wait;
}

/* Large Lyrics' own wake, no longer than wait: as the next word or line
   starts, not up to HZ/5 after it, and while a word is sung at its sweep's
   next frame; not while the clock shows or the display is off. Woken so,
   only the lyrics are drawn (lyrics_wake()), Now Playing's own updates left
   at HZ/5 */
static int lyrics_wait(int wait)
{
    struct wps_state *state = get_wps_state();
    if (clock_shown || state->display_mode != WPS_MODE_LYRICS || !state->id3)
        return wait;
#if defined(HAVE_LCD_ENABLE) || defined(HAVE_LCD_SLEEP)
    if (!lcd_active())
        return wait;
#endif
    const int step = lyrics_next_step(state->id3->elapsed);
    return step > 0 ? MIN(wait, step) : wait;
}

static void lyrics_wake(void)
{
    struct wps_state *state = get_wps_state();
    if (state->display_mode != WPS_MODE_LYRICS || !state->id3)
        return;
    if (lyrics_follow(state->id3->elapsed))
    {
#ifdef HAVE_BACKLIGHT
        /* lit while they are followed, as display_mode_tick() keeps it */
#ifdef HAS_BUTTON_HOLD
        if (!button_hold())
#endif
            backlight_on();
#endif
        draw_lyrics();
    }
    else
        lyrics_sweep_draw(&screens[SCREEN_MAIN], lyrics_viewport());
}

/* Classic (7G)'s idle clock (skin_idle_clock()), as a stock classic's with
   2.0.5: a minute after the light goes out while music plays on battery, it
   takes all of the screen, sliding in as a Menu step back does; with the
   light on again, the music not playing or on the adapter, Now Playing comes
   back over it. Only where the display still has its picture then (Keep
   Picture at Always or 5 min): the clock never wakes the display nor keeps it
   awake, and while it shows Now Playing's own updates of the screen wait,
   only a new minute or battery level drawn */
#define IDLE_CLOCK_AFTER (60 * HZ)
static int clock_minute, clock_level;  /* as drawn */

/* playing on battery, the light out by its timer (not set to Off), in a
   skin with the clock: the cheap checks first, the skin's walk last */
static bool idle_clock_may(void)
{
    if (is_backlight_on(false)
        || (audio_status() & (AUDIO_STATUS_PLAY | AUDIO_STATUS_PAUSE))
           != AUDIO_STATUS_PLAY)
        return false;
#if CONFIG_CHARGING
    if (charger_inserted())
        return false;
#endif
    return skin_idle_clock();
}

static bool display_shows(void)
{
#if defined(HAVE_LCD_ENABLE) || defined(HAVE_LCD_SLEEP)
    return lcd_active();
#else
    return true;
#endif
}

/* the clock drawn whole, or if its minute or the battery's level changed;
   not yet on the screen. True where drawn */
static bool idle_clock_render(bool whole)
{
    const struct tm *tm = get_time();
    const int minute = tm->tm_hour * 60 + tm->tm_min;
    const int level = battery_level();
    if (!whole && minute == clock_minute && level == clock_level)
        return false;
    clock_minute = minute;
    clock_level = level;
    int hour = tm->tm_hour;
    /* 12-hour without AM or PM, as stock's */
    if (global_settings.timeformat == 1)
        hour = (hour + 11) % 12 + 1;
    char time[8];
    snprintf(time, sizeof(time), "%d:%02d", hour, tm->tm_min);
    skin_idle_clock_draw(&screens[SCREEN_MAIN], time, level);
    return true;
}

/* and the screen updated unless a slide holds it */
static void idle_clock_draw(bool whole)
{
    if (display_shows() && idle_clock_render(whole) && !transition_pending())
        screens[SCREEN_MAIN].update();
}

/* Gone: Now Playing, drawn whole next, to cover it. From the clock drawn
   whole again, as an action taken while it stayed, the light out (a
   remote's Play), may have drawn over it */
static void idle_clock_leave(void)
{
    clock_shown = false;
    if (display_shows())
    {
        idle_clock_render(true);
        transition_begin_clock(false);
    }
    skin_request_full_update(WPS);
}

/* An action while the clock shows, before it's taken: with the light on, as
   the press that has it lit the screen, the clock leaves, Now Playing then
   covering it as the action leaves it, as stock's (the next song after
   Next). With the light out, as a remote's keys leave it, or ⏮/⏭ and the
   wheel with Wake Screen at Select & Menu, the clock stays, drawn whole
   again after the action; but for a seek, which draws Now Playing as it
   goes */
static void idle_clock_action(int action)
{
    if (!clock_shown || action == ACTION_NONE || action == ACTION_UNKNOWN
        || action == ACTION_REDRAW || IS_SYSEVENT(action))
        return;
    if (idle_clock_may() && action != ACTION_WPS_SEEKFWD
        && action != ACTION_WPS_SEEKBACK)
        clock_minute = -1;
    else
        idle_clock_leave();
}

/* Before Now Playing's main screen is drawn: true while the clock shows,
   come now or staying, that screen left to it; false otherwise, and where
   it went, Now Playing to be drawn whole and its slide begun */
static bool idle_clock_follow(void)
{
    if (!clock_shown)
    {
        unsigned int count;
        if (!idle_clock_may() || !display_shows() || transition_pending()
            || TIME_BEFORE(current_tick,
                           backlight_off_since(&count) + IDLE_CLOCK_AFTER))
            return false;
        clock_shown = true;
        /* Now Playing's scrolling lines would go on over it */
        screens[SCREEN_MAIN].scroll_stop();
        transition_begin_clock(true);
        idle_clock_draw(true);
        return true;
    }
    if (idle_clock_may())
    {
        idle_clock_draw(false);
        return true;
    }
    /* a press held, which lit the screen, or its release not read yet: the
       clock leaves with its action, on its release or as it repeats
       (idle_clock_action()). button_tick() queues the release as the
       button comes up: a tap over before Now Playing read its press has
       the release waiting here, the song not yet skipped */
    if (button_status() != BUTTON_NONE || !button_queue_empty())
        return true;
    idle_clock_leave();
    return false;
}

/* in the stock iPod's order: the scrubber, the rating, the large cover, the
   lyrics; in Classic (5G) a stock 5G's with 1.3: the scrubber, the large
   cover, the lyrics, the rating (UI_METRIC_NP_ORDER_5G). A podcast's or an
   audiobook's speeds after the scrubber, and with Pitch in Now Playing a
   song's Pitch; with Album Notes its page right after the lyrics */
static void next_display_mode(void)
{
    static const enum wps_display_mode orders[2][WPS_MODE_COUNT] = {
        { WPS_MODE_VOLUME, WPS_MODE_SCRUB, WPS_MODE_SPEED, WPS_MODE_RATING,
          WPS_MODE_ALBUMART, WPS_MODE_LYRICS, WPS_MODE_NOTES },
        { WPS_MODE_VOLUME, WPS_MODE_SCRUB, WPS_MODE_SPEED, WPS_MODE_ALBUMART,
          WPS_MODE_LYRICS, WPS_MODE_NOTES, WPS_MODE_RATING },
    };
    const enum wps_display_mode *order =
        orders[ui_metric(UI_METRIC_NP_ORDER_5G) ? 1 : 0];
    int i = 0;
    while (order[i] != get_wps_state()->display_mode)
        i++;
    do
        i = (i + 1) % WPS_MODE_COUNT;
    while (!display_mode_available(order[i]));
    change_display_mode(order[i]);
}

/* After a track change, before the wheel or a tick uses the views */
static void follow_track_change(void)
{
    struct wps_state *state = get_wps_state();
    if (!mode_track_changed)
        return;
    /* the scrubber, rating and speed views were for the old track, as was a
       pending scrub; the album art and lyrics views stay, the skin shows
       the normal view for a track without them; so does Album Notes, the
       new song's read now */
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
    else if (wps_text_page(state->display_mode))
        set_display_mode(display_mode_available(state->display_mode) ?
                         state->display_mode : WPS_MODE_VOLUME);
}

/* The wheel in the scrubber, lyrics, rating and speed views */
bool wps_wheel_is_volume(void)
{
    const int mode = get_wps_state()->display_mode;
    return mode != WPS_MODE_SCRUB && !wps_text_page(mode)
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

/* the lines a text page's step of the wheel goes, the large view's timed
   ones, by the wheel's stages as a list's rows go */
static int text_page_rows(void)
{
    int rows = 1;
#ifdef HAVE_WHEEL_ACCELERATION
    rows = MAX(1, wheel_data_rows(get_action_data()));
#endif
    return rows;
}

/* The wheel's click on Album Notes' and the lyrics' page: only for a step
   that moves the text, as a list has none at its ends
   (gui_synclist_keyclick_callback()). None at the first line or the last,
   the large view's too, nor where all of it fits. As ever for any other
   key, for a remote's volume buttons, the volume there, and for a step
   after a track change not yet followed (follow_track_change()), the page
   perhaps the old song's */
static bool text_page_click(int action, void *data)
{
    (void)data;
    if ((action != ACTION_WPS_VOLUP && action != ACTION_WPS_VOLDOWN)
        || (get_action_statuscode(NULL) & ACTION_REMOTE)
        || mode_track_changed
        || !wps_text_page(get_wps_state()->display_mode))
        return true;
    return lyrics_can_scroll((action == ACTION_WPS_VOLUP ? 1 : -1)
                             * text_page_rows());
}

static void display_mode_turn(int direction)
{
    struct wps_state *state = get_wps_state();
    /* a turn right after a track change rated or scrubbed the new one */
    follow_track_change();
    struct mp3entry *id3 = state->id3;
    mode_last_used = current_tick;

    if (wps_text_page(state->display_mode))
    {
        /* the step text_page_click() asked about */
        if (lyrics_scroll(direction * text_page_rows()))
        {
            lyrics_moved = current_tick;
            lyrics_thumb_due = lyrics_bar_fades() ? current_tick : 0;
            draw_lyrics();
        }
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
        }
    }
#endif
#ifdef HAVE_TAGCACHE
    else if (state->display_mode == WPS_MODE_RATING)
    {
        /* on the 0..10 database scale, from what it has there, as its own
           may be of when it was buffered: by half stars with Half-Star
           Ratings on;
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
            tagcache_update_track(id3, tag_rating, id3->rating);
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
    else if (state->display_mode == WPS_MODE_LYRICS)
        lyrics_sweep_draw(&screens[SCREEN_MAIN], lyrics_viewport());
    /* the lyrics' thumb a step fainter, or gone, as due */
    if (wps_text_page(state->display_mode) && lyrics_thumb_due
        && !TIME_BEFORE(current_tick, lyrics_thumb_due))
        draw_lyrics_bar();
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
        change_display_mode(WPS_MODE_VOLUME);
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
    bool lyrics_woke = false;
    bool theme_enabled = true;
    long last_left = 0, last_right = 0;
    struct wps_state *state = get_wps_state();

    ab_reset_markers();
    night_mode_theme_changed(); /* one made elsewhere, as it's set up now anyway */

    wps_state_init();
    state->display_mode = WPS_MODE_VOLUME;
    lyrics_thumb_due = 0;
    clock_shown = false;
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
            /* drawn whole again, the clock gone with whatever covered it */
            clock_shown = false;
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
               chosen in Cover Flow, or as the screen under Now Playing was
               opened again by its Menu (buf_hold_fill()) */
            buf_hold_fill(0);
            theme_enabled = true;
        }
        else
        {
            gwps_caption_backlight(state);
            const bool clock = idle_clock_follow();

            FOR_NB_SCREENS(i)
            {
                if (clock && i == SCREEN_MAIN)
                    continue;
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

        if (!lamp_wake && !lyrics_woke)
            update_due = current_tick + HZ/5;
        const int normal_wait = view_wait(MAX(1, update_due - current_tick));
        const int lamp_timeout = rating_lamp_wait(state->id3, normal_wait);
        const int timeout = lyrics_wait(lamp_timeout);
        button = skin_wait_for_action(WPS, CONTEXT_WPS|ALLOW_SOFTLOCK, timeout,
                                      wps_text_page(state->display_mode) ?
                                      text_page_click : NULL, NULL);
        /* woken for the lamp: a wait it shortened, run out at its step;
           not a BUTTON_NONE posted for a full update (the screen woken, a
           track's cover), which takes the update below */
        lamp_wake = button == ACTION_NONE && lamp_timeout < normal_wait
                    && TIME_BEFORE(current_tick, update_due)
                    && rating_lamp_due(state->id3);
        /* the same for the lyrics, before Now Playing's own update */
        lyrics_woke = !lamp_wake && button == ACTION_NONE
                      && timeout < lamp_timeout
                      && TIME_BEFORE(current_tick, update_due);

        /* Exit if audio has stopped playing. This happens e.g. at end of
           playlist or if using the sleep timer; not for music stopped to
           go on, as by the audio buffer giving way (audio_reload_held()),
           or by After an Album's mix, its event still to come */
        if (!(audio_status() & AUDIO_STATUS_PLAY) && !audio_reload_held()
            && !after_album_go_on())
            exit = true;
#ifdef HAVE_TOUCHSCREEN
        if (button == ACTION_TOUCHSCREEN)
            button = skintouch_to_wps();
#endif
        button = do_party_mode(button); /* block select actions in party mode */

        button = action_wpsab_single(button); /* iPods/X5/M5 */

        idle_clock_action(button);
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
                    if (!audio_status() && !audio_reload_held())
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
                /* if music is stopped in the context menu we want to exit the
                   wps, not for music stopped to go on (audio_reload_held()) */
                if (retval == ONPLAY_MAINMENU
                    || (!audio_status() && !audio_reload_held()))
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
                    /* The music's buffer not filled ahead for a second, or
                       until Now Playing is entered again, as the screen
                       under it opens again: just after a start, that
                       screen's small reads waited behind the buffer's chunks
                       on the iPod, as Cover Flow's did (root_menu.c). Held
                       only while the audio ahead lasts the rest of the hold
                       and a second more (buf_hold_fill()) */
                    buf_hold_fill(HZ);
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
                    change_display_mode(WPS_MODE_VOLUME);
#ifdef HAVE_PITCHCONTROL
                /* Pitch's view, opened from the menu, isn't one of the
                   track's views Select goes through, but with Pitch in
                   Now Playing */
                else if (state->display_mode == WPS_MODE_SPEED
                         && !track_kind(state->id3)
                         && !global_settings.music_pitch_view)
                    change_display_mode(WPS_MODE_VOLUME);
#endif
                else
                    next_display_mode();
                break;

            case ACTION_WPS_VOLUP: /* fall through */
            case ACTION_WPS_VOLDOWN:
                /* the views turn by the wheel; a remote's volume buttons are
                   the volume in every view */
                if ((state->display_mode == WPS_MODE_SCRUB
                     || wps_text_page(state->display_mode)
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
                /* with the light out: the idle clock stays, the volume not
                   drawn over it (idle_clock_action()) */
                if (clock_shown)
                {
                    update = false;
                    break;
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
                clock_minute = -1;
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
                if (lyrics_woke)
                {
                    /* a word, a line or the sweep's frame, alone */
                    if (!clock_shown)
                        lyrics_wake();
                    break;
                }
                update = true;
                ffwd_rew(button, false); /* hopefully fix the ffw/rwd bug */
                if (!clock_shown)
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

