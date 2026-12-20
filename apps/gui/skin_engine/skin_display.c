/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002-2007 Björn Stenberg
 * Copyright (C) 2007-2008 Nicolas Pennequin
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
#include "disk.h"
#include "config.h"
#include <stdio.h>
#include "string-extra.h"
#include "core_alloc.h"
#include "misc.h"
#include "font.h"
#include "system.h"
#include "rbunicode.h"
#include "sound.h"
#include "powermgmt.h"
#ifdef DEBUG
#include "debug.h"
#endif
#include "action.h"
#include "abrepeat.h"
#include "lang.h"
#include "language.h"
#include "statusbar.h"
#include "settings.h"
#include "scrollbar.h"
#include "screen_access.h"
#include "line.h"
#include "stepped_div.h"
#include "glass.h"
#include "gui/ui_theme.h"
#include "playlist.h"
#include "audio.h"
#include "tagcache.h"
#include "list.h"
#include "option_select.h"
#include "buffering.h"

#include "peakmeter.h"
/* Image stuff */
#include "bmp.h"
#ifdef HAVE_ALBUMART
#include "albumart.h"
#include "itunesdb.h"
#endif

#include "cuesheet.h"
#include "chapters.h"
#include "playback.h"
#include "backdrop.h"
#include "viewport.h"
#if CONFIG_TUNER
#include "radio.h"
#include "tuner.h"
#endif
#include "root_menu.h"

#include "wps.h"
#include "wps_internals.h"
#include "skin_engine.h"
#include "cover_palette.h"
#include "statusbar-skinned.h"
#include "skin_display.h"
#include "menu_cover.h"
#include "skin_ratio.h"
#include "health_log.h"
#include "fixedpoint.h"

static bool dirty[NB_SCREENS];

/* when all that changes of a skin was last drawn */
static long dynamic_tick[SKINNABLE_SCREENS_COUNT];

void skin_render(struct gui_wps *gwps, unsigned refresh_mode);
bool skin_render_volume_area(int *x, int *y, int *width, int *height);
bool skin_render_was_part(void);

bool skin_is_dirty(enum screen_type screen)
{
    return dirty[screen] && !(dirty[screen] = false);
}

void skin_mark_dirty(enum screen_type screen)
{
    dirty[screen] = true;
}

const struct bitmap *skin_image(const char *label)
{
    struct wps_data *data = skin_get_gwps(CUSTOM_STATUSBAR, SCREEN_MAIN)->data;
    if (!data->wps_loaded)
        return NULL;
    struct gui_img *img = skin_find_item(label, SKIN_FIND_IMAGE, data);
    if (!img || !img->loaded || img->buflib_handle <= 0
        || img->bm.format == FORMAT_MONO)
        return NULL;
    img->bm.data = core_get_data(img->buflib_handle);
    return &img->bm;
}

#if LCD_DEPTH >= 16
const fb_data *skin_status_backdrop(void)
{
    struct wps_data *data = skin_get_gwps(CUSTOM_STATUSBAR, SCREEN_MAIN)->data;
    return data->wps_loaded ? skin_backdrop_buffer(data->backdrop_id) : NULL;
}
#endif

/* update a skinned screen, update_type is WPS_REFRESH_* values.
 * Usually it should only be WPS_REFRESH_NON_STATIC
 * A full update will be done if required (skin_do_full_update() == true)
 */
#if LCD_DEPTH == 16
/* The pixels of the screen in the skin's viewports that show, but for where the
   menus' lists go, by a hash, which of them show too: as they were after the
   last redraw, nothing of the skin has to be put on the screen again. A redraw
   of what hadn't changed, as the status bar's every seventh of a second and
   Now Playing's five times a second, put the whole screen on it each time,
   10 ms. Of the hidden viewports too, the panels', it held up the lists for
   100 ms each time. The status bar's left out where its list is, as the
   album art's strip over the main menu's right end: a step of the wheel there
   put all of it on the screen again. Nor the cover beside the menus as it
   pans: its steps put it on the screen themselves. False in *known if the
   skin draws into its backdrop instead. */
/* row[from, to): two pixels a word, a row starting on a word as the frame
   buffer does. A multiply carries only upward, so each word's step folds the
   upper half down: a change of a word's upper pixel alone reaches all of h. */
static uint32_t hash_span(uint32_t h, const fb_data *row, int from, int to)
{
    if (from >= to)
        return h;
    if (from & 1)
        h = (h ^ FB_UNPACK_SCALAR_LCD(row[from++])) * 16777619u;
    const uint32_t *word = (const uint32_t *)(row + from);
    for (; from + 1 < to; from += 2)
    {
        h = (h ^ *word++) * 16777619u;
        h ^= h >> 16;
    }
    if (from < to)
        h = (h ^ FB_UNPACK_SCALAR_LCD(row[from])) * 16777619u;
    return h;
}

/* a viewport of the status bar's that skin_pixels() takes */
static bool bar_vp_hashed(const struct skin_viewport *svp)
{
    return svp && !svp->is_infovp && svp->label != VP_DEFAULT_LABEL
           && !(svp->hidden_flags & (VP_NEVER_VISIBLE | VP_DRAW_HIDDEN));
}

/* the screen's part of a viewport */
struct screen_box { int x0, y0, x1, y1; };
static struct screen_box vp_on_screen(const struct viewport *vp)
{
    return (struct screen_box){
        MAX(vp->x, 0), MAX(vp->y, 0),
        MIN(vp->x + vp->width, LCD_WIDTH), MIN(vp->y + vp->height, LCD_HEIGHT)
    };
}

/* whether a viewport before this one, taken too, has all of it: its pixels
   are in the hash then, as are the list's and the cover's parts it leaves
   out */
static bool bar_vp_covered(char *buffer, struct skin_element *viewport,
                           struct skin_element *upto,
                           const struct screen_box *box)
{
    for (; viewport != upto;
         viewport = SKINOFFSETTOPTR(buffer, viewport->next))
    {
        const struct skin_viewport *svp = SKINOFFSETTOPTR(buffer, viewport->data);
        if (!bar_vp_hashed(svp))
            continue;
        const struct screen_box b = vp_on_screen(&svp->vp);
        if (b.x0 <= box->x0 && b.y0 <= box->y0
            && b.x1 >= box->x1 && b.y1 >= box->y1)
            return true;
    }
    return false;
}

static uint32_t skin_pixels(struct gui_wps *gwps, enum skinnable_screens skin,
                            bool *known)
{
    uint32_t h = 2166136261u;
    *known = true;
    int lx0 = 0, lx1 = 0, ly0 = 0, ly1 = 0; /* the list's */
    int cx0 = 0, cx1 = 0, cy0 = 0, cy1 = 0; /* the moving cover's */
    if (skin == CUSTOM_STATUSBAR)
    {
        const struct viewport *list = sb_skin_get_info_vp(SCREEN_MAIN);
        if (list)
        {
            lx0 = list->x;
            lx1 = list->x + list->width;
            ly0 = list->y;
            ly1 = list->y + list->height;
        }
#ifdef HAVE_MENU_COVER
        menu_cover_area(&cx0, &cy0, &cx1, &cy1);
#endif
    }
    char *const buffer = get_skin_buffer(gwps->data);
    struct skin_element *viewport = SKINOFFSETTOPTR(buffer, gwps->data->tree);
    if (skin != CUSTOM_STATUSBAR)
    {
        /* Now Playing, which has the screen to itself: all of it, two pixels a
           word. By its viewports, a pixel at a time and those that overlap
           again, it took 36 ms on the iPod, more than putting the screen on it,
           five times a second, and its volume bar went by fits */
        for (; viewport; viewport = SKINOFFSETTOPTR(buffer, viewport->next))
        {
            const struct skin_viewport *svp = SKINOFFSETTOPTR(buffer, viewport->data);
            if (svp && !(svp->hidden_flags & (VP_NEVER_VISIBLE | VP_DRAW_HIDDEN))
                && svp->output_to_backdrop_buffer)
            {
                *known = false;
                return 0;
            }
        }
        /* in one run from its first word, the buffer's rows being one after
           the other: the Q2's 375 px row is 750 bytes, so every other row
           starts half a word in, and on its MIPS each of that row's loads
           was a trap the kernel made good, some 29,000 a refresh */
        const uint32_t *word = (const uint32_t *)FBADDR(0, 0);
        for (size_t n = LCD_FBWIDTH * LCD_HEIGHT * sizeof(fb_data) / sizeof(*word);
             n >= 4; n -= 4, word += 4)
        {
            h = (h ^ word[0]) * 16777619u;
            h = (h ^ word[1]) * 16777619u;
            h = (h ^ word[2]) * 16777619u;
            h = (h ^ word[3]) * 16777619u;
        }
        return h;
    }
    struct skin_element *const first = viewport;
    for (int n = 0; viewport; viewport = SKINOFFSETTOPTR(buffer, viewport->next), n++)
    {
        const struct skin_viewport *svp = SKINOFFSETTOPTR(buffer, viewport->data);
        if (!bar_vp_hashed(svp))
            continue;
        if (svp->output_to_backdrop_buffer)
        {
            *known = false;
            return 0;
        }
        h = (h ^ (uint32_t)n) * 16777619u; /* that it shows */
        const struct screen_box box = vp_on_screen(&svp->vp);
        if (bar_vp_covered(buffer, first, viewport, &box))
            continue;
        const int x0 = box.x0, y0 = box.y0, x1 = box.x1, y1 = box.y1;
        for (int y = y0; y < y1; y++)
        {
            /* the row but for the list's part and the cover's, a before b */
            int a0 = x1, a1 = x1, b0 = x1, b1 = x1;
            if (y >= ly0 && y < ly1)
                a0 = lx0, a1 = lx1;
            if (y >= cy0 && y < cy1)
            {
                b0 = cx0, b1 = cx1;
                if (b0 < a0)
                    b0 = a0, b1 = a1, a0 = cx0, a1 = cx1;
            }
            const fb_data *p = FBADDR(0, y);
            h = hash_span(h, p, x0, MIN(a0, x1));
            h = hash_span(h, p, MAX(x0, a1), MIN(b0, x1));
            h = hash_span(h, p, MAX(x0, MAX(a1, b1)), x1);
        }
    }
    return h;
}

/* of each skin, as the screen was last updated for it */
static uint32_t shown_pixels[SKINNABLE_SCREENS_COUNT];
static bool shown_known[SKINNABLE_SCREENS_COUNT];
#endif

/* what was drawn wasn't put on the screen after all, as the theme was turned
   off: the next redraw is, whatever it shows */
void skin_forget_shown(void)
{
#if LCD_DEPTH == 16
    for (int i = 0; i < SKINNABLE_SCREENS_COUNT; i++)
        shown_known[i] = false;
#endif
}

/* Now Playing's kept cover has had its time (skin_art_kept_expired()): the
   update that finds it draws all of Now Playing, the %Cd's placeholder too */
static bool kept_art_expired(enum skinnable_screens skin,
                             enum screen_type screen)
{
#ifdef HAVE_ALBUMART
    return skin == WPS && screen == SCREEN_MAIN && skin_art_kept_expired();
#else
    (void)skin; (void)screen;
    return false;
#endif
}

void skin_update(enum skinnable_screens skin, enum screen_type screen,
                 unsigned int update_type)
{
    struct gui_wps *gwps = skin_get_gwps(skin, screen);
    /* This maybe shouldnt be here,
     * This is also safe for skined screen which dont use the id3 */
    struct mp3entry *id3 = get_wps_state()->id3;
    bool cuesheet_update = (id3 != NULL ? cuesheet_subtrack_changed(id3) : false);
    if (cuesheet_update || (skin == WPS && chapters_changed(id3)))
        skin_request_full_update(skin);

    const bool expired = kept_art_expired(skin, screen);
    const bool full = skin_do_full_update(skin, screen) || expired;
    const unsigned int refresh = full ? SKIN_REFRESH_ALL : update_type;
    if (skin == CUSTOM_STATUSBAR && screen == SCREEN_MAIN
        && (refresh & SKIN_REFRESH_ALL) == SKIN_REFRESH_ALL)
        menu_cover_stop();
    skin_render(gwps, refresh);
    if (update_type & SKIN_REFRESH_DYNAMIC)
        dynamic_tick[skin] = current_tick;
#if LCD_DEPTH == 16
    if (screen == SCREEN_MAIN)
    {
#if LCD_STRIDEFORMAT != VERTICAL_STRIDE
        /* what the screen's update changes last (lcd_update_filter), as
           the list's shadow over the pane, changed now: the pixels hashed
           below are then those that will show. Else each redraw of a line
           there, as at the status line's changes, put all of the screen on
           it again */
        if (skin == CUSTOM_STATUSBAR)
            lcd_update_filter_rect(0, 0, LCD_WIDTH, LCD_HEIGHT);
#endif
        /* Now Playing drawn whole as this update found it due, its
           viewport left dirty (as for a view's slide) or its kept cover
           expired, all of it shown: not hashed now, 7 ms before a slide,
           but at its next update, which then shows all of it once more.
           Not so the status bar, drawn whole as the menus change: its next
           update would show all of the screen again each time. Nor one
           asked for that Now Playing's loop takes with its own
           skin_do_full_update() (wps.c): it comes here as not full */
        if (full && skin == WPS)
        {
            shown_known[skin] = false;
            skin_mark_dirty(screen);
            return;
        }
        bool known;
        const uint32_t now = skin_pixels(gwps, skin, &known);
        const bool same = !full && known && shown_known[skin]
                          && now == shown_pixels[skin];
        shown_pixels[skin] = now;
        shown_known[skin] = known;
        if (same)
            return;
    }
#endif
    skin_mark_dirty(screen);
}

/* Only what shows the volume drawn again, and only that put on the screen, as
   the wheel turns it. All of Now Playing drawn for each step, and all of the
   screen put on it, the bar went by fits and starts. Not shown, as on the
   first step after a while, all that changes is drawn, which shows it. */
static void volume_update(enum skinnable_screens skin, enum screen_type screen)
{
    struct gui_wps *gwps = skin_get_gwps(skin, screen);
    int x, y, width, height;
    const bool expired = kept_art_expired(skin, screen);
    if (skin_do_full_update(skin, screen) || expired)
        skin_request_full_update(skin);
    /* the rest as often as Now Playing's own updates: the wheel turning on,
       they waited for it to stop, the time and the scrolling lines */
    else if (TIME_BEFORE(current_tick, dynamic_tick[skin] + HZ/5))
    {
        skin_render(gwps, SKIN_REFRESH_VOLUME);
        if (skin_render_volume_area(&x, &y, &width, &height))
        {
            /* of the screen, whatever the viewport */
            gwps->display->update_rect(x, y, width, height);
#if LCD_DEPTH == 16
            /* the screen isn't as the last hash of it has it */
            if (screen == SCREEN_MAIN)
                shown_known[skin] = false;
#endif
            return;
        }
    }
    skin_update(skin, screen, SKIN_REFRESH_NON_STATIC);
}

void skin_update_volume(enum skinnable_screens skin, enum screen_type screen)
{
    const unsigned long since = health_usec();
    volume_update(skin, screen);
    if (skin == WPS && screen == SCREEN_MAIN)
        health_step_time("Now Playing's volume steps drawn", since);
}

/* what an update of the lamps alone changed, on the screen: the boxes of
   the pictures drawn at another subimage than before */
static bool lamp_part;
static struct { int x0, y0, x1, y1; } lamp_area;

static void lamp_area_add(int x, int y, int width, int height)
{
    const int x0 = MAX(x, 0), y0 = MAX(y, 0);
    const int x1 = MIN(x + width, LCD_WIDTH), y1 = MIN(y + height, LCD_HEIGHT);
    if (x1 <= x0 || y1 <= y0)
        return;
    if (lamp_area.x1 <= lamp_area.x0)
    {
        lamp_area.x0 = x0; lamp_area.y0 = y0;
        lamp_area.x1 = x1; lamp_area.y1 = y1;
        return;
    }
    lamp_area.x0 = MIN(lamp_area.x0, x0);
    lamp_area.y0 = MIN(lamp_area.y0, y0);
    lamp_area.x1 = MAX(lamp_area.x1, x1);
    lamp_area.y1 = MAX(lamp_area.y1, y1);
}

/* Only the viewports with the lamp drawn again, and only the box of the
   picture that changed put on the screen, as the volume's bar is, not all
   of it for each step: the screen's hash taken again after, so that Now
   Playing's next update doesn't send all of it for the lamp. Between Now
   Playing's own updates, which have put the rest on the screen; all of it
   drawn where a full update is asked for; nothing with the screen off */
void skin_update_lamp(enum skinnable_screens skin, enum screen_type screen)
{
    struct gui_wps *gwps = skin_get_gwps(skin, screen);
#if defined(HAVE_LCD_ENABLE) || defined(HAVE_LCD_SLEEP)
    if (screen == SCREEN_MAIN && !lcd_active())
        return;
#endif
    if (skin_do_full_update(skin, screen) || kept_art_expired(skin, screen))
    {
        /* asked again, as the call above takes the asking */
        skin_request_full_update(skin);
        skin_update(skin, screen, SKIN_REFRESH_NON_STATIC);
        return;
    }
    lamp_area.x0 = lamp_area.y0 = lamp_area.x1 = lamp_area.y1 = 0;
    lamp_part = true;
    skin_render(gwps, SKIN_REFRESH_LAMP);
    lamp_part = false;
    if (!skin_render_was_part())
    {
        /* all of it drawn, in a cover's new colours: all of it shown */
        skin_mark_dirty(screen);
#if LCD_DEPTH == 16
        shown_known[skin] = false;
#endif
        return;
    }
    if (lamp_area.x1 <= lamp_area.x0)
        return;
    gwps->display->update_rect(lamp_area.x0, lamp_area.y0,
                               lamp_area.x1 - lamp_area.x0,
                               lamp_area.y1 - lamp_area.y0);
#if LCD_DEPTH == 16
    if (screen == SCREEN_MAIN)
    {
        bool known;
        shown_pixels[skin] = skin_pixels(gwps, skin, &known);
        shown_known[skin] = known;
    }
#endif
}

#ifdef AB_REPEAT_ENABLE

#define DIRECTION_RIGHT 1
#define DIRECTION_LEFT -1

static int ab_calc_mark_x_pos(int mark, int capacity,
        int offset, int size)
{
    return offset + ( (size * mark) / capacity );
}

static void ab_draw_vertical_line_mark(struct screen * screen,
                                              int x, int y, int h)
{
    screen->set_drawmode(DRMODE_COMPLEMENT);
    screen->vline(x, y, y+h-1);
}

static void ab_draw_arrow_mark(struct screen * screen,
                                      int x, int y, int h, int direction)
{
    /* draw lines in decreasing size until a height of zero is reached */
    screen->set_drawmode(DRMODE_SOLID|DRMODE_INVERSEVID);
    while( h > 0 )
    {
        screen->vline(x, y, y+h-1);
        h -= 2;
        y++;
        x += direction;
        screen->set_drawmode(DRMODE_COMPLEMENT);
    }
}

void ab_draw_markers(struct screen * screen, int capacity,
                     int x, int y, int w, int h)
{
    bool a_set, b_set;
    unsigned int a, b;
    int xa, xb;

    a_set = ab_get_A_marker(&a);
    b_set = ab_get_B_marker(&b);
    xa = ab_calc_mark_x_pos(a, capacity, x, w);
    xb = ab_calc_mark_x_pos(b, capacity, x, w);
    /* if both markers are set, determine if they're far enough apart
    to draw arrows */
    if ( a_set && b_set )
    {
        int arrow_width = (h+1) / 2;
        if ( (xb-xa) < (arrow_width*2) )
        {
            ab_draw_vertical_line_mark(screen, xa, y, h);
            ab_draw_vertical_line_mark(screen, xb, y, h);
            return;
        }
    }

    if (a_set)
        ab_draw_arrow_mark(screen, xa, y, h, DIRECTION_RIGHT);

    if (b_set)
        ab_draw_arrow_mark(screen, xb, y, h, DIRECTION_LEFT);
}

#endif

/* A peak meter bar with the hold option: the level falls back by the peak
 * release rate - pixels per tick, here of a bar of the given size - and
 * the highest recent level is held for the peak hold time. */
static unsigned long peak_bar_hold(struct progressbar *pb, unsigned long end,
                                   int size)
{
    int release, hold_ticks;
    long delta = current_tick - pb->last_tick;
    int level = end;

    peak_meter_get_times(&release, &hold_ticks);
    pb->last_tick = current_tick;
    if (size <= 0)
        size = 1;
    if (delta >= 0 && delta < HZ)
        level = MAX(level, pb->level - delta * release * MAX_PEAK / size);
    pb->level = level;

    if (TIME_AFTER(current_tick, pb->hold_tick))
        pb->hold_pos = 0;
    if (level > pb->hold_pos)
    {
        pb->hold_pos = level;
        pb->hold_tick = current_tick + hold_ticks;
    }
    return level;
}

#if defined(HAVE_LCD_COLOR) && LCD_DEPTH >= 16 && !defined(DISABLE_ALPHA_BITMAP)
extern void lcd_alpha_bitmap_part(const unsigned char *src, int src_x,
                                  int src_y, int stride, int x, int y,
                                  int width, int height);
#endif

#if LCD_DEPTH >= 16
/* The format's mark, then a lossless file's bit depth and sample rate and its
   bitrate, a lossy one's bitrate, all in the theme's colour for the bitrate, or
   under Cover Colours the colour of the lines over it. The texts are on the
   baseline of the viewport's font, in the font of a viewport the theme names
   "bitrate" and doesn't show (in Classic lighter letters), or the viewport's.
   When the whole line doesn't fit, a lossless file's goes without the bitrate,
   then without the rate's tenth ("24/176"). Right to left the line is its
   mirror in the viewport: the texts by putsxy(), which mirrors there, the
   mark at the other end, its name read as anywhere. */
#define FORMAT_TEXT_Y   1
#define BITRATE_GAP     7

/* The mark: a capsule with the format's name in capitals of 6 rows, with 2
   over and under them, 3 columns at the ends, and a gap of 5 to the text */
#define MARK_ROWS       10
#define MARK_PAD_X      3
#define MARK_PAD_Y      2
#define MARK_GAP        5
#define MARK_LETTERS    5
#define MARK_GLYPH_ROWS 6
#define MARK_MAX_WIDTH  (MARK_LETTERS * 6 - 1 + 2 * MARK_PAD_X)
#define MARK_STRIDE     ((MARK_MAX_WIDTH + 1) & ~1)

/* A capital, each row's bits its columns, the left one the highest */
struct mark_glyph
{
    unsigned char width;
    unsigned char rows[MARK_GLYPH_ROWS];
};

/* A to Z, 0 to 9 and + */
static const struct mark_glyph mark_glyphs[] =
{
    { 4, { 0b0110, 0b1001, 0b1001, 0b1111, 0b1001, 0b1001 } },
    { 4, { 0b1110, 0b1001, 0b1110, 0b1001, 0b1001, 0b1110 } },
    { 4, { 0b0111, 0b1000, 0b1000, 0b1000, 0b1000, 0b0111 } },
    { 4, { 0b1110, 0b1001, 0b1001, 0b1001, 0b1001, 0b1110 } },
    { 4, { 0b1111, 0b1000, 0b1110, 0b1000, 0b1000, 0b1111 } },
    { 4, { 0b1111, 0b1000, 0b1110, 0b1000, 0b1000, 0b1000 } },
    { 4, { 0b0111, 0b1000, 0b1011, 0b1001, 0b1001, 0b0111 } },
    { 4, { 0b1001, 0b1001, 0b1111, 0b1001, 0b1001, 0b1001 } },
    { 3, { 0b111,  0b010,  0b010,  0b010,  0b010,  0b111  } },
    { 4, { 0b0001, 0b0001, 0b0001, 0b0001, 0b1001, 0b0110 } },
    { 4, { 0b1001, 0b1010, 0b1100, 0b1010, 0b1001, 0b1001 } },
    { 4, { 0b1000, 0b1000, 0b1000, 0b1000, 0b1000, 0b1111 } },
    { 5, { 0b10001, 0b11011, 0b10101, 0b10001, 0b10001, 0b10001 } },
    { 4, { 0b1001, 0b1101, 0b1011, 0b1001, 0b1001, 0b1001 } },
    { 4, { 0b0110, 0b1001, 0b1001, 0b1001, 0b1001, 0b0110 } },
    { 4, { 0b1110, 0b1001, 0b1001, 0b1110, 0b1000, 0b1000 } },
    { 4, { 0b0110, 0b1001, 0b1001, 0b1001, 0b1010, 0b0101 } },
    { 4, { 0b1110, 0b1001, 0b1001, 0b1110, 0b1010, 0b1001 } },
    { 4, { 0b0111, 0b1000, 0b0110, 0b0001, 0b0001, 0b1110 } },
    { 3, { 0b111,  0b010,  0b010,  0b010,  0b010,  0b010  } },
    { 4, { 0b1001, 0b1001, 0b1001, 0b1001, 0b1001, 0b0110 } },
    { 5, { 0b10001, 0b10001, 0b10001, 0b01010, 0b01010, 0b00100 } },
    { 5, { 0b10001, 0b10001, 0b10001, 0b10101, 0b11011, 0b10001 } },
    { 4, { 0b1001, 0b1001, 0b0110, 0b0110, 0b1001, 0b1001 } },
    { 3, { 0b101,  0b101,  0b101,  0b010,  0b010,  0b010  } },
    { 4, { 0b1111, 0b0001, 0b0010, 0b0100, 0b1000, 0b1111 } },
    { 4, { 0b0110, 0b1001, 0b1011, 0b1101, 0b1001, 0b0110 } },
    { 3, { 0b010,  0b110,  0b010,  0b010,  0b010,  0b111  } },
    { 4, { 0b1110, 0b0001, 0b0001, 0b0110, 0b1000, 0b1111 } },
    { 4, { 0b1110, 0b0001, 0b0110, 0b0001, 0b0001, 0b1110 } },
    { 4, { 0b1001, 0b1001, 0b1001, 0b1111, 0b0001, 0b0001 } },
    { 4, { 0b1111, 0b1000, 0b1110, 0b0001, 0b0001, 0b1110 } },
    { 4, { 0b0110, 0b1000, 0b1110, 0b1001, 0b1001, 0b0110 } },
    { 4, { 0b1111, 0b0001, 0b0010, 0b0100, 0b0100, 0b0100 } },
    { 4, { 0b0110, 0b1001, 0b0110, 0b1001, 0b1001, 0b0110 } },
    { 4, { 0b0110, 0b1001, 0b1001, 0b0111, 0b0001, 0b0110 } },
    { 3, { 0b000,  0b010,  0b111,  0b010,  0b000,  0b000  } },
};

static const struct mark_glyph *mark_glyph(int c)
{
    if (c >= 'A' && c <= 'Z')
        return &mark_glyphs[c - 'A'];
    if (c >= '0' && c <= '9')
        return &mark_glyphs[26 + c - '0'];
    if (c == '+')
        return &mark_glyphs[36];
    return NULL;
}

/* The name in a format's mark: its label in capitals, digits and +, five at
   most, or a short name where the label is long or not the one people use */
static void format_mark_label(unsigned int codec, char label[MARK_LETTERS + 1])
{
    const char *name;
    int n = 0;

    switch (codec)
    {
        case AFMT_MPC_SV7:
        case AFMT_MPC_SV8:      name = "MPC";  break;
        case AFMT_SPEEX:        name = "SPX";  break;
        case AFMT_WMAPRO:
        case AFMT_WMAVOICE:     name = "WMA";  break;
        case AFMT_RM_COOK:      name = "RA";   break;
        case AFMT_RM_AAC:       name = "AAC";  break;
        case AFMT_RM_ATRAC3:
        case AFMT_OMA_ATRAC3:   name = "AT3";  break;
        case AFMT_WAVE64:       name = "W64";  break;
        case AFMT_MP4_AAC_HE:   name = "AAC+"; break;
        default:                name = get_codec_string(codec); break;
    }
    for (; *name && n < MARK_LETTERS; name++)
    {
        int c = *name;
        if (c >= 'a' && c <= 'z')
            c -= 'a' - 'A';
        if (mark_glyph(c))
            label[n++] = c;
    }
    label[n] = '\0';
}

static int mark_width(const char *label)
{
    int width = 2 * MARK_PAD_X - 1;
    for (; *label; label++)
        width += mark_glyph(*label)->width + 1;
    return width;
}

/* The mark at x, y of the viewport, in its foreground colour, its capitals
   what is behind it. In alpha as a font's (0 all of the colour, 15 none), two
   pixels a byte, the first in its low nibble: the capsule's corners a quarter
   of a circle of 2.5 pixels, as much of each pixel as is in it. */
static void draw_format_mark(struct screen *display, int x, int y,
                             const char *label, int width)
{
    static const unsigned char corner[3][3] =
        { { 13, 4, 0 }, { 4, 0, 0 }, { 0, 0, 0 } };
    unsigned char alpha[MARK_ROWS][MARK_STRIDE / 2];

    memset(alpha, 0xff, sizeof(alpha));
    for (int r = 0; r < MARK_ROWS; r++)
    {
        const int cr = MIN(r, MARK_ROWS - 1 - r);
        for (int c = 0; c < width; c++)
        {
            const int cc = MIN(c, width - 1 - c);
            const int value = (cr < 3 && cc < 3) ? corner[cr][cc] : 0;
            alpha[r][c / 2] &= (c & 1) ? (value << 4) | 0x0f : value | 0xf0;
        }
    }
    /* the capitals' pixels none of the colour */
    for (int c = MARK_PAD_X; *label; label++)
    {
        const struct mark_glyph *g = mark_glyph(*label);
        for (int r = 0; r < MARK_GLYPH_ROWS; r++)
            for (int k = 0; k < g->width; k++)
                if (g->rows[r] & (1 << (g->width - 1 - k)))
                    alpha[MARK_PAD_Y + r][(c + k) / 2] |= ((c + k) & 1) ? 0xf0 : 0x0f;
        c += g->width + 1;
    }

#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    if (display->screen_type == SCREEN_MAIN)
    {
        display->set_drawmode(DRMODE_FG);
        lcd_alpha_bitmap_part(&alpha[0][0], 0, 0, MARK_STRIDE, x, y,
                              width, MARK_ROWS);
        return;
    }
#endif
    /* elsewhere the pixels more of the colour than not */
    display->set_drawmode(DRMODE_SOLID);
    for (int r = 0; r < MARK_ROWS; r++)
        for (int c = 0; c < width; c++)
            if (((alpha[r][c / 2] >> ((c & 1) * 4)) & 0x0f) < 8)
                display->drawpixel(x + c, y + r);
}

/* A lossless file's depth and rate in kHz, "16/44.1", "24/48", or without the
   tenth, "24/176" */
static void format_depth_rate(char *buf, size_t size, const struct mp3entry *id3,
                              bool tenth)
{
    const unsigned long tenths = (id3->frequency + 50) / 100;
    if (tenth && tenths % 10)
        snprintf(buf, size, str(LANG_DEPTH_RATE), id3->bits_per_sample,
                 (int)(tenths / 10), (int)(tenths % 10));
    else
        snprintf(buf, size, "%d/%d", id3->bits_per_sample,
                 (int)(tenth ? tenths / 10 : id3->frequency / 1000));
}

void draw_format_bitrate(struct gui_wps *gwps, struct skin_viewport *skin_viewport)
{
    struct screen *display = gwps->display;
    struct viewport *vp = &skin_viewport->vp;
    const struct mp3entry *id3 = get_wps_state()->id3;
    const struct skin_viewport *bitrate_vp =
        skin_find_item("bitrate", SKIN_FIND_VP, gwps->data);
    const int format_font = vp->font;
    const int bitrate_font = bitrate_vp ? bitrate_vp->vp.font : format_font;
    char label[MARK_LETTERS + 1], rate[24], bitrate[32];
    int rate_width = 0, bitrate_width = 0;

    screen_clear_area(display, 0, 0, vp->width, vp->height);
    if (!id3)
        return;

    /* What the database gives at first has no format, but it comes with what the
       path tells, and the bitrate, not the depth. AAC and ALAC have the same
       extensions, but iTunes makes AAC of 320 kbps at most, and ALAC is nearly
       always well over this. An ALAC file that's under it shows as AAC until
       the file has been read. A bitrate of 1 is the database having none. */
    unsigned int codec = id3->codectype;
    if (codec == AFMT_UNKNOWN)
    {
        codec = id3->path_codectype;
        if (codec == AFMT_MP4_ALAC || codec == AFMT_MP4_AAC
            || codec == AFMT_MP4_AAC_HE)
            codec = id3->bitrate < 400 ? AFMT_MP4_AAC : AFMT_MP4_ALAC;
    }
    const bool has_depth = id3->bits_per_sample && id3->frequency;
    if (codec == AFMT_UNKNOWN || codec >= AFMT_NUM_CODECS
        || (id3->bitrate <= 1 && !has_depth))
        return;
    format_mark_label(codec, label);
    if (!*label)
        return;

    /* the texts measured in their font; a lossless file's line without the
       bitrate if it doesn't fit, then without the rate's tenth */
    vp->font = bitrate_font;
    if (id3->bitrate > 1)
    {
        if (id3->bitrate >= 1000)
            snprintf(bitrate, sizeof(bitrate), str(LANG_BITRATE_MBPS),
                     (int)((id3->bitrate + 50) / 1000),
                     (int)((id3->bitrate + 50) / 100 % 10));
        else
            snprintf(bitrate, sizeof(bitrate), str(LANG_BITRATE_KBPS),
                     (int)id3->bitrate);
        display->getstringsize(bitrate, &bitrate_width, NULL);
    }
    const int mark_w = mark_width(label);
    if (has_depth)
    {
        format_depth_rate(rate, sizeof(rate), id3, true);
        display->getstringsize(rate, &rate_width, NULL);
        int width = mark_w + MARK_GAP + rate_width;
        if (bitrate_width && width + BITRATE_GAP + bitrate_width > vp->width)
            bitrate_width = 0;
        if (width > vp->width)
        {
            format_depth_rate(rate, sizeof(rate), id3, false);
            display->getstringsize(rate, &rate_width, NULL);
        }
    }

    const unsigned old_fg = display->get_foreground();
    /* a theme with a tone has it neutral, as the album's line over it: not
       the tint its small text takes */
    unsigned colour = ui_theme_current()->cover_tone
        ? ui_theme_look(global_settings.dark_theme)->colour[UI_COLOUR_BITRATE]
        : ui_colour(UI_COLOUR_BITRATE);
#ifdef HAVE_ALBUMART
    const struct cover_palette *palette = cover_palette_get();
    /* under Cover Colours as the lines over it: Neo's neutral ones take
       the secondary colour, Classic's the muted one */
    if (palette)
        colour = ui_theme_current()->cover_tone ? palette->secondary : palette->muted;
#endif
    display->set_foreground(colour);

    /* the capsule from 8 rows over the baseline to one under it: centred on
       capitals 8 rows high, as the themes' fonts' are (Classic's lighter ones
       are 7, their middle half a row under the capsule's) */
    const int baseline = FORMAT_TEXT_Y + font_get(format_font)->ascent - 1;
    const int text_y = baseline + 1 - font_get(bitrate_font)->ascent;
    draw_format_mark(display, VP_IS_RTL(vp) ? vp->width - mark_w : 0,
                     baseline + 2 - MARK_ROWS, label, mark_w);

    display->set_drawmode(DRMODE_FG);
    int x = mark_w + MARK_GAP;
    if (has_depth)
    {
        display->putsxy(x, text_y, rate);
        x += rate_width + BITRATE_GAP;
    }
    if (bitrate_width)
        display->putsxy(x, text_y, bitrate);
    vp->font = format_font;

    display->set_drawmode(DRMODE_SOLID);
    display->set_foreground(old_fg);
}
#else
void draw_format_bitrate(struct gui_wps *gwps, struct skin_viewport *skin_viewport)
{
    (void)gwps;
    (void)skin_viewport;
}
#endif /* LCD_DEPTH >= 16 */

#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
static bool in_cover_colours(const struct gui_wps *gwps, const struct bitmap *bm)
{
    const struct cover_palette *palette = cover_palette_get();
    /* (a theme with a tone has its own way: draw_marks_part()) */
    return palette && palette->whole_screen && bm->format != FORMAT_MONO
        && gwps->data == skin_get_gwps(WPS, SCREEN_MAIN)->data
        && !ui_theme_current()->cover_tone;
}

/* The columns of a picture's line that a part of it from src_x, width wide,
   draws, the only ones the screen's bitmap functions read of it as they
   clip it: from *from, *to - *from of them, 0 or fewer for none */
static void part_columns(const struct bitmap *bm, int src_x, int width,
                         int *from, int *to)
{
    *from = MAX(src_x, 0);
    *to = MIN(src_x + width, bm->width);
}

/* A part of a picture of a theme with a tone whose shape is in its alpha, as
   its stars and glyphs, or of any theme's on the lists' status line in a
   page's colours: each pixel's colour by cover_palette_mark_colour(),
   its alpha kept. A line at a time, the line's alpha after its pixels;
   nothing is taken for it. No wider than the screen */
static void draw_marks_part(struct screen *display, const struct bitmap *bm,
                            int src_x, int src_y, int x, int y, int width, int height)
{
    static uint32_t line[(LCD_WIDTH * sizeof(fb_data) + LCD_WIDTH / 2) / 4 + 2];
    const struct viewport *const vp = *display->current_viewport;
    const bool status = vp->y + y + height <= ui_metric(UI_METRIC_STATUS_ROWS);
    const int alpha_stride = (bm->width + 1) / 2;
    const fb_data *row = (const fb_data *)bm->data + bm->width * src_y;
    const unsigned char *alpha = bm->data + bm->alpha_offset + src_y * alpha_stride;
    fb_data *const pixels = (fb_data *)line;
    struct bitmap line_bm = *bm;

    int from, to;
    part_columns(bm, src_x, width, &from, &to);
    line_bm.data = (void *)line;
    line_bm.height = 1;
    line_bm.alpha_offset = bm->width * sizeof(fb_data);
    for (int i = 0; i < height; i++, row += bm->width, alpha += alpha_stride)
    {
        for (int c = from; c < to; c++)
            pixels[c] = FB_SCALARPACK(
                cover_palette_mark_colour(FB_UNPACK_SCALAR_LCD(row[c]), status));
        memcpy((unsigned char *)line + line_bm.alpha_offset, alpha, alpha_stride);
        display->bmp_part(&line_bm, src_x, 0, x, y + i, width, 1);
    }
}

/* Whether a picture of a progress bar of Now Playing, its fill or its knob,
   takes the cover's colour a line at a time (cover_palette_bar_tinted()) */
static bool bar_in_cover_tint(const struct gui_wps *gwps, const struct bitmap *bm)
{
    return bm->format != FORMAT_MONO && bm->width <= LCD_WIDTH
        && gwps->display->screen_type == SCREEN_MAIN
        && gwps->data == skin_get_gwps(WPS, SCREEN_MAIN)->data
        && cover_palette_bar_tinted();
}

/* A part of such a picture, a line at a time, any alpha after the line's
   pixels; nothing is taken for it */
static void draw_cover_bar_part(struct screen *display, const struct bitmap *bm,
                                int src_x, int src_y, int x, int y, int width,
                                int height)
{
    static uint32_t line[(LCD_WIDTH * sizeof(fb_data) + LCD_WIDTH / 2) / 4 + 2];
    const int alpha_stride = (bm->width + 1) / 2;
    const fb_data *row = (const fb_data *)bm->data + bm->width * src_y;
    const unsigned char *alpha = bm->data + bm->alpha_offset + src_y * alpha_stride;
    fb_data *const pixels = (fb_data *)line;
    struct bitmap line_bm = *bm;

    int from, to;
    part_columns(bm, src_x, width, &from, &to);
    line_bm.data = (void *)line;
    line_bm.height = 1;
    if (bm->alpha_offset > 0)
        line_bm.alpha_offset = bm->width * sizeof(fb_data);
    for (int i = 0; i < height; i++, row += bm->width, alpha += alpha_stride)
    {
        cover_palette_bar_line(row + from, pixels + from, to - from);
        if (bm->alpha_offset > 0)
            memcpy((unsigned char *)line + line_bm.alpha_offset, alpha, alpha_stride);
        display->bmp_part(&line_bm, src_x, 0, x, y + i, width, 1);
    }
}

/* whether a picture of Now Playing is drawn so: any with alpha once a theme
   with a tone has the screen filled with the cover's colour; and of the
   lists' status line while it has a page's (cover_palette_status_fill()) */
static bool in_tone_fill(const struct gui_wps *gwps, const struct bitmap *bm)
{
    if (bm->alpha_offset <= 0 || bm->format == FORMAT_MONO || bm->width > LCD_WIDTH
        || gwps->display->screen_type != SCREEN_MAIN)
        return false;
    if (gwps->data == skin_get_gwps(WPS, SCREEN_MAIN)->data)
        return cover_palette_tone_filled(NULL);
    return gwps->data == skin_get_gwps(CUSTOM_STATUSBAR, SCREEN_MAIN)->data
        && cover_palette_status_filled();
}
#endif

/* What the fill of a bar is drawn from, in the colours of the cover if they are on the
   whole screen: it's drawn from inside the scrollbar code, so a copy of all of it */
static struct bitmap *tinted_bar_bitmap(const struct gui_wps *gwps, struct bitmap *bm)
{
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    static struct bitmap tinted;

    if (in_cover_colours(gwps, bm) && bm->alpha_offset == 0)
    {
        void *pixels = cover_palette_bar(bm);
        if (pixels)
        {
            tinted = *bm;
            tinted.data = pixels;
            return &tinted;
        }
    }
#else
    (void)gwps;
#endif
    return bm;
}

/* the image being drawn keeps its own colours, as the battery does */
static bool keep_own_colours;
/* and is a progress bar's own track (%pb's backdrop) */
static bool bar_track;
/* and is in the theme's accent (%xA) */
static bool accent_image;
/* and is a progress bar's fill or its knob, in the cover's colour under Text
   and Stars where it has one (bar_in_cover_tint()) */
static bool bar_part;

#if LCD_DEPTH >= 16
/* A line of a picture that takes Classic's colour, in it if it has one (as
   it has a line of the screen's width at most): the line at the screen's
   row y, whose pale tints are the status line's own there (the theme's
   rows of it, Classic (7G)'s 20); else the picture's own */
static const fb_data *accent_row(bool accent, const fb_data *row, int count, int y)
{
    static fb_data line[LCD_WIDTH];
    if (!accent)
        return row;
    const bool status = y < ui_theme_status_rows();
    fb_data from = 0, to = 0;
    for (int i = 0; i < count; i++)
    {
        /* whole rows of a colour, as a bar's */
        if (i == 0 || row[i] != from)
        {
            from = row[i];
            to = FB_SCALARPACK(ui_theme_accent(FB_UNPACK_SCALAR_LCD(from), status));
        }
        line[i] = to;
    }
    return line;
}
#endif

/* A bitmap of the theme, in the colours of the cover if they are on the whole screen,
   and in Classic's colour if it takes it */
static void draw_bmp_part(struct gui_wps *gwps, const struct bitmap *bm,
                          int src_x, int src_y, int x, int y, int width, int height)
{
#if LCD_DEPTH >= 16
    const bool accent = accent_image && ui_theme_accent_shown()
                        && bm->format != FORMAT_MONO && bm->width <= LCD_WIDTH
                        && gwps->display->screen_type == SCREEN_MAIN;
    const int top = (*gwps->display->current_viewport)->y + y;
#endif
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    if (in_tone_fill(gwps, bm))
    {
        draw_marks_part(gwps->display, bm, src_x, src_y, x, y, width, height);
        return;
    }
    if (width <= LCD_WIDTH && in_cover_colours(gwps, bm))
    {
        static fb_data line[LCD_WIDTH];
        struct bitmap line_bm = *bm;
        const fb_data *row = (const fb_data *)bm->data + src_y * bm->width + src_x;

        /* an icon of the status bar as the theme has it, if it reads so there:
           in Classic's colour, its own then; tinted, the picture's shades as
           they are, which the cover's colours are made for */
        bool own_ink = false;
        if (global_settings.status_icons == STATUS_ICONS_OWN
            && cover_palette_in_status_bar(top))
        {
            const int left = (*gwps->display->current_viewport)->x + x;
            int most = 0;
            const fb_data *r = row;
            for (int i = 0; i < height; i++, r += bm->width)
                cover_palette_status_bar_contrast(accent_row(accent, r, width, top + i),
                                                  width, left, top + i, &most);
            own_ink = most >= COVER_PALETTE_ICON_CONTRAST;
        }

        if (bm->alpha_offset > 0)
        {
            /* Its alpha channel comes after its pixels, in whole bytes a row, so a line
               of each with the line's alpha after it. The line is laid out at all of
               the bitmap's width, so its alpha and its pixels stay in step; only the
               part's columns are tinted (part_columns()). */
            static uint32_t alpha_line[(LCD_WIDTH * sizeof(fb_data) + LCD_WIDTH / 2) / 4 + 2];
            fb_data *const pixels = (fb_data *)alpha_line;
            const int alpha_stride = (bm->width + 1) / 2;
            const unsigned char *alpha = bm->data + bm->alpha_offset + src_y * alpha_stride;
            if (bm->width > LCD_WIDTH)
            {
                gwps->display->bmp_part(bm, src_x, src_y, x, y, width, height);
                return;
            }
            row -= src_x;
            int from, to;
            part_columns(bm, src_x, width, &from, &to);
            line_bm.data = (void *)alpha_line;
            line_bm.height = 1;
            line_bm.alpha_offset = bm->width * sizeof(fb_data);
            for (int i = 0; i < height; i++, row += bm->width, alpha += alpha_stride)
            {
                cover_palette_tint_line(row + from, pixels + from, to - from, top + i);
                if (own_ink)
                    cover_palette_keep_ink(accent_row(accent, row + from, to - from,
                                                      top + i),
                                           pixels + from, to - from);
                else if (keep_own_colours)
                    cover_palette_keep_colours(accent_row(accent, row + from, to - from,
                                                          top + i),
                                               pixels + from, to - from);
                memcpy((unsigned char *)alpha_line + line_bm.alpha_offset, alpha, alpha_stride);
                gwps->display->bmp_part(&line_bm, src_x, 0, x, y + i, width, 1);
            }
            return;
        }

        line_bm.data = (void *)line;
        line_bm.width = width;
        line_bm.height = 1;
        /* under Fill a bar's track as Classic's trough is there */
        const bool track = bar_track && cover_palette_filled();
        for (int i = 0; i < height; i++, row += bm->width)
        {
            if (track)
            {
                cover_palette_track_line(bm, src_x, src_y + i, line, width);
                gwps->display->bmp_part(&line_bm, 0, 0, x, y + i, width, 1);
                continue;
            }
            cover_palette_tint_line(row, line, width, top + i);
            if (own_ink)
                cover_palette_keep_ink(accent_row(accent, row, width, top + i), line, width);
            else if (keep_own_colours)
                cover_palette_keep_colours(accent_row(accent, row, width, top + i),
                                           line, width);
            gwps->display->bmp_part(&line_bm, 0, 0, x, y + i, width, 1);
        }
        return;
    }
    /* under Text and Stars a bar's fill and knob in the cover's colour, not
       Classic's: as Whole Screen has them (the owner, 2026-12-07) */
    if (bar_part && bar_in_cover_tint(gwps, bm))
    {
        draw_cover_bar_part(gwps->display, bm, src_x, src_y, x, y, width, height);
        return;
    }
#endif
#if LCD_DEPTH >= 16
    if (accent)
    {
        /* a line at a time, as above: the line's alpha after its pixels */
        static uint32_t accent_line[(LCD_WIDTH * sizeof(fb_data) + LCD_WIDTH / 2) / 4 + 2];
        struct bitmap line_bm = *bm;
        const fb_data *row = (const fb_data *)bm->data + src_y * bm->width;
        const int alpha_stride = (bm->width + 1) / 2;
        const unsigned char *alpha = bm->data + bm->alpha_offset + src_y * alpha_stride;
        int from, to;
        part_columns(bm, src_x, width, &from, &to);
        line_bm.data = (void *)accent_line;
        line_bm.height = 1;
        if (bm->alpha_offset > 0)
            line_bm.alpha_offset = bm->width * sizeof(fb_data);
        for (int i = 0; i < height; i++, row += bm->width, alpha += alpha_stride)
        {
            if (to > from)
                memcpy((fb_data *)accent_line + from,
                       accent_row(true, row + from, to - from, top + i),
                       (to - from) * sizeof(fb_data));
            if (bm->alpha_offset > 0)
                memcpy((unsigned char *)accent_line + line_bm.alpha_offset, alpha,
                       alpha_stride);
            gwps->display->bmp_part(&line_bm, src_x, 0, x, y + i, width, 1);
        }
        return;
    }
#endif
    gwps->display->bmp_part(bm, src_x, src_y, x, y, width, height);
}

/* A bar's fill that takes Classic's colour, in it as gui_bitmap_scrollbar_draw()
   draws the picture; with cover, in the cover's colour instead, under Text and
   Stars (bar_in_cover_tint()): false if it isn't drawn so. Not under Whole
   Screen or Fill, whose bar is the picture's own tinted (tinted_bar_bitmap()) */
static bool draw_accent_bar(struct gui_wps *gwps, struct gui_img *img, bool cover,
                            int x, int y, int width, int height, int items,
                            int max_shown, unsigned flags)
{
#if LCD_DEPTH >= 16
    struct screen *const display = gwps->display;
    if (!cover && (!img->accent || !ui_theme_accent_shown()
                   || display->screen_type != SCREEN_MAIN))
        return false;
#ifdef HAVE_ALBUMART
    if (in_cover_colours(gwps, &img->bm))
        return false;
#endif
    display->set_drawmode(DRMODE_SOLID|DRMODE_INVERSEVID);
    if (!(flags & DONT_CLEAR_EXCESS))
        display->fillrect(x, y, width, height);
    display->set_drawmode(DRMODE_SOLID);
    if (flags & INNER_NOFILL)
        return true;
    int src_x, src_y;
    gui_bitmap_scrollbar_part(&img->bm, &x, &y, &width, &height, items, 0, max_shown,
                              flags, &src_x, &src_y);
    if (width > 0 && height > 0)
    {
        accent_image = !cover;
        bar_part = cover;
        draw_bmp_part(gwps, &img->bm, src_x, src_y, x, y, width, height);
        accent_image = false;
        bar_part = false;
    }
    return true;
#else
    (void)gwps; (void)img; (void)cover; (void)x; (void)y; (void)width; (void)height;
    (void)items; (void)max_shown; (void)flags;
    return false;
#endif
}

#if LCD_DEPTH >= 16
/* Now Playing's volume bar (%pv), where its skin has one: the first in its
   viewports' lines, conditional ones too, and the viewport it stands in */
static struct progressbar *volume_bar_in(char *buf, struct skin_element *e)
{
    for (; e; e = SKINOFFSETTOPTR(buf, e->next))
    {
        if (e->type == TAG)
        {
            struct wps_token *token = SKINOFFSETTOPTR(buf, e->data);
            if (token && token->type == SKIN_TOKEN_VOLUMEBAR)
                return SKINOFFSETTOPTR(buf, token->value.data);
        }
        OFFSETTYPE(struct skin_element *) *kids = SKINOFFSETTOPTR(buf, e->children);
        for (int i = 0; kids && i < e->children_count; i++)
        {
            struct progressbar *pb = volume_bar_in(buf, SKINOFFSETTOPTR(buf, kids[i]));
            if (pb)
                return pb;
        }
    }
    return NULL;
}

static struct progressbar *volume_bar(struct wps_data *data, char *buf,
                                      struct skin_viewport **svp)
{
    for (struct skin_element *vp = SKINOFFSETTOPTR(buf, data->tree); vp;
         vp = SKINOFFSETTOPTR(buf, vp->next))
    {
        OFFSETTYPE(struct skin_element *) *kids = SKINOFFSETTOPTR(buf, vp->children);
        for (int i = 0; kids && i < vp->children_count; i++)
        {
            struct progressbar *pb = volume_bar_in(buf, SKINOFFSETTOPTR(buf, kids[i]));
            if (pb)
            {
                *svp = SKINOFFSETTOPTR(buf, vp->data);
                return *svp ? pb : NULL;
            }
        }
    }
    return NULL;
}

/* a picture's loaded data, NULL for none or one of one colour's bits */
static const struct bitmap *loaded_bitmap(char *buf, OFFSETTYPE(struct gui_img *) offset)
{
    struct gui_img *img = SKINOFFSETTOPTR(buf, offset);
    if (!img || !img->loaded || img->buflib_handle <= 0 || img->bm.format == FORMAT_MONO)
        return NULL;
    img->bm.data = core_get_data(img->buflib_handle);
    return &img->bm;
}

/* A bar of another width than its picture: the picture's left half at its
   start and its right half at its end, each half of the bar if it is
   narrower; wider, the picture's middle column over and over between them.
   Of the bar's columns from..to, those of each part, in the picture's
   columns and the bar's; one of the middle the same column of the picture
   in each of its own */
struct bar_run { int src, dst, width; bool repeat; };
static int bar_runs(int pic_width, int width, int from, int to, struct bar_run run[3])
{
    const int left = MIN(width / 2, pic_width / 2);
    const int right = width - MIN(width - width / 2, pic_width - pic_width / 2);
    int n = 0;
    if (from < MIN(to, left))
        run[n++] = (struct bar_run){ from, from, MIN(to, left) - from, false };
    const int a = MAX(from, left), b = MIN(to, right);
    if (a < b)
        run[n++] = (struct bar_run){ pic_width / 2, a, b - a, true };
    from = MAX(from, right);
    if (from < to)
        run[n++] = (struct bar_run){ pic_width - (width - from), from, to - from, false };
    return n;
}

/* the bar's parts, if it can be drawn width wide */
struct volume_bar_parts
{
    char *buf;
    struct progressbar *pb;
    const struct bitmap *bm, *track;
    const fb_data *backdrop;
    int x, y, rows;
    int track_width; /* of the track picture, or of the bar's place in the backdrop */
};

static bool volume_bar_parts(struct volume_bar_parts *p, int width)
{
    struct wps_data *data = skin_get_gwps(WPS, SCREEN_MAIN)->data;
    struct skin_viewport *svp;
    p->buf = data->wps_loaded ? get_skin_buffer(data) : NULL;
    p->pb = p->buf ? volume_bar(data, p->buf, &svp) : NULL;
    p->bm = p->pb && !p->pb->nobar ? loaded_bitmap(p->buf, p->pb->image) : NULL;
    if (!p->bm || p->bm->width < 2 || width < 2 || width > LCD_WIDTH)
        return false;
    p->track = loaded_bitmap(p->buf, p->pb->backdrop);
    if (p->track && p->track->width < 2)
        return false;
    /* the track in Now Playing's backdrop where its bar stands, as Classic's:
       only its own columns, which Classic (5G)'s fill is wider than */
    p->backdrop = p->track ? NULL : skin_backdrop_buffer(data->backdrop_id);
    p->x = svp->vp.x + p->pb->x;
    p->y = svp->vp.y + MAX(p->pb->y, 0);
    p->rows = p->bm->height;
    p->track_width = p->track ? p->track->width
                     : p->pb->width > 0 ? p->pb->width : p->bm->width;
    if (p->track)
        p->rows = MIN(p->rows, p->track->height);
    else if (!p->backdrop || p->track_width < 2 || p->x < 0
             || p->x + p->track_width > LCD_WIDTH
             || p->y < 0 || p->y + p->rows > LCD_HEIGHT)
        return false;
    return true;
}

/* the fill's one colour in a theme with a tone, as the bar has it there: 0
   if it is a picture of its own colours */
static unsigned bar_flat_colour(const struct bitmap *bm)
{
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    if (bm->alpha_offset > 0 && ui_theme_current()->cover_tone)
    {
        const fb_data *pixels = (const fb_data *)bm->data;
        const unsigned plain = FB_UNPACK_SCALAR_LCD(
            pixels[bm->height / 2 * bm->width + bm->width / 2]);
        const unsigned flat = ui_theme_skin_text(plain);
        return flat == plain ? 0 : flat;
    }
#else
    (void)bm;
#endif
    return 0;
}
#endif /* LCD_DEPTH >= 16 */

bool skin_volume_bar_place(int *x, int *y, int *width, int *rows)
{
#if LCD_DEPTH >= 16
    struct volume_bar_parts p;
    if (!volume_bar_parts(&p, 2))
        return false;
    *x = p.x;
    *y = p.y;
    *width = p.pb->width > 0 ? p.pb->width : p.bm->width;
    *rows = p.rows;
    return true;
#else
    (void)x; (void)y; (void)width; (void)rows;
    return false;
#endif
}

int skin_volume_bar_rows(int width)
{
#if LCD_DEPTH >= 16
    struct volume_bar_parts p;
    return volume_bar_parts(&p, width) ? p.rows : 0;
#else
    (void)width;
    return 0;
#endif
}

bool skin_volume_bar_draw(int x, int y, int width, int rows, int fill)
{
#if LCD_DEPTH >= 16
    struct volume_bar_parts p;
    if (!volume_bar_parts(&p, width))
        return false;
    char *buf = p.buf;
    const struct progressbar *pb = p.pb;
    const struct bitmap *bm = p.bm, *track = p.track;
    const fb_data *backdrop = p.backdrop;
    const int bar_x = p.x, bar_y = p.y;
    rows = MIN(rows, p.rows);
    fill = MAX(MIN(fill, width), 0);
    /* the rows on the screen, for the loops that write the framebuffer
       themselves, clipped as the pictures' drawing clips */
    const int row_from = MAX(-y, 0), row_to = MIN(rows, LCD_HEIGHT - y);

    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *last = display->set_viewport(NULL);
    const unsigned old_fg = display->get_foreground();
    struct bar_run run[3];
    int n;

    /* the track, after the fill: a column at a time of the middle that
       repeats one */
    n = bar_runs(p.track_width, width, fill, width, run);
    for (int i = 0; i < n; i++)
    {
        for (int c = 0; c < (run[i].repeat ? run[i].width : 1); c++)
        {
            const int src = run[i].src, dst = run[i].dst + c;
            const int w = run[i].repeat ? 1 : run[i].width;
            if (!track)
            {
                const int skip = MAX(-(x + dst), 0);
                const int cols = MIN(w, LCD_WIDTH - (x + dst)) - skip;
                for (int r = row_from; cols > 0 && r < row_to; r++)
                    memcpy(FBADDR(x + dst + skip, y + r),
                           backdrop + (bar_y + r) * LCD_WIDTH + bar_x + src
                           + skip, cols * sizeof(fb_data));
                continue;
            }
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
            /* one colour, its shape in its alpha: in its tone, as the bar's */
            if (track->alpha_offset > 0)
            {
                const fb_data *pixels = (const fb_data *)track->data;
                const unsigned plain = FB_UNPACK_SCALAR_LCD(
                    pixels[track->height / 2 * track->width + track->width / 2]);
                const unsigned toned = ui_theme_surface(plain);
                if (toned != plain)
                {
                    display->set_foreground(toned);
                    display->set_drawmode(DRMODE_FG);
                    lcd_alpha_bitmap_part(track->data + track->alpha_offset, src, 0,
                                          ALIGN_UP(track->width, 2), x + dst, y,
                                          w, rows);
                    display->set_drawmode(DRMODE_SOLID);
                    continue;
                }
            }
#endif
            display->bmp_part(track, src, 0, x + dst, y, w, rows);
        }
    }

    /* the fill: in Classic's colour if it takes it, a theme's tone's grey if
       the picture is of one colour, else as it is */
    const struct gui_img *img = SKINOFFSETTOPTR(buf, pb->image);
    const bool accent = img->accent && ui_theme_accent_shown();
    const unsigned flat = bar_flat_colour(bm);
    n = bar_runs(bm->width, width, 0, fill, run);
    for (int i = 0; i < n; i++)
    {
        for (int c = 0; c < (run[i].repeat ? run[i].width : 1); c++)
        {
            const int src = run[i].src, dst = run[i].dst + c;
            const int w = run[i].repeat ? 1 : run[i].width;
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
            if (flat)
            {
                display->set_foreground(flat);
                display->set_drawmode(DRMODE_FG);
                lcd_alpha_bitmap_part(bm->data + bm->alpha_offset, src, 0,
                                      ALIGN_UP(bm->width, 2), x + dst, y, w, rows);
                display->set_drawmode(DRMODE_SOLID);
                continue;
            }
#endif
            display->bmp_part(bm, src, 0, x + dst, y, w, rows);
            /* Classic's bar, of no alpha: its colours in the framebuffer
               turned to Classic's colour, a run of one colour at a time */
            if (accent && bm->alpha_offset == 0)
            {
                const int skip = MAX(-(x + dst), 0);
                const int cols = MIN(w, LCD_WIDTH - (x + dst)) - skip;
                for (int r = row_from; cols > 0 && r < row_to; r++)
                {
                    fb_data *px = FBADDR(x + dst + skip, y + r);
                    fb_data from = 0, to = 0;
                    for (int k = 0; k < cols; k++)
                    {
                        if (k == 0 || px[k] != from)
                        {
                            from = px[k];
                            to = FB_SCALARPACK(ui_theme_accent(FB_UNPACK_SCALAR_LCD(from),
                                                               false));
                        }
                        px[k] = to;
                    }
                }
            }
        }
    }
    display->set_foreground(old_fg);
    display->set_viewport(last);
    return true;
#else
    (void)x; (void)y; (void)width; (void)rows; (void)fill;
    return false;
#endif
}

bool skin_volume_bar_colour(unsigned *colour)
{
#if LCD_DEPTH >= 16
    struct volume_bar_parts p;
    if (!volume_bar_parts(&p, 2))
        return false;
    *colour = bar_flat_colour(p.bm);
    if (!*colour)
    {
        const fb_data *pixels = (const fb_data *)p.bm->data;
        *colour = FB_UNPACK_SCALAR_LCD(
            pixels[p.bm->height / 2 * p.bm->width + p.bm->width / 2]);
    }
    return true;
#else
    (void)colour;
    return false;
#endif
}

#if LCD_DEPTH >= 16
/* whether the elements from e, and those in them, show the picture of that
   label: by %xd, or as the speaker of %nL */
static bool shows_image(char *buf, struct skin_element *e, const char *label,
                        const struct gui_img *img)
{
    for (; e; e = SKINOFFSETTOPTR(buf, e->next))
    {
        const struct wps_token *token = e->type == TAG ? SKINOFFSETTOPTR(buf, e->data)
                                                       : NULL;
        if (token && token->type == SKIN_TOKEN_IMAGE_PRELOAD_DISPLAY)
        {
            const struct image_display *id = SKINOFFSETTOPTR(buf, token->value.data);
            const char *shown = id ? SKINOFFSETTOPTR(buf, id->label) : NULL;
            if (shown && !strcmp(shown, label))
                return true;
        }
        else if (token && token->type == SKIN_TOKEN_VOLUME_LOCK)
        {
            const struct volume_lock *vl = SKINOFFSETTOPTR(buf, token->value.data);
            if (vl && SKINOFFSETTOPTR(buf, vl->speaker) == img)
                return true;
        }
        OFFSETTYPE(struct skin_element *) *kids = SKINOFFSETTOPTR(buf, e->children);
        for (int i = 0; kids && i < e->children_count; i++)
        {
            if (shows_image(buf, SKINOFFSETTOPTR(buf, kids[i]), label, img))
                return true;
        }
    }
    return false;
}
#endif

const struct bitmap *skin_volume_image(const char *label, int *x, int *y)
{
#if LCD_DEPTH >= 16
    struct wps_data *data = skin_get_gwps(WPS, SCREEN_MAIN)->data;
    if (!data->wps_loaded)
        return NULL;
    char *buf = get_skin_buffer(data);
    struct gui_img *img = skin_find_item(label, SKIN_FIND_IMAGE, data);
    if (!img || !img->loaded || img->buflib_handle <= 0 || img->bm.format == FORMAT_MONO)
        return NULL;
    /* where its viewport is */
    for (struct skin_element *vp = SKINOFFSETTOPTR(buf, data->tree); vp;
         vp = SKINOFFSETTOPTR(buf, vp->next))
    {
        const struct skin_viewport *svp = SKINOFFSETTOPTR(buf, vp->data);
        OFFSETTYPE(struct skin_element *) *kids = SKINOFFSETTOPTR(buf, vp->children);
        for (int i = 0; svp && kids && i < vp->children_count; i++)
        {
            if (shows_image(buf, SKINOFFSETTOPTR(buf, kids[i]), label, img))
            {
                img->bm.data = core_get_data(img->buflib_handle);
                *x = svp->vp.x + img->x;
                *y = svp->vp.y + img->y;
                return &img->bm;
            }
        }
    }
#else
    (void)label; (void)x; (void)y;
#endif
    return NULL;
}

/* When the volume bar was last drawn, a change of the volume to draw still, and
   when it came */
static long volume_shown_tick;
static bool volume_pending;
static long volume_changed_tick;

/* the bar's frames at most, apart: the BCM puts all of the screen on the panel
   at each, in more than a frame's time */
#define VOLUME_FRAME_TICKS 2

static unsigned long volume_bar_end(unsigned long end)
{
    volume_shown_tick = current_tick;
    volume_pending = false;
    return end;
}

void skin_volume_changed(enum skinnable_screens skin, enum screen_type screen)
{
    /* At once, unless it was drawn less than a frame's time ago: then at the
       frame's time. A step of the bar a step of the wheel, all of them the
       same, it goes as the wheel does without gliding between: the glide
       didn't feel quick, and steps of 1 to 4% of it went by fits */
    if (!TIME_BEFORE(current_tick, volume_shown_tick + VOLUME_FRAME_TICKS))
        skin_update_volume(skin, screen);
    else
    {
        volume_pending = true;
        volume_changed_tick = current_tick;
    }
}

/* the volume as the volume bar has it, 0 to 1000 */
int skin_volume_share(void)
{
    int minvol = sound_min(SOUND_VOLUME);
    int maxvol = sound_max(SOUND_VOLUME);
    const int length = 1000;
    int end;
#if defined(SHANLING_Q2) && !defined(SIMULATOR)
    if (shanlingq2_device_volume())
        /* the headset's own volume: a position on its scale, not a loudness */
        end = (global_status.volume - minvol) * length / MAX(maxvol - minvol, 1);
    else
#endif
#ifdef HAVE_PERCEPTUAL_VOLUME
    if (global_settings.volume_adjust_mode == VOLUME_ADJUST_PERCEPTUAL)
    {
        /* by the volume's step of the bar's even ones */
        int count;
        end = volume_get_step(&count) * length / MAX(count, 1);
    }
    else
#endif
#if defined(HAVE_PERCEPTUAL_VOLUME) || defined(HAVE_TOUCHSCREEN)
    end = to_normalized_volume(global_status.volume, minvol, maxvol, length);
#else
    end = (global_status.volume - minvol) * length / MAX(maxvol - minvol, 1);
#endif
    return end;
}

/* that, as Now Playing draws it now */
static int volume_share(void)
{
    return volume_bar_end(skin_volume_share());
}

#ifdef HAVE_PITCHCONTROL
/* The speed view's bar's mark (%kb's "mark"): its picture at Normal's place
   on the bar from x, its middle there, at its own y under the bar's top; in
   a theme with a tone a grey one in the colour its text takes there, as a
   slider's (draw_progressbar()). Its rows outside the bar's, which nothing
   else may draw again, are cleared first: blended over itself at each
   update, a mark of alpha went to its full ink */
static void draw_speed_view_mark(struct gui_wps *gwps, const struct progressbar *pb,
                                 int x, int y, int width, int height)
{
    struct gui_img *img = SKINOFFSETTOPTR(get_skin_buffer(gwps->data), pb->mark);
    int at, normal, last;
    if (!img || !img->loaded || !wps_speed_view_place(&at, &normal, &last) || last <= 0)
        return;
    struct screen *display = gwps->display;
    img->bm.data = core_get_data(img->buflib_handle);
    const int mx = x + skin_bar_place(width, normal, last) - img->bm.width / 2;
    const int my = y + img->y;
    const int w = img->bm.width, h = img->bm.height;
    if (my < y)
        screen_clear_area(display, mx, my, w, MIN(y, my + h) - my);
    if (my + h > y + height)
        screen_clear_area(display, mx, MAX(my, y + height), w,
                          my + h - MAX(my, y + height));
#if defined(HAVE_ALBUMART) && defined(HAVE_LCD_COLOR) && LCD_DEPTH >= 16 \
    && !defined(DISABLE_ALPHA_BITMAP)
    if (img->bm.alpha_offset > 0 && img->bm.format != FORMAT_MONO
        && display->screen_type == SCREEN_MAIN && ui_theme_current()->cover_tone
        && !in_tone_fill(gwps, &img->bm))
    {
        const fb_data *const pixels = (const fb_data *)img->bm.data;
        const unsigned plain = FB_UNPACK_SCALAR_LCD(
            pixels[img->bm.height / 2 * img->bm.width + img->bm.width / 2]);
        const unsigned colour = ui_theme_skin_text(plain);
        if (colour != plain)
        {
            const unsigned old_fg = display->get_foreground();
            display->set_foreground(colour);
            display->set_drawmode(DRMODE_FG);
            lcd_alpha_bitmap_part(img->bm.data + img->bm.alpha_offset, 0, 0,
                                  ALIGN_UP(img->bm.width, 2), mx, my,
                                  img->bm.width, img->bm.height);
            display->set_drawmode(DRMODE_SOLID);
            display->set_foreground(old_fg);
            return;
        }
    }
#endif
    display->set_drawmode(DRMODE_FG);
    draw_bmp_part(gwps, &img->bm, 0, 0, mx, my, img->bm.width, img->bm.height);
    display->set_drawmode(DRMODE_SOLID);
}
#endif

#if defined(HAVE_ALBUMART) && LCD_DEPTH >= 16
/* whether the fill's pixels are the track's, of two pictures of a size: read
   once both are loaded, as they stay so while the skin is */
static bool bar_fill_same(struct progressbar *pb, const struct gui_img *img,
                          const struct gui_img *track)
{
    if (pb->fill_same != FILL_SAME_UNKNOWN)
        return pb->fill_same == FILL_SAME_YES;
    const bool same = !memcmp(core_get_data(img->buflib_handle),
                              core_get_data(track->buflib_handle),
                              img->bm.width * img->bm.height * sizeof(fb_data));
    if (img->loaded && track->loaded
        && img->buflib_handle > 0 && track->buflib_handle > 0)
        pb->fill_same = same ? FILL_SAME_YES : FILL_SAME_NO;
    return same;
}
#endif

void draw_progressbar(struct gui_wps *gwps, struct skin_viewport* skin_viewport,
                      int line, struct progressbar *pb)
{
    struct screen *display = gwps->display;
    struct viewport *vp = &skin_viewport->vp;
    struct wps_state *state = get_wps_state();
    struct mp3entry *id3 = state->id3;
    int x = pb->x, y = pb->y, width = pb->width, height = pb->height;
    unsigned long length = 1, end = 0;
    int flags = HORIZONTAL;

    if (height < 0)
        height = font_get(vp->font)->height;

    if (y < 0)
    {
        int line_height = font_get(vp->font)->height;
        /* center the pb in the line, but only if the line is higher than the pb */
        int center = (line_height-height)/2;
        /* if Y was not set calculate by font height,Y is -line_number-1 */
        y = line*line_height + (0 > center ? 0 : center);
    }

    if (pb->type == SKIN_TOKEN_VOLUMEBAR)
    {
        length = 1000;
        end = volume_share();
    }
    else if (pb->type == SKIN_TOKEN_BATTERY_PERCENTBAR)
    {
        length = 100;
        end = battery_level();
    }
    else if (pb->type == SKIN_TOKEN_DISK_USEDBAR)
    {
        sector_t size = 0, free = 0;
        volume_size(IF_MV(0,) &size, &free);
        length = size;
        end = size - free;
    }
    else if (pb->type == SKIN_TOKEN_PLAYLIST_PROGRESSBAR)
    {
        unsigned long pl_elapsed, pl_total;
        if (id3 && wps_get_playlist_percent(id3,
                       id3->elapsed + state->ff_rewind_count,
                       &pl_elapsed, &pl_total)
            && pl_total > 0)
        {
            length = pl_total;
            end = pl_elapsed;
        }
    }
    else if (pb->type == SKIN_TOKEN_PEAKMETER_LEFTBAR ||
             pb->type == SKIN_TOKEN_PEAKMETER_RIGHTBAR)
    {
        int left, right, val;
        peak_meter_current_vals(&left, &right);
        val = pb->type == SKIN_TOKEN_PEAKMETER_LEFTBAR ? left : right;
        length = MAX_PEAK;
        end = peak_meter_scale_value(val, length);
        if (pb->hold)
            end = peak_bar_hold(pb, end, pb->horizontal ? width : height);
    }
    else if (pb->type == SKIN_TOKEN_PLAYLIST_PERCENTBAR)
    {
        length = playlist_amount();
        end = playlist_get_display_index();
    }
    else if (pb->type == SKIN_TOKEN_LIST_SCROLLBAR)
    {
        int val, min, max;
        skinlist_get_scrollbar(&val, &min, &max);
        end = val - min;
        length = max - min;
    }
    else if (pb->type == SKIN_TOKEN_SETTINGBAR)
    {
        int val, count;
        get_setting_info_for_bar(pb->setting, pb->setting_offset, &count, &val);
        length = count - 1;
        end = val;
    }
    else if (pb->type == SKIN_TOKEN_SPEED_VIEW_BAR)
    {
#ifdef HAVE_PITCHCONTROL
        int at, normal, last;
        if (wps_speed_view_place(&at, &normal, &last))
        {
            length = last;
            end = at;
        }
#endif
    }
#if CONFIG_TUNER
    else if (in_radio_screen() || (get_radio_status() != FMRADIO_OFF))
    {
#ifdef HAVE_RADIO_RSSI
        if (pb->type == SKIN_TOKEN_TUNER_RSSI_BAR)
        {
            int val = tuner_get(RADIO_RSSI);
            int min = tuner_get(RADIO_RSSI_MIN);
            int max = tuner_get(RADIO_RSSI_MAX);
            end = val - min;
            length = max - min;
        }
        else
#endif
        {
            int min = fm_region_data[global_settings.fm_region].freq_min;
            end = radio_get_current_frequency() - min;
            length = fm_region_data[global_settings.fm_region].freq_max - min;
        }
    }
#endif
    else if (id3 && id3->length)
    {
        length = id3->length;
        end = id3->elapsed + state->ff_rewind_count;
    }

    if (length <= 0)
    {
        length = 1;
        end = 0;
    }

    if (!pb->horizontal)
    {
        /* we want to fill upwards which is technically inverted. */
        flags = INVERTFILL;
    }

    if (pb->invert_fill_direction)
    {
        flags ^= INVERTFILL;
    }

    if (pb->nofill)
    {
        flags |= INNER_NOFILL;
    }

    if (pb->noborder)
    {
        flags |= BORDER_NOFILL;
    }

    const bool track_bar = pb->type == SKIN_TOKEN_PROGRESSBAR && (flags&HORIZONTAL)
                           && display->screen_type == SCREEN_MAIN;
    const int inset = !track_bar || !id3 ? 0
                      : id3->length >= 10 * 3600 * 1000 ? pb->inset_long
                      : id3->length >= 3600 * 1000 ? pb->inset : 0;
    const struct gui_img *knob = SKINOFFSETTOPTR(get_skin_buffer(gwps->data), pb->slider);
    const int knob_half = knob && pb->slider_centre ? knob->bm.width / 2 : 0;
    x += inset;
    width -= 2 * inset;
    if (track_bar && pb->times_y >= 0)
    {
        /* the times' places, clear of the knob's */
        const int times_h = font_get(vp->font)->height;
        screen_clear_area(display, 0, pb->times_y, x - knob_half, times_h);
        screen_clear_area(display, x + width + knob_half, pb->times_y,
                          vp->width - (x + width + knob_half), times_h);
    }

    if (SKINOFFSETTOPTR(get_skin_buffer(gwps->data), pb->slider))
    {
        struct gui_img *img = SKINOFFSETTOPTR(get_skin_buffer(gwps->data), pb->slider);
        if (pb->slider_centre)
        {
            /* clear the slider, which can stand out past the ends */
            if (flags&HORIZONTAL)
                screen_clear_area(display, x - img->bm.width / 2, y,
                                  width + img->bm.width, height);
            else
                screen_clear_area(display, x, y - img->bm.height / 2,
                                  width, height + img->bm.height);
        }
        else
        {
            /* clear the slider */
            screen_clear_area(display, x, y, width, height);

            /* account for the sliders width in the progressbar */
            if (flags&HORIZONTAL)
            {
                width -= img->bm.width;
            }
            else
            {
                height -= img->bm.height;
            }
        }
    }

#if LCD_DEPTH >= 16
    if (inset > 0)
    {
        /* The ends of the place as the screen is beside it: from the backdrop,
           whole patterns of its dither away (16 px), which has the empty bar
           here. Without one the clears above and the bar's own leave them
           plain, as they do where the bar draws its own track (Classic
           (7G)'s, over a reflection the backdrop has there). */
        const fb_data *backdrop = lcd_get_backdrop();
        const int away = (inset + 15) & ~15;
        const int top = vp->y + y, left = vp->x + pb->x;
        if (backdrop && !SKINOFFSETTOPTR(get_skin_buffer(gwps->data), pb->backdrop)
            && left >= away && left + pb->width + away <= LCD_WIDTH)
        {
            display->bitmap_part(backdrop, left - away, top,
                                 STRIDE(SCREEN_MAIN, LCD_WIDTH, LCD_HEIGHT),
                                 pb->x, y, inset, height);
            display->bitmap_part(backdrop, left + pb->width - inset + away, top,
                                 STRIDE(SCREEN_MAIN, LCD_WIDTH, LCD_HEIGHT),
                                 pb->x + pb->width - inset, y, inset, height);
        }
    }
#endif

    if (SKINOFFSETTOPTR(get_skin_buffer(gwps->data), pb->backdrop))
    {
        struct gui_img *img = SKINOFFSETTOPTR(get_skin_buffer(gwps->data), pb->backdrop);
        img->bm.data = core_get_data(img->buflib_handle);
        /* a shorter bar's track: the image's two ends, each half of the bar */
        const int first = inset > 0 ? width / 2 : pb->width;
        const int second = inset > 0 ? width - first : 0;
#if defined(HAVE_LCD_COLOR) && LCD_DEPTH >= 16 && !defined(DISABLE_ALPHA_BITMAP)
        /* A track of one colour, its shape in its alpha: in that colour's
           tone, where the theme's surfaces have one. Under a tone's Fill
           also where the cover's track is the picture's own grey: as a
           picture it would take a quiet mark's colour (draw_marks_part()) */
        unsigned toned = 0;
        bool flat = false;
        if (img->bm.alpha_offset > 0 && img->bm.format != FORMAT_MONO
            && display->screen_type == SCREEN_MAIN)
        {
            const fb_data *const pixels = (const fb_data *)img->bm.data;
            const unsigned plain = FB_UNPACK_SCALAR_LCD(
                pixels[img->bm.height / 2 * img->bm.width + img->bm.width / 2]);
            toned = ui_theme_surface(plain);
            flat = toned != plain;
#ifdef HAVE_ALBUMART
            flat = flat || in_tone_fill(gwps, &img->bm);
#endif
        }
#endif
#if defined(HAVE_LCD_COLOR) && LCD_DEPTH >= 16 && !defined(DISABLE_ALPHA_BITMAP)
        if (flat)
        {
            const unsigned char *const alpha = img->bm.data + img->bm.alpha_offset;
            const int stride = ALIGN_UP(img->bm.width, 2);
            const unsigned old_fg = display->get_foreground();
            display->set_foreground(toned);
            display->set_drawmode(DRMODE_FG);
            lcd_alpha_bitmap_part(alpha, 0, 0, stride, x, y, first, height);
            if (second > 0)
                lcd_alpha_bitmap_part(alpha, img->bm.width - second, 0, stride,
                                      x + first, y, second, height);
            display->set_drawmode(DRMODE_SOLID);
            display->set_foreground(old_fg);
        }
        else
#endif
        {
            bar_track = true;
            draw_bmp_part(gwps, &img->bm, 0, 0, x, y, first, height);
            if (second > 0)
                draw_bmp_part(gwps, &img->bm, img->bm.width - second, 0,
                              x + first, y, second, height);
            bar_track = false;
        }
        flags |= DONT_CLEAR_EXCESS;
    }

    if (!pb->nobar)
    {
        struct gui_img *img = SKINOFFSETTOPTR(get_skin_buffer(gwps->data), pb->image);
        bool fill_is_track = false, cover_fill = false;
#if defined(HAVE_ALBUMART) && LCD_DEPTH >= 16
        /* A fill that is the track's own picture, as Classic (7G)'s
           scrubber's, which shows no fill: under Fill the track as drawn
           there, as it would otherwise come out in the bar's colour
           (cover_palette_bar()); under Text and Stars drawn as it is, so
           the scrubber still shows no fill. Any other fill takes the
           cover's colour under Text and Stars (cover_fill) */
        const struct gui_img *track = SKINOFFSETTOPTR(get_skin_buffer(gwps->data),
                                                      pb->backdrop);
        const bool cover_bar = img && bar_in_cover_tint(gwps, &img->bm);
        const bool fill_same = img && track && !ui_theme_current()->cover_tone
            && (cover_palette_filled() || cover_bar)
            && img->bm.width == track->bm.width && img->bm.height == track->bm.height
            && img->bm.format != FORMAT_MONO && track->bm.format != FORMAT_MONO
            && img->bm.alpha_offset == 0 && track->bm.alpha_offset == 0
            && bar_fill_same(pb, img, track);
        fill_is_track = fill_same && cover_palette_filled();
        cover_fill = cover_bar && !fill_same;
#endif
        if (fill_is_track)
            ; /* nothing over the track */
        else if (img)
        {
            char *img_data = core_get_data(img->buflib_handle);
            img->bm.data = img_data;
#if defined(HAVE_ALBUMART) && defined(HAVE_LCD_COLOR) && LCD_DEPTH >= 16 \
    && !defined(DISABLE_ALPHA_BITMAP)
            /* a theme with a tone under Fill: the fill's shape in the
               colour Classic gives the bar, what the scrollbar would draw
               of it */
            unsigned bar_colour;
            bool flat_fill = in_tone_fill(gwps, &img->bm)
                             && cover_palette_tone_filled(&bar_colour);
            /* and without Fill, a fill in a grey the theme gives its tone
               (ui_theme_skin_text()): its shape in that colour */
            if (!flat_fill && img->bm.alpha_offset > 0 && img->bm.format != FORMAT_MONO
                && display->screen_type == SCREEN_MAIN && ui_theme_current()->cover_tone)
            {
                const fb_data *const pixels = (const fb_data *)img->bm.data;
                const unsigned plain = FB_UNPACK_SCALAR_LCD(
                    pixels[img->bm.height / 2 * img->bm.width + img->bm.width / 2]);
                bar_colour = ui_theme_skin_text(plain);
                flat_fill = bar_colour != plain;
            }
            if (flat_fill)
            {
                int fx = x, fy = y, fw = width, fh = height, sx, sy;
                if (!(flags & DONT_CLEAR_EXCESS))
                    screen_clear_area(display, x, y, width, height);
                gui_bitmap_scrollbar_part(&img->bm, &fx, &fy, &fw, &fh, length, 0,
                                          end, flags, &sx, &sy);
                if (!(flags & INNER_NOFILL) && fw > 0 && fh > 0)
                {
                    const unsigned old_fg = display->get_foreground();
                    display->set_foreground(bar_colour);
                    display->set_drawmode(DRMODE_FG);
                    lcd_alpha_bitmap_part(img->bm.data + img->bm.alpha_offset, sx, sy,
                                          ALIGN_UP(img->bm.width, 2), fx, fy, fw, fh);
                    display->set_drawmode(DRMODE_SOLID);
                    display->set_foreground(old_fg);
                }
            }
            else
#endif
            if (!draw_accent_bar(gwps, img, cover_fill, x, y, width, height, length, end,
                                 flags))
            {
                struct bitmap *bm = tinted_bar_bitmap(gwps, &img->bm);
                gui_bitmap_scrollbar_draw(display, bm, x, y, width, height,
                                          length, 0, end, flags);
                const struct gui_img *slider =
                    SKINOFFSETTOPTR(get_skin_buffer(gwps->data), pb->slider);
                if (pb->fill_under && slider && !pb->slider_centre
                    && (flags & HORIZONTAL) && !(flags & (INVERTFILL|INNER_NOFILL)))
                {
                    /* on from the fill's end to the middle of the slider,
                       at its place below (skin_bar_place()): the picture's
                       own columns there, as the bar's are */
                    int fx = x, fy = y, fw = width, fh = height, sx, sy;
                    gui_bitmap_scrollbar_part(bm, &fx, &fy, &fw, &fh, length, 0,
                                              end, flags, &sx, &sy);
                    const int from = fx - x + fw;
                    const int to = MIN(skin_bar_place(width, end, length)
                                       + slider->bm.width / 2, bm->width);
                    if (to > from)
                        display->bmp_part(bm, sx + fw, sy, x + from, fy, to - from, fh);
                }
            }
        }
        else
            gui_scrollbar_draw(display, x, y, width, height,
                               length, 0, end, flags);
    }

    /* the held peak of a peak meter bar: a block hold_size pixels thick
     * ending at the held level, cut from the fill image if the bar has one,
     * so that a bar drawn as LED segments holds a segment */
    if (pb->hold && pb->hold_pos > 0 &&
        (pb->type == SKIN_TOKEN_PEAKMETER_LEFTBAR ||
         pb->type == SKIN_TOKEN_PEAKMETER_RIGHTBAR))
    {
        struct gui_img *img = pb->nobar ? NULL :
                        SKINOFFSETTOPTR(get_skin_buffer(gwps->data), pb->image);
        int hx = x, hy = y, hw = width, hh = height;
        int len, pos, off, size = pb->hold_size;

        if (!img && !(flags&BORDER_NOFILL))
        {
            /* inside the frame, like the bar */
            hx++; hy++; hw -= 2; hh -= 2;
        }
        len = (flags&HORIZONTAL) ? hw : hh;
        pos = len * pb->hold_pos / MAX_PEAK;
        off = pos - size;
        if (off < 0)
        {
            size += off;
            off = 0;
        }
        if (flags&INVERTFILL)
            off = len - pos;

        if (flags&HORIZONTAL)
        {
            hx += off;
            hw = size;
        }
        else
        {
            hy += off;
            hh = size;
        }

        if (img)
        {
            /* the image maps onto the bar 1:1, as in the bar itself */
            int bx = hx - x, by = hy - y;
            img->bm.data = core_get_data(img->buflib_handle);
            hw = MIN(hw, img->bm.width - bx);
            hh = MIN(hh, img->bm.height - by);
            if (hw > 0 && hh > 0)
            {
                accent_image = img->accent;
                draw_bmp_part(gwps, &img->bm, bx, by, hx, hy, hw, hh);
                accent_image = false;
            }
        }
        else if (hw > 0 && hh > 0)
            display->fillrect(hx, hy, hw, hh);
    }

    if (SKINOFFSETTOPTR(get_skin_buffer(gwps->data), pb->slider))
    {
        int xoff = 0, yoff = 0;
        int w = width, h = height;
        struct gui_img *img = SKINOFFSETTOPTR(get_skin_buffer(gwps->data), pb->slider);
        img->bm.data = core_get_data(img->buflib_handle);

        if (flags&HORIZONTAL)
        {
            w = img->bm.width;
            xoff = skin_bar_place(width, end, length);
            if (flags&INVERTFILL)
                xoff = width - xoff;
            if (pb->slider_centre)
                xoff -= w / 2;
        }
        else
        {
            h = img->bm.height;
            yoff = skin_bar_place(height, end, length);
            if (flags&INVERTFILL)
                yoff = height - yoff;
            if (pb->slider_centre)
                yoff -= h / 2;
        }
#if defined(HAVE_ALBUMART) && defined(HAVE_LCD_COLOR) && LCD_DEPTH >= 16 \
    && !defined(DISABLE_ALPHA_BITMAP)
        /* in a theme with a tone a knob in the fill's grey is the fill's
           colour too (ui_theme_skin_text()): its shape in that colour.
           Under Fill it is a picture, coloured as the others are */
        unsigned knob_colour = 0;
        bool flat_knob = false;
        if (img->bm.alpha_offset > 0 && img->bm.format != FORMAT_MONO
            && display->screen_type == SCREEN_MAIN && ui_theme_current()->cover_tone
            && !in_tone_fill(gwps, &img->bm))
        {
            const fb_data *const pixels = (const fb_data *)img->bm.data;
            const unsigned plain = FB_UNPACK_SCALAR_LCD(
                pixels[img->bm.height / 2 * img->bm.width + img->bm.width / 2]);
            knob_colour = ui_theme_skin_text(plain);
            flat_knob = knob_colour != plain;
        }
        if (flat_knob)
        {
            const unsigned old_fg = display->get_foreground();
            display->set_foreground(knob_colour);
            display->set_drawmode(DRMODE_FG);
            lcd_alpha_bitmap_part(img->bm.data + img->bm.alpha_offset, 0, 0,
                                  ALIGN_UP(img->bm.width, 2), x + xoff, y + yoff, w, h);
            display->set_drawmode(DRMODE_SOLID);
            display->set_foreground(old_fg);
        }
        else
#endif
        {
            /* in Classic's colour if it takes it (%xA), as the fill, and in
               the cover's under Text and Stars, as the fill there */
            accent_image = img->accent;
#if defined(HAVE_ALBUMART) && LCD_DEPTH >= 16
            bar_part = bar_in_cover_tint(gwps, &img->bm);
#endif
            if (pb->slider_centre || pb->fill_under)
            {
                /* over the end of the fill, which shows through the corners
                   of the image rather than the backdrop; so does the fill
                   under a slider not centred (fillunder: Dieter's needle) */
                display->set_drawmode(DRMODE_FG);
                draw_bmp_part(gwps, &img->bm, 0, 0, x + xoff, y + yoff, w, h);
                display->set_drawmode(DRMODE_SOLID);
            }
            else
                draw_bmp_part(gwps, &img->bm, 0, 0, x + xoff, y + yoff, w, h);
            accent_image = false;
            bar_part = false;
        }
    }

#ifdef HAVE_PITCHCONTROL
    if (pb->type == SKIN_TOKEN_SPEED_VIEW_BAR && (flags & HORIZONTAL))
        draw_speed_view_mark(gwps, pb, x, y, width, height);
#endif

    if (track_bar && pb->times_y >= 0 && id3)
    {
        /* as the skin's %pc and -%pr; left to right in any language */
        const unsigned long played = id3->elapsed + state->ff_rewind_count;
        const unsigned fg = display->get_foreground();
        const unsigned vp_flags = vp->flags;
        char text[16];
        int w;
        vp->flags &= ~VP_FLAG_ALIGNMENT_MASK;
        display->set_foreground(vp->fg_pattern);
        display->set_drawmode(DRMODE_FG);
        format_time(text, sizeof(text), played);
        display->getstringsize(text, &w, NULL);
        display->putsxy((x - w) / 2, pb->times_y, text);
        text[0] = '-';
        format_time(text + 1, sizeof(text) - 1, id3->length - played);
        display->getstringsize(text, &w, NULL);
        display->putsxy(x + width + (vp->width - x - width - w) / 2,
                        pb->times_y, text);
        display->set_drawmode(DRMODE_SOLID);
        display->set_foreground(fg);
        vp->flags = vp_flags;
    }

    if (pb->type == SKIN_TOKEN_PROGRESSBAR)
    {
        if (id3 && id3->length)
        {
#ifdef AB_REPEAT_ENABLE
            if (ab_repeat_mode_enabled())
                ab_draw_markers(display, id3->length, x, y, width, height);
#endif

            if (id3->cuesheet)
                cue_draw_markers(display, id3->cuesheet, id3->length,
                                 x, y+1, width, height-2);
        }
#if 0 /* disable for now CONFIG_TUNER */
        else if (in_radio_screen() || (get_radio_status() != FMRADIO_OFF))
        {
            presets_draw_markers(display, x, y, width, height);
        }
#endif
    }
}

/* clears the area where the image was shown */
void clear_image_pos(struct gui_wps *gwps, struct gui_img *img)
{
    if(!gwps)
        return;
    gwps->display->set_drawmode(DRMODE_SOLID|DRMODE_INVERSEVID);
    gwps->display->fillrect(img->x, img->y, img->bm.width, img->subimage_height);
    gwps->display->set_drawmode(DRMODE_SOLID);
}

#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
/* a line at a time, as only the shade of each pixel matters; a picture
   with alpha, as Classic (5G)'s and Classic (7G)'s stars, keeps it: a line
   of its pixels with the line's alpha after them */
static void draw_cover_tinted_image(struct screen *display, const struct gui_img *img,
                                    int subimage, const fb_data *shades)
{
    static uint32_t buf[(LCD_WIDTH * sizeof(fb_data) + LCD_WIDTH / 2) / 4 + 2];
    fb_data *const line = (fb_data *)buf;
    const int width = MIN(img->bm.width, LCD_WIDTH);
    const fb_data *row = (const fb_data *)img->bm.data
                         + img->bm.width * img->subimage_height * subimage;
    const bool dark = ui_theme_dark();
    /* The dark theme's ground, which Classic's and Classic (5G)'s star
       pictures have round their stars (the rating view's panel, the small
       stars' row): a pixel no lighter stays as it is, as the light theme's
       white does, so the panel is the ground beside it, not a box in a
       shade near the ramp's dark end, in the cover's hue */
    const unsigned ground = ui_theme_look(global_settings.dark_theme)
                                ->colour[UI_COLOUR_GROUND];
    const int ground_level = MAX(MAX(RGB_UNPACK_RED(ground), RGB_UNPACK_GREEN(ground)),
                                 RGB_UNPACK_BLUE(ground));
    const bool has_alpha = img->bm.alpha_offset > 0 && img->bm.width <= LCD_WIDTH;
    const int alpha_stride = (img->bm.width + 1) / 2;
    const unsigned char *alpha = img->bm.data + img->bm.alpha_offset
                                 + img->subimage_height * subimage * alpha_stride;
    struct bitmap line_bm = img->bm;
    line_bm.data = (void *)buf;
    line_bm.height = 1;
    line_bm.alpha_offset = img->bm.width * sizeof(fb_data);

    for (int y = 0; y < img->subimage_height; y++, row += img->bm.width)
    {
        for (int x = 0; x < width; x++)
        {
            /* by its green, the theme's stars being grey: on the dark theme, which
               has them light on dark, by its lightest part, as a coloured star
               has the green of a shade near the background */
            const unsigned px = FB_UNPACK_SCALAR_LCD(row[x]);
            const int level = dark
                ? MAX(MAX(RGB_UNPACK_RED(px), RGB_UNPACK_GREEN(px)), RGB_UNPACK_BLUE(px))
                : RGB_UNPACK_GREEN(px);
            const int shade = level >> 2;
            /* the dark theme's lightest shade is the stars themselves */
            line[x] = dark && level <= ground_level ? row[x]
                : shade < COVER_PALETTE_STAR_KEPT ? shades[shade]
                : dark ? shades[COVER_PALETTE_STAR_KEPT - 1] : row[x];
        }
        if (has_alpha)
        {
            memcpy((unsigned char *)buf + line_bm.alpha_offset, alpha, alpha_stride);
            alpha += alpha_stride;
            display->bmp_part(&line_bm, 0, 0, img->x, img->y + y, width, 1);
        }
        else
            display->bitmap_part(line, 0, 0, STRIDE(display->screen_type, width, 1),
                                 img->x, img->y + y, width, 1);
    }
}
#endif

void wps_draw_image(struct gui_wps *gwps, struct gui_img *img,
                    int subimage, struct viewport* vp)
{
    struct screen *display = gwps->display;
    img->bm.data = core_get_data(img->buflib_handle);
    display->set_drawmode(DRMODE_SOLID);

#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    const struct cover_palette *palette = img->cover_tint ? cover_palette_get() : NULL;
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    /* A note, or a large sign: its place in the viewport's ground, then
       the picture's alpha blended over that in the theme's colours for a
       note or in the signs' paint (glass.h), so that drawn again it is the
       same. It is shown only as its viewport is drawn whole (%xd) */
    if ((img->note || img->glass) && img->bm.alpha_offset > 0
        && img->bm.format != FORMAT_MONO && display->screen_type == SCREEN_MAIN)
    {
        const unsigned fg = display->get_foreground();
        const int stride = ALIGN_UP(img->bm.width, 2);
        display->set_drawmode(DRMODE_SOLID | DRMODE_INVERSEVID);
        display->fillrect(img->x, img->y, img->bm.width, img->subimage_height);
        if (img->glass)
            glass_draw_bitmap(&img->bm, img->subimage_height * subimage,
                              img->subimage_height, img->x, img->y);
        else
            line_draw_note_rows(img->bm.data + img->bm.alpha_offset
                                + img->subimage_height * subimage * (stride / 2),
                                stride, img->bm.width, img->subimage_height,
                                img->x, img->y);
        display->set_foreground(fg);
        display->set_drawmode(DRMODE_SOLID);
    }
    else
#endif
    /* a theme with a tone: its stars, whatever Cover Colours is: the
       outline of one not set has a colour of its own
       (cover_palette_mark_colour()) */
    if (img->cover_tint && img->bm.alpha_offset > 0 && img->bm.width <= LCD_WIDTH
        && img->bm.format != FORMAT_MONO && ui_theme_current()->cover_tone)
        draw_marks_part(display, &img->bm, 0, img->subimage_height * subimage,
                        img->x, img->y, img->bm.width, img->subimage_height);
    else if (palette && !palette->whole_screen)
        draw_cover_tinted_image(display, img, subimage, palette->star);
    else
#endif
    if (img->is_9_segment)
        display->nine_segment_bmp(&img->bm, 0, 0, vp->width, vp->height);
    else
    {
        keep_own_colours = img->cover_keep
                           && global_settings.status_icons != STATUS_ICONS_COVER;
        accent_image = img->accent;
        draw_bmp_part(gwps, &img->bm, 0, img->subimage_height * subimage,
                      img->x, img->y, img->bm.width, img->subimage_height);
        keep_own_colours = false;
        accent_image = false;
    }
}

#ifdef HAVE_ALBUMART
/* The next track's cover takes a moment to load, and with no cover there the
   backdrop's note would show until then. So the last one stays that long
   (COVER_KEPT_TIME, as its colours): a copy, as the buffer may have dropped it.
   Not for a track known to have none. */
#ifdef UI_220X176
/* the iPod photo's Now Playing shows 96 and Finder's 140 at the most */
#define ART_KEPT_SIZE   140
#elif defined(UI_375X320)
/* the Shanling Q2's album art view shows Finder's 200 scaled to 264 */
#define ART_KEPT_SIZE   264
#else
#define ART_KEPT_SIZE   200
#endif

static struct {
    fb_data pixels[ART_KEPT_SIZE * ART_KEPT_SIZE];
    short width, height;
    int handle;     /* the one it's a copy of, or -1 for a cover from the database: */
#ifdef ITUNESDB_HAVE_ART
    uint32_t offset;
    char path[sizeof(((struct itunesdb_art *)0)->path)];
    /* the space it was read to fit: a skin's of another size has it read again */
    short asked_width, asked_height;
    uint32_t colour;
#endif
    bool had_cover; /* it had one when last looked at */
    bool keeping;   /* it has none now, and the copy stays until then */
    long until;
} kept_art[2];

static void art_seen(int index, int handle)
{
    if (handle >= 0)
    {
        kept_art[index].had_cover = true;
        kept_art[index].keeping = false;
    }
    else if (handle == ERR_UNSUPPORTED_TYPE)
    {
        /* the track has none, as playback knows once it has loaded it: the
           note at once, with its title, not the last cover for its time; a
           cover kept already, while it loaded, goes at the next update,
           which skin_art_kept_expired() makes whole */
        kept_art[index].had_cover = false;
        if (kept_art[index].keeping)
            kept_art[index].until = current_tick;
    }
    else if (kept_art[index].had_cover)
    {
        kept_art[index].had_cover = false;
        kept_art[index].keeping = true;
        kept_art[index].until = current_tick + COVER_KEPT_TIME;
    }
}

/* Until skin_art_kept_expired() has said its time is up, which a full update
   follows: by the time alone, %?C could go without it in an update that
   doesn't draw the %Cd, and a theme's note under it would show flat */
static bool art_is_kept(int index)
{
    return kept_art[index].keeping;
}

static void keep_album_art(int index, int handle)
{
    struct bitmap *bmp;

    if (kept_art[index].width > 0 && kept_art[index].handle == handle)
        return;
    if (bufgetdata(handle, 0, (void *)&bmp) <= 0)
        return;

    const int width = bmp->width, height = bmp->height;
    if (width > ART_KEPT_SIZE || height > ART_KEPT_SIZE)
    {
        kept_art[index].width = 0;
        return;
    }
    memcpy(kept_art[index].pixels, bmp->data, width * height * sizeof(fb_data));
    kept_art[index].width = width;
    kept_art[index].height = height;
    kept_art[index].handle = handle;
}

/* The cover a theme asks for so with %Cr, as Now Playing's, stands in
   (x, y, w, h) with its reflection under it, as
   Cover Flow's covers have theirs: what the backdrop had there, the theme's
   placeholder note and its shadow, gives way to the background beside it.
   With Angled Cover it's turned a little away from the text, as an iPod
   classic shows it, and larger than the space: its left edge taller and nearer
   the screen's edge, the right one further and shorter, its top and bottom
   edges smoothed and its picture filtered as Cover Flow's covers at rest.
   The reflection ends where the space's would. */
/* As measured on a photo of an iPod classic taken straight on, in its screen's
   pixels: the left edge 142 high from 11 px off the screen's edge, the right one
   0.87 of it, 0.96 of the left edge's height wide, its middle 2 px below the
   space's; under it a reflection at half the cover's strength */
#define ANGLE_NEAR  267 /* of 256: the left edge's height to the space's */
#define ANGLE_FAR   223 /* of 256: the right edge's height to the left one's */
#define ANGLE_WIDTH 246 /* of 256: how wide it is turned, to the left edge's height */
#define ANGLE_LEFT  1   /* the left edge out of the space towards the screen's */
#define ANGLE_DROP  2   /* its middle below the space's */
#define ART_SPILL   12  /* how far past the space a cover can go */

#if LCD_DEPTH == 16
/* for a theme whose ui_theme.cover_angle is NULL: Modern and Neo */
static const struct ui_cover_angle classic_angle = {
    .near = ANGLE_NEAR, .far = ANGLE_FAR, .width = ANGLE_WIDTH,
    .left = ANGLE_LEFT, .drop = ANGLE_DROP, .slope = 0,
};

static const struct ui_cover_angle *cover_angle(void)
{
    const struct ui_cover_angle *angle = ui_theme_current()->cover_angle;
    return angle ? angle : &classic_angle;
}

/* a of 256 of one, the rest of the other */
static FORCE_INLINE fb_data mix_pixel(fb_data one, fb_data other, int a)
{
    return LCD_RGBPACK_LCD(
        (RGB_UNPACK_RED_LCD(one) * a + RGB_UNPACK_RED_LCD(other) * (256 - a)) >> 8,
        (RGB_UNPACK_GREEN_LCD(one) * a + RGB_UNPACK_GREEN_LCD(other) * (256 - a)) >> 8,
        (RGB_UNPACK_BLUE_LCD(one) * a + RGB_UNPACK_BLUE_LCD(other) * (256 - a)) >> 8);
}

/* The turned cover's picture filtered as Cover Flow's covers at rest
   (pictureflow.c smooth_lerp(), smooth_at()): a pixel spread with room above
   each of its channels, and from a towards b by f in 32nds, every channel at
   once, rounded */
static FORCE_INLINE uint32_t cover_spread(fb_data c)
{
#if LCD_PIXELFORMAT == RGB565SWAPPED
    c = swap16(c);
#endif
    return ((uint32_t)c | ((uint32_t)c << 16)) & 0x07e0f81fu;
}

static FORCE_INLINE fb_data cover_unspread(uint32_t w)
{
    const fb_data c = (w & 0xf81fu) | ((w >> 16) & 0x07e0u);
#if LCD_PIXELFORMAT == RGB565SWAPPED
    return swap16(c);
#else
    return c;
#endif
}

static FORCE_INLINE uint32_t cover_lerp(uint32_t a, uint32_t b, unsigned f)
{
    return ((a * (32 - f) + b * f + 0x02008010u) >> 5) & 0x07e0f81fu;
}

/* The picture at v, in 16.16 of its rows from its top edge, in the column
   col: the pixel v is in; or smooth, the four round it, each by how near v
   falls to its middle, across from col's towards next's by fx 32nds */
static FORCE_INLINE fb_data cover_at(const fb_data *col, const fb_data *next,
                                     int stride, unsigned fx, bool smooth, int sh,
                                     long v)
{
    if (!smooth)
        return col[MAX(0, MIN((int)(v >> 16), sh - 1)) * stride];
    const long w = v - 32768; /* from the middle of its first row */
    int r = 0;
    unsigned fy = 0;
    if (w > 0)
    {
        r = w >> 16;
        fy = (w >> 11) & 31;
        if (r >= sh - 1)
        {
            r = sh - 1;
            fy = 0;
        }
    }
    col += r * stride;
    next += r * stride;
    if (!fx && !fy)
        return *col;
    const uint32_t top = cover_lerp(cover_spread(*col), cover_spread(*next), fx);
    if (!fy)
        return cover_unspread(top);
    return cover_unspread(cover_lerp(top, cover_lerp(cover_spread(col[stride]),
                                                     cover_spread(next[stride]), fx),
                                     fy));
}

/* the background of each row of the area, as beside the cover */
static fb_data cover_bg[LCD_HEIGHT];
/* the reflection's strength of 256 at its top, of the cover being drawn */
static int reflection_alpha;
/* one that fades as a stock iPod classic's (%Cr's third number): its rows,
   else 0 for the linear fade to the area's foot; its strength of 256 at
   each whole row below a column's foot, none from the last on */
static int reflection_fade;
static int reflection_curve[SKIN_REFLECTION_ROWS_MAX + 2];

/* (1 - t)^1.65 of 255 for t in 64ths: how a stock iPod classic's
   reflection fades over its rows (measured in firmware 2.0.5's Now
   Playing, 0.51 of the cover at its top) */
static const unsigned char fade_curve[65] = {
    255, 248, 242, 236, 229, 223, 217, 211, 205, 199, 193, 187, 181, 175, 170,
    164, 159, 153, 148, 143, 137, 132, 127, 122, 117, 113, 108, 103, 99, 94,
    90, 85, 81, 77, 73, 69, 65, 61, 58, 54, 51, 47, 44, 41, 37, 34, 31, 29,
    26, 23, 21, 18, 16, 14, 12, 10, 8, 7, 5, 4, 3, 2, 1, 0, 0,
};

static void set_reflection_curve(int alpha, int fade)
{
    reflection_fade = fade;
    for (int d = 0; d < (int)ARRAYLEN(reflection_curve); d++)
    {
        if (d >= fade)
        {
            reflection_curve[d] = 0;
            continue;
        }
        /* in 256ths of the table's steps */
        const int pos = d * 64 * 256 / fade;
        const int i = pos >> 8, f = pos & 255;
        const int q = (fade_curve[i] * (256 - f) + fade_curve[i + 1] * f) >> 8;
        reflection_curve[d] = alpha * q / 255;
    }
}

/* A column of the cover in the area's column px, from the source column sx,
   or smooth from it towards the next by fx 32nds (cover_at()): its top and
   height in 16.16 rows of the area, and its reflection under it, as much
   shorter as the column is, down to the area's foot at most. A row of the
   source is found with a multiply by the column's step at the cover's edges
   and by an addition elsewhere; a 64-bit divide per pixel took 60 ms. */
struct cover_column {
    fb_data *fb;                /* its pixel in the next of its rows drawn */
    const fb_data *col, *next;  /* its column of the source, and the next */
    long top, bottom, fade;     /* in 16.16 rows of the area */
    int64_t rows;               /* rows of the source to one of the area's */
    int first, last;            /* the rows of the area it draws */
    /* the rows it covers whole, and from the first wholly under its foot
       those under it: in each of them the place in the source is the last
       one's and rows more, and is kept so for the next of them, the cover's
       v (a long, wrapping as cover_column_pixel()'s does), and the
       reflection's up and below */
    int whole_first, whole_last, under_first;
    unsigned long whole_v;
    int64_t up;
    long below;
    unsigned fx;
    /* the linear fade's strength under the foot, reflection_at()'s
       alpha * (fade - below) / fade, rounded down (the same where it's over
       0, the only strength drawn) and stepped a row at a time; where no
       product of it goes past 31 bits */
    bool fade_stepped;
    struct stepped_div fade_at;
};

/* Column k set out, its rows of the source to one of the area's 16.16 in
   32.32 being (sh << 32) / col_h: false where none of it is in the area */
static bool cover_column(const struct viewport *area, const fb_data *src, int sx,
                         unsigned fx, int px, long top, long col_h, int64_t rows,
                         struct cover_column *k)
{
    if (px < 0 || px >= area->width)
        return false;
    k->top = top;
    k->bottom = top + col_h;
    /* to the foot of the area, where the space's would end: none at the foot
       of the screen */
    k->fade = MAX(((long)area->height << 16) - k->bottom, 0);
    k->first = MAX(0, (int)(top >> 16));
    k->last = MIN(area->height - 1, (int)((k->bottom + k->fade - 1) >> 16));
    if (k->first > k->last)
        return false;
    k->rows = rows;
    k->col = src + sx;
    k->next = fx ? k->col + 1 : k->col;
    k->fx = fx;
    k->fb = area->buffer->get_address_fn(area->x + px, area->y + k->first);
    k->whole_first = MAX(k->first, (int)((top + 65535) >> 16));
    k->whole_last = MIN(k->last, (int)(k->bottom >> 16) - 1);
    k->whole_v = (unsigned long)(long)(((int64_t)(((long)k->whole_first << 16)
                                                  + 32768 - top) * k->rows) >> 16);
    k->under_first = MAX(k->first, (int)((k->bottom + 65535) >> 16));
    k->below = ((long)k->under_first << 16) + 32768 - k->bottom;
    k->up = ((int64_t)k->below * k->rows) >> 16;
    k->fade_stepped = !reflection_fade && k->fade > 0
                      && (int64_t)reflection_alpha * k->fade <= INT32_MAX;
    if (k->fade_stepped)
        stepped_div_start(&k->fade_at, reflection_alpha * (k->fade - k->below),
                          -((long)reflection_alpha << 16), k->fade);
    return true;
}

/* the reflection's strength of 256 below the foot of a column whose fade is
   that */
static FORCE_INLINE int reflection_at(long below, long fade)
{
    if (reflection_fade)
    {
        const int i = below >> 16, f = (below >> 8) & 255;
        return i > SKIN_REFLECTION_ROWS_MAX ? 0
               : (reflection_curve[i] * (256 - f) + reflection_curve[i + 1] * f) >> 8;
    }
    return reflection_alpha * (fade - below) / fade;
}

/* Column k's pixel in the area's row r, whose background is bg */
static NO_INLINE fb_data cover_column_pixel(const struct cover_column *k,
                                            int stride, bool smooth, int sh, int r,
                                            fb_data bg)
{
    const long from = (long)r << 16, to = from + 65536, mid = from + 32768;
    /* the reflection at this row, the cover upside down and fading */
    fb_data under = bg;
    if (to > k->bottom && k->fade > 0)
    {
        const long below = MAX(mid - k->bottom, 0);
        /* the place mirrored in the source: as far up from its foot as
           the row's middle is below the column's foot, in 16.16 of its
           rows; a 16.16 step less, so that one on the line between two
           rows is in the upper one */
        const int64_t up = ((int64_t)below * k->rows) >> 16;
        const long v = (long)MAX(((int64_t)sh << 16) - 1 - up, -1);
        const int a = reflection_at(below, k->fade);
        if (a > 0)
            under = mix_pixel(cover_at(k->col, k->next, stride, k->fx, smooth, sh, v),
                              bg, a);
    }
    /* the cover over it, as much of the row as it covers */
    const int cover = MAX(0, (int)((MIN(k->bottom, to) - MAX(k->top, from)) >> 8));
    if (cover <= 0)
        return under;
    const long v = (long)(((int64_t)(MIN(mid, k->bottom - 1) - k->top) * k->rows) >> 16);
    const fb_data pixel = cover_at(k->col, k->next, stride, k->fx, smooth, sh, v);
    /* above the cover, the background; below, the reflection */
    const fb_data behind = from < k->top ? bg : under;
    return cover >= 256 ? pixel : mix_pixel(pixel, behind, cover);
}

/* Column k's pixel in the next of the rows it covers whole: its v as
   cover_column_pixel() has it, taken on by its step */
static FORCE_INLINE fb_data whole_pixel(struct cover_column *k, int stride,
                                        bool smooth, int sh)
{
    const fb_data pixel = cover_at(k->col, k->next, stride, k->fx, smooth, sh,
                                   (long)k->whole_v);
    k->whole_v += (unsigned long)k->rows;
    return pixel;
}

/* Column k's pixel in the next of the rows wholly under its foot, whose
   background is bg: its reflection's, as cover_column_pixel() has it */
static FORCE_INLINE fb_data under_pixel(struct cover_column *k, int stride,
                                        bool smooth, int sh, fb_data bg)
{
    fb_data pixel = bg;
    if (k->fade > 0)
    {
        const long v = (long)MAX(((int64_t)sh << 16) - 1 - k->up, -1);
        const int a = k->fade_stepped ? (int)k->fade_at.q
                                      : reflection_at(k->below, k->fade);
        if (a > 0)
            pixel = mix_pixel(cover_at(k->col, k->next, stride, k->fx, smooth, sh, v),
                              bg, a);
        if (k->fade_stepped)
            stepped_div_next(&k->fade_at);
    }
    k->up += k->rows;
    k->below += 65536;
    return pixel;
}

/* Columns of the cover side by side, at most COVER_BAND of them set out in
   cover_band[], drawn a row of them at a time: so that the pixels drawn one
   after another, and those read for them in the source, are next to each
   other in memory, not a row of each apart, as a column at a time has them.
   Each pixel as cover_column_pixel() has it; in the rows a column covers
   whole and those wholly under it, as whole_pixel() and under_pixel() find
   it, and in the rows where every column of the band is in one of those,
   without asking which for each */
#define COVER_BAND 16
static struct cover_column cover_band[COVER_BAND];

static void draw_cover_band(const struct viewport *area, int n, int stride,
                            bool smooth, int sh)
{
    if (n <= 0)
        return;
    int first = cover_band[0].first, last = cover_band[0].last;
    int whole_first = cover_band[0].whole_first, whole_last = cover_band[0].whole_last;
    int under_first = cover_band[0].under_first, under_last = cover_band[0].last;
    for (int i = 1; i < n; i++)
    {
        const struct cover_column *k = &cover_band[i];
        first = MIN(first, k->first);
        last = MAX(last, k->last);
        whole_first = MAX(whole_first, k->whole_first);
        whole_last = MIN(whole_last, k->whole_last);
        under_first = MAX(under_first, k->under_first);
        under_last = MIN(under_last, k->last);
    }
    const ptrdiff_t step = area->buffer->stride;
    struct cover_column *const end = cover_band + n;
    for (int r = first; r <= last; r++)
    {
        const fb_data bg = cover_bg[r];
        if (r >= whole_first && r <= whole_last)
        {
            for (struct cover_column *k = cover_band; k < end; k++)
            {
                *k->fb = whole_pixel(k, stride, smooth, sh);
                k->fb += step;
            }
            continue;
        }
        if (r >= under_first && r <= under_last)
        {
            for (struct cover_column *k = cover_band; k < end; k++)
            {
                *k->fb = under_pixel(k, stride, smooth, sh, bg);
                k->fb += step;
            }
            continue;
        }
        for (struct cover_column *k = cover_band; k < end; k++)
        {
            if (r < k->first || r > k->last)
                continue;
            if (r >= k->whole_first && r <= k->whole_last)
                *k->fb = whole_pixel(k, stride, smooth, sh);
            else if (r >= k->under_first)
                *k->fb = under_pixel(k, stride, smooth, sh, bg);
            else
                *k->fb = cover_column_pixel(k, stride, smooth, sh, r, bg);
            k->fb += step;
        }
    }
}

/* Column c of pw of a turned cover: across the columns the nearness goes
   from 1 to the angle's far, and the place on the cover with it, as a plane
   in perspective has them: s * far / near of the way across, its height
   near of the left edge's, and its middle on the line from the left edge's
   to the right one's. The place in the source, between its column sx and
   the next, fx 32nds of the way; the column's top and height in 16.16 rows
   of the area */
static void angled_column(const struct ui_cover_angle *angle, int c, int pw,
                          int near_h, long middle, int sw,
                          int *sx, unsigned *fx, long *top, long *col_h)
{
    const long s16 = ((long)c << 16) / pw + (32768 / pw);
    const long near = 65536 - (((256 - angle->far) * s16) >> 8);
    /* in 16.16 of the source's columns, from the middle of its first */
    const int64_t u = (((int64_t)s16 * angle->far * sw) << 16) / ((int64_t)near * 256)
                      - 32768;
    *sx = 0;
    *fx = 0;
    if (u > 0)
    {
        *sx = (int)(u >> 16);
        *fx = (unsigned)(u >> 11) & 31;
        if (*sx >= sw - 1)
        {
            *sx = sw - 1;
            *fx = 0;
        }
    }
    *col_h = (long)near_h * near;
    *top = middle + ((angle->slope * s16) >> 4) - *col_h / 2;
}

#if LCD_STRIDEFORMAT != VERTICAL_STRIDE
/* A reflection that runs on under the skin's other viewports (struct
   skin_reflection_strip): drawn into the WPS's backdrop where that has its
   ground's colour, so that the times' lines, the bar's and whatever else is
   cleared there each second show it as the backdrop. The backdrop is the
   one this skin alone loaded (a picture of its own), or the one Cover
   Colours made of it in the cover's colours while that is shown instead
   (strip->tinted), not in its status bar nor in Fill's trough. Its bits of
   the ground are read once from the skin's, as that was loaded, and the
   ground is put back in them where the cover goes: the viewport it is in
   hidden, as by the lyrics view, or the cover cleared; and in the skin's
   before Cover Colours reads it to make theirs (skin_cover_strips_clean()) */
static bool strip_ground(const struct skin_reflection_strip *strip, int x, int y)
{
    return strip->mask[y][x >> 3] & (1 << (x & 7));
}

static struct skin_reflection_strip *cover_strip(struct gui_wps *gwps,
                                                 const struct skin_albumart *aa)
{
    struct wps_data *data = gwps->data;
    if (gwps->display->screen_type != SCREEN_MAIN
        || data != skin_get_gwps(WPS, SCREEN_MAIN)->data)
        return NULL;
    return SKINOFFSETTOPTR(get_skin_buffer(data), aa->strip);
}

/* the backdrop's ground again, where it had it: in the cover's colours'
   backdrop its ground there, if that is still made (else it goes, made
   again from the skin's, which has none of the reflection in it) */
static void strip_clear(struct gui_wps *gwps, struct skin_reflection_strip *strip)
{
    if (!strip || !strip->drawn)
        return;
    strip->drawn = false;
    if (strip->tinted)
    {
#ifdef HAVE_ALBUMART
        fb_data *tinted = cover_palette_backdrop(gwps->data->backdrop_id);
        if (!tinted)
            return;
        for (int r = 0; r < strip->height; r++)
        {
            fb_data *row = tinted + (strip->y + r) * LCD_FBWIDTH + strip->x;
            unsigned char ground[sizeof(strip->mask[0])];
            memcpy(ground, strip->mask[r], sizeof(ground));
            cover_palette_backdrop_grounds(strip->x, strip->y + r, strip->width, ground,
                                           row);
        }
#endif
        return;
    }
    fb_data *backdrop = (fb_data *)skin_backdrop_buffer(gwps->data->backdrop_id);
    if (!backdrop)
        return;
    for (int r = 0; r < strip->height; r++)
    {
        fb_data *row = backdrop + (strip->y + r) * LCD_FBWIDTH + strip->x;
        for (int c = 0; c < strip->width; c++)
            if (strip_ground(strip, c, r))
                row[c] = strip->ground[r];
    }
}

/* The strip of the area from the screen's row y0 to the area's foot, ready
   for the cover in vp: its bits, and the ground of its rows in cover_bg,
   which its reflection is mixed with. NULL, the backdrop's ground put back,
   where it can't be drawn into */
static struct skin_reflection_strip *strip_ready(struct gui_wps *gwps,
                                                 const struct skin_albumart *aa,
                                                 const struct viewport *vp,
                                                 const struct viewport *area,
                                                 int y0, fb_data **backdrop)
{
    struct skin_reflection_strip *strip = cover_strip(gwps, aa);
    if (!strip)
        return NULL;
    const int x = area->x, width = MIN(area->width, LCD_WIDTH - area->x);
    const int y = MAX(y0, area->y);
    const int height = MIN(area->y + area->height - y, SKIN_REFLECTION_ROWS_MAX);
    /* the skin's backdrop, or the one in the cover's colours made of it
       shown instead: its bits are the skin's either way */
    fb_data *const own = skin_backdrop_own_buffer(gwps->data->backdrop_id);
    fb_data *tinted = NULL;
#ifdef HAVE_ALBUMART
    tinted = cover_palette_backdrop(gwps->data->backdrop_id);
#endif
    const bool in_tinted = tinted && lcd_get_backdrop() == tinted;
    *backdrop = in_tinted ? tinted : own;
    if (width <= 0 || height <= 0 || !own || lcd_get_backdrop() != *backdrop)
    {
        strip_clear(gwps, strip);
        return NULL;
    }
    if (strip->drawn && strip->tinted != in_tinted)
        strip_clear(gwps, strip);
    if (strip->built && (strip->x != x || strip->y != y || strip->width != width
                         || strip->height != height))
    {
        /* elsewhere, as with Angled Cover set: its bits read anew */
        strip_clear(gwps, strip);
        strip->built = false;
    }
    if (!strip->built)
    {
        /* the ground as beside the cover, where cover_bg is read */
        const int bx = MAX(x - 2, 1);
        strip->x = x;
        strip->y = y;
        strip->width = width;
        strip->height = height;
        memset(strip->mask, 0, sizeof(strip->mask));
        for (int r = 0; r < height; r++)
        {
            const fb_data *row = own + (y + r) * LCD_FBWIDTH;
            strip->ground[r] = row[bx];
            for (int c = 0; c < width; c++)
                if (row[x + c] == strip->ground[r])
                    strip->mask[r][c >> 3] |= 1 << (c & 7);
        }
        strip->built = true;
    }
    for (int r = 0; r < height; r++)
    {
        fb_data ground = strip->ground[r];
#ifdef HAVE_ALBUMART
        if (in_tinted)
            cover_palette_backdrop_ground(MAX(x - 2, 1), y + r, &ground);
#endif
        cover_bg[y - area->y + r] = ground;
    }
    strip->tinted = in_tinted;
    strip->vp_x = vp->x;
    strip->vp_y = vp->y;
    strip->vp_width = vp->width;
    strip->vp_height = vp->height;
    return strip;
}

/* the reflection just drawn in the strip's rows, into the backdrop where
   that has its ground, and the backdrop's own pixels elsewhere, as the
   bar's track */
static void strip_store(struct skin_reflection_strip *strip, fb_data *backdrop,
                        const struct viewport *area)
{
    for (int r = 0; r < strip->height; r++)
    {
        fb_data *fb = area->buffer->get_address_fn(strip->x, strip->y + r);
        fb_data *bd = backdrop + (strip->y + r) * LCD_FBWIDTH + strip->x;
        const unsigned char *bits = strip->mask[r];
#ifdef HAVE_ALBUMART
        /* in the cover's colours' backdrop, its ground where that has one */
        unsigned char tinted[sizeof(strip->mask[0])];
        if (strip->tinted)
        {
            memcpy(tinted, bits, sizeof(tinted));
            cover_palette_backdrop_grounds(strip->x, strip->y + r, strip->width, tinted,
                                           NULL);
            bits = tinted;
        }
#endif
        for (int c = 0; c < strip->width; c++)
        {
            if (bits[c >> 3] & (1 << (c & 7)))
                bd[c] = fb[c];
            else
                fb[c] = bd[c];
        }
    }
    strip->drawn = true;
}
#endif /* LCD_STRIDEFORMAT != VERTICAL_STRIDE */

/* the reflection's room round the space (x, y, w, h) of vp: under the status
   line, whose hairline Neo's cover is 12 rows under */
static void cover_area(const struct viewport *vp, const struct skin_albumart *aa,
                       int x, int y, int w, int h, struct viewport *area)
{
    *area = *vp;
    area->x = MAX(vp->x + x - ART_SPILL, 0);
    area->y = MAX(vp->y + y - ART_SPILL, ui_metric(UI_METRIC_STATUS_ROWS));
    area->width = MIN(vp->x + x + w + ART_SPILL, LCD_WIDTH) - area->x;
    area->height = MIN(vp->y + y + h + aa->reflect_rows, LCD_HEIGHT) - area->y;
}
#endif

static void draw_cover(struct gui_wps *gwps, struct skin_albumart *aa,
                       const fb_data *src, int stride,
                       int sw, int sh, int x, int y, int w, int h)
{
    struct screen *display = gwps->display;
#if LCD_DEPTH == 16
    /* the cover a theme asks for so with %Cr, as Now Playing's */
    if (aa->reflect && w > 1 && h > 1)
    {
        reflection_alpha = aa->reflect_alpha;
        reflection_fade = 0;
        if (aa->reflect_fade)
            set_reflection_curve(aa->reflect_alpha, aa->reflect_fade);
        struct viewport *vp = display->set_viewport(NULL);
        display->set_viewport(vp);
        /* the space with room around it, and the reflection under it */
        struct viewport area;
        cover_area(vp, aa, x, y, w, h, &area);
        const int ax = vp->x + x - area.x, ay = vp->y + y - area.y;
        /* the background left of it, where nothing is drawn over the backdrop:
           right of it the text starts */
        const int bx = MAX(area.x - 2, 1);
        for (int r = 0; r < area.height; r++)
            cover_bg[r] = *(fb_data *)vp->buffer->get_address_fn(bx, area.y + r);

        const bool angled = ui_theme_angled_cover();
        const struct ui_cover_angle *angle = cover_angle();
        const int near_h = h * angle->near / 256;
        const int pw = near_h * angle->width / 256;
        const long middle = ((long)(ay + angle->drop) << 16) + ((long)h << 15);
#if LCD_STRIDEFORMAT != VERTICAL_STRIDE
        /* a reflection that runs on under the other viewports: from the
           lowest foot of the cover's columns, the first or the last turned,
           and not into the space, which a placeholder is read from */
        struct skin_reflection_strip *strip = NULL;
        fb_data *backdrop = NULL;
        if (aa->reflect_fade)
        {
            long foot = (long)(ay + MIN(h, sh)) << 16;
            if (angled && pw > 0)
            {
                int sx;
                unsigned fx;
                long top, col_h;
                angled_column(angle, 0, pw, near_h, middle, sw, &sx, &fx, &top, &col_h);
                foot = top + col_h;
                angled_column(angle, pw - 1, pw, near_h, middle, sw, &sx, &fx, &top,
                              &col_h);
                foot = MAX(foot, top + col_h);
            }
            const int y0 = MAX(area.y + (int)((foot + 65535) >> 16), vp->y + y + h);
            strip = strip_ready(gwps, aa, vp, &area, y0, &backdrop);
        }
#endif
        display->set_viewport(&area);
        for (int r = 0; r < area.height; r++)
        {
            display->set_foreground(cover_bg[r]);
            display->hline(0, area.width - 1, r);
        }

        int n = 0;
        if (angled)
        {
            const int left = ax - angle->left;
            for (int c = 0; c < pw; c++)
            {
                int sx;
                unsigned fx;
                long top, col_h;
                angled_column(angle, c, pw, near_h, middle, sw, &sx, &fx, &top, &col_h);
                if (cover_column(&area, src, sx, fx, left + c, top, col_h,
                                 ((int64_t)sh << 32) / col_h, &cover_band[n])
                    && ++n == COVER_BAND)
                {
                    draw_cover_band(&area, n, stride, true, sh);
                    n = 0;
                }
            }
            draw_cover_band(&area, n, stride, true, sh);
        }
        else
        {
            /* every column as high as the next */
            const long col_h = (long)MIN(h, sh) << 16;
            const int64_t rows = ((int64_t)sh << 32) / col_h;
            for (int c = 0; c < MIN(w, sw); c++)
            {
                if (cover_column(&area, src, c, 0, ax + c, (long)ay << 16, col_h, rows,
                                 &cover_band[n])
                    && ++n == COVER_BAND)
                {
                    draw_cover_band(&area, n, stride, false, sh);
                    n = 0;
                }
            }
            draw_cover_band(&area, n, stride, false, sh);
            /* rounded at the top where the theme rounds its covers, square
               at the foot, which the reflection goes on from */
            area.bg_pattern = cover_bg[MAX(ay, 0)];
            line_round_top_corners(display, ax, ay, MIN(w, sw),
                                   ui_metric(UI_METRIC_COVER_RADIUS));
        }
#if LCD_STRIDEFORMAT != VERTICAL_STRIDE
        if (strip)
            strip_store(strip, backdrop, &area);
#endif
        display->set_foreground(vp->fg_pattern);
        display->set_viewport(vp);
        return;
    }
#endif
    display->bitmap_part(src, 0, 0, stride, x, y, MIN(w, sw), MIN(h, sh));
    /* Now Playing's, where the theme rounds them: not the one that fills the
       main menu's pane */
    if (aa->width > 0 && aa->width < 240)
        line_round_corners(display, x, y, MIN(w, sw), MIN(h, sh),
                           ui_metric(UI_METRIC_COVER_RADIUS));
}

/* where Now Playing's cover and its reflection were, the backdrop again */
static void clear_cover_reflection(struct gui_wps *gwps, struct skin_albumart *aa,
                                   int x, int y, int w, int h)
{
#if LCD_DEPTH == 16
    struct screen *display = gwps->display;
    if (!aa->reflect)
        return;
#if LCD_STRIDEFORMAT != VERTICAL_STRIDE
    strip_clear(gwps, cover_strip(gwps, aa));
#endif
    struct viewport *vp = display->set_viewport(NULL);
    struct viewport area;
    cover_area(vp, aa, x, y, w, h, &area);
    display->set_viewport(&area);
    display->set_drawmode(DRMODE_SOLID | DRMODE_INVERSEVID);
    display->fillrect(0, 0, area.width, area.height);
    display->set_drawmode(DRMODE_SOLID);
    display->set_viewport(vp);
#else
    (void)gwps; (void)aa; (void)x; (void)y; (void)w; (void)h;
#endif
}

void skin_cover_hidden(struct gui_wps *gwps, const struct viewport *vp)
{
#if LCD_DEPTH == 16 && LCD_STRIDEFORMAT != VERTICAL_STRIDE
    struct wps_data *data = gwps->data;
    for (int i = 0; i < 2; i++)
    {
        struct skin_albumart *aa = SKINOFFSETTOPTR(get_skin_buffer(data),
                                        i ? data->albumart2 : data->albumart);
        struct skin_reflection_strip *strip = aa ? cover_strip(gwps, aa) : NULL;
        if (strip && strip->drawn && strip->vp_x == vp->x && strip->vp_y == vp->y
            && strip->vp_width == vp->width && strip->vp_height == vp->height)
            strip_clear(gwps, strip);
    }
#else
    (void)gwps; (void)vp;
#endif
}

void skin_cover_strips_clean(void)
{
#if LCD_DEPTH == 16 && LCD_STRIDEFORMAT != VERTICAL_STRIDE
    struct gui_wps *gwps = skin_get_gwps(WPS, SCREEN_MAIN);
    struct wps_data *data = gwps->data;
    if (!data || !data->wps_loaded)
        return;
    for (int i = 0; i < 2; i++)
    {
        struct skin_albumart *aa = SKINOFFSETTOPTR(get_skin_buffer(data),
                                        i ? data->albumart2 : data->albumart);
        struct skin_reflection_strip *strip = aa ? cover_strip(gwps, aa) : NULL;
        if (strip && strip->drawn && !strip->tinted)
            strip_clear(gwps, strip);
    }
#endif
}

/* the glass over Now Playing's cover just drawn at (x, y) of the current
   viewport, once a draw: the WPS's, where the theme has it */
static void np_cover_glass(struct gui_wps *gwps, int x, int y, int width, int height)
{
    if (!ui_metric(UI_METRIC_COVER_GLASS) || gwps->display->screen_type != SCREEN_MAIN
        || gwps->data != skin_get_gwps(WPS, SCREEN_MAIN)->data)
        return;
    const struct viewport *cur = *gwps->display->current_viewport;
    cover_glass(cur->x + x, cur->y + y, width, height, GLASS_WINDOW);
}

static void draw_art_pixels(struct gui_wps *gwps, struct skin_albumart *aa,
                            const fb_data *pixels, int width, int height,
                            const struct viewport *vp)
{
    int x = aa->x, y = aa->y;

    if (aa->xalign & WPS_ALBUMART_ALIGN_RIGHT)
        x += aa->width - width;
    else if (aa->xalign & WPS_ALBUMART_ALIGN_CENTER)
        x += (aa->width - width) / 2;
    if (aa->yalign & WPS_ALBUMART_ALIGN_BOTTOM)
        y += aa->height - height;
    else if (aa->yalign & WPS_ALBUMART_ALIGN_CENTER)
        y += (aa->height - height) / 2;
#ifdef HAVE_MENU_COVER
    if (vp && !aa->reflect)
    {
        x += menu_cover_place(vp, x, y, width, height);
        pixels = menu_cover_placed_pixels(pixels);
    }
#else
    (void)vp;
#endif

    draw_cover(gwps, aa, pixels,
               STRIDE(gwps->display->screen_type, width, height),
               width, height, x, y, width, height);
#ifdef HAVE_MENU_COVER
    /* the pane's wall's shadow over it, where the theme's pane is a recess;
       its glass */
    if (vp && !aa->reflect)
    {
        menu_cover_shade(vp->x + x, vp->y + y, vp->y + y + height);
        menu_cover_glass();
    }
#endif
    /* Now Playing's cover in its window, behind glass */
    if (!vp && !aa->reflect)
        np_cover_glass(gwps, x, y, width, height);
}

static void draw_kept_album_art(struct gui_wps *gwps, struct skin_albumart *aa,
                                int index)
{
    draw_art_pixels(gwps, aa, kept_art[index].pixels, kept_art[index].width,
                    kept_art[index].height, NULL);
}

/* A %Cr cover's space with no cover shows the theme's placeholder, a note on
   a tile. It is drawn as the cover would be, so that Now Playing looks the
   same with a cover and without: its reflection under it, turned with Angled
   Cover, the ground beside it over what lay round it (Classic's backdrop has
   a flat reflection of its own under the note). */
#if LCD_DEPTH == 16 && LCD_STRIDEFORMAT != VERTICAL_STRIDE
/* the %nc viewport that stands for it, pending until its images are drawn */
static struct {
    const struct wps_data *data;
    struct skin_albumart *aa;
    int index;
    bool whole;     /* its viewport drawn whole, not at an update */
} placeholder;

/* Classic's: the backdrop's picture in the space of the %Cd, read in place.
   The backdrop is a buffer apart from the frame (or the cover's tinted copy
   of it), laid out as the frame is; with none there is nothing to draw */
static void draw_backdrop_placeholder(struct gui_wps *gwps,
                                      struct skin_albumart *aa)
{
    const fb_data *backdrop = lcd_get_backdrop();
    const struct viewport *vp = *gwps->display->current_viewport;
    const int x = vp->x + aa->x, y = vp->y + aa->y;
    if (!aa->reflect || !backdrop || gwps->display->screen_type != SCREEN_MAIN
        || aa->width <= 1 || aa->height <= 1 || x < 0 || y < 0
        || x + aa->width > LCD_WIDTH || y + aa->height > LCD_HEIGHT)
        return;
    draw_cover(gwps, aa, backdrop + y * LCD_FBWIDTH + x, LCD_FBWIDTH,
               aa->width, aa->height, aa->x, aa->y, aa->width, aa->height);
}

/* Modern's and Neo's: the tile as its viewport has drawn it, copied first, as
   the cover is drawn over its place. The copy goes where the last cover is
   kept between tracks, which holds nothing to show while the note does, and
   is then taken as empty: the next cover is copied there again, or read
   again from the database */
static void draw_tile_placeholder(struct gui_wps *gwps)
{
    struct skin_albumart *aa = placeholder.aa;
    const int index = placeholder.index;
    const struct viewport *vp = *gwps->display->current_viewport;
    const int w = vp->width, h = vp->height;
    if (art_is_kept(index) || vp->x < 0 || vp->y < 0
        || vp->x + w > LCD_WIDTH || vp->y + h > LCD_HEIGHT)
        return;
    fb_data *copy = kept_art[index].pixels;
    kept_art[index].width = 0;
    for (int r = 0; r < h; r++)
        memcpy(copy + r * w, vp->buffer->get_address_fn(vp->x, vp->y + r),
               w * sizeof(fb_data));
    draw_cover(gwps, aa, copy, w, w, h, 0, 0, w, h);
}
#endif

/* A viewport with %nc of a %Cr cover's size is Modern's and Neo's
   placeholder for it: drawn whole, it is drawn as the cover after the
   viewport's images, its note; at an update its images aren't drawn, as they
   would come flat over it turned. True if so, and then its corners are the
   cover's to round */
bool skin_cover_placeholder(struct gui_wps *gwps, const struct viewport *vp,
                            bool whole)
{
#if LCD_DEPTH == 16 && LCD_STRIDEFORMAT != VERTICAL_STRIDE
    const struct wps_data *data = gwps->data;
    if (data != skin_get_gwps(WPS, SCREEN_MAIN)->data)
        return false;
    for (int i = 0; i < 2; i++)
    {
        struct skin_albumart *aa = SKINOFFSETTOPTR(get_skin_buffer(gwps->data),
                                        i ? data->albumart2 : data->albumart);
        if (aa && aa->reflect && aa->width == vp->width
            && aa->height == vp->height && aa->width > 1 && aa->height > 1
            && aa->width <= ART_KEPT_SIZE && aa->height <= ART_KEPT_SIZE)
        {
            placeholder.data = data;
            placeholder.aa = aa;
            placeholder.index = i;
            placeholder.whole = whole;
            return true;
        }
    }
#else
    (void)gwps; (void)vp; (void)whole;
#endif
    return false;
}

#if defined(ITUNESDB_HAVE_ART) && defined(AUDIO_FAST_SKIP_PREVIEW)
/* The cover Finder made for the track Now Playing shows, when the buffer has none of it:
   while a skip is on its way to a track that isn't in the buffer, as Now Playing already
   shows what the database tells of it, and for the track that started then, as playback
   leaves its cover to Now Playing */
static bool shown_db_art(int handle, struct itunesdb_art *art)
{
    if (playback_skip_art(art))
        return true;
    const struct mp3entry *id3 = get_wps_state()->id3;
    return handle < 0 && id3 && id3->path[0] && global_settings.album_art != AA_OFF
           && (audio_status() & AUDIO_STATUS_PLAY)
           && itunesdb_find_track_art(id3, id3->path, art);
}

/* A handle not found yet, of a playing track the database has no cover of
   either (shown_db_art() having missed): none, as every cover is made at
   Updating Library. Playback says so as it reads the track's tags; a skip
   landing before that kept the last cover under the new title for
   COVER_KEPT_TIME. */
static int settled_handle(int handle)
{
    const struct mp3entry *id3 = get_wps_state()->id3;
    return handle == ERR_HANDLE_NOT_FOUND && id3 && id3->path[0]
           && global_settings.album_art != AA_OFF
           && (audio_status() & AUDIO_STATUS_PLAY)
           ? ERR_UNSUPPORTED_TYPE : handle;
}

/* That cover, in the copy kept between covers */
static bool db_art_ready(const struct wps_data *data, int index, int handle)
{
    struct skin_albumart *aa = SKINOFFSETTOPTR(get_skin_buffer((struct wps_data *)data),
                                               index ? data->albumart2 : data->albumart);
    struct itunesdb_art art;
    if (!aa || !shown_db_art(handle, &art))
        return false;
    const short width = MIN(aa->width, ART_KEPT_SIZE);
    const short height = MIN(aa->height, ART_KEPT_SIZE);
    if (kept_art[index].width > 0 && kept_art[index].handle < 0
        && kept_art[index].offset == art.offset && !strcmp(kept_art[index].path, art.path)
        && kept_art[index].asked_width == width && kept_art[index].asked_height == height)
        return true;

    struct bitmap bm;
    memset(&bm, 0, sizeof(bm));
    bm.width = width;
    bm.height = height;
    bm.data = (unsigned char *)kept_art[index].pixels;
    kept_art[index].width = 0;
    if (itunesdb_load_art(&art, &bm, sizeof(bm) + sizeof(kept_art[index].pixels)) < 0)
        return false;
    kept_art[index].width = bm.width;
    kept_art[index].height = bm.height;
    kept_art[index].handle = -1;
    kept_art[index].offset = art.offset;
    strcpy(kept_art[index].path, art.path);
    kept_art[index].asked_width = width;
    kept_art[index].asked_height = height;
    /* one whose album wasn't given its colour at an import */
    kept_art[index].colour = art.colour;
    if (art.colour == COVER_COLOUR_UNKNOWN && global_settings.cover_colours != COVER_COLOURS_OFF)
        kept_art[index].colour = cover_palette_colour(kept_art[index].pixels, bm.width,
                                                      bm.height);
    return true;
}
#endif

#ifdef ITUNESDB_HAVE_ART
/* the covers made on Updating Library made again: an album's new one in the
   place of its old one, or of another's, which the copies here are known by */
void skin_forget_db_art(void)
{
    for (size_t i = 0; i < ARRAYLEN(kept_art); i++)
    {
        if (kept_art[i].handle < 0)
            kept_art[i].width = 0;
    }
    menu_cover_forget();
}
#endif /* ITUNESDB_HAVE_ART */

/* What %?C says: it comes before the %Cd, and a theme may change what it shows by
   it, so going without a cover has to start here already */
bool skin_art_found(const struct wps_data *data, int handle)
{
    if (data != skin_get_gwps(WPS, SCREEN_MAIN)->data)
#ifdef HAVE_MENU_ART
        return handle >= 0 || menu_cover_ready(data);
#else
        return handle >= 0;
#endif

#if defined(ITUNESDB_HAVE_ART) && defined(AUDIO_FAST_SKIP_PREVIEW)
    struct itunesdb_art art;
    if (handle < 0 && shown_db_art(handle, &art))
    {
        art_seen(0, 0); /* as one it has */
        return true;
    }
    handle = settled_handle(handle);
#endif
    art_seen(0, handle);
    return handle >= 0 || art_is_kept(0);
}

/* Whether Now Playing has a cover to show, with the handle of the buffer's */
bool skin_art_available(int handle)
{
#if defined(ITUNESDB_HAVE_ART) && defined(AUDIO_FAST_SKIP_PREVIEW)
    struct itunesdb_art art;
    if (handle < 0 && shown_db_art(handle, &art))
        return true;
#endif
    return handle >= 0;
}

#if LCD_DEPTH == 16 && LCD_STRIDEFORMAT != VERTICAL_STRIDE
/* Now Playing's cover, flat, as its first %Cd has it: the buffer's picture,
   else the copy shown until that is in (iTunes' own, or the last track's,
   for its while); none with Album Art off. Read alone, nothing noted of it */
static bool np_cover(const fb_data **pixels, int *width, int *height)
{
    const struct wps_data *data = skin_get_gwps(WPS, SCREEN_MAIN)->data;
    if (data->playback_aa_slot < 0 || global_settings.album_art == AA_OFF)
        return false;
    const int handle = playback_current_aa_hid(data->playback_aa_slot);
    struct bitmap *bmp;
    if (handle >= 0 && bufgetdata(handle, 0, (void *)&bmp) > 0)
    {
        *pixels = (const fb_data *)bmp->data;
        *width = bmp->width;
        *height = bmp->height;
        return *width > 0 && *height > 0;
    }
    if (kept_art[0].width > 0 && (kept_art[0].handle < 0 || kept_art[0].keeping))
    {
        *pixels = kept_art[0].pixels;
        *width = kept_art[0].width;
        *height = kept_art[0].height;
        return true;
    }
    return false;
}

/* A picture sw x sh scaled down into the box (x, y, w, h) of the screen,
   its middle in the box's, each pixel the mean of those it covers; only
   what is within clip, of the screen */
static void cover_in_box(const fb_data *pixels, int sw, int sh, int x, int y,
                         int w, int h, const struct viewport *clip)
{
    int dw = w, dh = h;
    if (sw * h > sh * w)
        dh = MAX(1, sh * w / sw);
    else
        dw = MAX(1, sw * h / sh);
    x += (w - dw) / 2;
    y += (h - dh) / 2;
    if (dw <= 0 || dh <= 0)
        return;
    /* ox * sw / dw and oy * sh / dh as they step; a pixel covers one of two
       counts across and down, each mean divided by a reciprocal of its
       count, exact for sums under 256 times a count of up to 4096 */
    const int qx = sw / dw, rx = sw % dw, qy = sh / dh, ry = sh % dh;
    const int nx0 = MAX(1, qx), ny0 = MAX(1, qy);
    const bool by_recip = (nx0 + 1) * (ny0 + 1) <= 4096;
    uint64_t recip[2][2] = { { 0, 0 }, { 0, 0 } };
    if (by_recip)
    {
        for (int i = 0; i < 4; i++)
        {
            const uint64_t n = (ny0 + (i >> 1)) * (nx0 + (i & 1));
            recip[i >> 1][i & 1] = ((1ull << 32) + n - 1) / n;
        }
    }
    int y0 = 0, fy = 0;
    for (int oy = 0; oy < dh; oy++)
    {
        int next_y = y0 + qy;
        fy += ry;
        if (fy >= dh)
        {
            fy -= dh;
            next_y++;
        }
        const int py = y + oy, y1 = MAX(y0 + 1, next_y);
        if (py < clip->y || py >= clip->y + clip->height || py < 0 || py >= LCD_HEIGHT)
        {
            y0 = next_y;
            continue;
        }
        int x0 = 0, fx = 0;
        for (int ox = 0; ox < dw; ox++)
        {
            int next_x = x0 + qx;
            fx += rx;
            if (fx >= dw)
            {
                fx -= dw;
                next_x++;
            }
            const int px = x + ox, x1 = MAX(x0 + 1, next_x);
            if (px < clip->x || px >= clip->x + clip->width || px < 0 || px >= LCD_WIDTH)
            {
                x0 = next_x;
                continue;
            }
            int r = 0, g = 0, b = 0, n = 0;
            for (int sy = y0; sy < y1; sy++)
                for (int sx = x0; sx < x1; sx++)
                {
                    const unsigned c = FB_UNPACK_SCALAR_LCD(pixels[sy * sw + sx]);
                    r += RGB_UNPACK_RED(c);
                    g += RGB_UNPACK_GREEN(c);
                    b += RGB_UNPACK_BLUE(c);
                    n++;
                }
            if (by_recip)
            {
                const uint64_t m = recip[y1 - y0 - ny0][x1 - x0 - nx0];
                *FBADDR(px, py) = FB_RGBPACK((unsigned)((r + n / 2) * m >> 32),
                                             (unsigned)((g + n / 2) * m >> 32),
                                             (unsigned)((b + n / 2) * m >> 32));
            }
            else
                *FBADDR(px, py) = FB_RGBPACK((r + n / 2) / n, (g + n / 2) / n,
                                             (b + n / 2) / n);
            x0 = next_x;
        }
        y0 = next_y;
    }
}
#endif

int skin_lyrics_head(void)
{
    struct wps_data *data = skin_get_gwps(WPS, SCREEN_MAIN)->data;
    struct skin_viewport *svp = skin_find_item("lyricshead", SKIN_FIND_VP, data);
    return svp ? svp->vp.height : 0;
}

/* The header's viewport while a part of it draws. Not on the stack: the one
   set last stays the LCD's current one into the call that sets clip again,
   which the compiler may make after this function's frame has gone, and that
   call clears the dirty flag of the one it leaves */
static struct viewport head_vp;

void skin_lyrics_head_draw(struct screen *display, struct viewport *clip, int dy)
{
    struct gui_wps *gwps = skin_get_gwps(WPS, SCREEN_MAIN);
    struct wps_data *data = gwps->data;
    const struct mp3entry *id3 = get_wps_state()->id3;
    struct skin_viewport *svp;
    if (!id3 || display->screen_type != SCREEN_MAIN)
        return;
#if LCD_DEPTH == 16 && LCD_STRIDEFORMAT != VERTICAL_STRIDE
    const fb_data *pixels;
    int width, height;
    svp = skin_find_item("lyricscover", SKIN_FIND_VP, data);
    if (svp && np_cover(&pixels, &width, &height))
        cover_in_box(pixels, width, height, svp->vp.x, svp->vp.y + dy,
                     svp->vp.width, svp->vp.height, clip);
#endif
    /* the album and the artist, as Now Playing names them, each in its
       viewport's font and colour, across its width and within clip */
    static const char *const labels[2] = { "lyricsalbum", "lyricsartist" };
    for (int i = 0; i < 2; i++)
    {
        svp = skin_find_item(labels[i], SKIN_FIND_VP, data);
        if (!svp)
            continue;
        const char *text = i == 0 ? id3->album : id3->artist;
        if (i == 1 && (!text || !*text))
            text = id3->albumartist;
        if (!text || !*text)
            text = (const char *)str(i == 0 ? LANG_UNKNOWN_ALBUM : LANG_UNKNOWN_ARTIST);
        head_vp = *clip;
        head_vp.x = MAX(svp->vp.x, clip->x);
        head_vp.width = MIN(svp->vp.x + svp->vp.width, clip->x + clip->width) - head_vp.x;
        if (head_vp.width <= 0)
            continue;
        head_vp.font = svp->vp.font;
        head_vp.fg_pattern = svp->vp.fg_pattern;
#if defined(HAVE_ALBUMART) && LCD_DEPTH >= 16
        /* in the cover's colours, as the skin's texts are (skin_render.c) */
        if (cover_palette_get())
            head_vp.fg_pattern = cover_palette_text_colour(svp->vp.fg_pattern);
#endif
        display->set_viewport_ex(&head_vp, VP_FLAG_VP_SET_CLEAN);
        display->set_drawmode(DRMODE_FG);
        display->putsxy(svp->vp.x - head_vp.x, svp->vp.y + dy - head_vp.y, text);
    }
#ifdef HAVE_TAGCACHE
    /* its stars, the skin's picture "R" at the song's rating, as Now Playing
       has them, where they show whole: the header scrolls by the lyrics'
       lines, between which they are all in or all out; none with Now
       Playing's Rating at Never. Over the lyrics' ground (DRMODE_FG): drawn
       solid, a picture's alpha is taken over the backdrop */
    svp = skin_find_item("lyricsstars", SKIN_FIND_VP, data);
    struct gui_img *img = skin_find_item("R", SKIN_FIND_IMAGE, data);
    if (svp && img && img->loaded && img->buflib_handle > 0
        && global_settings.np_rating != 2)
    {
        const int rating = tagcache_track_rating(id3);
        head_vp = svp->vp;
        head_vp.y += dy;
        head_vp.buffer = NULL;
        if (rating > 0 && rating < img->num_subimages
            && head_vp.x >= clip->x && head_vp.x + head_vp.width <= clip->x + clip->width
            && head_vp.y >= clip->y && head_vp.y + head_vp.height <= clip->y + clip->height)
        {
            display->set_viewport_ex(&head_vp, VP_FLAG_VP_SET_CLEAN);
            display->set_drawmode(DRMODE_FG);
            img->bm.data = core_get_data(img->buflib_handle);
#if defined(HAVE_ALBUMART) && LCD_DEPTH >= 16
            /* under Text and Stars in the cover's colours, as Now Playing's
               stars are (wps_draw_image()) */
            const struct cover_palette *palette = cover_palette_get();
            if (img->cover_tint && palette && !palette->whole_screen
                && !ui_theme_current()->cover_tone)
                draw_cover_tinted_image(display, img, rating, palette->star);
            else
#endif
            draw_bmp_part(gwps, &img->bm, 0, img->subimage_height * rating,
                          img->x, img->y, img->bm.width, img->subimage_height);
        }
    }
#endif
    display->set_viewport_ex(clip, VP_FLAG_VP_SET_CLEAN);
}

bool skin_idle_clock(void)
{
    struct wps_data *data = skin_get_gwps(WPS, SCREEN_MAIN)->data;
    return skin_find_item("idleclock", SKIN_FIND_VP, data) != NULL;
}

/* The clock's own viewport, all of the screen; static as head_vp */
static struct viewport clock_vp;

/* the skin's picture of that label, its columns from src_x on, width of
   them at most, drawn at its place moved right by x; over what's there, its
   ink by its alpha (DRMODE_FG) */
static void idle_clock_part(struct screen *display, struct wps_data *data,
                            const char *label, int src_x, int x, int width)
{
    struct gui_img *img = skin_find_item(label, SKIN_FIND_IMAGE, data);
    if (!img || !img->loaded || img->buflib_handle <= 0 || src_x < 0)
        return;
    width = MIN(width, img->bm.width - src_x);
    if (width <= 0)
        return;
    img->bm.data = core_get_data(img->buflib_handle);
    display->bmp_part(&img->bm, src_x, 0, img->x + x, img->y, width,
                      img->subimage_height);
}

/* the charge's last columns, its end, drawn at the level (classic7g_clock.py
   END) */
#define IDLE_CHARGE_END 5

void skin_idle_clock_draw(struct screen *display, const char *time, int level)
{
    struct wps_data *data = skin_get_gwps(WPS, SCREEN_MAIN)->data;
    struct skin_viewport *svp = skin_find_item("idleclock", SKIN_FIND_VP, data);
    if (!svp || display->screen_type != SCREEN_MAIN)
        return;
    viewport_set_fullscreen(&clock_vp, SCREEN_MAIN);
    struct viewport *last = display->set_viewport(&clock_vp);
    /* the clock's ground, over the backdrop too */
    display->set_foreground(svp->vp.bg_pattern);
    display->set_drawmode(DRMODE_SOLID);
    display->fillrect(0, 0, clock_vp.width, clock_vp.height);
    display->set_foreground(svp->vp.fg_pattern);
    display->set_drawmode(DRMODE_FG);
    clock_vp.font = svp->vp.font;
    int w, h;
    display->getstringsize(time, &w, &h);
    display->putsxy(svp->vp.x + (svp->vp.width - w) / 2, svp->vp.y, time);

    idle_clock_part(display, data, "idleplay", 0, 0, LCD_WIDTH);
    idle_clock_part(display, data, "idlebattery", 0, 0, LCD_WIDTH);
    /* the charge to the level, an even number of its columns, so that its
       end's checkerboard falls as the rest's; the room's outline from the
       column before */
    struct gui_img *charge = skin_find_item("idlecharge", SKIN_FIND_IMAGE, data);
    const int full = charge ? charge->bm.width : 0;
    int fill = MAX(0, MIN(level, 100)) * full / 100;
    fill -= (full - fill) & 1;
    if (fill > IDLE_CHARGE_END)
    {
        idle_clock_part(display, data, "idlecharge", 0, 0, fill - IDLE_CHARGE_END);
        idle_clock_part(display, data, "idlecharge", full - IDLE_CHARGE_END,
                        fill - IDLE_CHARGE_END, IDLE_CHARGE_END);
    }
    else if (fill > 0)
        idle_clock_part(display, data, "idlecharge", full - fill, 0, fill);
    const int room = MAX(fill - 1, 0);
    idle_clock_part(display, data, "idleroom", room, room, full - room);
    display->set_viewport(last);
}

bool skin_section_update(void)
{
    if (!ui_theme_multicolor())
        return false;
    int kind = 0;
#ifdef HAVE_TAGCACHE
    const struct mp3entry *id3 = get_wps_state()->id3;
    if (id3)
        kind = tagcache_id3_kind(id3);
#endif
    /* the status line is Now Playing's own, drawn whole with the rest */
    if (!ui_theme_set_section(kind == UI_SECTION_PODCASTS || kind == UI_SECTION_AUDIOBOOKS
                              ? kind : UI_SECTION_MUSIC, false))
        return false;
#if defined(HAVE_ALBUMART) && LCD_DEPTH >= 16
    /* (Classic's colour changes no ground of the cover's colours) */
    if (ui_theme_current()->cover_tone)
        cover_palette_theme_changed();
#endif
    return true;
}

/* Now Playing's colours for the cover it shows */
bool skin_art_colours_update(const struct wps_data *data)
{
    const int handle = playback_current_aa_hid(data->playback_aa_slot);
#if defined(ITUNESDB_HAVE_ART) && defined(AUDIO_FAST_SKIP_PREVIEW)
    struct itunesdb_art art;
    if (shown_db_art(handle, &art))
    {
        if (art.colour == COVER_COLOUR_UNKNOWN && db_art_ready(data, 0, handle))
            art.colour = kept_art[0].colour;
        if (art.colour != COVER_COLOUR_UNKNOWN)
            return cover_palette_update(COVER_ART_BY_COLOUR, art.colour);
    }
    else
        return cover_palette_update(settled_handle(handle),
                                    playback_current_cover_colour());
#endif
    return cover_palette_update(handle, playback_current_cover_colour());
}

const fb_data *skin_db_art_pixels(int *width, int *height)
{
#if defined(ITUNESDB_HAVE_ART) && defined(AUDIO_FAST_SKIP_PREVIEW)
    const struct wps_data *data = skin_get_gwps(WPS, SCREEN_MAIN)->data;
    /* the copy skin_art_handle() has the cover drawn from */
    if (data->playback_aa_slot < 0 || global_settings.album_art == AA_OFF
        || !db_art_ready(data, 0, playback_current_aa_hid(data->playback_aa_slot)))
        return NULL;
    *width = kept_art[0].width;
    *height = kept_art[0].height;
    return kept_art[0].pixels;
#else
    (void)width;
    (void)height;
    return NULL;
#endif
}

int skin_art_handle(const struct wps_data *data, int index, int handle)
{
    if (data != skin_get_gwps(WPS, SCREEN_MAIN)->data)
    {
#ifdef HAVE_MENU_ART
        if (handle < 0 && menu_cover_ready(data))
            return SKIN_ART_MENU;
#endif
#ifdef HAVE_MENU_COVER
        if (handle >= 0 && data == skin_get_gwps(CUSTOM_STATUSBAR, SCREEN_MAIN)->data
            && menu_cover_take(handle))
            return SKIN_ART_MENU;
#endif
        /* none: the buffer's errors, -2 on, would read as the SKIN_ART_ ones */
        return handle >= 0 ? handle : -1;
    }

#if defined(ITUNESDB_HAVE_ART) && defined(AUDIO_FAST_SKIP_PREVIEW)
    if (db_art_ready(data, index, handle))
    {
        /* as one it has, so it stays when the track changes until the next is in */
        art_seen(index, 0);
        return SKIN_ART_KEPT;
    }
    struct itunesdb_art art;
    if (!shown_db_art(handle, &art))
        handle = settled_handle(handle);
#endif
    art_seen(index, handle);
    if (handle < 0 && kept_art[index].width > 0 && art_is_kept(index))
        return SKIN_ART_KEPT;
    return handle < 0 ? SKIN_ART_NONE : handle;
}

/* True once, when the time for it is up with no cover there: the note can show */
bool skin_art_kept_expired(void)
{
    bool expired = false;
    for (int i = 0; i < 2; i++)
    {
        if (kept_art[i].keeping && !TIME_BEFORE(current_tick, kept_art[i].until))
        {
            kept_art[i].keeping = false;
            expired = true;
        }
    }
    return expired;
}
#endif /* HAVE_ALBUMART */

void wps_display_images(struct gui_wps *gwps, struct viewport* vp)
{
    if(!gwps || !gwps->data || !gwps->display)
        return;
    (void)vp;
    struct wps_data *data = gwps->data;
    struct screen *display = gwps->display;

    /* Start with album art, as it may be drawn over by mask images */
#ifdef HAVE_ALBUMART
    for (int i = 0; i < 2; i++)
    {
        struct skin_albumart *aa = SKINOFFSETTOPTR(get_skin_buffer(data),
                                        i ? data->albumart2 : data->albumart);
        if (aa && aa->draw_handle >= 0)
        {
            draw_album_art(gwps, aa, aa->draw_handle, false);
            /* not what the lists' skin draws, of another size */
            if (data == skin_get_gwps(WPS, SCREEN_MAIN)->data)
                keep_album_art(i, aa->draw_handle);
            aa->draw_handle = -1;
        }
        else if (aa && aa->draw_handle == SKIN_ART_KEPT)
        {
            draw_kept_album_art(gwps, aa, i);
            aa->draw_handle = -1;
        }
#ifdef HAVE_MENU_ART
        else if (aa && aa->draw_handle == SKIN_ART_MENU)
        {
            int width, height;
            const fb_data *pixels = menu_cover_pixels(&width, &height);
            /* it pans beside the menus, not in the radio's screen */
            const bool sbs = data == skin_get_gwps(CUSTOM_STATUSBAR, SCREEN_MAIN)->data;
            draw_art_pixels(gwps, aa, pixels, width, height, sbs ? vp : NULL);
            aa->draw_handle = -1;
        }
#endif
        else if (aa && aa->draw_handle == SKIN_ART_NONE)
        {
#if LCD_DEPTH == 16 && LCD_STRIDEFORMAT != VERTICAL_STRIDE
            draw_backdrop_placeholder(gwps, aa);
#endif
            aa->draw_handle = -1;
        }
    }
#endif
#if defined(HAVE_ALBUMART) && LCD_DEPTH == 16 && LCD_STRIDEFORMAT != VERTICAL_STRIDE
    const bool placeholder_here = placeholder.aa && placeholder.data == data;
    /* a cover's placeholder: its note only with its tile, drawn whole */
    const bool images = !placeholder_here || placeholder.whole;
#else
    const bool images = true;
#endif
    struct skin_token_list *list = SKINOFFSETTOPTR(get_skin_buffer(data), data->images);
    while (images && list)
    {
        struct wps_token *token = SKINOFFSETTOPTR(get_skin_buffer(data), list->token);
        struct gui_img *img = NULL;
        if (token)
            img = (struct gui_img*)SKINOFFSETTOPTR(get_skin_buffer(data), token->value.data);
        if (img) {
            if (img->using_preloaded_icons && img->display >= 0)
            {
                screen_put_icon(display, img->x, img->y, img->display);
            }
            else if (img->loaded)
            {
                if (img->display >= 0)
                {
                    if (lamp_part && img->display != img->drawn)
                        lamp_area_add(vp->x + img->x, vp->y + img->y,
                                      img->bm.width, img->subimage_height);
                    img->drawn = img->display;
                    wps_draw_image(gwps, img, img->display, vp);
                }
            }
        }
        list = SKINOFFSETTOPTR(get_skin_buffer(data), list->next);
    }
#if defined(HAVE_ALBUMART) && LCD_DEPTH == 16 && LCD_STRIDEFORMAT != VERTICAL_STRIDE
    /* the placeholder's tile with its note on it, now drawn as its cover */
    if (placeholder_here && placeholder.whole)
        draw_tile_placeholder(gwps);
    placeholder.aa = NULL;
#endif

    display->set_drawmode(DRMODE_SOLID);
}

/* Evaluate the conditional that is at *token_index and return whether a skip
   has ocurred. *token_index is updated with the new position.
*/
int evaluate_conditional(struct gui_wps *gwps, int offset,
                         struct conditional *conditional, int num_options)
{
    if (!gwps)
        return false;

    char result[128];
    const char *value;

    int intval = num_options < 2 ? 2 : num_options;
    /* get_token_value needs to know the number of options in the enum */
    value = get_token_value(gwps, SKINOFFSETTOPTR(get_skin_buffer(gwps->data), conditional->token),
                    offset, result, sizeof(result), &intval);

    /* intval is now the number of the enum option we want to read,
       starting from 1. If intval is -1, we check if value is empty. */
    if (intval == -1)
    {
        if (num_options == 1) /* so %?AA<true> */
            intval = (value && *value) ? 1 : 0; /* returned as 0 for true, -1 for false */
        else
            intval = (value && *value) ? 1 : num_options;
    }
    else if (intval > num_options || intval < 1)
        intval = num_options;

    return intval -1;
}


/* where a text centred alone goes with the speaker after it, room wide, in a
   line width wide: in the middle as without it, or left of that as far as
   it needs; -1 if the two don't fit */
static int speaker_xpos(int width, int text_width, int room)
{
    const int x = MIN((width - text_width) / 2, width - text_width - room);
    return x < 0 ? -1 : x;
}

/* Display a line appropriately according to its alignment format.
   format_align contains the text, separated between left, center and right.
   line is the index of the line on the screen.
   scroll indicates whether the line is a scrolling one or not.
*/
void write_line(struct screen *display, struct align_pos *format_align,
                int line, bool scroll, bool cut, struct line_desc *linedes)
{
    int left_width = 0;
    int center_width = 0, center_xpos;
    int right_width = 0,  right_xpos;
    int space_width;
    int string_height;
    int scroll_width;
    int viewport_width = display->getwidth();

    /* an explicit song's name (%iE): the room of the badge after it, as
       wide a text cut short or scrolling leaves it */
    const int room = linedes->badge ?
                     line_badge_room(display, *display->current_viewport) : 0;
    /* the speaker after the list's title (line_desc.speaker): its room after
       the text, which keeps its own place */
    const int speaker = linedes->speaker ?
                        line_speaker_room(display, *display->current_viewport) : 0;
    /* That name alone on its line, at the left or centred, is measured, cut
       and drawn without the spaces at its end, which MP4, Vorbis and APE
       tags keep: they alone would have it cut short or scroll, where
       put_text() has the badge after its ink. They go in the line's own
       buffer. A line of more than one text keeps them: a merge below joins
       its texts at their separators, and a cut inside one would end the
       joined text there */
    if (room > 0 || speaker > 0)
    {
        const bool no_left = !format_align->left || !*format_align->left;
        const bool no_center = !format_align->center || !*format_align->center;
        const bool no_right = !format_align->right || !*format_align->right;
        char *only = !no_right ? NULL
                   : no_center ? (no_left ? NULL : format_align->left)
                   : no_left ? format_align->center : NULL;
        size_t len = only ? strlen(only) : 0;
        while (len > 0 && only[len - 1] == ' ')
            len--;
        if (len > 0)
            only[len] = '\0';
    }

    /* calculate different string sizes and positions */
    display->getstringsize((unsigned char *)" ", &space_width, &string_height);
    if (format_align->left != 0) {
        display->getstringsize((unsigned char *)format_align->left,
                                &left_width, &string_height);
    }

    if (format_align->right != 0) {
        display->getstringsize((unsigned char *)format_align->right,
                                &right_width, &string_height);
    }

    if (format_align->center != 0) {
        display->getstringsize((unsigned char *)format_align->center,
                                &center_width, &string_height);
    }

    right_xpos = (viewport_width - right_width);
    /* the name centred alone is centred with the badge after it, and with
       it wider than the line goes to the left as below */
    const int center_room = left_width == 0 && right_width == 0 ? room : 0;
    center_xpos = (viewport_width - center_width - center_room) / 2;
    /* 1 px too wide halves to 0, not below it */
    if (center_room && center_width + center_room > viewport_width)
        center_xpos = -1;
    /* the name centred alone with the speaker after it: in the middle as
       without it, moved left only as far as the speaker needs; with no room
       for both, to the left as below, cut short there */
    const int center_speaker = left_width == 0 && right_width == 0 ? speaker : 0;
    if (center_speaker)
        center_xpos = speaker_xpos(viewport_width, center_width, center_speaker);

    scroll_width = viewport_width;

    /* Checks for overlapping strings.
        If needed the overlapping strings will be merged, separated by a
        space */

    /* CASE 1: left and centered string overlap */
    /* there is a left string, need to merge left and center */
    if (center_width != 0)
    {
        if (left_width != 0 && left_width + space_width > center_xpos) {
            /* replace the former separator '\0' of left and
                center string with a space */
            *(--format_align->center) = ' ';
            /* calculate the new width and position of the merged string */
            left_width = left_width + space_width + center_width;
            /* there is no centered string anymore */
            center_width = 0;
        }
        /* there is no left string, move center to left */
        else if (left_width == 0 && center_xpos < 0) {
            /* move the center string to the left string */
            format_align->left = format_align->center;
            /* calculate the new width and position of the string */
            left_width = center_width;
            /* there is no centered string anymore */
            center_width = 0;
        }
    } /*(center_width != 0)*/

    /* CASE 2: centered and right string overlap */
    /* there is a right string, need to merge center and right */
    if (center_width != 0)
    {
        int center_left_x = center_xpos + center_width;
        if (right_width != 0 && center_left_x + space_width > right_xpos) {
            /* replace the former separator '\0' of center and
                right string with a space */
            *(--format_align->right) = ' ';
            /* move the center string to the right after merge */
            format_align->right = format_align->center;
            /* calculate the new width and position of the merged string */
            right_width = center_width + space_width + right_width;
            right_xpos = (viewport_width - right_width);
            /* there is no centered string anymore */
            center_width = 0;
        }
        /* there is no right string, move center to right */
        else if (right_width == 0 && center_left_x > right_xpos) {
            /* move the center string to the right string */
            format_align->right = format_align->center;
            /* calculate the new width and position of the string */
            right_width = center_width;
            right_xpos = (viewport_width - right_width);
            /* there is no centered string anymore */
            center_width = 0;
        }
    } /*(center_width != 0)*/

    /* CASE 3: left and right overlap
        There is no center string anymore, either there never
        was one or it has been merged in case 1 or 2 */
    /* there is a left string, need to merge left and right */
    if (center_width == 0 && right_width != 0)
    {
        if (left_width != 0 && left_width + space_width > right_xpos
            && cut && !scroll && right_xpos > space_width)
        {
            /* A line cut short (%nx), not scrolled: the right text stays
               whole where it is, and the left one ends with "…" a space
               before it, as Now Playing's time left beside the speed; more
               room between them is the right text's own leading spaces. A
               language written right to left mirrors the viewport: the left
               text at its right end, the right one at its left. Without
               %nx, or with a right text as wide as the line, they merge as
               below. A line is drawn by the UI's thread alone. */
            static char left_fitted[160];
            const size_t len = strlcpy(left_fitted, format_align->left,
                                       sizeof(left_fitted));
            skin_fit_with_ellipsis(left_fitted, MIN(len, sizeof(left_fitted) - 1),
                                   sizeof(left_fitted),
                                   (*display->current_viewport)->font,
                                   right_xpos - space_width);
            format_align->left = left_fitted;
            display->getstringsize((unsigned char *)left_fitted, &left_width,
                                   &string_height);
        }
        else if (left_width != 0 && left_width + space_width > right_xpos) {
            /* replace the former separator '\0' of left and
                right string with a space */
            *(--format_align->right) = ' ';
            /* calculate the new width and position of the string */
            left_width = left_width + space_width + right_width;
            /* there is no right string anymore */
            right_width = 0;
        }
        /* there is no left string, move right to left */
        else if (left_width == 0 && right_xpos < 0) {
            /* move the right string to the left string */
            format_align->left = format_align->right;
            /* calculate the new width and position of the string */
            left_width = right_width;
            /* there is no right string anymore */
            right_width = 0;
        }
    } /* (center_width == 0 && right_width != 0)*/

    /* the badge goes after the first text drawn (print_line()): the left
       one, which a centred one alone may have become above */
    const int badge_room = left_width ? room + speaker : 0;
    if (cut && !scroll)
    {
        /* the one text of the line that is wider than the viewport (%nx);
           a line is drawn by the UI's thread alone */
        static char fitted[160];
        int *width = left_width + badge_room > viewport_width ? &left_width
                   : center_width > viewport_width ? &center_width
                   : right_width > viewport_width ? &right_width : NULL;
        if (width)
        {
            char **text = width == &left_width ? &format_align->left
                        : width == &center_width ? &format_align->center
                        : &format_align->right;
            const size_t len = strlcpy(fitted, *text, sizeof(fitted));
            skin_fit_with_ellipsis(fitted, MIN(len, sizeof(fitted) - 1), sizeof(fitted),
                                   (*display->current_viewport)->font,
                                   viewport_width - (width == &left_width ? badge_room : 0));
            *text = fitted;
            display->getstringsize((unsigned char *)fitted, width, &string_height);
        }
    }

    if (scroll && ((left_width + badge_room > scroll_width) ||
                   (center_width > scroll_width) ||
                   (right_width > scroll_width)))
    {
        /* strings can be as large as MAX_LINE which exceeds put_lines()
         * limit for inline strings. Use $t to avoid truncation */
        linedes->scroll = true;
        display->put_line(0, line * string_height, linedes, "$t", format_align->left);
    }
    else
    {
        linedes->scroll = false;
        /* clear the line first */
        display->set_drawmode(DRMODE_SOLID|DRMODE_INVERSEVID);
        display->fillrect(0, line*string_height, viewport_width, string_height);
        display->set_drawmode(DRMODE_SOLID);

        /* Nasty hack: we output an empty scrolling string,
        which will reset the scroller for that line */
        display->puts_scroll(0, line, (unsigned char *)"");
        line *= string_height;
        center_xpos = (viewport_width - center_width
                       - (center_width ? center_room : 0)) / 2;
        if (center_width && center_speaker)
            center_xpos = speaker_xpos(viewport_width, center_width,
                                       center_speaker);
        right_xpos = viewport_width-right_width;
        /* print aligned strings. print whole line at once so that %Vs works
         * across the full viewport width */
        char *left   = format_align->left   ?: "";
        char *center = format_align->center ?: "";
        char *right  = format_align->right  ?: "";

        display->put_line(0, line, linedes, "$t$*s$t$*s$t", left_width == 0 ? "" : left ,
                center_xpos - left_width, center_width == 0 ? "" : center,
                right_xpos - center_xpos - center_width, right_width == 0 ? "" : right);
    }
}

void draw_peakmeters(struct gui_wps *gwps, int line_number,
                     struct viewport *viewport)
{
    struct wps_data *data = gwps->data;
    if (!data->peak_meter_enabled)
    {
        peak_meter_enable(false);
    }
    else
    {
        int h = font_get(viewport->font)->height;
        int peak_meter_y = line_number * h;

        /* The user might decide to have the peak meter in the last
            line so that it is only displayed if no status bar is
            visible. If so we neither want do draw nor enable the
            peak meter. */
        if (peak_meter_y + h <= viewport->y+viewport->height) {
            peak_meter_enable(true);
            peak_meter_screen(gwps->display, 0, peak_meter_y,
                              MIN(h, viewport->y+viewport->height - peak_meter_y));
        }
    }
}

#ifdef HAVE_ALBUMART
/* Draw the album art bitmap from the given handle ID onto the given WPS.
   Call with clear = true to clear the bitmap instead of drawing it. */
#if defined(HAVE_LCD_COLOR) && LCD_DEPTH >= 16
#include "neo_ring.h"
#include "gui/dieter_glyphs.h"

static unsigned mix_colours(unsigned from, unsigned to, int sixteenths)
{
    int r = RGB_UNPACK_RED(from), g = RGB_UNPACK_GREEN(from), b = RGB_UNPACK_BLUE(from);
    r += ((int)RGB_UNPACK_RED(to) - r) * sixteenths / 16;
    g += ((int)RGB_UNPACK_GREEN(to) - g) * sixteenths / 16;
    b += ((int)RGB_UNPACK_BLUE(to) - b) * sixteenths / 16;
    return LCD_RGBPACK(r, g, b);
}
#endif

#if defined(HAVE_LCD_COLOR) && LCD_DEPTH >= 16 && !defined(DISABLE_ALPHA_BITMAP)
/* the floor of a square root */
static unsigned isqrt(unsigned v)
{
    unsigned r = 0, bit = 1u << 30;
    while (bit > v)
        bit >>= 2;
    while (bit)
    {
        if (v >= r + bit)
        {
            v -= r + bit;
            r = (r >> 1) + bit;
        }
        else
            r >>= 1;
        bit >>= 2;
    }
    return r;
}

/* a stroke from (x0, y0) to (x1, y1), w wide, its ends round, all in
   sixteenths of a pixel of the viewport, blended into what is there by its
   cover of each pixel. Along it a pixel's distance from it is the cross
   product's over its length, by the length's inverse taken once; only past
   its ends, its round caps', a square root */
static void knob_stroke(struct viewport *vp, int x0, int y0, int x1, int y1, int w,
                        unsigned colour)
{
    const int hw = w / 2;
    const int dx = x1 - x0, dy = y1 - y0;
    const int len2 = dx * dx + dy * dy;
    const int len = (int)isqrt(len2);
    if (len <= 0)
        return;
    const int64_t inv = ((int64_t)1 << 32) / len;
    const int left = MAX((MIN(x0, x1) - hw - 16) >> 4, 0);
    const int right = MIN((MAX(x0, x1) + hw + 16) >> 4, vp->width - 1);
    const int top = MAX((MIN(y0, y1) - hw - 16) >> 4, 0);
    const int bottom = MIN((MAX(y0, y1) + hw + 16) >> 4, vp->height - 1);
    for (int y = top; y <= bottom; y++)
    {
        const int ey = (y << 4) + 8 - y0;
#if LCD_STRIDEFORMAT != VERTICAL_STRIDE
        fb_data *p = FBADDR(vp->x + left, vp->y + y);
#endif
        for (int x = left; x <= right; x++)
        {
#if LCD_STRIDEFORMAT == VERTICAL_STRIDE
            fb_data *p = FBADDR(vp->x + x, vp->y + y);
#endif
            const int ex = (x << 4) + 8 - x0;
            const int along = ex * dx + ey * dy;
            int dist;
            if (along < 0)
                dist = (int)isqrt(ex * ex + ey * ey);
            else if (along > len2)
            {
                const int fx = ex - dx, fy = ey - dy;
                dist = (int)isqrt(fx * fx + fy * fy);
            }
            else
            {
                const int cross = ex * dy - ey * dx;
                dist = (int)(((cross < 0 ? -(int64_t)cross : (int64_t)cross) * inv) >> 32);
            }
            const int cover = hw + 8 - dist;
            if (cover > 0)
                *p = FB_SCALARPACK_LCD(mix_colours(FB_UNPACK_SCALAR_LCD(*p), colour,
                                                   MIN(cover, 16)));
#if LCD_STRIDEFORMAT != VERTICAL_STRIDE
            p++;
#endif
        }
    }
}

/* Dieter's knob, a share of 1000 turning it through 270 degrees from the
   lower left: its body the masks of dieter_glyphs.h in the signal colour
   (deeper in the dark look), its ticks round it in the viewport's colour to
   the level and the minor ticks' past it, its pointer of light; a dot past
   the ticks at the share normal, where it isn't -1. The viewport is drawn
   whole, its backdrop again under it */
static void draw_knob(struct gui_wps *gwps, int share, int normal)
{
    struct screen *display = gwps->display;
    if (display->screen_type != SCREEN_MAIN)
        return;
    struct viewport *vp = *display->current_viewport;
    const bool dark = global_settings.dark_theme;
    const unsigned ink = vp->fg_pattern;
    const unsigned quiet = ui_colour(UI_COLOUR_RING_TICK_MINOR);
    const unsigned signal = ui_colour(UI_COLOUR_SIGNAL);
    const unsigned body = dark ? mix_colours(signal, LCD_BLACK,
                                             DIETER_KNOB_BODY_DARK * 16 / 100) : signal;
    const unsigned light = LCD_RGBPACK(0xff, 0xf5, 0xeb);
    const unsigned pointer = dark ? mix_colours(light, body,
                                                DIETER_KNOB_POINTER_DARK * 16 / 100) : light;
    const int cx = vp->width / 2, cy = vp->height / 2;
    const int side = DIETER_KNOB_SIDE;
    display->clear_viewport();
    /* the ticks: eleven, every 27 degrees, the ends' and the middle's long */
    for (int i = 0; i <= 10; i++)
    {
        const int deg = 135 + 27 * i;
        const long c = fp14_cos(deg), sn = fp14_sin(deg);
        const bool major = i == 0 || i == 5 || i == 10;
        const int r0 = DIETER_KNOB_TICK_IN, r1 = major ? DIETER_KNOB_TICK_OUT
                                                       : DIETER_KNOB_TICK_MINOR;
        knob_stroke(vp, (cx << 4) + (int)(c * r0 >> 14), (cy << 4) + (int)(sn * r0 >> 14),
                    (cx << 4) + (int)(c * r1 >> 14), (cy << 4) + (int)(sn * r1 >> 14),
                    major ? DIETER_KNOB_TICK_W : DIETER_KNOB_TICK_W_MINOR,
                    i * 100 <= share + 1 ? ink : quiet);
    }
    if (normal >= 0)
    {
        /* a stroke a sixteenth of a pixel long: a dot as wide as it */
        const int deg = 135 + 270 * normal / 1000;
        const long c = fp14_cos(deg), sn = fp14_sin(deg);
        const int dx = (cx << 4) + (int)(c * DIETER_KNOB_NORMAL_AT >> 14);
        const int dy = (cy << 4) + (int)(sn * DIETER_KNOB_NORMAL_AT >> 14);
        knob_stroke(vp, dx, dy, dx + 1, dy, DIETER_KNOB_NORMAL_W, quiet);
    }
    /* the body */
    const unsigned fg = display->get_foreground();
    display->set_drawmode(DRMODE_FG);
    const int stride = ALIGN_UP(side, 2), bx = cx - side / 2, by = cy - side / 2;
    display->set_foreground(body);
    lcd_alpha_bitmap_part(dieter_knob_disc_alpha, 0, 0, stride, bx, by, side, side);
    display->set_foreground(LCD_BLACK);
    lcd_alpha_bitmap_part(dark ? dieter_knob_shade_dark_alpha : dieter_knob_shade_light_alpha,
                          0, 0, stride, bx, by, side, side);
    display->set_foreground(LCD_WHITE);
    lcd_alpha_bitmap_part(dark ? dieter_knob_light_dark_alpha : dieter_knob_light_light_alpha,
                          0, 0, stride, bx, by, side, side);
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
    /* the pointer at the level */
    const int deg = 135 + 270 * share / 1000;
    const long c = fp14_cos(deg), sn = fp14_sin(deg);
    knob_stroke(vp, (cx << 4) + (int)(c * DIETER_KNOB_POINT_IN >> 14),
                (cy << 4) + (int)(sn * DIETER_KNOB_POINT_IN >> 14),
                (cx << 4) + (int)(c * DIETER_KNOB_POINT_OUT >> 14),
                (cy << 4) + (int)(sn * DIETER_KNOB_POINT_OUT >> 14),
                DIETER_KNOB_POINT_W, pointer);
}

/* %nK: the volume */
void draw_volume_knob(struct gui_wps *gwps)
{
    draw_knob(gwps, volume_share(), -1);
}

/* %kK: the speed view's value, Normal's dot, and the pictures at the scale's
   ends drawn with the viewport's others, after its lines, as %nL's */
void draw_speed_view_knob(struct gui_wps *gwps, const struct speed_knob *sk)
{
#ifdef HAVE_PITCHCONTROL
    int at, normal, last;
    if (!wps_speed_view_place(&at, &normal, &last) || last <= 0)
        return;
    draw_knob(gwps, at * 1000 / last, normal * 1000 / last);
    char *buf = get_skin_buffer(gwps->data);
    struct gui_img *slower = sk ? SKINOFFSETTOPTR(buf, sk->slower) : NULL;
    struct gui_img *faster = sk ? SKINOFFSETTOPTR(buf, sk->faster) : NULL;
    if (slower && slower->loaded)
        slower->display = 0;
    if (faster && faster->loaded)
        faster->display = 0;
#else
    (void)gwps; (void)sk;
#endif
}

/* a pixel darker by dark sixteenths, then lighter by light */
static inline fb_data glass_pixel(fb_data p, int dark, int light)
{
#if LCD_PIXELFORMAT == RGB565
    int r = p >> 11, g = (p >> 5) & 63, b = p & 31;
    r -= r * dark >> 4;
    g -= g * dark >> 4;
    b -= b * dark >> 4;
    r += (31 - r) * light >> 4;
    g += (63 - g) * light >> 4;
    b += (31 - b) * light >> 4;
    return (fb_data)(r << 11 | g << 5 | b);
#else
    unsigned c = FB_UNPACK_SCALAR_LCD(p);
    int r = RGB_UNPACK_RED(c), g = RGB_UNPACK_GREEN(c), b = RGB_UNPACK_BLUE(c);
    r -= r * dark >> 4;
    g -= g * dark >> 4;
    b -= b * dark >> 4;
    r += (255 - r) * light >> 4;
    g += (255 - g) * light >> 4;
    b += (255 - b) * light >> 4;
    return FB_SCALARPACK_LCD(LCD_RGBPACK(r, g, b));
#endif
}

/* By the tables of dieter_glyphs.h: each row's walls, rim and frame, and
   the glare only as far along the row as it reaches (dieter_glass_last);
   the rest of a row is left as it is but its frame at its right end. Its
   place across the cover, u in 256ths, stepped along a row in 16.16 rather
   than divided a pixel; a row's pixels by its pointer: on every frame of
   Moving Cover, the pane's (menu_cover_glass()) */
void cover_glass(int x0, int y0, int w, int h, unsigned flags)
{
    cover_glass_part(x0, y0, w, h, flags, LCD_HEIGHT);
}

void cover_glass_part(int x0, int y0, int w, int h, unsigned flags, int y_end)
{
    if (!ui_metric(UI_METRIC_COVER_GLASS) || w < 2 || h < 2)
        return;
    const int look = global_settings.dark_theme ? 1 : 0;
    const unsigned char *wall = dieter_glass_wall[look];
    const unsigned char *glare = dieter_glass_glare[look];
    const unsigned char *lit = dieter_glass_lit[look];
    const bool window = flags & GLASS_WINDOW;
    const int rim = window ? dieter_glass_rim[look] : 0;
    const int last = dieter_glass_last[look];
    const int depth = window ? DIETER_GLASS_DEPTH : 0;
    /* the frame (the window's alone): the lit edge and the band */
    const int edge = window ? DIETER_GLASS_EDGE : 0, band = window ? DIETER_GLASS_BAND : 0;
    const int band_dark = dieter_glass_band[look];
    /* the columns at a row's right end it takes: the rim's, the lit edge's
       and the band's */
    const int right = MAX(rim ? 1 : 0, MAX(edge, band));
    /* the columns on the screen, and u's step along a row, down the cover */
    const int xs = MAX(0, -x0), xe = MIN(w, LCD_WIDTH - x0);
    if (xs >= xe)
        return;
    const unsigned ux_step = (256u << 16) / (unsigned)w;
    const unsigned uy_step = (256u << 16) / (unsigned)h;
    unsigned uy16 = 0;
    for (int y = 0; y < h; y++, uy16 += uy_step)
    {
        const int sy = y0 + y;
        if (sy >= y_end)
            break;
        if (sy < 0 || sy >= LCD_HEIGHT)
            continue;
        const int uy = uy16 >> 16;
        const int up = h - 1 - y; /* rows from the bottom */
        int top = y < DIETER_GLASS_DEPTH ? wall[y] : 0;
        if (y == 0 || y == h - 1)
            top = MAX(top, rim);
        if (y < band || up < band)
            top = MAX(top, band_dark);
        const int row_lit = up < edge ? lit[up] : 0;
        /* the glare's end: u = (ux + uy) / 2 to last, ux = x * 256 / w */
        const int ux_end = 2 * last + 1 - uy;
        const int glare_end = ux_end <= 0 ? 0 : MIN(w, (ux_end * w + 255) >> 8);
        /* the whole row under the top wall, on the rim, in the band or the
           lit edge; else its start and its end */
        const bool whole = top || row_lit;
        const int end = MIN(whole ? w : MAX(glare_end, MAX(depth, band)), xe);
        const int tail = whole ? end : MAX(end, MAX(w - right, xs));
#if LCD_STRIDEFORMAT == VERTICAL_STRIDE
#define GLASS_AT(x) FBADDR(x0 + (x), sy)
#else
        fb_data *const row = FBADDR(x0, sy);
#define GLASS_AT(x) (row + (x))
#endif
        if (!window)
        {
            /* the pane (Moving Cover's every frame): only its top wall and
               the glare, so one pass along the row to the glare's end (the
               whole row under the wall), with nothing tested a pixel that
               can't be there */
            unsigned ux16 = (unsigned)xs * ux_step;
            for (int x = xs; x < end; x++, ux16 += ux_step)
            {
                const int light = x < glare_end ? glare[((ux16 >> 16) + uy) >> 1] : 0;
                if (top || light)
                {
                    fb_data *p = GLASS_AT(x);
                    *p = glass_pixel(*p, top, light);
                }
            }
            continue;
        }
        const int spans[2][2] = {{xs, end}, {tail, whole ? tail : xe}};
        for (int k = 0; k < 2; k++)
        {
            unsigned ux16 = (unsigned)spans[k][0] * ux_step;
            for (int x = spans[k][0]; x < spans[k][1]; x++, ux16 += ux_step)
            {
                int dark = top;
                const int in_right = w - 1 - x; /* columns from the right */
                if (x < depth)
                    dark = MAX(dark, wall[x]);
                if (x == 0 || x == w - 1)
                    dark = MAX(dark, rim);
                if (x < band || in_right < band)
                    dark = MAX(dark, band_dark);
                int light = x < glare_end ? glare[((ux16 >> 16) + uy) >> 1] : 0;
                light = MAX(light, row_lit);
                if (in_right < edge && up >= in_right)
                    light = MAX(light, lit[in_right]);
                if (dark || light)
                {
                    fb_data *p = GLASS_AT(x);
                    *p = glass_pixel(*p, dark, light);
                }
            }
        }
#undef GLASS_AT
    }
}
#else
void draw_volume_knob(struct gui_wps *gwps)
{
    (void)gwps;
}

void draw_speed_view_knob(struct gui_wps *gwps, const struct speed_knob *sk)
{
    (void)gwps; (void)sk;
}

void cover_glass(int x0, int y0, int w, int h, unsigned flags)
{
    (void)x0; (void)y0; (void)w; (void)h; (void)flags;
}

void cover_glass_part(int x0, int y0, int w, int h, unsigned flags, int y_end)
{
    (void)x0; (void)y0; (void)w; (void)h; (void)flags; (void)y_end;
}
#endif

/* %nL: the right speaker, or the lock in its place while the volume is at a
   limit under the most, Volume Limit's or Night Mode's, which is the same
   setting meanwhile. The viewport is cleared first: it is drawn again at each
   step of the volume, and a picture with alpha laid on itself would darken
   its edges */
void draw_volume_lock(struct gui_wps *gwps, const struct volume_lock *vl)
{
    if (!vl)
        return;
    const bool locked = volume_at_limit();
    struct gui_img *img = SKINOFFSETTOPTR(get_skin_buffer(gwps->data),
                                          locked ? vl->lock : vl->speaker);
    gwps->display->clear_viewport();
    /* drawn with the viewport's other pictures, after its lines */
    if (img && img->loaded)
        img->display = 0;
}

/* By the table of a quarter of it: each pixel's share of the ring and its
   place on the turn, clockwise from 12 o'clock, the used part first */
void draw_disk_ring(struct gui_wps *gwps)
{
#if defined(HAVE_LCD_COLOR) && LCD_DEPTH >= 16
    struct screen *display = gwps->display;
    struct viewport *vp = *display->current_viewport;
    sector_t size = 0, free = 0;
    volume_size(IF_MV(0,) &size, &free);
    const int used = size > 0 ? (int)((uint64_t)(size - free) * 256 / size) : 0;
    const unsigned surface = vp->bg_pattern, arc = vp->fg_pattern;
    /* the free part: the theme's colour for it; in a theme with a tone a
       third of the arc's colour over the pane, which the ground's colour
       did not show on; else the ground's colour */
    const unsigned track = ui_metric(UI_METRIC_RING_TRACK) ?
        ui_colour(UI_COLOUR_RING_TRACK) :
        ui_theme_current()->cover_tone ? mix_colours(surface, arc, 5) :
        (unsigned)global_settings.bg_color;
    const int cx = vp->width / 2, cy = vp->height / 2;
    display->set_drawmode(DRMODE_SOLID);
    for (int y = -NEO_RING_Q; y < NEO_RING_Q; y++)
    {
        for (int x = -NEO_RING_Q; x < NEO_RING_Q; x++)
        {
            const int qx = x >= 0 ? x : -1 - x, qy = y < 0 ? -1 - y : y;
            const int cover = neo_ring_cover[qy * NEO_RING_Q + qx];
            if (!cover)
                continue;
            /* the quarters clockwise from the top right one: in the second
               and the fourth the turn runs along the other axis */
            const int quarter = x >= 0 ? (y < 0 ? 0 : 1) : (y < 0 ? 3 : 2);
            const int turn = 64 * quarter
                + (quarter & 1 ? neo_ring_turn[qx * NEO_RING_Q + qy]
                               : neo_ring_turn[qy * NEO_RING_Q + qx]);
            display->set_foreground(mix_colours(surface, turn < used ? arc : track,
                                                cover + 1));
            display->drawpixel(cx + x, cy + y);
        }
    }
    /* a theme's printed scale round it, its ticks drawn with the ring as
       nothing of the skin's would stay over it: a picture of them is drawn
       again at every update, the ring only as the screen is drawn whole */
    if (ui_metric(UI_METRIC_RING_TICKS))
    {
        const unsigned major = ui_colour(UI_COLOUR_RING_TICK);
        const unsigned minor = ui_colour(UI_COLOUR_RING_TICK_MINOR);
        for (int y = -DIETER_TICKS_Q; y < DIETER_TICKS_Q; y++)
        {
            for (int x = -DIETER_TICKS_Q; x < DIETER_TICKS_Q; x++)
            {
                const int qx = x >= 0 ? x : -1 - x, qy = y < 0 ? -1 - y : y;
                const int tick = dieter_ticks[qy * DIETER_TICKS_Q + qx];
                if (!(tick & 15))
                    continue;
                display->set_foreground(mix_colours(surface, tick & 16 ? major : minor,
                                                    (tick & 15) + 1));
                display->drawpixel(cx + x, cy + y);
            }
        }
    }
    display->set_foreground(arc);
#else
    (void)gwps;
#endif
}

void draw_album_art(struct gui_wps *gwps, struct skin_albumart *aa,
                    int handle_id, bool clear)
{
    if (!gwps || !gwps->data || !gwps->display || !aa || handle_id < 0)
        return;

    struct bitmap *bmp;
    if (bufgetdata(handle_id, 0, (void *)&bmp) <= 0)
        return;

    short x = aa->x;
    short y = aa->y;
    short width = bmp->width;
    short height = bmp->height;

    if (aa->width > 0)
    {
        /* Crop if the bitmap is too wide */
        width = MIN(bmp->width, aa->width);

        /* Align */
        if (aa->xalign & WPS_ALBUMART_ALIGN_RIGHT)
            x += aa->width - width;
        else if (aa->xalign & WPS_ALBUMART_ALIGN_CENTER)
            x += (aa->width - width) / 2;
    }

    if (aa->height > 0)
    {
        /* Crop if the bitmap is too high */
        height = MIN(bmp->height, aa->height);

        /* Align */
        if (aa->yalign & WPS_ALBUMART_ALIGN_BOTTOM)
            y += aa->height - height;
        else if (aa->yalign & WPS_ALBUMART_ALIGN_CENTER)
            y += (aa->height - height) / 2;
    }

    if (!clear)
    {
        /* Draw the bitmap */
        draw_cover(gwps, aa, (fb_data*)bmp->data,
                   STRIDE(gwps->display->screen_type, bmp->width, bmp->height),
                   bmp->width, bmp->height, x, y, width, height);
        /* in its window, behind glass, as the cover kept or from the
           database is (draw_art_pixels()) */
        if (!aa->reflect)
            np_cover_glass(gwps, x, y, width, height);
#ifdef HAVE_LCD_INVERT
        if (global_settings.invert) {
            gwps->display->set_drawmode(DRMODE_COMPLEMENT);
            gwps->display->fillrect(x, y, width, height);
            gwps->display->set_drawmode(DRMODE_SOLID);
        }
#endif
    }
    else
    {
        /* Clear the bitmap */
        gwps->display->set_drawmode(DRMODE_SOLID|DRMODE_INVERSEVID);
        gwps->display->fillrect(x, y, width, height);
        gwps->display->set_drawmode(DRMODE_SOLID);
        clear_cover_reflection(gwps, aa, x, y, width, height);
    }
}
#endif

bool skin_has_sbs(struct gui_wps *gwps)
{
    struct wps_data *data = gwps->data;

    bool draw = false;
    if (data->wps_sb_tag)
        draw = data->show_sb_on_wps;
    else if (statusbar_position(gwps->display->screen_type) != STATUSBAR_OFF)
        draw = true;
    return draw;
}

/* Enter button loop updating peak meter at a high refresh rate */
int skin_wait_for_action(enum skinnable_screens skin, int context, int timeout,
                         bool (*click)(int action, void *data),
                         void *click_data)
{
    /* Skip updates if peak meter disabled. */
    bool peak_meter_enabled = false;
    FOR_NB_SCREENS(i)
        peak_meter_enabled |= skin_get_gwps(skin, i)->data->peak_meter_enabled;
    /* the caller's click callback set before each get_action(), which
       clears it */
    if (!peak_meter_enabled && !volume_pending)
    {
        keyclick_set_callback(click, click_data);
        return get_action(context, timeout);
    }

    long next_refresh = current_tick;
    long timeout_tick = current_tick + timeout;

    while (true)
    {
        keyclick_set_callback(click, click_data);
        int action = get_action(context, TIMEOUT_NOBLOCK);
        if (action != ACTION_NONE || !(TIME_BEFORE(current_tick, timeout_tick)))
            return action;

        peak_meter_peek(); /* Read peak values */
        sleep(0); /* Sleep until end of current tick. */

        /* a change of the volume, at its frame's time; not drawn after a
           while, the bar isn't there */
        if (volume_pending)
        {
            if (TIME_AFTER(current_tick, volume_changed_tick + HZ/10))
                volume_pending = false;
            else if (!TIME_BEFORE(current_tick, volume_shown_tick + VOLUME_FRAME_TICKS))
                FOR_NB_SCREENS(i)
                    skin_update_volume(skin, i);
        }
        if (!peak_meter_enabled && !volume_pending)
        {
            keyclick_set_callback(click, click_data);
            return get_action(context, TIME_BEFORE(current_tick, timeout_tick)
                                       ? timeout_tick - current_tick : 0);
        }

        if (!peak_meter_enabled || TIME_BEFORE(current_tick, next_refresh))
            continue;

        FOR_NB_SCREENS(i)
            if (skin_get_gwps(skin, i)->data->peak_meter_enabled)
                skin_update(skin, i, SKIN_REFRESH_PEAK_METER);

        next_refresh += HZ/PEAK_METER_FPS;
    }
}
