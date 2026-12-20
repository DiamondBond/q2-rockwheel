/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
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
#include <string.h>
#include "lcd.h"
#include "kernel.h"
#include "system.h"
#include "button.h"
#include "backlight.h"
#include "statusbar-skinned.h"
#include "misc.h"
#include "plugin.h"
#include "transition.h"
#include "ui_theme.h"
#include "fixedpoint.h"
#include "skin_engine/menu_cover.h"

#if LCD_DEPTH == 16 && LCD_STRIDEFORMAT != VERTICAL_STRIDE && !defined(BOOTLOADER)

/* Shorter than a stock iPod's 270 ms, whatever the width, and slowing to its
   end the more: most of the way at once, by its time, a position each tick, as
   fast as the display takes them. As long as the stock one's, it felt slow. */
#define SLIDE_TICKS (HZ * 20 / 100)
/* while the next screen is drawn: as a slow one, Songs of a large library,
   would keep the display still for longer than this, it shows then */
#define HOLD_TICKS (HZ/2)

static bool pending;
static bool sliding;
static enum transition_dir pending_dir;
/* The two screens, 300 KB of their own: borrowed memory, the plugins' buffer
   or the audio buffer, isn't free for the slide's time. The core lends the
   plugins' to the playlist viewer and the theme's parser, and taking from the
   audio buffer stops the music */
static fb_data old_pic[LCD_WIDTH * LCD_HEIGHT];
static fb_data new_pic[LCD_WIDTH * LCD_HEIGHT];
static int top, rows;              /* what slides: below the title bar */
static int old_width;              /* and from the left, of the old screen */
static bool old_pane;              /* which was a list beside the pane */
/* Now Playing stays still, the other screen sliding off it or over it, its
   own title and panel with it: a busy screen, Now Playing flickered sliding,
   and the panel's top stayed behind its panel */
static bool old_wps;
/* A slide of Now Playing's views (transition_begin_view()): its theme's
   kind (UI_METRIC_NP_SLIDE), 0 for any other slide; and whether only what
   the skin drew over its backdrop moves */
static int view_kind;
static bool view_strip;
/* and how the two screens move */
static enum
{
    VIEW_PUSH,                     /* the old out to the left, the new in */
    VIEW_PUSH_BACK,                /* the new in from the left, the old out */
    VIEW_COVER,                    /* the new in from the right over the old */
} view_motion;
/* their times, a 5G's with 1.3 and a classic's with 2.0.5, as the
   emulator's frames of stock's slides have them: 300 ms and 274 */
#define VIEW_TICKS_5G (HZ * 30 / 100)
#define VIEW_TICKS_7G (HZ * 27 / 100)
/* A band's slide (transition_begin_band()): its height, 0 for any other
   slide, the rows of the foot, the list's pitch and spread, and whether it
   goes */
static int band_h;
static int band_foot;
static int band_pitch, band_spread;
static bool band_up;
/* A screen kept for a plugin's open (transition_keep()), all of it, in
   old_pic, and its pane's left edge; and a plugin's close, which splits in
   any theme (transition_close()), at the pane's edge */
static bool kept;
static int kept_edge;
static bool close_split;
/* both screens lent to the Control Center (transition_lend()): no slide
   begins */
static bool lent;
/* the Control Center's close begun as it gave them back
   (transition_give_back_shade()): its frame in old_pic goes up off the
   screen drawn next */
static bool shade;

/* The doors, as stock 2.0.5's Cover Flow opens from Music's menu, and in
   the themes with that Cover Flow, and on the iPod photo, any screen of the
   whole width from a list beside the pane (doors_edge()): the old list,
   columns 0 to the pane's edge, title rows and all, leaves to the left, its
   shadow over the new screen after it, gone at DOORS_LIST_MS; the old pane,
   the rest, leaves to
   the right, gone at DOORS_MS; both faster as they go, by the square of the
   time; between them the new screen at rest, its title too. Stock's took
   260 ms, its list gone at two thirds of it: here as long as the other
   slides */
#define DOORS_MS        200
#define DOORS_LIST_MS   135
#define DOORS_SHADOW    32  /* the shadow's columns, at most */

/* a row of the main framebuffer */
static fb_data *row(int y)
{
    return FBADDR(0, y);
}

/* the display awake and its light on: else a slide has none to see it */
static bool display_lit(void)
{
#if defined(HAVE_LCD_ENABLE) || defined(HAVE_LCD_SLEEP)
    if (!lcd_active())
        return false;
#endif
    return is_backlight_on(false);
}

/* A title bar as long as a list beside the theme's panel, whose top is right
   of it, gets longer or shorter with the slide when the list does: its icons at
   the end that moves, the bar's colour before them, and past it the panel's
   top where the slide has brought the panel, the bar's colour beside. At once,
   the panel's top showed where the panel would come, over the old screen,
   while the panel was still on its way */
struct bar
{
    fb_data *title;                /* the screen's title rows */
    fb_data colour[LCD_HEIGHT];    /* its bar's, row by row, where it ends */
    int icons;                     /* its icons from here to its end */
};
static struct bar old_bar, new_bar;
static bool old_bar_read;
static struct
{
    bool on;
    bool narrower;                 /* the new screen's list is */
    const struct bar *narrow, *wide;
    int narrow_width;
    int from, to;                  /* where it ends as the slide begins, ends */
} moving;

/* The title rows of the screen shown, the bar's colour at its end, from its
   backdrop, and where its icons begin, as the theme has them. Without a
   backdrop, no bar moves */
static bool bar_read(struct bar *bar, fb_data *title, int width)
{
    bar->title = title;
    memcpy(title, row(0), top * LCD_WIDTH * sizeof(fb_data));
    const fb_data *backdrop = lcd_get_backdrop();
    if (!backdrop || width <= 0)
        return false;
    for (int y = 0; y < top; y++)
        bar->colour[y] = backdrop[y * LCD_WIDTH + width - 1];
    const int icons = sb_skin_bar_icons(SCREEN_MAIN, top, width);
    bar->icons = icons >= 0 ? icons : width;
    return true;
}

/* The bar ending at end: the new title's words, the narrower bar's icons at
   the end, the wider bar's colour between; past it the narrower screen's
   panel, its top shifted as its rows below are, by shift */
static void bar_draw(int end, int shift)
{
    const struct bar *narrow = moving.narrow;
    const int words = narrow->icons;
    const int icons = moving.narrow_width - words;
    for (int y = 0; y < top; y++)
    {
        fb_data *dst = row(y);
        const fb_data *from = narrow->title + y * LCD_WIDTH;
        const fb_data colour = moving.wide->colour[y];
        memcpy(dst, new_bar.title + y * LCD_WIDTH, words * sizeof(fb_data));
        for (int x = words; x < end - icons; x++)
            dst[x] = colour;
        memcpy(dst + end - icons, from + words, icons * sizeof(fb_data));
        for (int x = end; x < LCD_WIDTH; x++)
        {
            const int panel_x = x + shift;
            dst[x] = panel_x >= moving.narrow_width && panel_x < LCD_WIDTH ?
                     from[panel_x] : colour;
        }
    }
}

/* where in the narrower screen a column shows, less the column: as the rows
   below slide, off of the width come, keep to come */
static int bar_shift(int off, int keep)
{
    const bool forward = pending_dir == TRANSITION_FORWARD;
    if (moving.narrower)
        return forward ? -keep : keep;
    return forward ? off : -off;
}

/* whether the bar moves, from where to where: when the list gets wider or
   narrower beside a panel, both bars read */
static void bar_plan(int width)
{
    moving.on = false;
    if (top <= 0 || width == old_width || !old_bar_read
        || !bar_read(&new_bar, new_pic + rows * LCD_WIDTH, width))
        return;
    const bool narrower = width < old_width;
    moving.narrower = narrower;
    moving.narrow = narrower ? &new_bar : &old_bar;
    moving.wide = narrower ? &old_bar : &new_bar;
    moving.narrow_width = MIN(width, old_width);
    moving.from = old_width;
    moving.to = width;
    moving.on = true;
}

/* a row of a snapshot, its title rows kept after the rest */
static const fb_data *pic_row(const fb_data *pic, int y)
{
    return pic + (y < top ? rows + y : y - top) * LCD_WIDTH;
}

/* A list beside the panel and one of the whole width, in a theme whose slides
   split at the panel's edge as a stock iPod classic's (ui_theme_split_slide()),
   title rows and all, u of the width come. Forward, to the wide list: the new
   screen comes from the right over the panel and, once past its edge, pushes
   the old list off to the left. Back, to the narrow one: the panel comes from
   the right over the wide list to its edge, then the new list comes from the
   left, pushing the old one on under the panel */
static void split_draw(int edge, int u)
{
    for (int y = 0; y < LCD_HEIGHT; y++)
    {
        fb_data *dst = row(y);
        const fb_data *o = pic_row(old_pic, y);
        const fb_data *n = pic_row(new_pic, y);
        if (pending_dir == TRANSITION_FORWARD)
        {
            const int new_left = LCD_WIDTH - u;
            const int pushed = MAX(edge - new_left, 0);
            memcpy(dst, o + pushed, new_left * sizeof(fb_data));
            memcpy(dst + new_left, n, u * sizeof(fb_data));
        }
        else
        {
            const int panel_left = MAX(edge, LCD_WIDTH - u);
            const int list_end = MAX(u - (LCD_WIDTH - edge), 0);
            memcpy(dst, n + edge - list_end, list_end * sizeof(fb_data));
            memcpy(dst + list_end, o, (panel_left - list_end) * sizeof(fb_data));
            memcpy(dst + panel_left, n + edge,
                   (LCD_WIDTH - panel_left) * sizeof(fb_data));
        }
    }
}

/* The doors' frame ms into them: the old list's right edge, its shadow off
   the screen too in the end, and the old pane's left edge; the shadow's
   columns darkened by keep, of 256, RGB565's channels as menu_cover.c's */
static void doors_draw(int edge, int ms, const unsigned short *keep, int shadow)
{
    const int list = ms >= DOORS_LIST_MS ? -shadow
        : edge - (edge + shadow) * ms * ms / (DOORS_LIST_MS * DOORS_LIST_MS);
    const int pane = ms >= DOORS_MS ? LCD_WIDTH
        : edge + (LCD_WIDTH - edge) * ms * ms / (DOORS_MS * DOORS_MS);
    const int shown = MAX(list, 0);
    const int shade_to = MIN(list + shadow, pane);
    for (int y = 0; y < LCD_HEIGHT; y++)
    {
        fb_data *dst = row(y);
        const fb_data *o = pic_row(old_pic, y);
        const fb_data *n = pic_row(new_pic, y);
        memcpy(dst, o + edge - shown, shown * sizeof(fb_data));
        memcpy(dst + shown, n + shown, (pane - shown) * sizeof(fb_data));
        memcpy(dst + pane, o + edge, (LCD_WIDTH - pane) * sizeof(fb_data));
        for (int x = shown; x < shade_to; x++)
        {
            const unsigned c = dst[x], k = keep[x - list];
            dst[x] = (((c >> 11) * k >> 8) << 11)
                     | ((((c >> 5) & 0x3f) * k >> 8) << 5)
                     | ((c & 0x1f) * k >> 8);
        }
    }
}

/* the doors from the old screen to the new, both in their pictures, the
   list's edge at edge: a frame a tick, as the other slides */
static void doors_run(int edge)
{
    unsigned short keep[DOORS_SHADOW];
    const int shadow = menu_cover_pane_shadow_keep(keep, DOORS_SHADOW);
    lcd_own_updates(true);
    lcd_update_wait();
    cpu_boost(true);
    const long start = current_tick;
    long now = start;
    int ms;
    do
    {
        while (current_tick == now)
            yield();
        lcd_update_wait();
        now = current_tick;
        ms = MIN((now - start) * 1000 / HZ, DOORS_MS);
        doors_draw(edge, ms, keep, shadow);
        lcd_update_rect(0, 0, LCD_WIDTH, LCD_HEIGHT);
    } while (ms < DOORS_MS);
    cpu_boost(false);
    /* what other threads drew meanwhile shows now */
    if (lcd_own_updates(false))
        lcd_update();
}

/* How much of the width moves: a list beside the theme's panel, which stays as a
   stock iPod's does, or all of it */
static int slide_width(void)
{
    switch (get_current_activity())
    {
        case ACTIVITY_WPS:
        case ACTIVITY_FM:
        case ACTIVITY_RECORDING:
            return LCD_WIDTH;
        default:
            break;
    }
    struct viewport *info = sb_skin_get_info_vp(SCREEN_MAIN);
    const int width = info ? MIN(info->x + info->width, LCD_WIDTH) : LCD_WIDTH;
    return width > 0 ? width : LCD_WIDTH;
}

/* In a theme whose Cover Flow opens with the doors (UI_METRIC_COVERFLOW_STOCK),
   and on the iPod photo in any theme with the pane, whatever its Cover Flow,
   the pane's left edge: a list beside the pane opens any screen of the whole
   width with them too, and the way back to it splits there as Cover Flow's
   close does; 0 in the other themes */
static int doors_edge(void)
{
    const int edge = ui_metric(UI_METRIC_PANE_LEFT);
#ifdef UI_220X176
    return edge > 0 && edge < LCD_WIDTH ? edge : 0;
#else
    return ui_metric(UI_METRIC_COVERFLOW_STOCK) && edge > 0 && edge < LCD_WIDTH
           ? edge : 0;
#endif
}

void transition_begin(enum transition_dir dir)
{
    transition_cancel();
    view_kind = 0;
    band_h = 0;
    shade = false;
    close_split = false;
    /* a plugin's menus are over a screen of its own, which it draws as it
       likes: none there */
    if (plugin_is_running() || lent)
        return;

    struct viewport *info = sb_skin_get_info_vp(SCREEN_MAIN);
    top = info ? info->y : 0;
    old_width = slide_width();
    old_pane = menu_cover_pane_shown();
    rows = LCD_HEIGHT - top;
    if (rows <= 0)
        return;

    struct viewport *vp = lcd_set_viewport(NULL);
    for (int y = 0; y < rows; y++)
        memcpy(old_pic + y * LCD_WIDTH, row(top + y), LCD_WIDTH * sizeof(fb_data));
    /* the title rows after the rest, where the snapshot has room */
    old_bar_read = top > 0 && bar_read(&old_bar, old_pic + rows * LCD_WIDTH, old_width);
    old_wps = get_current_activity() == ACTIVITY_WPS;
    lcd_set_viewport(vp);

    pending_dir = dir;
    pending = true;
    lcd_hold_updates(HOLD_TICKS);
    menu_cover_wait();
}

void transition_begin_wide(enum transition_dir dir)
{
    transition_begin(dir);
    if (!pending)
        return;
    old_width = LCD_WIDTH;
    old_bar_read = false;
}

static void view_begin(int top_row, bool strip, int motion)
{
    transition_cancel();
    view_kind = 0;
    band_h = 0;
    shade = false;
    const int kind = ui_metric(UI_METRIC_NP_SLIDE);
    if (!kind || plugin_is_running() || lent || top_row < 0
        || top_row >= LCD_HEIGHT)
        return;

    top = top_row;
    rows = LCD_HEIGHT - top;
    old_width = LCD_WIDTH;
    old_bar_read = false;
    old_wps = true;
    struct viewport *vp = lcd_set_viewport(NULL);
    for (int y = 0; y < rows; y++)
        memcpy(old_pic + y * LCD_WIDTH, row(top + y), LCD_WIDTH * sizeof(fb_data));
    lcd_set_viewport(vp);

    view_kind = kind;
    view_strip = strip;
    view_motion = motion;
    pending_dir = TRANSITION_FORWARD;
    pending = true;
    lcd_hold_updates(HOLD_TICKS);
}

void transition_begin_view(int top_row, bool strip)
{
    if (top_row > 0)
        view_begin(top_row, strip, VIEW_PUSH);
    else
        transition_cancel();
}

void transition_begin_clock(bool in)
{
    view_begin(0, false, in ? VIEW_PUSH_BACK : VIEW_COVER);
}

void transition_begin_band(int y, int h, int foot, int pitch, int spread,
                           bool up)
{
    transition_cancel();
    view_kind = 0;
    band_h = 0;
    shade = false;
    if (plugin_is_running() || lent || y < 0 || h <= 0 || y + h >= LCD_HEIGHT
        || foot < 0 || y + h + foot >= LCD_HEIGHT)
        return;
    /* none to see, the display asleep or its light out, as a dark Play
       leaves it: the screen drawn next at once, as wps.c's view slides */
    if (!display_lit())
        return;

    top = y;
    rows = LCD_HEIGHT - top;
    struct viewport *vp = lcd_set_viewport(NULL);
    for (int r = 0; r < rows; r++)
        memcpy(old_pic + r * LCD_WIDTH, row(top + r), LCD_WIDTH * sizeof(fb_data));
    lcd_set_viewport(vp);

    band_h = h;
    band_foot = foot;
    /* no more spread rows than the band has rows, as a pixel row comes or
       goes as the band moves by its share: the list never runs past its
       screen */
    band_pitch = pitch;
    band_spread = pitch > 0 && spread > 0 && spread <= h ? spread : 0;
    band_up = up;
    pending_dir = up ? TRANSITION_FORWARD : TRANSITION_BACK;
    pending = true;
    lcd_hold_updates(HOLD_TICKS);
}

bool transition_pending(void)
{
    return pending;
}

bool transition_active(void)
{
    return pending || sliding;
}

void transition_wait(long ticks)
{
    if (pending)
        lcd_hold_updates(ticks);
}

fb_data *transition_spare(void)
{
    return pending || sliding || kept || lent ? NULL : old_pic;
}

fb_data *transition_lend(fb_data **second)
{
    *second = NULL;
    if (pending || sliding || lent)
        return NULL;
    lent = true;
    /* old_pic keeps the screen a plugin opens over with the doors */
    if (kept)
        return new_pic;
    *second = new_pic;
    return old_pic;
}

void transition_give_back(void)
{
    lent = false;
}

void transition_shade_hold(void)
{
    if (lent)
        lcd_hold_updates(HOLD_TICKS);
}

static void shade_run(const fb_data *over, const fb_data *under, bool down);

void transition_shade(const fb_data *over, const fb_data *under, bool down)
{
    /* the time was up and the screen shown, or none to see a slide: the
       framebuffer, the slide's last frame, at once */
    if (!lcd_release_updates() || !display_lit())
    {
        lcd_update();
        return;
    }
    sliding = true;
    shade_run(over, under, down);
    sliding = false;
}

void transition_give_back_shade(void)
{
    lent = false;
    view_kind = 0;
    band_h = 0;
    close_split = false;
    /* old_pic keeps the screen a plugin opens over with the doors */
    shade = !kept && display_lit();
    /* the hold run out while the theme was drawn again here, and the display
       shows that already: no slide */
    if (shade && !lcd_release_updates())
        shade = false;
    if (!shade)
    {
        if (lcd_release_updates())
            lcd_update();
        return;
    }
    pending_dir = TRANSITION_BACK;
    pending = true;
    lcd_hold_updates(HOLD_TICKS);
}

void transition_keep(void)
{
    transition_cancel();
    kept = false;
    if (lent)
        return;
    const int edge = ui_metric(UI_METRIC_PANE_LEFT);
    if (edge <= 0 || edge >= LCD_WIDTH)
        return;
    /* the pane's cover, a frame on its way to the display from the COP */
    menu_cover_wait();
    struct viewport *vp = lcd_set_viewport(NULL);
    for (int y = 0; y < LCD_HEIGHT; y++)
        memcpy(old_pic + y * LCD_WIDTH, row(y), LCD_WIDTH * sizeof(fb_data));
    lcd_set_viewport(vp);
    /* all of it in order, as doors_draw() reads it with pic_row() */
    top = 0;
    rows = LCD_HEIGHT;
    kept_edge = edge;
    kept = true;
}

bool transition_open(void)
{
    if (!kept)
    {
        lcd_update();
        return false;
    }
    kept = false;
    sliding = true;
    struct viewport *vp = lcd_set_viewport(NULL);
    top = 0;
    rows = LCD_HEIGHT;
    for (int y = 0; y < LCD_HEIGHT; y++)
        memcpy(new_pic + y * LCD_WIDTH, row(y), LCD_WIDTH * sizeof(fb_data));
    doors_run(kept_edge);
    lcd_set_viewport(vp);
    sliding = false;
    return true;
}

void transition_close(bool back)
{
    kept = false;
    if (!back)
        return;
    transition_begin_wide(TRANSITION_BACK);
    close_split = pending;
}

void transition_cancel(void)
{
    if (!pending)
        return;
    pending = false;
    shade = false;
    if (lcd_release_updates())
        lcd_update();
}

void transition_drop(void)
{
    if (!pending)
        return;
    pending = false;
    shade = false;
    lcd_release_updates();
}

/* How far a view's slide has come at t of its ticks: a 5G's slow at both
   ends, (1 - cos(pi t / ticks)) / 2 of the width; a classic's slowing to
   its end, 1 - (1 - t / ticks)^2 of it. Each within 2 px of stock's frames */
static int view_off(int t, int ticks)
{
    if (t >= ticks)
        return LCD_WIDTH;
    if (view_kind == 1)
    {
        long c;
        fp_sincos((unsigned long)t * (0x80000000UL / ticks), &c);
        return (int)(((int64_t)LCD_WIDTH * (0x80000000LL - c)) >> 32);
    }
    const int left = ticks - t;
    return LCD_WIDTH - LCD_WIDTH * left * left / (ticks * ticks);
}

/* The view's slide: the old rows out to the left as the new come in from
   the right, both whole, or in a strip only what differs from the backdrop
   under it, carried over the backdrop of its place now; the idle clock's,
   all of the screen, pushed the other way or covered (view_motion). The
   title's rows at once, as stock changes its title as the slide begins.
   The viewports switched without marking them dirty, as the scrolling
   lines' are (lcd-scroll.c): the slide's last frame is the screen just
   drawn whole, and one left dirty had Now Playing draw all of it again at
   its next update (skin_do_full_update()), 220 ms on the iPod Video in
   Classic (7G) with the cover. view_begin() still marks it: Now Playing's
   next redraw, whole anyway, clears all of the screen first for it
   (skin_render()) */
static void view_run(void)
{
    struct viewport *vp = lcd_set_viewport_ex(NULL, 0);
    for (int y = 0; y < rows; y++)
        memcpy(new_pic + y * LCD_WIDTH, row(top + y), LCD_WIDTH * sizeof(fb_data));
    /* nothing that would move, as where the skin has the one view */
    if (!memcmp(old_pic, new_pic, rows * LCD_WIDTH * sizeof(fb_data)))
    {
        lcd_update();
        lcd_set_viewport_ex(vp, 0);
        return;
    }
    const fb_data *backdrop = view_strip ? lcd_get_backdrop() : NULL;
    const fb_data background = lcd_get_background();
    const int ticks = view_kind == 1 ? VIEW_TICKS_5G : VIEW_TICKS_7G;

    lcd_own_updates(true);
    /* as transition_run()'s first frame */
    lcd_update_wait();
    if (top > 0)
        lcd_update_rect(0, 0, LCD_WIDTH, top);
    cpu_boost(true);
    const long start = current_tick;
    long now = start;
    int t;
    do
    {
        while (current_tick == now)
            yield();
        lcd_update_wait();
        now = current_tick;
        t = MIN(now - start, ticks);
        const int off = view_off(t, ticks);
        const int keep = LCD_WIDTH - off;
        for (int y = 0; y < rows; y++)
        {
            fb_data *dst = row(top + y);
            const fb_data *o = old_pic + y * LCD_WIDTH;
            const fb_data *n = new_pic + y * LCD_WIDTH;
            if (view_motion == VIEW_PUSH_BACK)
            {
                memcpy(dst, n + keep, off * sizeof(fb_data));
                memcpy(dst + off, o, keep * sizeof(fb_data));
                continue;
            }
            if (view_motion == VIEW_COVER)
            {
                memcpy(dst, o, keep * sizeof(fb_data));
                memcpy(dst + keep, n, off * sizeof(fb_data));
                continue;
            }
            if (!view_strip)
            {
                memcpy(dst, o + off, keep * sizeof(fb_data));
                memcpy(dst + keep, n, off * sizeof(fb_data));
                continue;
            }
            const fb_data *g = backdrop ? backdrop + (top + y) * LCD_FBWIDTH : NULL;
            for (int x = 0; x < LCD_WIDTH; x++)
            {
                const int from = x < keep ? x + off : x - keep;
                const fb_data p = x < keep ? o[from] : n[from];
                if (p != (g ? g[from] : background))
                    dst[x] = p;
                else
                    dst[x] = g ? g[x] : background;
            }
        }
        lcd_update_rect(0, top, LCD_WIDTH, rows);
    } while (t < ticks);
    cpu_boost(false);
    /* what other threads drew meanwhile shows now */
    if (lcd_own_updates(false))
        lcd_update();
    lcd_set_viewport_ex(vp, 0);
}

/* The rows of the list's screen without the band to show 0, 1, 2... rows
   under the list's top, one after another, as many of its first rows spread
   (a pixel row higher at their top) as s, of band_spread there: those as
   they are there, the others at the pitch, without that pixel row. Past the
   spread ones, row k of the pitch and o rows into it, each taken on by one */
struct band_rows {
    int u, high;    /* the next row under the list's top; the spread's rows */
    int k, o;
};

static void band_rows_start(struct band_rows *b, int s)
{
    b->u = 0;
    b->high = s * (band_pitch + 1);
    b->k = s;
    b->o = 0;
}

static int band_rows_next(struct band_rows *b)
{
    const int u = b->u++;
    if (!band_spread || u < b->high)
        return u;
    const int r = b->k < band_spread ? b->k * (band_pitch + 1) + 1 + b->o
                                     : b->k * band_pitch + band_spread + b->o;
    if (++b->o == band_pitch)
    {
        b->o = 0;
        b->k++;
    }
    return r;
}

/* The band's slide: each frame's rows from the band's top down, as far up as
   the band has gone, the band's own from the screen with it and those under
   it from the list's screen without it, whose rows go on under the band,
   spread as far as the band has gone: a pixel row for each of the first
   rows, at the pitch of the screen with it at the start and of the one
   without it at the end. The title's rows and the foot the new screen's at
   once. The last frame the new screen itself, coming back its shorter
   list's scroll bar with it; anything in the button queue (a key, the
   wheel, an event) ends it at once, a key then taken as there */
static void band_run(void)
{
    struct viewport *vp = lcd_set_viewport(NULL);
    for (int y = 0; y < rows; y++)
        memcpy(new_pic + y * LCD_WIDTH, row(top + y), LCD_WIDTH * sizeof(fb_data));
    const fb_data *with = band_up ? old_pic : new_pic;
    const fb_data *without = band_up ? new_pic : old_pic;
    const int moving = rows - band_foot;

    lcd_own_updates(true);
    /* as transition_run()'s first frame */
    lcd_update_wait();
    if (top > 0)
        lcd_update_rect(0, 0, LCD_WIDTH, top);
    cpu_boost(true);
    const long start = current_tick;
    long now = start;
    int t;
    do
    {
        while (current_tick == now)
            yield();
        lcd_update_wait();
        now = current_tick;
        t = MIN(now - start, SLIDE_TICKS);
        if (!button_queue_empty())
            t = SLIDE_TICKS;
        /* as a menu's slide: an ease out of the third power */
        const int left = SLIDE_TICKS - t;
        const int gone = band_h - band_h * left * left * left
                                  / (SLIDE_TICKS * SLIDE_TICKS * SLIDE_TICKS);
        /* the band's rows above the top, and the list's rows spread */
        const int above = band_up ? gone : band_h - gone;
        const int spread = band_spread * above / band_h;
        /* the list's from its top on, as y goes past the band's foot */
        struct band_rows list_rows;
        band_rows_start(&list_rows, spread);
        for (int y = 0; y < rows; y++)
        {
            const int v = y + above;
            const fb_data *src = t >= SLIDE_TICKS || y >= moving ?
                                 new_pic + y * LCD_WIDTH
                                 : v < band_h ? with + v * LCD_WIDTH
                                 : without + band_rows_next(&list_rows)
                                             * LCD_WIDTH;
            memcpy(row(top + y), src, LCD_WIDTH * sizeof(fb_data));
        }
        lcd_update_rect(0, top, LCD_WIDTH, rows);
    } while (t < SLIDE_TICKS);
    cpu_boost(false);
    if (lcd_own_updates(false))
        lcd_update();
    lcd_set_viewport(vp);
}

/* A frame over another, both all of the screen: the over's last rows shown
   from the top, as far down as its foot has come, the under's rows after
   them */
static void shade_draw(const fb_data *over, const fb_data *under, int shown)
{
    for (int y = 0; y < LCD_HEIGHT; y++)
        memcpy(row(y), y < shown ? over + (LCD_HEIGHT - shown + y) * LCD_WIDTH
                                 : under + y * LCD_WIDTH,
               LCD_WIDTH * sizeof(fb_data));
}

/* The Control Center's slide: its frame, over, comes down from the top
   over the screen under it, or goes back up off it; at a menu slide's pace
   and ease, a frame a tick, all of the screen each. Not ended by a key: the
   chord's buttons come up as it opens, and Menu held, which closes it, as
   it goes */
static void shade_run(const fb_data *over, const fb_data *under, bool down)
{
    struct viewport *vp = lcd_set_viewport(NULL);
    lcd_own_updates(true);
    lcd_update_wait();
    cpu_boost(true);
    const long start = current_tick;
    long now = start;
    int t;
    do
    {
        while (current_tick == now)
            yield();
        lcd_update_wait();
        now = current_tick;
        t = MIN(now - start, SLIDE_TICKS);
        const int left = SLIDE_TICKS - t;
        const int come = LCD_HEIGHT - LCD_HEIGHT * left * left * left
                                      / (SLIDE_TICKS * SLIDE_TICKS * SLIDE_TICKS);
        shade_draw(over, under, down ? come : LCD_HEIGHT - come);
        lcd_update_rect(0, 0, LCD_WIDTH, LCD_HEIGHT);
    } while (t < SLIDE_TICKS);
    cpu_boost(false);
    /* what other threads drew meanwhile shows now */
    if (lcd_own_updates(false))
        lcd_update();
    lcd_set_viewport(vp);
}

void transition_run(void)
{
    if (!pending)
        return;
    pending = false;
    /* the time was up and the screen shown */
    if (!lcd_release_updates())
    {
        shade = false;
        lcd_update();
        return;
    }
    sliding = true;
    if (shade)
    {
        /* the screen under the Control Center, drawn again, from under its
           frame going up */
        struct viewport *vp = lcd_set_viewport(NULL);
        memcpy(new_pic, row(0), LCD_WIDTH * LCD_HEIGHT * sizeof(fb_data));
        lcd_set_viewport(vp);
        shade_run(old_pic, new_pic, false);
        shade = false;
        sliding = false;
        return;
    }
    if (view_kind)
    {
        view_run();
        view_kind = 0;
        sliding = false;
        return;
    }
    if (band_h)
    {
        band_run();
        band_h = 0;
        sliding = false;
        return;
    }

    /* a list that gets wider or narrower, as Music's menu beside the panel and
       Artists, slides with all of the screen under the title, the panel too:
       it came at once, as on a stock iPod, which felt abrupt */
    int width = slide_width();
    struct viewport *vp = lcd_set_viewport(NULL);
    /* the doors forward from a list beside the pane to a screen of the whole
       width, Now Playing too, in a theme with them: all of the new screen at
       rest between them, its title too */
    const int doors = doors_edge();
    if (doors && old_pane && pending_dir == TRANSITION_FORWARD
        && old_width < LCD_WIDTH && width == LCD_WIDTH)
    {
        memcpy(new_pic + rows * LCD_WIDTH, row(0), top * LCD_WIDTH * sizeof(fb_data));
        for (int y = 0; y < rows; y++)
            memcpy(new_pic + y * LCD_WIDTH, row(top + y), LCD_WIDTH * sizeof(fb_data));
        doors_run(doors);
        lcd_set_viewport(vp);
        sliding = false;
        return;
    }
    const bool new_wps = get_current_activity() == ACTIVITY_WPS;
    const bool still = old_wps != new_wps;
    moving.on = false;
    /* split at the panel's edge forward to the wider list and back to the
       narrower one; the other way round the bar moves, as in the other
       themes. Back so in a theme with the doors too, and from a plugin
       opened with them in any theme */
    const bool split = !still && width != old_width
                       && (ui_theme_split_slide() || close_split
                           || (doors && pending_dir == TRANSITION_BACK))
                       && (pending_dir == TRANSITION_FORWARD) == (width > old_width);
    /* at the pane's edge, where the doors open (doors_edge(),
       transition_keep()), as a list beside it may end short of it, Neo's
       2 px before; at the narrower list's end in a theme without one
       (UI_METRIC_PANE_LEFT 0, the pane where that list ends) */
    const int pane = ui_metric(UI_METRIC_PANE_LEFT);
    const int edge = pane > 0 && pane < LCD_WIDTH ? pane : MIN(width, old_width);
    if (!still && !split)
        bar_plan(width);
    /* a list that gets wider or narrower in a theme whose bar can't be read,
       one without a backdrop: all of both screens slide, their titles too.
       The new title and its panel's top, which is in the title's rows, came
       at once over the old screen, the panel below still on its way */
    const bool whole = !still && !split && !moving.on && width != old_width
                       && top > 0;
    if (still || whole || split)
        memcpy(new_pic + rows * LCD_WIDTH, row(0), top * LCD_WIDTH * sizeof(fb_data));
    if (width != old_width || still)
        width = LCD_WIDTH;

    for (int y = 0; y < rows; y++)
        memcpy(new_pic + y * LCD_WIDTH, row(top + y), LCD_WIDTH * sizeof(fb_data));
    /* the new title and panel at once, the rest sliding; or the bar as long as
       the old one; or with Now Playing, all of both as they were */
    lcd_own_updates(true);
    /* and before each frame: where an update returns while its DMA goes on,
       the next waited for it after the frame was drawn, and a scrolling
       line's step drawn meanwhile went out in the frame */
    lcd_update_wait();
    if (moving.on)
        bar_draw(moving.from, bar_shift(0, width));
    if (top > 0 && !still && !whole && !split)
        lcd_update_rect(0, 0, LCD_WIDTH, top);
    if (width < LCD_WIDTH)
        lcd_update_rect(width, top, LCD_WIDTH - width, rows);

    /* a frame of the whole width is 12 ms boosted (16 on the iPod Photo,
       paced to its panel), more than the tick it has: unboosted, every other
       position was dropped */
    cpu_boost(true);
    const long start = current_tick;
    long now = start;
    int t;
    do
    {
        while (current_tick == now)
            yield();
        lcd_update_wait();
        now = current_tick;
        t = MIN(now - start, SLIDE_TICKS);
        /* fast, then settling: an ease out of the third power */
        int left = SLIDE_TICKS - t;
        int off = width - width * left * left * left
                          / (SLIDE_TICKS * SLIDE_TICKS * SLIDE_TICKS);
        int keep = width - off;
        if (split)
        {
            split_draw(edge, off);
            lcd_update_rect(0, 0, LCD_WIDTH, LCD_HEIGHT);
            continue;
        }
        if (still || whole)
        {
            /* the screen that isn't Now Playing as it would slide, Now
               Playing where it is; or both sliding */
            for (int y = 0; y < LCD_HEIGHT; y++)
            {
                fb_data *dst = row(y);
                const fb_data *o = pic_row(old_pic, y);
                const fb_data *n = pic_row(new_pic, y);
                if (pending_dir == TRANSITION_FORWARD)
                {
                    memcpy(dst, old_wps ? o : o + off, keep * sizeof(fb_data));
                    memcpy(dst + keep, new_wps ? n + keep : n, off * sizeof(fb_data));
                }
                else
                {
                    memcpy(dst, new_wps ? n : n + keep, off * sizeof(fb_data));
                    memcpy(dst + off, old_wps ? o + off : o, keep * sizeof(fb_data));
                }
            }
            lcd_update_rect(0, 0, LCD_WIDTH, LCD_HEIGHT);
            continue;
        }
        for (int y = 0; y < rows; y++)
        {
            fb_data *dst = row(top + y);
            const fb_data *o = old_pic + y * LCD_WIDTH;
            const fb_data *n = new_pic + y * LCD_WIDTH;
            if (pending_dir == TRANSITION_FORWARD)
            {
                memcpy(dst, o + off, keep * sizeof(fb_data));
                memcpy(dst + keep, n, off * sizeof(fb_data));
            }
            else
            {
                memcpy(dst, n + width - off, off * sizeof(fb_data));
                memcpy(dst + off, o, keep * sizeof(fb_data));
            }
        }
        if (moving.on)
        {
            /* as far as the slide has come; at its end the new title itself */
            if (t < SLIDE_TICKS)
                bar_draw(moving.from + (moving.to - moving.from) * off / width,
                         bar_shift(off, keep));
            else
                memcpy(row(0), new_bar.title, top * LCD_WIDTH * sizeof(fb_data));
            lcd_update_rect(0, 0, width, top + rows);
        }
        else
            lcd_update_rect(0, top, width, rows);
    } while (t < SLIDE_TICKS);
    cpu_boost(false);
    /* what other threads drew meanwhile, such as a splash over it, shows now */
    if (lcd_own_updates(false))
        lcd_update();
    lcd_set_viewport(vp);
    sliding = false;
}

#endif /* LCD_DEPTH == 16 && rows one after another && !BOOTLOADER */
