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
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <ctype.h>
#include "strlcat.h"

#include "config.h"
#include "core_alloc.h"
#include "kernel.h"
#include "appevents.h"
#include "button.h"
#include "statusbar-skinned.h"
#ifdef HAVE_ALBUMART
#include "albumart.h"
#endif
#include "settings.h"
#include "line.h"
#include "scroll_engine.h"
#include "gui/ui_theme.h"
#include "skin_display.h"
#include "menu_cover.h"
#include "skin_engine.h"
#include "cover_palette.h"
#include "skin_parser.h"
#include "tag_table.h"
#include "skin_scan.h"
#if CONFIG_TUNER
#include "radio.h"
#endif
#include "viewport.h"
#include "cuesheet.h"
#include "language.h"
#include "playback.h"
#include "playlist.h"
#include "root_menu.h"
#include "misc.h"
#include "list.h"
#include "wps.h"
#include "strmemccpy.h"
#include "cover_caution.h"
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
#include "pane_clock.h"
#include "menu_slideshow.h"
#endif

#define MAX_LINE 1024

struct skin_draw_info {
    struct gui_wps *gwps;
    struct skin_viewport *skin_vp;
    int line_number;
    unsigned long refresh_type;
    struct line_desc line_desc;

    char* cur_align_start;
    struct align_pos align;
    bool no_line_break;
    bool line_scrolls;
    bool line_cut; /* %nx */
    int line_dy; /* %ny(n) */
    bool line_badge; /* %iE of an explicit song */
    bool force_redraw;

    char *buf;
    size_t buf_size;

    int offset; /* used by the playlist viewer */

    /* the bars of the line, to draw again if it's cleared */
    struct progressbar *bars[4];
    int bar_count;
    /* the list's title (%Lt) with the speaker after it (sb_title_speaker()) */
    bool line_speaker;
};

extern void sb_set_info_vp(enum screen_type screen, OFFSETTYPE(char*) label);

typedef bool (*skin_render_func)(struct skin_element* alternator, struct skin_draw_info *info);
bool skin_render_alternator(struct skin_element* alternator, struct skin_draw_info *info);

static void skin_render_playlistviewer(struct playlistviewer* viewer,
                                       struct gui_wps *gwps,
                                       struct skin_viewport* skin_viewport,
                                       unsigned long refresh_type);

static char* skin_buffer;

static inline struct skin_element*
get_child(OFFSETTYPE(struct skin_element**) children, int child)
{
    OFFSETTYPE(struct skin_element*) *kids = SKINOFFSETTOPTR(skin_buffer, children);
    return SKINOFFSETTOPTR(skin_buffer, kids[child]);
}


#ifdef HAVE_ALBUMART
/* the album art a %Cd shows and its playback slot, see wps_data.albumart2 */
static struct skin_albumart *token_albumart(struct wps_data *data,
                                            struct wps_token *token, int *slot)
{
    if (token->value.i == 2)
    {
        *slot = data->playback_aa_slot2;
        return SKINOFFSETTOPTR(skin_buffer, data->albumart2);
    }
    *slot = data->playback_aa_slot;
    return SKINOFFSETTOPTR(skin_buffer, data->albumart);
}
#endif

static bool do_non_text_tags(struct gui_wps *gwps, struct skin_draw_info *info,
                             struct skin_element *element)
{
    struct wps_token *token = (struct wps_token *)SKINOFFSETTOPTR(skin_buffer, element->data);
    if (!token) return false;
    struct skin_viewport *skin_vp = info->skin_vp;
    struct wps_data *data = gwps->data;
    bool do_refresh = (element->tag->flags & info->refresh_type) > 0;

    switch (token->type)
    {
#if (LCD_DEPTH > 1) || (defined(HAVE_REMOTE_LCD) && (LCD_REMOTE_DEPTH > 1))
        case SKIN_TOKEN_VIEWPORT_BGCOLOUR:
        case SKIN_TOKEN_VIEWPORT_FGCOLOUR:
        {
            struct viewport_colour *col = SKINOFFSETTOPTR(skin_buffer, token->value.data);
            if (!col) return false;
            if (token->type == SKIN_TOKEN_VIEWPORT_FGCOLOUR)
            {
                skin_vp->vp.fg_pattern = ui_theme_skin_text(col->colour);
#ifdef HAVE_ALBUMART
                if (cover_palette_get()
                    && data == skin_get_gwps(WPS, SCREEN_MAIN)->data)
                    skin_vp->vp.fg_pattern = cover_palette_text_colour_in(col->colour,
                                                                          &skin_vp->vp);
                else if (data == skin_get_gwps(CUSTOM_STATUSBAR, SCREEN_MAIN)->data)
                    skin_vp->vp.fg_pattern = cover_palette_status_text(
                        skin_vp->vp.fg_pattern, &skin_vp->vp);
#endif
            }
            else
                skin_vp->vp.bg_pattern = skin_surface(data, &skin_vp->vp, col->colour);
            skin_vp->fgbg_changed = true;
        }
        break;
        case SKIN_TOKEN_VIEWPORT_TEXTSTYLE:
        {
            struct line_desc *data = SKINOFFSETTOPTR(skin_buffer, token->value.data);
            struct line_desc *linedes = &info->line_desc;
            if (!data || !linedes) return false;
            /* gradient colors are handled with a separate tag
             * (SKIN_TOKEN_VIEWPORT_GRADIENT_SETUP, see below). since it may
             * come before the text style tag color fields need to be preserved */
            if (data->style & STYLE_GRADIENT)
            {
                unsigned tc  = linedes->text_color,
                         lc  = linedes->line_color,
                         lec = linedes->line_end_color;
                *linedes = *data;
                linedes->text_color     = tc;
                linedes->line_color     = lc;
                linedes->line_end_color = lec;
            }
            else
                *linedes = *data;
        }
        break;
#endif
#ifdef HAVE_LCD_COLOR
        case SKIN_TOKEN_VIEWPORT_GRADIENT_SETUP:
        {
            struct gradient_config *cfg = SKINOFFSETTOPTR(skin_buffer, token->value.data);
            struct line_desc *linedes = &info->line_desc;
            if (!cfg || !linedes) return false;
            linedes->text_color     = cfg->text;
            linedes->line_color     = cfg->start;
            linedes->line_end_color = cfg->end;
        }
        break;
#endif
        case SKIN_TOKEN_VIEWPORT_ENABLE:
        {
            char *label = SKINOFFSETTOPTR(skin_buffer, token->value.data);
            char temp = VP_DRAW_HIDEABLE;
            struct skin_element *viewport = SKINOFFSETTOPTR(skin_buffer, gwps->data->tree);
            while (viewport)
            {
                struct skin_viewport *skinvp = SKINOFFSETTOPTR(skin_buffer, viewport->data);

                if (skinvp) {
                    char *vplabel = SKINOFFSETTOPTR(skin_buffer, skinvp->label);
                    if (skinvp->label == VP_DEFAULT_LABEL)
                        vplabel = VP_DEFAULT_LABEL_STRING;
                    if (vplabel && !skinvp->is_infovp &&
                        !strcmp(vplabel, label))
                    {
                        if (skinvp->hidden_flags&VP_DRAW_HIDDEN)
                        {
                            temp |= VP_DRAW_WASHIDDEN;
                        }
                        skinvp->hidden_flags = temp;
                    }
                }
                viewport = SKINOFFSETTOPTR(skin_buffer, viewport->next);
            }
        }
        break;
        case SKIN_TOKEN_LIST_ITEM_CFG:
            skinlist_set_cfg(gwps->display->screen_type,
                                SKINOFFSETTOPTR(skin_buffer, token->value.data));
            break;
        case SKIN_TOKEN_UIVIEWPORT_ENABLE:
            sb_set_info_vp(gwps->display->screen_type, token->value.data);
            break;
        case SKIN_TOKEN_PEAKMETER:
            data->peak_meter_enabled = true;
            if (do_refresh)
                draw_peakmeters(gwps, info->line_number, &skin_vp->vp);
            break;
        case SKIN_TOKEN_DRAWRECTANGLE:
            if (do_refresh)
            {
                struct draw_rectangle *rect =
                        SKINOFFSETTOPTR(skin_buffer, token->value.data);
                if (!rect) break;
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16) && defined(UI_THEME_HAS_CLASSIC_5G)
                /* Classic (5G)'s main WPS, the only built-in skin with %dr:
                   there a rectangle of one colour is a mask, a ground or a
                   frame on the backdrop, so it takes the cover's colours as
                   the backdrop does while they're on the whole screen
                   (cover_palette_fill_rect()). Any other theme's %dr, which
                   a skin may use as ink, keeps its colour */
                if (rect->start_colour == rect->end_colour
                    && global_settings.ui_theme == UI_THEME_CLASSIC_5G
                    && data == skin_get_gwps(WPS, SCREEN_MAIN)->data
                    && cover_palette_fill_rect(gwps->display, rect->x, rect->y,
                                               rect->width, rect->height,
                                               rect->start_colour))
                    break;
#endif
#ifdef HAVE_LCD_COLOR
                if (rect->start_colour != rect->end_colour &&
                    gwps->display->screen_type == SCREEN_MAIN)
                {
                    gwps->display->gradient_fillrect(rect->x, rect->y, rect->width,
                        rect->height, rect->start_colour, rect->end_colour);
                }
                else
#endif
                {
#if LCD_DEPTH > 1
                    unsigned backup = skin_vp->vp.fg_pattern;
                    skin_vp->vp.fg_pattern = rect->start_colour;
#endif
                    gwps->display->fillrect(rect->x, rect->y, rect->width,
                        rect->height);
#if LCD_DEPTH > 1
                    skin_vp->vp.fg_pattern = backup;
#endif
                }
            }
            break;
        case SKIN_TOKEN_PEAKMETER_LEFTBAR:
        case SKIN_TOKEN_PEAKMETER_RIGHTBAR:
            data->peak_meter_enabled = true;
            /* fall through to the progressbar code */
        case SKIN_TOKEN_VOLUMEBAR:
        case SKIN_TOKEN_BATTERY_PERCENTBAR:
        case SKIN_TOKEN_DISK_USEDBAR:
        case SKIN_TOKEN_PLAYLIST_PERCENTBAR:
        case SKIN_TOKEN_SETTINGBAR:
        case SKIN_TOKEN_PROGRESSBAR:
        case SKIN_TOKEN_PLAYLIST_PROGRESSBAR:
        case SKIN_TOKEN_TUNER_RSSI_BAR:
        case SKIN_TOKEN_LIST_SCROLLBAR:
        case SKIN_TOKEN_SPEED_VIEW_BAR:
        {
            struct progressbar *bar = (struct progressbar*)SKINOFFSETTOPTR(skin_buffer, token->value.data);
            if (do_refresh)
                draw_progressbar(gwps, info->skin_vp, info->line_number, bar);
            /* this update's or not, the clear of its line takes it */
            if (info->bar_count < (int)ARRAYLEN(info->bars))
                info->bars[info->bar_count++] = bar;
        }
        break;
        case SKIN_TOKEN_FORMAT_BITRATE:
            if (do_refresh)
                draw_format_bitrate(gwps, info->skin_vp);
            break;
        case SKIN_TOKEN_DISK_RING:
            if (do_refresh)
                draw_disk_ring(gwps);
            break;
        case SKIN_TOKEN_VOLUME_KNOB:
            if (do_refresh)
                draw_volume_knob(gwps);
            break;
        case SKIN_TOKEN_SPEED_VIEW_KNOB:
            if (do_refresh)
                draw_speed_view_knob(gwps, SKINOFFSETTOPTR(skin_buffer, token->value.data));
            break;
        case SKIN_TOKEN_VOLUME_LOCK:
            if (do_refresh)
                draw_volume_lock(gwps, SKINOFFSETTOPTR(skin_buffer, token->value.data));
            break;
        case SKIN_TOKEN_ROUND_CORNERS:
        {
            struct screen *display = gwps->display;
            struct viewport *vp = *display->current_viewport;
#ifdef HAVE_ALBUMART
            /* at every update too: a cover's placeholder keeps its images
               for when it is drawn whole */
            if (skin_cover_placeholder(gwps, vp, do_refresh))
                break;
#endif
#ifdef HAVE_LCD_COLOR
            /* rounded in the theme's ground; a greyscale screen has none
               (line.c round_corners()) */
            if (do_refresh)
            {
                const unsigned tile = vp->bg_pattern;
                vp->bg_pattern = global_settings.bg_color;
                line_round_corners(display, 0, 0, vp->width, vp->height,
                                   ui_metric(UI_METRIC_COVER_RADIUS));
                vp->bg_pattern = tile;
            }
#endif
            break;
        }
        case SKIN_TOKEN_IMAGE_DISPLAY:
        {
            struct gui_img *img = SKINOFFSETTOPTR(skin_buffer, token->value.data);
            if (img && img->loaded && do_refresh)
                img->display = 0;
        }
        break;
        case SKIN_TOKEN_IMAGE_DISPLAY_LISTICON:
        case SKIN_TOKEN_IMAGE_PRELOAD_DISPLAY:
        case SKIN_TOKEN_IMAGE_DISPLAY_9SEGMENT:
        {
            struct image_display *id = SKINOFFSETTOPTR(skin_buffer, token->value.data);
            if (!id) break;
            const char* label = SKINOFFSETTOPTR(skin_buffer, id->label);
            struct gui_img *img = skin_find_item(label,SKIN_FIND_IMAGE, data);
            /* a note's rows, and a large sign's (%xG), are blended over
               the ground: only when its viewport is drawn whole, cleared
               before, not at every update of it; nothing else draws in its
               place between */
            if (img && (img->note || img->glass)
                && !(info->refresh_type & SKIN_REFRESH_STATIC))
                break;
            if (img && img->loaded)
            {
                if (SKINOFFSETTOPTR(skin_buffer, id->token) == NULL)
                {
                    img->display = id->subimage;
                }
                else
                {
                    char buf[16];
                    const char *out;
                    int a = img->num_subimages;
                    out = get_token_value(gwps, SKINOFFSETTOPTR(skin_buffer, id->token),
                            info->offset, buf, sizeof(buf), &a);

                    /* NOTE: get_token_value() returns values starting at 1! */
                    if (a == -1)
                        a = (out && *out) ? 1 : 2;
                    if (token->type == SKIN_TOKEN_IMAGE_DISPLAY_LISTICON)
                        a -= 2; /* 2 is added in statusbar-skinned.c! */
                    else
                        a--;
                    a += id->offset;

                    /* Clear the image, as in conditionals */
                    clear_image_pos(gwps, img);

                    /* If the token returned a value which is higher than
                     * the amount of subimages, don't draw it. */
                    if (a >= 0 && a < img->num_subimages)
                    {
                        img->display = a;
                    }
                }
            }
            break;
        }
#ifdef HAVE_ALBUMART
        case SKIN_TOKEN_ALBUMART_DISPLAY:
        {
            /* now draw the AA */
            if (do_refresh)
            {
                int slot;
                struct skin_albumart *aa = token_albumart(data, token, &slot);
                if (aa)
                {
                    int handle = playback_current_aa_hid(slot);
#if CONFIG_TUNER
                    if (in_radio_screen() || (get_radio_status() != FMRADIO_OFF))
                    {
                        struct dim dim = {aa->width, aa->height};
                        handle = radio_get_art_hid(&dim);
                    }
#endif
                    aa->draw_handle = skin_art_handle(data, token->value.i == 2,
                                                      handle);
                }
            }
            break;
        }
#endif
        case SKIN_TOKEN_DRAW_INBUILTBAR:
            gui_statusbar_draw(&(statusbars.statusbars[gwps->display->screen_type]),
                               info->refresh_type == SKIN_REFRESH_ALL,
                               SKINOFFSETTOPTR(skin_buffer, token->value.data));
            break;
        case SKIN_TOKEN_VIEWPORT_CUSTOMLIST:
            if (do_refresh)
                skin_render_playlistviewer(SKINOFFSETTOPTR(skin_buffer, token->value.data), gwps,
                                           info->skin_vp, info->refresh_type);
            break;
#ifdef HAVE_SKIN_VARIABLES
        case SKIN_TOKEN_VAR_SET:
            {
                struct skin_var_changer *data = SKINOFFSETTOPTR(skin_buffer, token->value.data);
                struct skin_var *var = SKINOFFSETTOPTR(skin_buffer, data->var);
                if (data->direct)
                    var->value = data->newval;
                else
                {
                    var->value += data->newval;
                    if (data->max)
                    {
                        if (var->value > data->max)
                            var->value = 1;
                        else if (var->value < 1)
                            var->value = data->max;
                    }
                }
                if (var->value < 1)
                    var->value = 1;
                var->last_changed = current_tick;
            }
            break;
#endif
        default:
            return false;
    }
    return true;
}

/* A viewport of the status-bar skin that lies over the lists' area has been
   cleared as it was hidden: on an update that isn't of the whole skin the
   list under it would stay wiped, as a selected row's end under the strip
   beside the main menu's cover when the cover goes */
static bool ui_overdrawn;

static void note_ui_overdrawn(const struct gui_wps *gwps, const struct viewport *vp)
{
    if (gwps->display->screen_type != SCREEN_MAIN
        || gwps->data != skin_get_gwps(CUSTOM_STATUSBAR, SCREEN_MAIN)->data)
        return;
    const struct viewport *ui = sb_skin_peek_info_vp(SCREEN_MAIN);
    if (ui && vp->x < ui->x + ui->width && ui->x < vp->x + vp->width
        && vp->y < ui->y + ui->height && ui->y < vp->y + vp->height)
        ui_overdrawn = true;
}

static void do_tags_in_hidden_conditional(struct skin_element* branch,
                                          struct skin_draw_info *info)
{
    struct gui_wps *gwps = info->gwps;
    struct wps_data *data = gwps->data;

    /* Tags here are ones which need to be "turned off" or cleared
     * if they are in a conditional branch which isnt being used */
    if (branch->type == LINE_ALTERNATOR)
    {
        int i;
        for (i=0; i<branch->children_count; i++)
        {
            do_tags_in_hidden_conditional(get_child(branch->children, i), info);
        }
    }
    else if (branch->type == LINE && branch->children_count)
    {
        struct skin_element *child = get_child(branch->children, 0);
        struct wps_token *token;
        while (child)
        {
            if (child->type == CONDITIONAL)
            {
                int i;
                for (i=0; i<child->children_count; i++)
                {
                    do_tags_in_hidden_conditional(get_child(child->children, i), info);
                }
                goto skip;
            }
            else if (child->type != TAG || !SKINOFFSETTOPTR(skin_buffer, child->data))
            {
                goto skip;
            }

            token = (struct wps_token *)SKINOFFSETTOPTR(skin_buffer, child->data);

            /* clear all pictures in the conditional and nested ones */
            if (token->type == SKIN_TOKEN_IMAGE_PRELOAD_DISPLAY)
            {
                struct image_display *id = SKINOFFSETTOPTR(skin_buffer, token->value.data);
                if (!id) goto skip;

                struct gui_img *img = skin_find_item(SKINOFFSETTOPTR(skin_buffer, id->label),
                                                     SKIN_FIND_IMAGE, data);
                clear_image_pos(gwps, img);
            }
            else if (token->type == SKIN_TOKEN_PEAKMETER)
            {
                data->peak_meter_enabled = false;
            }
            else if (token->type == SKIN_TOKEN_VIEWPORT_ENABLE)
            {
                char *label = SKINOFFSETTOPTR(skin_buffer, token->value.data);
                struct skin_element *viewport;
                for (viewport = SKINOFFSETTOPTR(skin_buffer, data->tree);
                     viewport;
                     viewport = SKINOFFSETTOPTR(skin_buffer, viewport->next))
                {
                    struct skin_viewport *skin_viewport = SKINOFFSETTOPTR(skin_buffer, viewport->data);
                    if (!skin_viewport) continue;
                    char *vplabel = SKINOFFSETTOPTR(skin_buffer, skin_viewport->label);
                    if (skin_viewport->label == VP_DEFAULT_LABEL)
                        vplabel = VP_DEFAULT_LABEL_STRING;
                    if (vplabel && strcmp(vplabel, label))
                        continue;
                    if (skin_viewport->hidden_flags&VP_NEVER_VISIBLE)
                    {
                        continue;
                    }
                    if (skin_viewport->hidden_flags&VP_DRAW_HIDEABLE)
                    {
                        if (skin_viewport->hidden_flags&VP_DRAW_HIDDEN)
                            skin_viewport->hidden_flags |= VP_DRAW_WASHIDDEN;
                        else
                        {
                            menu_cover_hidden(&skin_viewport->vp);
#ifdef HAVE_ALBUMART
                            skin_cover_hidden(gwps, &skin_viewport->vp);
#endif
#if (LCD_DEPTH > 1) || (defined(HAVE_REMOTE_LCD) && (LCD_REMOTE_DEPTH > 1))
                            if (skin_viewport->output_to_backdrop_buffer)
                            {
                                skin_backdrop_set_buffer(data->backdrop_id, skin_viewport);
                                skin_backdrop_show(-1);
                            }

                            gwps->display->set_viewport_ex(&skin_viewport->vp, VP_FLAG_VP_SET_CLEAN);
                            gwps->display->clear_viewport();
                            gwps->display->set_viewport_ex(&info->skin_vp->vp, VP_FLAG_VP_SET_CLEAN);

                            if (skin_viewport->output_to_backdrop_buffer)
                            {
                                skin_backdrop_set_buffer(-1, skin_viewport);
                                skin_backdrop_show(skin_shown_backdrop(data));
                            }
#else
                            gwps->display->set_viewport_ex(&skin_viewport->vp, VP_FLAG_VP_SET_CLEAN);
                            gwps->display->clear_viewport();
                            gwps->display->set_viewport_ex(&info->skin_vp->vp, VP_FLAG_VP_SET_CLEAN);
#endif
                            skin_viewport->hidden_flags |= VP_DRAW_HIDDEN;
                            note_ui_overdrawn(gwps, &skin_viewport->vp);
                        }
                    }
                }
            }
#ifdef HAVE_ALBUMART
            else if (token->type == SKIN_TOKEN_ALBUMART_DISPLAY)
            {
                int slot;
                struct skin_albumart *aa = token_albumart(data, token, &slot);
                draw_album_art(gwps, aa, playback_current_aa_hid(slot), true);
            }
#endif
        skip:
            child = SKINOFFSETTOPTR(skin_buffer, child->next);
        }
    }
}

static void fix_line_alignment(struct skin_draw_info *info, struct skin_element *element)
{
    struct align_pos *align = &info->align;
    char *cur_pos = info->cur_align_start + strlen(info->cur_align_start);
    char *next_pos = cur_pos + 1;
    switch (element->tag->type)
    {
        case SKIN_TOKEN_ALIGN_LEFT:
            align->left = next_pos;
            break;
        case SKIN_TOKEN_ALIGN_LEFT_RTL:
            if (UNLIKELY(lang_is_rtl()))
                align->right = next_pos;
            else
                align->left = next_pos;
            break;
        case SKIN_TOKEN_ALIGN_CENTER:
            align->center = next_pos;
            break;
        case SKIN_TOKEN_ALIGN_RIGHT:
            align->right = next_pos;
            break;
        case SKIN_TOKEN_ALIGN_RIGHT_RTL:
            if (UNLIKELY(lang_is_rtl()))
                align->left = next_pos;
            else
                align->right = next_pos;
            break;
        default:
            return;
    }
    info->cur_align_start = next_pos;
    *cur_pos = '\0';
    *next_pos = '\0';
}

/* Draw a LINE element onto the display */
static bool skin_render_line(struct skin_element* line, struct skin_draw_info *info)
{
    bool needs_update = false;

    int last_value, value;

    if (line->children_count == 0)
        return false; /* empty line, do nothing */

    struct skin_element *child = get_child(line->children, 0);
    struct conditional *conditional;
    skin_render_func func = skin_render_line;
    int old_refresh_mode = info->refresh_type;
    while (child)
    {
        switch (child->type)
        {
            case CONDITIONAL:
                conditional = SKINOFFSETTOPTR(skin_buffer, child->data);
                if (!conditional) break;
                last_value = conditional->last_value;
                value = evaluate_conditional(info->gwps, info->offset,
                                             conditional, child->children_count);
                conditional->last_value = value;
                if (child->children_count == 1)
                {
                    /* special handling so
                     * %?aa<true> and %?<true|false> need special handlng here */

                    if (value == -1) /* tag is false */
                    {
                        /* we are in a false branch of a %?aa<true> conditional */
                        if (last_value == 0)
                            do_tags_in_hidden_conditional(get_child(child->children, 0), info);
                        break;
                    }
                }
                else
                {
                    if (last_value >= 0 && value != last_value && last_value < child->children_count)
                        do_tags_in_hidden_conditional(get_child(child->children, last_value), info);
                }

                struct skin_element* se_child =  get_child(child->children, value);
                if (se_child->type == LINE_ALTERNATOR)
                {
                    func = skin_render_alternator;
                }
                else if (se_child->type == LINE)
                    func = skin_render_line;

                if (value != last_value)
                {
                    info->refresh_type = SKIN_REFRESH_ALL;
                    info->force_redraw = true;
                }

                if (func(se_child, info))
                    needs_update = true;
                else
                    needs_update = needs_update || (last_value != value);

                info->refresh_type = old_refresh_mode;
                break;
            case TAG:
                if (child->tag->flags & NOBREAK)
                    info->no_line_break = true;
                if (child->tag->type == SKIN_TOKEN_SUBLINE_SCROLL)
                    info->line_scrolls = true;
                if (child->tag->type == SKIN_TOKEN_LINE_CUT)
                    info->line_cut = true;
                if (child->tag->type == SKIN_TOKEN_LINE_TEXT_DY)
                {
                    /* no text: where the line's text goes, from its row's
                       middle; text_dy is an int8_t */
                    struct wps_token *token = SKINOFFSETTOPTR(skin_buffer, child->data);
                    if (token)
                        info->line_dy = MIN(MAX(token->value.l, -64), 64);
                    break;
                }
                if (child->tag->type == SKIN_TOKEN_METADATA_EXPLICIT)
                {
                    /* no text: the badge after the line's, for its song */
                    char badge[2];
                    struct wps_token *token = SKINOFFSETTOPTR(skin_buffer, child->data);
                    if (token && get_token_value(info->gwps, token, info->offset,
                                                 badge, sizeof(badge), NULL))
                        info->line_badge = true;
                    break;
                }
                if (child->tag->type == SKIN_TOKEN_LIST_TITLE_TEXT
                    && sb_title_speaker(info->gwps->display->screen_type))
                    info->line_speaker = true;

                fix_line_alignment(info, child);

                if (!SKINOFFSETTOPTR(skin_buffer, child->data))
                {
                    break;
                }

                if (!do_non_text_tags(info->gwps, info, child))
                {
                    size_t used = strlen(info->cur_align_start);
                    char *bufstart = info->cur_align_start + used;
                    size_t bufsz = info->buf_size - used;

                    const char *valuestr = get_token_value(info->gwps,
                                               SKINOFFSETTOPTR(skin_buffer, child->data),
                                               info->offset, bufstart, bufsz, NULL);
                    if (valuestr)
                    {
#if CONFIG_RTC
                        if (child->tag->flags&SKIN_RTC_REFRESH)
                            needs_update = needs_update || info->refresh_type&SKIN_REFRESH_DYNAMIC;
#endif
                        needs_update = needs_update ||
                                ((child->tag->flags&info->refresh_type)!=0);
                        if (valuestr != bufstart)
                        {
                            strmemccpy(bufstart, valuestr, bufsz);
                        }
                    }
                    else
                        bufstart[0] = '\0';
                }
                break;
            case TEXT:
                strlcat(info->cur_align_start, SKINOFFSETTOPTR(skin_buffer, child->data),
                        info->buf_size - (info->cur_align_start-info->buf));
                needs_update = needs_update ||
                                (info->refresh_type&SKIN_REFRESH_STATIC) != 0;
                break;
            case COMMENT:
            default:
                break;
        }

        child = SKINOFFSETTOPTR(skin_buffer, child->next);
    }
    return needs_update;
}

static int get_subline_timeout(struct gui_wps *gwps, struct skin_element* line)
{
    struct skin_element *element=line;
    struct wps_token *token = NULL;
    int retval = DEFAULT_SUBLINE_TIME_MULTIPLIER*TIMEOUT_UNIT;
    if (element->type == LINE)
    {
        if (element->children_count == 0)
            return retval; /* empty line, so force redraw */
        element = get_child(element->children, 0);
    }
    while (element)
    {
        int type = element->type;
        if (type == TAG && element->tag->type == SKIN_TOKEN_SUBLINE_TIMEOUT)
        {
            token = SKINOFFSETTOPTR(skin_buffer, element->data);
            if (token)
            {
                if (token->type == SKIN_TOKEN_SUBLINE_TIMEOUT_HIDE)
                {
                    struct wps_subline_timeout *st;
                    st = SKINOFFSETTOPTR(skin_buffer, token->value.data);
                    retval = st->show * TIMEOUT_UNIT;
                    if (st->hide != 0)
                    {
                        if(TIME_BEFORE(current_tick, st->next_tick))
                            retval = 0; /* don't display yet.. */
                        else
                            st->next_tick = current_tick + st->hide * TIMEOUT_UNIT;
                    }
                }
                else
                    retval = token->value.i;
            }
        }
        else if (type == CONDITIONAL)
        {
            struct conditional *conditional = SKINOFFSETTOPTR(skin_buffer, element->data);
            int val = evaluate_conditional(gwps, 0, conditional, element->children_count);

            if (val >= 0 || (token && token->type == SKIN_TOKEN_SUBLINE_TIMEOUT_HIDE))
            {/* only need tmoval in false case if SKIN_TOKEN_SUBLINE_TIMEOUT_HIDE */
                int tmoval = get_subline_timeout(gwps, get_child(element->children, val));
                if (tmoval >= 0)
                    return MAX(retval, tmoval); /* Bugfix %t()%?CONDITIONAL tmo ignored */
            }
        }
        else if (type == COMMENT)
        {
            retval = 0; /* don't display this item */
        }
        element = SKINOFFSETTOPTR(skin_buffer, element->next);
    }
    return retval;
}

bool skin_render_alternator(struct skin_element* element, struct skin_draw_info *info)
{
    bool changed_lines = false;
    struct line_alternator *alternator = SKINOFFSETTOPTR(skin_buffer, element->data);
    unsigned old_refresh = info->refresh_type;

    if (info->refresh_type == SKIN_REFRESH_ALL)
    {
        alternator->current_line = element->children_count-1;
        changed_lines = true;
    }
    else if (TIME_AFTER(current_tick, alternator->next_change_tick))
    {
        changed_lines = true;
    }

    if (changed_lines)
    {
        struct skin_element *current_line;
        int start = alternator->current_line;
        int try_line = start;
        bool suitable = false;
        int rettimeout = DEFAULT_SUBLINE_TIME_MULTIPLIER*TIMEOUT_UNIT;

        /* find a subline which has at least one token in it,
         * and that line doesnt have a timeout set to 0 through conditionals */
        do {
            try_line++;
            if (try_line >= element->children_count)
                try_line = 0;

            struct skin_element* child =  get_child(element->children, try_line);
            if (child->children_count != 0)
            {
                current_line = child;
                rettimeout = get_subline_timeout(info->gwps,
                                    get_child(current_line->children, 0));
                if (rettimeout > 0)
                {
                    suitable = true;
                }
            }
        }
        while (try_line != start && !suitable);

        if (info->refresh_type == SKIN_REFRESH_ALL
            || try_line != alternator->current_line)
        {
            info->force_redraw = true;
        }
        info->refresh_type = SKIN_REFRESH_ALL;

        if (suitable)
        {
            alternator->current_line = try_line;
            alternator->next_change_tick = current_tick + rettimeout;
        }
    }
    bool ret = skin_render_line(get_child(element->children, alternator->current_line), info);
    info->refresh_type = old_refresh;
    return changed_lines || ret;
}

/* A stock 5G's title with 1.3 (UI_METRIC_NP_MARQUEE): still 5 s at its
   start and after each pass, then 4 px every 141 ms, its text again 27 px
   after its end */
static const struct scroll_pace np_marquee = { 5 * HZ, HZ * 141 / 1000, 4, 27 };

/* the pace of the lines that scroll in the main screen's Now Playing in a
   theme that has one of its own; NULL the engine's */
static const struct scroll_pace *line_pace(struct gui_wps *gwps)
{
    if (gwps->display->screen_type != SCREEN_MAIN || !ui_metric(UI_METRIC_NP_MARQUEE))
        return NULL;
    const struct gui_wps *const wps = skin_get_gwps(WPS, SCREEN_MAIN);
    return wps && gwps->data == wps->data ? &np_marquee : NULL;
}

/* %ny(dy) of the line'th line of vp: write_line() clears the line's own
   rows alone, so its text moves only where what leaves them is cut off by
   the viewport's edge, up on the first line, down on one that ends at the
   viewport's foot; elsewhere it would leave its pixels in the line beside,
   and stays at the line's place */
static int line_text_dy(struct screen *display, const struct viewport *vp,
                        int line, int dy)
{
    if (dy < 0)
        return line == 0 ? dy : 0;
    if (dy > 0)
        return (line + 1) * display->getcharheight() >= vp->height ? dy : 0;
    return 0;
}

void skin_render_viewport(struct skin_element* viewport, struct gui_wps *gwps,
                        struct skin_viewport* skin_viewport, unsigned long refresh_type)
{
    struct screen *display = gwps->display;
    char linebuf[MAX_LINE];
    skin_render_func func = skin_render_line;
    struct skin_element* line = viewport;
    struct skin_draw_info info = {
        .gwps = gwps,
        .buf = linebuf,
        .buf_size = sizeof(linebuf),
        .line_number = 0,
        .no_line_break = false,
        .line_scrolls = false,
        .refresh_type = refresh_type,
        .skin_vp = skin_viewport,
        .offset = 0,
        .line_desc = LINE_DESC_DEFINIT,
    };

    struct align_pos * align = &info.align;
    bool needs_update, update_all = false;
    skin_buffer = get_skin_buffer(gwps->data);
    /* Set images to not to be displayed */
    struct skin_token_list *imglist = SKINOFFSETTOPTR(skin_buffer, gwps->data->images);
    while (imglist)
    {
        struct wps_token *token = SKINOFFSETTOPTR(skin_buffer, imglist->token);
        if (token) {
            struct gui_img *img = (struct gui_img *)SKINOFFSETTOPTR(skin_buffer, token->value.data);
        if (img)
                img->display = -1;
        }
        imglist = SKINOFFSETTOPTR(skin_buffer, imglist->next);
    }

    /* fix font ID's */
    if (skin_viewport->parsed_fontid == 1)
        skin_viewport->vp.font = display->getuifont();

    while (line)
    {
        linebuf[0] = '\0';
        info.no_line_break = false;
        info.line_scrolls = false;
        info.line_cut = false;
        info.line_dy = 0;
        info.line_badge = false;
        info.force_redraw = false;
        info.bar_count = 0;
#if (LCD_DEPTH > 1) || (defined(HAVE_REMOTE_LCD) && (LCD_REMOTE_DEPTH > 1))
        skin_viewport->fgbg_changed = false;
#ifdef HAVE_LCD_COLOR
        if (info.line_desc.style&STYLE_GRADIENT)
        {
            if (++info.line_desc.line > info.line_desc.nlines)
                info.line_desc.style = STYLE_DEFAULT;
        }
#endif
#endif
        info.cur_align_start = info.buf;
        info.line_speaker = false;
        align->left = info.buf;
        align->center = NULL;
        align->right = NULL;

        if (line->type == LINE_ALTERNATOR)
            func = skin_render_alternator;
        else if (line->type == LINE)
            func = skin_render_line;

        needs_update = func(line, &info);
#if (LCD_DEPTH > 1) || (defined(HAVE_REMOTE_LCD) && (LCD_REMOTE_DEPTH > 1))
        if (skin_viewport->fgbg_changed)
        {
            /* if fg/bg changed due to a conditional tag the colors
             * need to be set (2bit displays requires set_{fore,back}ground
             * for this. the rest of the viewport needs to be redrawn
             * to get the new colors */
            display->set_foreground(skin_viewport->vp.fg_pattern);
            display->set_background(skin_viewport->vp.bg_pattern);
            if (needs_update)
                update_all = true;
        }
#endif
        /* only update if the line needs to be, and there is something to write */
        if (refresh_type && (needs_update || update_all))
        {
            info.line_desc.speaker = info.line_speaker;
            if (info.force_redraw)
            {
                int h = display->getcharheight();
                display->scroll_stop_viewport_rect(&skin_viewport->vp,
                    0, info.line_number*h, skin_viewport->vp.width, h);
            }
            info.line_desc.badge = info.line_badge;
            info.line_desc.text_dy = line_text_dy(display, &skin_viewport->vp,
                                                  info.line_number, info.line_dy);
            info.line_desc.pace = info.line_scrolls ? line_pace(gwps) : NULL;
            write_line(display, align, info.line_number,
                    info.line_scrolls, info.line_cut, &info.line_desc);
            /* A line of no text with a bar, as one in a conditional that has
               changed: the line is cleared before its text, and the bar went
               with it, the backdrop under it shown until the next update. The
               bars of a line with text stay under it as they were. */
            if (!*align->left && (!align->center || !*align->center)
                && (!align->right || !*align->right))
            {
                for (int i = 0; i < info.bar_count; i++)
                    draw_progressbar(gwps, skin_viewport, info.line_number, info.bars[i]);
            }
        }
        if (!info.no_line_break)
            info.line_number++;
        line = SKINOFFSETTOPTR(skin_buffer, line->next);
    }
    wps_display_images(gwps, &skin_viewport->vp);
}

/* whether the lines from this one on have a tag of that refresh type */
static bool lines_refresh(struct skin_element *line, unsigned flag)
{
    for (; line; line = SKINOFFSETTOPTR(skin_buffer, line->next))
    {
        switch (line->type)
        {
            case TAG:
            case CONDITIONAL:
                if (line->tag && (line->tag->flags & flag))
                    return true;
                if (line->type == TAG)
                    break;
                /* fall through */
            case LINE:
            case LINE_ALTERNATOR:
                for (int i = 0; i < line->children_count; i++)
                {
                    if (lines_refresh(get_child(line->children, i), flag))
                        return true;
                }
                break;
            default:
                break;
        }
    }
    return false;
}

/* what an update of the volume alone drew, on the screen */
static struct { int x0, y0, x1, y1; } volume_area;

/* whether the last render drew only what it was asked to, as the volume or
   the lamp, not all of it (as for a cover's new colours) */
static bool rendered_part;

bool skin_render_was_part(void)
{
    return rendered_part;
}

bool skin_render_volume_area(int *x, int *y, int *width, int *height)
{
    if (volume_area.x1 <= volume_area.x0 || volume_area.y1 <= volume_area.y0)
        return false;
    *x = volume_area.x0;
    *y = volume_area.y0;
    *width = volume_area.x1 - volume_area.x0;
    *height = volume_area.y1 - volume_area.y0;
    return true;
}

#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
/* The lists' status line flat in a page's colours, in a theme without a tone
   (cover_palette_status_fill()), as it is drawn whole: its rows over the
   lists' viewport in the page's ground, the last its hairline in rule, before
   its viewports, which take the ground too. Of what the theme draws there
   Modern's bar is a viewport; Dieter's is its backdrop's, off meanwhile */
static void status_flat_ground(struct screen *display)
{
    unsigned ground, rule;
    const struct viewport *info = sb_skin_peek_info_vp(SCREEN_MAIN);
    if (!cover_palette_status_flat(&ground, &rule) || !info || info->y <= 0)
        return;
    struct viewport bar = *info;
    bar.y = 0;
    bar.height = info->y;
    display->set_viewport_ex(&bar, 0);
    display->set_drawmode(DRMODE_SOLID);
    display->set_foreground(ground);
    display->fillrect(0, 0, bar.width, bar.height - 1);
    display->set_foreground(rule);
    display->hline(0, bar.width - 1, bar.height - 1);
    display->set_viewport_ex(NULL, 0);
}
#endif

void skin_render(struct gui_wps *gwps, unsigned refresh_mode)
{
    const int vp_is_appearing = (VP_DRAW_WASHIDDEN|VP_DRAW_HIDEABLE);
    struct wps_data *data = gwps->data;
    struct screen *display = gwps->display;

    struct skin_element* viewport;
    struct skin_viewport* skin_viewport;
    char *label;

    int old_refresh_mode = refresh_mode;
    skin_buffer = get_skin_buffer(gwps->data);
    volume_area.x0 = volume_area.y0 = volume_area.x1 = volume_area.y1 = 0;

#ifdef HAVE_ALBUMART
    if (data == skin_get_gwps(WPS, SCREEN_MAIN)->data)
    {
        /* Multicolor's colours of the track's section first: the cover's
           are made on its ground */
        bool anew = skin_section_update();
        if (data->playback_aa_slot >= 0 && skin_art_colours_update(data))
            anew = true;
        if (anew)
        {
            /* all in the new colours in one go */
            refresh_mode = old_refresh_mode = SKIN_REFRESH_ALL;
            display->set_viewport_ex(NULL, 0);
            display->clear_viewport();
        }
    }
#endif

    /* the menus' pane as the skin has it, if the caution was drawn there */
    cover_caution_before(gwps, refresh_mode);

    /* the volume alone, or a half star's flickering lamp alone
       (skin_update_lamp()): only the viewports that show it, the rest as it
       is (not if the colours above had all of it drawn again) */
    const bool volume_only = refresh_mode == SKIN_REFRESH_VOLUME;
    const unsigned part = volume_only || refresh_mode == SKIN_REFRESH_LAMP
                          ? refresh_mode : 0;
    rendered_part = part != 0;
    /* Now Playing's lyrics viewport cleared, as by any full update */
    const bool now_playing = get_current_activity() == ACTIVITY_WPS
                             && data == skin_get_gwps(WPS, SCREEN_MAIN)->data;
    bool view_cleared = false;
#if CONFIG_TUNER
    const bool radio = in_radio_screen() && skin_data_is(data, FM_SCREEN);
#endif

    /* Framebuffer is likely dirty */
    if ((refresh_mode&SKIN_REFRESH_ALL) == SKIN_REFRESH_ALL)
    {
        /* should already be the default buffer */
        struct viewport * first_vp = display->set_viewport_ex(NULL, 0);
        if ((first_vp->flags & VP_FLAG_VP_SET_CLEAN) == VP_FLAG_VP_DIRTY &&
            get_current_activity() == ACTIVITY_WPS) /* only clear if in WPS */
        {
            display->clear_viewport();
        }
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
        if (data == skin_get_gwps(CUSTOM_STATUSBAR, SCREEN_MAIN)->data)
            status_flat_ground(display);
#endif
    }

    viewport = SKINOFFSETTOPTR(skin_buffer, data->tree);
    if (!viewport) return;
    skin_viewport = SKINOFFSETTOPTR(skin_buffer, viewport->data);
    if (!skin_viewport) return;
    label = SKINOFFSETTOPTR(skin_buffer, skin_viewport->label);
    if (skin_viewport->label == VP_DEFAULT_LABEL)
        label = VP_DEFAULT_LABEL_STRING;
    if (label && SKINOFFSETTOPTR(skin_buffer, viewport->next) &&
        !strcmp(label,VP_DEFAULT_LABEL_STRING))
        refresh_mode = 0;

    for (viewport = SKINOFFSETTOPTR(skin_buffer, data->tree);
         viewport;
         viewport = SKINOFFSETTOPTR(skin_buffer, viewport->next))
    {

        /* SETUP */
        skin_viewport = SKINOFFSETTOPTR(skin_buffer, viewport->data);
        if (!skin_viewport) continue;
        if (part
            && ((skin_viewport->hidden_flags & (VP_NEVER_VISIBLE|VP_DRAW_HIDDEN))
                || !viewport->children_count
                || !lines_refresh(get_child(viewport->children, 0), part)))
        {
            /* as after any viewport: the default one's 0 isn't the next's */
            refresh_mode = old_refresh_mode;
            continue;
        }
        unsigned vp_refresh_mode = refresh_mode;
#if (LCD_DEPTH > 1) || (defined(HAVE_REMOTE_LCD) && LCD_REMOTE_DEPTH > 1)
        if (skin_viewport->output_to_backdrop_buffer)
        {
            skin_backdrop_set_buffer(data->backdrop_id, skin_viewport);
            skin_backdrop_show(-1);
        }
        else
        {
            skin_backdrop_set_buffer(-1, skin_viewport);
            skin_backdrop_show(skin_shown_backdrop(data));
        }
#endif

        /* dont redraw the viewport if its disabled */
        if (skin_viewport->hidden_flags&VP_NEVER_VISIBLE)
        {   /* don't draw anything into this one */
            vp_refresh_mode = 0;
        }
        else if ((skin_viewport->hidden_flags&VP_DRAW_HIDDEN))
        {
            skin_viewport->hidden_flags |= VP_DRAW_WASHIDDEN;
            continue;
        }
        else if ((skin_viewport->hidden_flags & vp_is_appearing) == vp_is_appearing)
        {
            vp_refresh_mode = SKIN_REFRESH_ALL;
            skin_viewport->hidden_flags = VP_DRAW_HIDEABLE;
        }
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
        /* the Extras pane's clock, a face with hands or the time in
           digits: drawn whole again as the minute turns; else not in a
           part update, whose face, drawn again as pictures are, would
           cover the hands, and whose time changes only with the minute */
        if (vp_refresh_mode && (vp_refresh_mode & SKIN_REFRESH_ALL) != SKIN_REFRESH_ALL
            && skin_viewport->label != VP_DEFAULT_LABEL)
        {
            const char *vplabel = SKINOFFSETTOPTR(skin_buffer, skin_viewport->label);
            if (pane_clock_due(vplabel))
                vp_refresh_mode = SKIN_REFRESH_ALL;
            else if (pane_clock_is(vplabel))
            {
                refresh_mode = old_refresh_mode;
                continue;
            }
        }
#endif

        display->set_viewport_ex(&skin_viewport->vp, VP_FLAG_VP_SET_CLEAN);

        if ((vp_refresh_mode&SKIN_REFRESH_ALL) == SKIN_REFRESH_ALL)
        {
            display->clear_viewport();
            if (now_playing && skin_viewport->label != VP_DEFAULT_LABEL)
            {
                const char *vplabel = SKINOFFSETTOPTR(skin_buffer, skin_viewport->label);
                if (vplabel && !strcmp(vplabel, "lyrics"))
                    view_cleared = true;
            }
        }
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
        /* the Extras pane's clock: the time it is drawn for, taken before its
           text is, so that a minute turning meanwhile leaves it due again */
        if ((vp_refresh_mode & SKIN_REFRESH_ALL) == SKIN_REFRESH_ALL
            && skin_viewport->label != VP_DEFAULT_LABEL)
            pane_clock_begin(display, SKINOFFSETTOPTR(skin_buffer, skin_viewport->label));
#endif
        /* render */
        if (viewport->children_count)
            skin_render_viewport(get_child(viewport->children, 0), gwps,
                                 skin_viewport, vp_refresh_mode);
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
        if ((vp_refresh_mode & SKIN_REFRESH_ALL) == SKIN_REFRESH_ALL
            && skin_viewport->label != VP_DEFAULT_LABEL)
        {
            const char *vplabel = SKINOFFSETTOPTR(skin_buffer, skin_viewport->label);
            if (vplabel)
            {
                pane_clock_draw(display, &skin_viewport->vp, vplabel);
                menu_slideshow_draw(display, &skin_viewport->vp, vplabel);
            }
        }
#endif
#if CONFIG_TUNER
        /* the radio's frequency and dial, and its pane beside the main menu,
           which a skin can't draw, as their viewports are cleared */
        if ((vp_refresh_mode & SKIN_REFRESH_ALL) == SKIN_REFRESH_ALL
            && skin_viewport->label != VP_DEFAULT_LABEL)
        {
            const char *vplabel = SKINOFFSETTOPTR(skin_buffer, skin_viewport->label);
            if (vplabel)
                radio_skin_draw(gwps, skin_viewport, vplabel, radio);
        }
#endif
        if (volume_only)
        {
            const struct viewport *vp = &skin_viewport->vp;
            const int x0 = MAX(vp->x, 0), y0 = MAX(vp->y, 0);
            const int x1 = MIN(vp->x + vp->width, display->lcdwidth);
            const int y1 = MIN(vp->y + vp->height, display->lcdheight);
            if (volume_area.x1 <= volume_area.x0)
            {
                volume_area.x0 = x0; volume_area.y0 = y0;
                volume_area.x1 = x1; volume_area.y1 = y1;
            }
            else
            {
                volume_area.x0 = MIN(volume_area.x0, x0);
                volume_area.y0 = MIN(volume_area.y0, y0);
                volume_area.x1 = MAX(volume_area.x1, x1);
                volume_area.y1 = MAX(volume_area.y1, y1);
            }
        }
        refresh_mode = old_refresh_mode;
    }
#if (LCD_DEPTH > 1) || (defined(HAVE_REMOTE_LCD) && (LCD_REMOTE_DEPTH > 1))
    skin_backdrop_set_buffer(-1, skin_viewport);
    skin_backdrop_show(skin_shown_backdrop(data));
#endif

    if (((refresh_mode&SKIN_REFRESH_ALL) == SKIN_REFRESH_ALL))
    {
        /* If this is the UI viewport then let the UI know
         * to redraw itself */
        send_event(GUI_EVENT_NEED_UI_UPDATE, NULL);
        ui_overdrawn = false;
    }
    else if (ui_overdrawn)
    {
        /* all of the skin and the list again, at once: as a change of track
           asks for it */
        ui_overdrawn = false;
        skin_request_full_update(CUSTOM_STATUSBAR);
        sb_skin_force_next_update();
        button_queue_post(BUTTON_NONE, 0);
    }
    /* Restore the default viewport */
    display->set_viewport_ex(NULL, VP_FLAG_VP_SET_CLEAN);
    /* why a song has no cover, over its note, in this frame */
    cover_caution_render(gwps);

    /* the WPS draws them: the skin can't wrap text */
    if (view_cleared)
        wps_view_redraw();
}

static __attribute__((noinline))
void skin_render_playlistviewer(struct playlistviewer* viewer,
                                struct gui_wps *gwps,
                                struct skin_viewport* skin_viewport,
                                unsigned long refresh_type)
{
    struct screen *display = gwps->display;
    char linebuf[MAX_LINE];
    skin_render_func func = skin_render_line;
    struct skin_element* line;
    struct skin_draw_info info = {
        .gwps = gwps,
        .buf = linebuf,
        .buf_size = sizeof(linebuf),
        .line_number = 0,
        .no_line_break = false,
        .line_scrolls = false,
        .refresh_type = refresh_type,
        .skin_vp = skin_viewport,
        .offset = viewer->start_offset,
        .line_desc = LINE_DESC_DEFINIT,
    };

    struct align_pos * align = &info.align;
    bool needs_update;
    int cur_pos, start_item, max;
    int nb_lines = viewport_get_nb_lines(&skin_viewport->vp);
#if CONFIG_TUNER
    if (get_current_activity() == ACTIVITY_FM)
    {
        cur_pos = radio_current_preset();
        start_item = cur_pos + viewer->start_offset;
        max = start_item+radio_preset_count();
    }
    else
#endif
    {
        struct wps_state *state = get_wps_state();
        struct cuesheet *cue = state->id3 ? state->id3->cuesheet : NULL;
        cur_pos = playlist_get_display_index();
        max = playlist_amount()+1;
        if (cue)
            max += cue->track_count;
        start_item = MAX(0, cur_pos + viewer->start_offset);
    }
    if (max-start_item > nb_lines)
        max = start_item + nb_lines;

    line = SKINOFFSETTOPTR(skin_buffer, viewer->line);
    while (start_item < max)
    {
        linebuf[0] = '\0';
        info.no_line_break = false;
        info.line_scrolls = false;
        info.line_cut = false;
        info.line_dy = 0;
        info.line_badge = false;
        info.force_redraw = false;
        info.bar_count = 0;
        info.line_speaker = false;

        info.cur_align_start = info.buf;
        align->left = info.buf;
        align->center = NULL;
        align->right = NULL;


        if (line->type == LINE_ALTERNATOR)
            func = skin_render_alternator;
        else if (line->type == LINE)
            func = skin_render_line;

        needs_update = func(line, &info);

        /* only update if the line needs to be, and there is something to write */
        if (refresh_type && needs_update)
        {
            struct viewport *vp = &skin_viewport->vp;
            if (!info.force_redraw)
            {
                int h = display->getcharheight();
                display->scroll_stop_viewport_rect(vp,
                    0, info.line_number*h, vp->width, h);
            }
            info.line_desc.badge = info.line_badge;
            info.line_desc.text_dy = line_text_dy(display, &skin_viewport->vp,
                                                  info.line_number, info.line_dy);
            write_line(display, align, info.line_number,
                    info.line_scrolls, info.line_cut, &info.line_desc);
        }
        info.line_number++;
        info.offset++;
        start_item++;
    }
}
