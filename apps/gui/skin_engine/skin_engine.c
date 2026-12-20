/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2010 Jonathan Gordon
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
#include <stddef.h>
#include <stdlib.h>
#include <limits.h>
#include "inttypes.h"
#include "config.h"
#include "action.h"
#include "crc32.h"
#include "settings.h"
#include "gui/ui_theme.h"
#include "font.h"
#include "rbpaths.h"
#include "wps.h"
#include "file.h"
#include "misc.h"
#include "playback.h"
#include "appevents.h"
#if CONFIG_TUNER
#include "radio.h"
#endif
#include "gui/list.h"
#include "skin_engine.h"
#include "skin_buffer.h"
#include "statusbar-skinned.h"
#include "wps_internals.h"
#include "cover_palette.h"
#include "menu_cover.h"
#include "hang_text.h"
#include "gui/classic_power.h"
#include "gui/lyrics.h"

#define FAILSAFENAME "rockbox_failsafe"

void skin_data_free_buflib_allocs(struct wps_data *wps_data);
#ifdef HAVE_ALBUMART
void playback_release_aa_slot(int slot, bool pane);
#endif
char* wps_default_skin(enum screen_type screen);
char* default_radio_skin(enum screen_type screen);
static bool skins_initialised = false;

struct gui_skin_helper {
    void (*process)(enum screen_type screen, struct wps_data *data, bool preprocess);
    char* (*default_skin)(enum screen_type screen);
    bool load_on_boot;
};

void dummy_process(enum screen_type screen, struct wps_data *data, bool preprocess)
{ (void)screen, (void)data, (void)preprocess; } /* dummy replaces conditionals */

static const struct gui_skin_helper empty_skin_helper = {&dummy_process,NULL,false};
static const struct gui_skin_helper * const skin_helpers[SKINNABLE_SCREENS_COUNT] =
{
#define SKH(proc, def, lob) &((struct gui_skin_helper){proc, def, lob})
    &empty_skin_helper,
    [CUSTOM_STATUSBAR] = SKH(sb_process, sb_create_from_settings, true),
    [WPS] =  SKH(dummy_process, wps_default_skin, true),
#if CONFIG_TUNER
    [FM_SCREEN] = SKH(dummy_process, default_radio_skin, false),
#endif
#ifdef HAVE_RECORDING
    /* no default: without a skin file the recording screen draws itself */
    [RECORDING_SCREEN] = SKH(dummy_process, NULL, false),
#endif
};

static struct gui_skin {
    struct gui_wps      gui_wps;
    struct wps_data     data;
    struct skin_stats   stats;
    bool                failsafe_loaded;
    bool                needs_full_update;
} skins[SKINNABLE_SCREENS_COUNT][NB_SCREENS];

int skin_get_num_skins(void)
{
    return SKINNABLE_SCREENS_COUNT;
}

struct skin_stats *skin_get_stats(int number, int screen)
{
    return &skins[number][screen].stats;
}

static void gui_skin_reset(struct gui_skin *skin)
{
    struct wps_data *data;
    skin->failsafe_loaded = false;
    skin->needs_full_update = true;
    skin->gui_wps.data = data = &skin->data;
#ifdef HAVE_ALBUMART
    struct skin_albumart *aa_save;
    unsigned char *buffer = get_skin_buffer(data);
    /* copy to temp var to protect against memset */
    if (buffer && (aa_save = SKINOFFSETTOPTR(buffer, data->albumart)))
    {
        short old_width, old_height;
        old_width = aa_save->width;
        old_height = aa_save->height;
        memset(data, 0, sizeof(struct wps_data));
        data->last_albumart_width = old_width;
        data->last_albumart_height = old_height;
    }
    else
#endif
        memset(data, 0, sizeof(struct wps_data));
    skin->data.wps_loaded = false;
    skin->data.buflib_handle = -1;
    skin->data.tree = -1;
#ifdef HAVE_TOUCHSCREEN
    skin->data.touchregions = -1;
    gesture_reset(&skin->data.gesture);
#endif
#ifdef HAVE_SKIN_VARIABLES
    skin->data.skinvars = -1;
#endif
    skin->data.font_ids = -1;
    skin->data.images = -1;
#ifdef HAVE_ALBUMART
    skin->data.albumart = -1;
    skin->data.playback_aa_slot = -1;
    skin->data.albumart2 = -1;
    skin->data.playback_aa_slot2 = -1;
#endif
#ifdef HAVE_BACKDROP_IMAGE
    skin->gui_wps.data->backdrop_id = -1;
    skin->gui_wps.data->about_backdrop_id = -1;
    skin->gui_wps.data->wide_backdrop_id = -1;
#endif
}

void gui_sync_skin_init(void)
{
    int j;
    for(j=0; j<SKINNABLE_SCREENS_COUNT; j++)
    {
        FOR_NB_SCREENS(i)
        {
            skin_data_free_buflib_allocs(&skins[j][i].data);
#ifdef HAVE_BACKDROP_IMAGE
            if (skins[j][i].data.backdrop_id != -1)
                skin_backdrop_unload(skins[j][i].data.backdrop_id);
            if (skins[j][i].data.about_backdrop_id != -1)
                skin_backdrop_unload(skins[j][i].data.about_backdrop_id);
            if (skins[j][i].data.wide_backdrop_id != -1)
                skin_backdrop_unload(skins[j][i].data.wide_backdrop_id);
#endif
            gui_skin_reset(&skins[j][i]);
            skins[j][i].gui_wps.display = &screens[i];
        }
    }
}

static void skin_reset_buffers(int item, int screen)
{
    skin_data_free_buflib_allocs(&skins[item][screen].data);
#ifdef HAVE_ALBUMART
    if (skins[item][screen].data.playback_aa_slot >= 0)
        playback_release_aa_slot(skins[item][screen].data.playback_aa_slot,
                                 skins[item][screen].data.aa_pane);
    if (skins[item][screen].data.playback_aa_slot2 >= 0)
        playback_release_aa_slot(skins[item][screen].data.playback_aa_slot2,
                                 skins[item][screen].data.aa_pane);
#endif
#ifdef HAVE_BACKDROP_IMAGE
    if (skins[item][screen].data.backdrop_id >= 0)
        skin_backdrop_unload(skins[item][screen].data.backdrop_id);
    if (skins[item][screen].data.about_backdrop_id >= 0)
        skin_backdrop_unload(skins[item][screen].data.about_backdrop_id);
    if (skins[item][screen].data.wide_backdrop_id >= 0)
        skin_backdrop_unload(skins[item][screen].data.wide_backdrop_id);
#endif
}

static void skins_reload(bool music_stopped)
{
    int i;
    /* With something on the screen the theme is off for this, as it is at boot: a
       redraw of the status bar now would ask for skins that are just being loaded */
    const bool on_screen = skins_initialised;

    if (on_screen)
    {
        FOR_NB_SCREENS(j)
            viewportmanager_theme_enable(j, false, NULL);
    }

    font_load_fallback();

    bool first_run = skin_backdrop_init();

    if (!first_run)
    {
        /* Make sure all skins unloaded */
        for (i=0; i<SKINNABLE_SCREENS_COUNT; i++)
        {
            FOR_NB_SCREENS(j)
                skin_reset_buffers(i, j);
        }
    }
    skins_initialised = true;

    /* Make sure each skin is loaded */
    for (i=0; i<SKINNABLE_SCREENS_COUNT; i++)
    {
        FOR_NB_SCREENS(j)
        {
            gui_skin_reset(&skins[i][j]);
            skins[i][j].gui_wps.display = &screens[j];
            if (skin_helpers[i]->load_on_boot)
                skin_get_gwps(i, j);
        }
    }

    /* Quick Scroll's, for good, after the skins', which come first for the
       fonts' places; its memory taken with the music stopped: at boot, or at
       a change of theme if it isn't loaded yet. Large Lyrics' before it, the
       one that gives its place up */
    if (music_stopped)
    {
        list_load_fonts();
        lyrics_large_apply();
        list_load_initial_font();
    }

    /* any backdrop that was loaded with "-" has to be reloaded because
     * the setting may have changed, which it hasn't for skins swapped while playing:
     * they've only just loaded it */
    if (music_stopped)
        skin_backdrop_load_setting();
    viewportmanager_theme_changed(THEME_STATUSBAR);

    FOR_NB_SCREENS(i)
        skin_backdrop_show(sb_get_backdrop(i));

    if (on_screen)
    {
        FOR_NB_SCREENS(j)
            viewportmanager_theme_undo(j, true);
        /* At the bottom of the theme's stack, in the browsers, that doesn't draw the
           status bar, and only that says which viewport the lists are to use */
        send_event(GUI_EVENT_ACTIONREDRAW, (void *)1);
        send_event(GUI_EVENT_THEME_CHANGED, NULL);
    }
}

/* Skins and fonts of any size, their memory taken with the music stopped; it
   goes on after them */
void settings_apply_skins(void)
{
    audio_reload_begin();
    skins_reload(true);
    /* in the language, the font and the colours now set */
    hang_text_render();
    classic_power_prime();
    audio_reload_end();
}

/* For skins with all the same album art sizes as those before them, so that what's
   loaded for the tracks stays right */
void skin_reload_while_playing(void)
{
    playback_hold_aa_slots(true);
    font_hold(true);
    skins_reload(false);
    font_hold(false);
    playback_hold_aa_slots(false);
}

unsigned skin_surface(const struct wps_data *data, const struct viewport *vp,
                      unsigned plain)
{
    if (data == &skins[WPS][SCREEN_MAIN].data
        && vp->y + vp->height <= ui_metric(UI_METRIC_STATUS_ROWS))
        return ui_theme_status_surface(plain);
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    if (data == &skins[CUSTOM_STATUSBAR][SCREEN_MAIN].data)
        plain = cover_palette_status_surface(plain, vp);
#endif
    return ui_theme_surface(plain);
}

/* each viewport's background by skin_surface() */
static void set_surfaces(struct wps_data *data)
{
    char *const buffer = get_skin_buffer(data);
    for (struct skin_element *viewport = SKINOFFSETTOPTR(buffer, data->tree);
         viewport; viewport = SKINOFFSETTOPTR(buffer, viewport->next))
    {
        struct skin_viewport *const svp = SKINOFFSETTOPTR(buffer, viewport->data);
        if (svp)
            svp->vp.bg_pattern = skin_surface(data, &svp->vp, svp->plain_bg);
    }
}

static void skin_surfaces(struct wps_data *data)
{
    if (!data->wps_loaded || !ui_theme_current()->cover_tone)
        return;
    set_surfaces(data);
}

void skin_surfaces_changed(void)
{
    for (int skin = 0; skin < SKINNABLE_SCREENS_COUNT; skin++)
        skin_surfaces(&skins[skin][SCREEN_MAIN].data);
}

void skin_status_surfaces_changed(void)
{
    struct wps_data *const data = &skins[CUSTOM_STATUSBAR][SCREEN_MAIN].data;
    if (data->wps_loaded)
        set_surfaces(data);
}

static void skin_load(enum skinnable_screens skin, enum screen_type screen,
                      const char *filename)
{
    bool loaded = false;

    if (skin == CUSTOM_STATUSBAR && screen == SCREEN_MAIN)
        menu_cover_stop();
    skin_helpers[skin]->process(screen, &skins[skin][screen].data, true);

    if (filename && *filename)
        loaded = skin_data_load(skin, screen, &skins[skin][screen].data,
                                filename, true, &skins[skin][screen].stats);

    if (!loaded && skin_helpers[skin]->default_skin)
    {
        loaded = skin_data_load(skin, screen, &skins[skin][screen].data,
                                skin_helpers[skin]->default_skin(screen),
                                false, &skins[skin][screen].stats);
        skins[skin][screen].failsafe_loaded = loaded;
    }

    skins[skin][screen].needs_full_update = true;
    if (screen == SCREEN_MAIN)
        skin_surfaces(&skins[skin][screen].data); /* read plain */
    skin_helpers[skin]->process(screen, &skins[skin][screen].data, false);
#ifdef HAVE_BACKDROP_IMAGE
    if (loaded)
        skin_backdrops_preload();
#endif
}

static char* get_skin_filename(enum skinnable_screens skin, enum screen_type screen,
                               char *buf, size_t buf_size)
{
    (void)screen;
    char *setting = NULL, *ext = NULL;
    switch (skin)
    {
        case CUSTOM_STATUSBAR:
#if defined(HAVE_REMOTE_LCD) && NB_SCREENS > 1
            if (screen == SCREEN_REMOTE)
            {
                setting = global_settings.rsbs_file;
                ext = "rsbs";
            }
            else
#endif
            {
                setting = global_settings.sbs_file;
                ext = "sbs";
            }
            break;
        case WPS:
#if defined(HAVE_REMOTE_LCD) && NB_SCREENS > 1
            if (screen == SCREEN_REMOTE)
            {
                setting = global_settings.rwps_file;
                ext = "rwps";
            }
            else
#endif
            {
                setting = global_settings.wps_file;
                ext = "wps";
            }
            break;
#if CONFIG_TUNER
        case FM_SCREEN:
#if defined(HAVE_REMOTE_LCD) && NB_SCREENS > 1
            if (screen == SCREEN_REMOTE)
            {
                setting = global_settings.rfms_file;
                ext = "rfms";
            }
            else
#endif
            {
                setting = global_settings.fms_file;
                ext = "fms";
            }
            break;
#endif
#ifdef HAVE_RECORDING
        case RECORDING_SCREEN:
#if defined(HAVE_REMOTE_LCD) && NB_SCREENS > 1
            if (screen == SCREEN_REMOTE)
            {
                setting = global_settings.rwrs_file;
                ext = "rwrs";
            }
            else
#endif
            {
                setting = global_settings.wrs_file;
                ext = "wrs";
            }
            break;
#endif
        default:
            return NULL;
    }

    buf[0] = '\0'; /* force it to reload the default */
    if (strcmp(setting, FAILSAFENAME) && strcmp(setting, "-"))
    {
        snprintf(buf, buf_size, WPS_DIR "/%s.%s", setting, ext);
    }
    return buf;
}

struct gui_wps *skin_get_gwps(enum skinnable_screens skin, enum screen_type screen)
{
    if (skin == CUSTOM_STATUSBAR && !skins_initialised)
        return &skins[skin][screen].gui_wps;

    if (skins[skin][screen].data.wps_loaded == false)
    {
        char buf[MAX_PATH];
        const char *filename = get_skin_filename(skin, screen, buf, sizeof buf);
        cpu_boost(true);
        skin_load(skin, screen, filename);
        cpu_boost(false);
    }
    return &skins[skin][screen].gui_wps;
}

bool skin_data_is(const struct wps_data *data, enum skinnable_screens skin)
{
    FOR_NB_SCREENS(i)
    {
        if (data == &skins[skin][i].data)
            return true;
    }
    return false;
}

bool skin_has_file(enum skinnable_screens skin, enum screen_type screen)
{
    struct gui_skin *s = &skins[skin][screen];

    return s->data.wps_loaded && !s->failsafe_loaded;
}

struct viewport *skin_get_info_vp(enum skinnable_screens skin,
                                  enum screen_type screen)
{
    struct wps_data *data = &skins[skin][screen].data;
    struct skin_viewport *vp;

    if (!data->wps_loaded)
        return NULL;
    vp = skin_find_item(VP_DEFAULT_LABEL_STRING, SKIN_FIND_UIVP, data);
    if (!vp)
        return NULL;
    if (vp->parsed_fontid == 1)
        vp->vp.font = screens[screen].getuifont();
    return &vp->vp;
}

/* This is called to find out if we the screen needs a full update.
 * if true you MUST do a full update as the next call will return false */
bool skin_do_full_update(enum skinnable_screens skin,
                            enum screen_type screen)
{
    struct viewport *vp = *(screens[screen].current_viewport);

    bool vp_is_dirty = ((vp->flags & VP_FLAG_VP_SET_CLEAN) == VP_FLAG_VP_DIRTY) &&
                       get_current_activity() == ACTIVITY_WPS;

    bool ret = (skins[skin][screen].needs_full_update || vp_is_dirty);
    skins[skin][screen].needs_full_update = false;
    return ret;
}

/* tell a skin to do a full update next time */
void skin_request_full_update(enum skinnable_screens skin)
{
    FOR_NB_SCREENS(i)
        skins[skin][i].needs_full_update = true;
}


/* Request skin update for lock state change */
void skin_request_update_locked(bool locked)
{
    if (get_current_activity() == ACTIVITY_WPS)
        return;

    sb_skin_force_next_update();

    /* fix themes that draw on top of the UI viewport when locked */
    if (!locked)
        skin_request_full_update(CUSTOM_STATUSBAR);
#ifdef HAS_BUTTON_HOLD
    button_queue_post(BUTTON_NONE, 0);
#endif
}

bool dbg_skin_engine(void)
{
    struct simplelist_info info;
    int i, total = 0;
#if defined(HAVE_BACKDROP_IMAGE)
    int ref_count;
    char *path;
    size_t bytes;
    int path_prefix_len = strlen(ROCKBOX_DIR "/wps/");
#endif
    simplelist_info_init(&info, "Skin engine usage", 0, NULL);
    simplelist_reset_lines();
    FOR_NB_SCREENS(j) {
#if NB_SCREENS > 1
        simplelist_addline("%s display:",
                           j == 0 ? "Main" : "Remote");
#endif
        for (i = 0; i < skin_get_num_skins(); i++) {
            struct skin_stats *stats = skin_get_stats(i, j);
            if (stats->buflib_handles)
            {
                simplelist_addline("Skin ID: %d, %zd allocations",
                        i, stats->buflib_handles);
                simplelist_addline("\t%s: %zd bytes",
                        "Skin", stats->tree_size);
                simplelist_addline("\t%s: %zd bytes",
                        "Images", stats->images_size);
                simplelist_addline("\t%s: %zd bytes",
                        "Total", stats->tree_size + stats->images_size);
                total += stats->tree_size + stats->images_size;
            }
        }
    }
    simplelist_addline("%s usage: %d bytes", "Skin total", total);
#if defined(HAVE_BACKDROP_IMAGE)
    simplelist_setline("Backdrop Images:");
    i = 0;
    while (skin_backdrop_get_debug(i++, &path, &ref_count, &bytes)) {
        if (ref_count > 0) {

            if (!strncasecmp(path, ROCKBOX_DIR "/wps/", path_prefix_len))
                path += path_prefix_len;
            simplelist_addline("%s", path);
            simplelist_addline("\tref_count: %d", ref_count);
            simplelist_addline("\tsize: %zd", bytes);
            total += bytes;
        }
    }
    simplelist_addline("%s usage: %d bytes", "Total", total);
#endif
    return simplelist_show_list(&info);
}
