/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2009 Thomas Martitz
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

#include "action.h"
#include "system.h"
#include "settings.h"
#include "appevents.h"
#include "screens.h"
#include "screen_access.h"
#include "skin_parser.h"
#include "skin_buffer.h"
#include "skin_engine/skin_engine.h"
#include "skin_engine/wps_internals.h"
#include "viewport.h"
#include "statusbar.h"
#include "statusbar-skinned.h"
#include "debug.h"
#include "font.h"
#include "icon.h"
#include "icons.h"
#include "option_select.h"
#include "string-extra.h"
#include "title_time.h"
#include "menu.h"
#include "ui_theme.h"
#include "transition.h"
#include "popup.h"
#ifdef HAVE_TOUCHSCREEN
#include "sound.h"
#include "misc.h"
#endif

/* initial setup of wps_data  */
static int update_delay = DEFAULT_UPDATE_DELAY;

static bool sbs_has_title[NB_SCREENS];
static const char* sbs_title[NB_SCREENS];
static char sbs_persistent_title[NB_SCREENS][80];
static enum themable_icons sbs_icon[NB_SCREENS];
static bool sbs_loaded[NB_SCREENS] = { false };
static bool sbs_title_speaker[NB_SCREENS];

void sb_set_info_vp(enum screen_type screen, OFFSETTYPE(char*) label);

bool sb_set_title_text(const char* title, enum themable_icons icon, enum screen_type screen)
{
    if (screen == SCREEN_MAIN)
        title_time_title(title, icon);
    sbs_title[screen] = title;
    sbs_title_speaker[screen] = false;
    /* Icon_NOICON == -1 which the skin engine wants at position 1, so + 2 */
    sbs_icon[screen] = icon + 2;
    return sbs_has_title[screen];
}

bool sb_set_persistent_title(const char* title, enum themable_icons icon, enum screen_type screen)
{
    if (!title)
        return sb_set_title_text(title, icon, screen);

    strlcpy(sbs_persistent_title[screen], title, sizeof(*sbs_persistent_title));
    return sb_set_title_text((const char *) sbs_persistent_title[screen], icon, screen);
}

void sb_skin_has_title(enum screen_type screen)
{
    sbs_has_title[screen] = true;
}

const char* sb_get_title(enum screen_type screen)
{
    return sbs_has_title[screen] ? sbs_title[screen] : NULL;
}

const char* sb_get_persistent_title(enum screen_type screen)
{
    return (sbs_has_title[screen] &&
            sbs_title[screen] == sbs_persistent_title[screen]) ?
            sbs_title[screen] : NULL;

}

enum themable_icons sb_get_icon(enum screen_type screen)
{
    return sbs_has_title[screen] ? sbs_icon[screen] : Icon_NOICON + 2;
}

void sb_set_title_speaker(enum screen_type screen, bool on)
{
    sbs_title_speaker[screen] = on;
}

bool sb_title_speaker(enum screen_type screen)
{
    return sbs_has_title[screen] && sbs_title_speaker[screen];
}

void sb_process(enum screen_type screen, struct wps_data *data, bool preprocess)
{
    if (preprocess)
    {
        sbs_loaded[screen] = false;
        sbs_has_title[screen] = false;
#ifdef HAVE_QUICKSCREEN
        quickscreen_set_skinned(screen, false); /* Revert to built-in QS UI */
#endif
        viewportmanager_theme_enable(screen, false, NULL);
        return;
    }
    if (data->wps_loaded)
    {
        /* hide the sb's default viewport because it has nasty effect with stuff
        * not part of the statusbar,
        * hence .sbs's without any other vps are unsupported*/
        struct skin_viewport *vp = skin_find_item(VP_DEFAULT_LABEL_STRING, SKIN_FIND_VP, data);
        struct skin_element *tree = SKINOFFSETTOPTR(get_skin_buffer(data), data->tree);
        struct skin_element *next_vp = NULL;
        if (tree) next_vp = SKINOFFSETTOPTR(get_skin_buffer(data), tree->next);

        if (vp)
        {
            if (!next_vp)
            {    /* no second viewport, let parsing fail */
                return;
            }
            /* hide this viewport, forever */
            vp->hidden_flags = VP_NEVER_VISIBLE;
        }
        sb_set_info_vp(screen, VP_DEFAULT_LABEL);
        sbs_loaded[screen] = true;
    }
    viewportmanager_theme_undo(screen, false);
}

static OFFSETTYPE(char*) infovp_label[NB_SCREENS];
static OFFSETTYPE(char*) oldinfovp_label[NB_SCREENS];
void sb_set_info_vp(enum screen_type screen, OFFSETTYPE(char*) label)
{
    infovp_label[screen] = label;
}

/* The lists' viewport as the theme has it now. Not sb_skin_get_info_vp() for
   what the theme's own render asks: that has all of the theme drawn again
   when the viewport has changed, from inside the render that changed it. */
struct viewport *sb_skin_peek_info_vp(enum screen_type screen)
{
    if (sbs_loaded[screen] == false)
        return NULL;
    struct wps_data *data = skin_get_gwps(CUSTOM_STATUSBAR, screen)->data;
    struct skin_viewport *vp = NULL;
    char *label;
    if (infovp_label[screen] == VP_DEFAULT_LABEL)
        label = VP_DEFAULT_LABEL_STRING;
    else
        label = SKINOFFSETTOPTR(get_skin_buffer(data), infovp_label[screen]);
    if (!label)
        return NULL;
    vp = skin_find_item(label, SKIN_FIND_UIVP, data);
    if (!vp)
        return NULL;
    if (vp->parsed_fontid == 1)
        vp->vp.font = screens[screen].getuifont();
    return &vp->vp;
}

static OFFSETTYPE(char*) kept_infovp_label, kept_oldinfovp_label;

void sb_skin_keep_info_vp(void)
{
    kept_infovp_label = infovp_label[SCREEN_MAIN];
    kept_oldinfovp_label = oldinfovp_label[SCREEN_MAIN];
}

void sb_skin_restore_info_vp(void)
{
    infovp_label[SCREEN_MAIN] = kept_infovp_label;
    oldinfovp_label[SCREEN_MAIN] = kept_oldinfovp_label;
}

struct viewport *sb_skin_get_info_vp(enum screen_type screen)
{
    if (sbs_loaded[screen] == false)
        return NULL;
    if (oldinfovp_label[screen] &&
        (oldinfovp_label[screen] != infovp_label[screen]))
    {
        /* UI viewport changed, so force a redraw */
        oldinfovp_label[screen] = infovp_label[screen];
        viewportmanager_theme_enable(screen, false, NULL);
        viewportmanager_theme_undo(screen, true);
    }
    return sb_skin_peek_info_vp(screen);
}

/* Where the title bar's icons begin, in a bar as wide as width over the top
   rows: the leftmost of the viewports shown as last drawn that are in those
   rows only, from the bar's middle on. The title's words are left of it, the
   theme's to say: by the pixels, a long name came too near the play icon to
   tell apart. -1 for none */
int sb_skin_bar_icons(enum screen_type screen, int top, int width)
{
    if (!sbs_loaded[screen])
        return -1;
    struct wps_data *data = skin_get_gwps(CUSTOM_STATUSBAR, screen)->data;
    char *buffer = get_skin_buffer(data);
    int first = -1;
    for (struct skin_element *viewport = SKINOFFSETTOPTR(buffer, data->tree);
         viewport; viewport = SKINOFFSETTOPTR(buffer, viewport->next))
    {
        const struct skin_viewport *svp = SKINOFFSETTOPTR(buffer, viewport->data);
        if (!svp || svp->is_infovp
            || (svp->hidden_flags & (VP_NEVER_VISIBLE | VP_DRAW_HIDDEN)))
            continue;
        const struct viewport *vp = &svp->vp;
        if (vp->y + vp->height <= top && vp->x >= width / 2 && vp->x < width
            && (first < 0 || vp->x < first))
            first = vp->x;
    }
    return first;
}

#if LCD_DEPTH == 16 && LCD_STRIDEFORMAT != VERTICAL_STRIDE
void skin_render(struct gui_wps *gwps, unsigned refresh_mode);

static bool title_bar_drawing;

bool sb_skin_title_bar_drawing(void)
{
    return title_bar_drawing;
}

int sb_skin_title_bar(const char *title, fb_data *out, int max_rows)
{
    if (!sbs_loaded[SCREEN_MAIN] || !sbs_has_title[SCREEN_MAIN])
        return 0;
    const int rows = ui_theme_status_rows();
    if (rows <= 0 || rows >= LCD_HEIGHT)
        return 0;
    if (!out)
        return rows;
    struct gui_wps *gwps = skin_get_gwps(CUSTOM_STATUSBAR, SCREEN_MAIN);
    fb_data *keep = transition_spare();
    if (rows > max_rows || !keep || !gwps->data->wps_loaded)
        return 0;

    /* no other thread's update shows what is drawn here meanwhile */
    lcd_own_updates(true);
    struct viewport *last = lcd_set_viewport(NULL);
    for (int y = 0; y < LCD_HEIGHT; y++)
        memcpy(keep + y * LCD_WIDTH, FBADDR(0, y), LCD_WIDTH * sizeof(fb_data));
    fb_data *const backdrop = lcd_get_backdrop();
    const bool was_wide = menu_wide();
    const char *const was_title = sbs_title[SCREEN_MAIN];
    const enum themable_icons was_icon = sbs_icon[SCREEN_MAIN];
    const OFFSETTYPE(char*) was_info = infovp_label[SCREEN_MAIN];

    /* in its wide form, the title's own, without an icon, as set by
       sb_set_title_text(), and never the title's time in its place, as a
       stock iPod's Cover Flow keeps its name: the time's token reads false
       meanwhile (sb_skin_title_bar_drawing()), the time's state
       (title_time.c) left the screen's under it */
    menu_set_wide_later(true);
    sbs_title[SCREEN_MAIN] = title;
    sbs_icon[SCREEN_MAIN] = Icon_NOICON + 2;
    title_bar_drawing = true;
    /* once for its views as it shows them now, the lists' too; then on the
       bar's ground, as the theme's around the lists (viewport.c's
       toggle_theme()), the backdrop's where it has one: what the skin
       leaves undrawn in the bar */
    skin_render(gwps, SKIN_REFRESH_ALL);
    struct viewport *info = sb_skin_peek_info_vp(SCREEN_MAIN);
    if (info)
    {
        struct viewport ground = *info;
        ground.x = 0;
        ground.y = 0;
        ground.width = LCD_WIDTH;
        ground.height = rows;
        skin_backdrop_show(skin_shown_backdrop(gwps->data));
        lcd_set_viewport(&ground);
        lcd_clear_viewport();
        lcd_set_viewport(NULL);
    }
    skin_render(gwps, SKIN_REFRESH_ALL);
    title_bar_drawing = false;
    for (int y = 0; y < rows; y++)
        memcpy(out + y * LCD_WIDTH, FBADDR(0, y), LCD_WIDTH * sizeof(fb_data));
    /* nothing of it to scroll on over the plugin's screen */
    lcd_scroll_stop();

    sbs_title[SCREEN_MAIN] = was_title;
    sbs_icon[SCREEN_MAIN] = was_icon;
    infovp_label[SCREEN_MAIN] = was_info;
    menu_set_wide_later(was_wide);
    if (backdrop)
        lcd_set_backdrop(backdrop);
    else
        skin_backdrop_show(-1);
    for (int y = 0; y < LCD_HEIGHT; y++)
        memcpy(FBADDR(0, y), keep + y * LCD_WIDTH, LCD_WIDTH * sizeof(fb_data));
    lcd_set_viewport(last);
    lcd_own_updates(false);
    return rows;
}
#endif

#if (LCD_DEPTH > 1) || (defined(HAVE_REMOTE_LCD) && LCD_REMOTE_DEPTH > 1)
int sb_get_backdrop(enum screen_type screen)
{
    struct wps_data *data = skin_get_gwps(CUSTOM_STATUSBAR, screen)->data;
    if (data->wps_loaded)
        return skin_shown_backdrop(data);
    else
        return -1;
}
#else
int sb_get_backdrop(enum screen_type screen)
{
    (void) screen;
    return -1;
}
#endif
static bool force_waiting[NB_SCREENS];
void sb_skin_update(enum screen_type screen, bool force)
{
    struct wps_data *data = skin_get_gwps(CUSTOM_STATUSBAR, screen)->data;
    static long next_update[NB_SCREENS];
    int i = screen;
    if (!data->wps_loaded)
        return;
#ifdef HAVE_POPUPS
    /* not over a popup past the list, on the theme's pane or its status
       line, while it's on the screen untouched: a popup drawn again in
       place, as a question waits, is drawn only inside (gui/popup.c) */
    if (screen == SCREEN_MAIN && popup_over_theme())
        return;
#endif
    if (TIME_AFTER(current_tick, next_update[i]) || force ||
        force_waiting[i])
    {
        force_waiting[i] = false;
#if defined(HAVE_LCD_ENABLE) || defined(HAVE_LCD_SLEEP)
        /* currently, all remotes are readable without backlight
         * so still update those */
        if (lcd_active() || (i != SCREEN_MAIN))
#endif
        {
            if (force)
                skin_request_full_update(CUSTOM_STATUSBAR);
            skin_update(CUSTOM_STATUSBAR, screen, SKIN_REFRESH_NON_STATIC);
        }
        next_update[i] = current_tick + update_delay; /* don't update too often */
    }
}

void do_sbs_update_callback(unsigned short id, void *param)
{
    (void)id;
    (void)param;
    /* the WPS handles changing the actual id3 data in the id3 pointers
     * we imported, we just want a full update */
    skin_request_full_update(CUSTOM_STATUSBAR);
    FOR_NB_SCREENS(i)
        force_waiting[i] = true;
    /* force timeout in wps main loop, so that the update is instantly */
    button_queue_post(BUTTON_NONE, 0);
}

void sb_skin_set_update_delay(int delay)
{
    update_delay = delay;
}

void sb_skin_force_next_update(void)
{
    FOR_NB_SCREENS(i)
        force_waiting[i] = true;
}

/* This creates and loads a ".sbs" based on the user settings for:
 *  - regular statusbar
 *  - colours
 *  - ui viewport
 *  - backdrop
 */
char* sb_create_from_settings(enum screen_type screen)
{
    static char buf[128];
    char *ptr, *ptr2;
    int len, remaining = sizeof(buf);
    int bar_position = statusbar_position(screen);
    ptr = buf;
    ptr[0] = '\0';

    /* setup the inbuilt statusbar */
    if (bar_position != STATUSBAR_OFF)
    {
        int y = 0, height = STATUSBAR_HEIGHT;
        if (bar_position == STATUSBAR_BOTTOM)
        {
            y = screens[screen].lcdheight - STATUSBAR_HEIGHT;
        }
        len = snprintf(ptr, remaining, "%%V(0,%d,-,%d,0)\n%%wi\n",
                       y, height);
        remaining -= len;
        ptr += len;
    }
    /* %Vi viewport, colours handled by the parser */
#if NB_SCREENS > 1
    if (screen == SCREEN_REMOTE)
        ptr2 = global_settings.remote_ui_vp_config;
    else
#endif
        ptr2 = global_settings.ui_vp_config;

    if (ptr2[0] && ptr2[0] != '-') /* from ui viewport setting */
    {
        char *comma = ptr;
        int param_count = 0;
        len = snprintf(ptr, remaining, "%%ax%%Vi(-,%s)\n", ptr2);
        /* The config put the colours at the end of the viewport,
         * they need to be stripped for the skin code though */
        do {
            param_count++;
            comma = strchr(comma+1, ',');

        } while (comma && param_count < 6);
        if (comma && strchr(comma+1, ','))
        {
            char *end = comma;
            char fg[8], bg[8];
            int i = 0;
            comma++;
            while (*comma != ',' && i < (int) sizeof(fg) - 1)
                fg[i++] = *comma++;
            fg[i] = '\0'; comma++; i=0;
            while (*comma != ')'  && i < (int) sizeof(bg) - 1)
                bg[i++] = *comma++;
            bg[i] = '\0';
            len += snprintf(end, remaining-len, ") %%Vf(%s) %%Vb(%s)\n", fg, bg);
        }
        else
        {
            ptr2[0] = '-';
            ptr2[1] = '\0';
        }
    }

    if (!ptr2[0] || ptr2[0] == '-')
    {
        int y = 0, height;
        switch (bar_position)
        {
            case STATUSBAR_TOP:
                y = STATUSBAR_HEIGHT;
                /* Fallthrough */
            case STATUSBAR_BOTTOM:
                height = screens[screen].lcdheight - STATUSBAR_HEIGHT;
                break;
            default:
                height = screens[screen].lcdheight;
        }
        len = snprintf(ptr, remaining, "%%ax%%Vi(-,0,%d,-,%d,1)\n",
                       y, height);
    }
    return buf;
}

void sb_skin_init(void)
{
    FOR_NB_SCREENS(i)
    {
        oldinfovp_label[i] = VP_DEFAULT_LABEL;
    }
}

#ifdef HAVE_TOUCHSCREEN
static bool bypass_sb_touchregions = true;
void sb_bypass_touchregions(bool enable)
{
    bypass_sb_touchregions = enable;
}

int sb_touch_to_button(int context)
{
    static int last_context = -1;
    int button, offset;
    if (bypass_sb_touchregions)
        return ACTION_TOUCHSCREEN;

    struct gui_wps *gwps = skin_get_gwps(CUSTOM_STATUSBAR, SCREEN_MAIN);
    if (last_context != context)
        skin_disarm_touchregions(gwps);
    last_context = context;

    button = skin_get_touchaction(gwps, &offset);
    switch (button)
    {
#ifdef HAVE_VOLUME_IN_LIST
        case ACTION_WPS_VOLUP:
            return ACTION_LIST_VOLUP;
        case ACTION_WPS_VOLDOWN:
            return ACTION_LIST_VOLDOWN;
#endif
        /* TODO */
    }
    return button;
}
#endif
