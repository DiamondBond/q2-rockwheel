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

/* About as a stock 5G has it (the 2.2.0 mockups' sheet 4, 4A): three cards
   under a band with a title, three dots at the foot telling which. Select
   goes to the next, from the last to the first; the wheel does nothing, as
   Apple's guides say only "press the Center button to cycle through the
   screens"; Menu leaves.
   1. The iPod's name; its capacity bar, the used space by kind (Audio,
      Photos, Other) and the free, with a legend of their sizes; Songs and
      Photos.
   2. Music: Songs, Albums, Artists, Photos, Battery, On Battery, Last Sync.
   3. iPod: Version, Rockbox, Serial, Model, Capacity, Format.
   Everything is read as the screen opens, as the list before it did, but
   Battery and On Battery, read at each draw of the second card, which
   follows them while it shows; the sizes by kind were counted at Updating
   Library (disk_use.c), not now. Nothing is allocated, so it opens while
   music plays.
   Or, in Classic (5G) (UI_METRIC_ABOUT_LIST), a list as a stock 5G's:
   the name in the middle of the first row, then a figure a row, stock's
   first (Songs, Photos, Capacity, Free, Version, Serial, Model, Format),
   then the others; no capacity bar and no cards, the wheel scrolling the
   rows a row a step, Select doing nothing and Next and Previous the
   music's, as in a list. Its battery rows follow the battery as the second
   card's.
   Or, in Classic (7G), stock 2.0.5's cards (draw_7g()), in the whole
   screen without the skin, in stock's one look with Dark Theme too: its
   dark title bar with the iPod's name, its ground, and on every card the
   band with the used space, the theme's logo and the free; 1. the capacity
   bar and the legend of its kinds, names alone; 2. Songs, Albums, Artists
   beside Photos, Battery, On Battery, Last Sync across under them;
   3. Serial, Model, Version, then Rockbox, Capacity, Format. The same facts
   as the cards above but for the kinds' sizes, which stock's legend has
   not. */

#include "config.h"
#include <stdio.h>
#include <string.h>
#include "string-extra.h"
#include <time.h>
#include "system.h"
#include "kernel.h"
#include "lcd.h"
#include "font.h"
#include "action.h"
#include "radio.h"
#include "audio.h"
#include "settings.h"
#include "lang.h"
#include "language.h"
#include "misc.h"
#include "menu.h"
#include "power.h"
#include "powermgmt.h"
#include "version.h"
#include "mv.h"
#include "screen_access.h"
#include "viewport.h"
#include "statusbar-skinned.h"
#include "line.h"
#include "list.h"
#include "ui_theme.h"
#include "wps.h"
#include "usb.h"
#ifdef HAVE_TAGCACHE
#include "tagcache.h"
#include "itunesdb.h"
#endif
#include "photos_panel.h"
#include "disk_use.h"
#include "about_screen.h"
#if defined(UI_CLASSIC_7G) && defined(USB_IPOD_IDENTITY) \
    && defined(UI_CLASSIC_5G_POWER)
#include "classic5g_power.h"
#include "skin_engine/skin_engine.h"
/* Classic (7G)'s cards as stock 2.0.5's (draw_7g()) */
#define ABOUT_7G
#endif

/* The Rockbox this is built on, from git describe of its upstream */
#define ABOUT_ROCKBOX   "4.0+ f3ffe789ef"

/* the mockup's places on the Video; the iPod photo's in its proportions,
   the legend in one column of four, as two of its 104 px were too narrow
   for "38.2 GB", its lines 16 px apart: the height of Unifont, which draws
   the alphabets the theme's Inter lacks, as Hindi's, whose lines touched
   at 14 */
#ifdef UI_220X176
#define BAND_H          24
#define BAR_X           10
#define BAR_DY          5   /* the bar under the band */
#define BAR_H           16
#define LEGEND_DY       4   /* the legend under the bar */
#define LEGEND_PITCH    16
#define LEGEND_COLUMNS  1
#define SWATCH          10
#define SWATCH_R        2
#define SWATCH_GAP      5   /* from a swatch to its name */
#define ROWS_DY         2   /* the first card's rows under the legend */
#define LIST_DY         2   /* the other cards' rows under the band */
#define DOT             5
#define DOT_PITCH       10
#define DOTS_UP         8   /* the dots' top from the screen's foot */
#else
#define BAND_H          39
#define BAR_X           16
#define BAR_DY          12
#define BAR_H           22
#define LEGEND_DY       10
#define LEGEND_PITCH    22
#define LEGEND_COLUMNS  2
#define SWATCH          12
#define SWATCH_R        3
#define SWATCH_GAP      6
#define ROWS_DY         8
#define LIST_DY         4
#define DOT             6
#define DOT_PITCH       12
#define DOTS_UP         14
#endif
#define COLUMN_GAP      12  /* between the legend's columns */
#define ROWS_FOOT_GAP   3   /* the least between the last row and the dots */
#define CARDS           3
#define MAX_ROWS        17  /* a card's, or the list's all */
#define GLOSS_PCT       35  /* Classic's bar: white over its top part */
/* a kind's colour as near as this to the theme's accent in hue, in
   degrees, the kind takes another */
#define HUE_NEAR        40

static struct viewport vp;
static bool rtl;

/* what the cards show, read as the screen opens */
static struct {
    char name[64];
    int songs, albums, artists, photos;
    sector_t size_kib, free_kib;
    bool kinds;               /* audio and photos counted */
    uint64_t audio, photo_bytes;
    bool synced;
    struct tm sync;
    char serial[20], model[20];
} about;

/** colours **/

static unsigned rgb(int r, int g, int b)
{
    return LCD_RGBPACK(r, g, b);
}

/* a moved pct percent of the way to b */
static unsigned mix(unsigned a, unsigned b, int pct)
{
    const int r = RGB_UNPACK_RED(a), g = RGB_UNPACK_GREEN(a),
              bl = RGB_UNPACK_BLUE(a);
    return LCD_RGBPACK(r + ((int)RGB_UNPACK_RED(b) - r) * pct / 100,
                       g + ((int)RGB_UNPACK_GREEN(b) - g) * pct / 100,
                       bl + ((int)RGB_UNPACK_BLUE(b) - bl) * pct / 100);
}

/* the hue of a colour in degrees, -1 for a grey */
static int hue_of(unsigned c)
{
    const int r = RGB_UNPACK_RED(c), g = RGB_UNPACK_GREEN(c),
              b = RGB_UNPACK_BLUE(c);
    const int hi = MAX(r, MAX(g, b)), d = hi - MIN(r, MIN(g, b));
    if (d < 24 || d * 4 < hi)
        return -1;
    const int h = hi == r ? 60 * (g - b) / d
                : hi == g ? 120 + 60 * (b - r) / d
                          : 240 + 60 * (r - g) / d;
    return (h + 360) % 360;
}

static bool hues_near(unsigned a, unsigned b)
{
    const int ha = hue_of(a), hb = hue_of(b);
    if (ha < 0 || hb < 0)
        return false;
    const int d = ha > hb ? ha - hb : hb - ha;
    return MIN(d, 360 - d) < HUE_NEAR;
}

static bool classic(void)
{
    return ui_theme_classic_family();
}

/* the look shown is dark */
static bool dark(void)
{
    return ui_theme_dark();
}

/* The theme's colour for what is chosen, as the EQ's editor takes it: its
   selection's, the darker end of Classic's gradient (the user's Classic
   Colour, or its blue), the tone's in Neo, Modern's red; Dieter's signal
   colour, which its selected row's name has */
static unsigned accent(void)
{
    return ui_metric(UI_METRIC_SELECTION_SIGNAL) ? ui_colour(UI_COLOUR_SIGNAL)
                                                 : ui_colour(UI_COLOUR_SELECTOR_END);
}

/* a kind's colours, from its top row to its foot: Classic's a glossy
   gradient, the others' flat */
struct kind {
    int lang;
    uint64_t bytes;
    unsigned top, foot;
};

enum { KIND_AUDIO, KIND_PHOTOS, KIND_OTHER, KIND_FREE, KINDS };

/* Audio in the accent, Photos in the battery's green, Other amber, Free the
   progress bar's grey, the mockup's (the owner's 4A). A green or amber as
   near as HUE_NEAR to the accent, as a green Classic Colour or Dieter's
   orange signal, gives way: Photos to Classic's blue, Other to a grey */
static void kind_colours(struct kind *k)
{
    const unsigned accent_now = accent();
    const unsigned ground = ui_colour(UI_COLOUR_GROUND);
    const unsigned value = ui_colour(UI_COLOUR_VALUE);
    if (classic())
    {
        k[KIND_AUDIO].top = mix(ui_colour(UI_COLOUR_SELECTOR_START), LCD_WHITE, 35);
        k[KIND_AUDIO].foot = accent_now;
        k[KIND_PHOTOS].top = rgb(0xa8, 0xec, 0x6a);
        k[KIND_PHOTOS].foot = rgb(0x3e, 0xa4, 0x14);
        k[KIND_OTHER].top = rgb(0xff, 0xcf, 0x6a);
        k[KIND_OTHER].foot = rgb(0xe0, 0x8a, 0x12);
        k[KIND_FREE].top = dark() ? rgb(0x3a, 0x3d, 0x44) : rgb(0xf4, 0xf6, 0xf8);
        k[KIND_FREE].foot = dark() ? rgb(0x26, 0x28, 0x2d) : rgb(0xd3, 0xd9, 0xdf);
    }
    else
    {
        k[KIND_AUDIO].top = k[KIND_AUDIO].foot = accent_now;
        k[KIND_PHOTOS].top = k[KIND_PHOTOS].foot = rgb(0x73, 0xc8, 0x3f);
        k[KIND_OTHER].top = k[KIND_OTHER].foot = rgb(0xef, 0xac, 0x3e);
        k[KIND_FREE].top = k[KIND_FREE].foot = mix(ground, value, 25);
    }
    if (hues_near(accent_now, mix(k[KIND_PHOTOS].top, k[KIND_PHOTOS].foot, 50)))
    {
        k[KIND_PHOTOS].top = classic() ? rgb(0x8f, 0xc0, 0xff) : rgb(0x4a, 0x8e, 0xf0);
        k[KIND_PHOTOS].foot = classic() ? rgb(0x2f, 0x74, 0xda) : rgb(0x4a, 0x8e, 0xf0);
    }
    if (hues_near(accent_now, mix(k[KIND_OTHER].top, k[KIND_OTHER].foot, 50)))
    {
        k[KIND_OTHER].top = classic() ? mix(ground, value, 30) : mix(ground, value, 55);
        k[KIND_OTHER].foot = classic() ? mix(ground, value, 75) : k[KIND_OTHER].top;
    }
}

/* Classic's edge round the bar and the swatches; none in the others */
static unsigned rim_colour(void)
{
    return dark() ? rgb(0x5a, 0x5e, 0x66) : rgb(0x8a, 0x93, 0x9c);
}

/** pixels, in the screen's coordinates **/

static unsigned get_px(int x, int y)
{
    return FB_UNPACK_SCALAR_LCD(*FBADDR(x, y));
}

static void put_px(int x, int y, unsigned c)
{
    *FBADDR(x, y) = FB_SCALARPACK(c);
}

/* under moved a sixteenths of the way to over */
static unsigned blend(unsigned under, unsigned over, int a)
{
    if (a >= 16)
        return over;
    if (a <= 0)
        return under;
    return mix(under, over, a * 100 / 16);
}

/* How much of the pixel at px, py, from a rectangle's top left, is inside
   it: w by h, its corners rounded to r8 eighths of a pixel; in sixteenths,
   by 4x4 points of the pixel */
static int cover(int px, int py, int w, int h, int r8)
{
    if (px < 0 || py < 0 || px >= w || py >= h)
        return 0;
    const int w8 = 8 * w, h8 = 8 * h;
    r8 = MIN(r8, 4 * MIN(w, h)); /* half the shorter side at most */
    /* its straight parts, between the corners */
    if ((8 * px >= r8 && 8 * (px + 1) <= w8 - r8)
        || (8 * py >= r8 && 8 * (py + 1) <= h8 - r8))
        return 16;
    int n = 0;
    for (int k = 0; k < 16; k++)
    {
        const int sx = 8 * px + 2 * (k & 3) + 1;
        const int sy = 8 * py + 2 * (k >> 2) + 1;
        const int dx = sx - MAX(r8, MIN(sx, w8 - r8));
        const int dy = sy - MAX(r8, MIN(sy, h8 - r8));
        n += dx * dx + dy * dy <= r8 * r8;
    }
    return n;
}

/* the colour of a shape's pixel, by its column and row in it */
typedef unsigned (*shape_fill)(int px, int py, const void *data);

/* A rounded shape at x, y over what the screen shows: filled, its edges
   blended in; with rim, a line of a pixel round it in that colour; with
   gloss, white over its top part, as Classic's bar */
static void draw_shape(int x, int y, int w, int h, int r8, shape_fill fill,
                       const void *data, bool rim, bool gloss)
{
    const unsigned rim_c = rim_colour();
    const int gloss_h = h * 42 / 100 - 2;
    for (int py = 0; py < h; py++)
    {
        for (int px = 0; px < w; px++)
        {
            const int a = cover(px, py, w, h, r8);
            if (!a || x + px < 0 || y + py < 0 || x + px >= LCD_WIDTH
                || y + py >= LCD_HEIGHT)
                continue;
            unsigned c = blend(get_px(x + px, y + py), fill(px, py, data), a);
            if (rim)
                c = blend(c, rim_c, a - cover(px - 1, py - 1, w - 2, h - 2,
                                              MAX(r8 - 8, 0)));
            if (gloss && py < gloss_h + 2)
                c = blend(c, LCD_WHITE,
                          cover(px - 2, py - 2, w - 4, gloss_h, 2 * h)
                          * GLOSS_PCT / 100);
            put_px(x + px, y + py, c);
        }
    }
}

/* a kind's gradient, for a swatch */
static unsigned swatch_fill(int px, int py, const void *data)
{
    (void)px;
    const struct kind *k = data;
    return mix(k->top, k->foot, py * 100 / (SWATCH - 1));
}

/* the bar's kinds by column, where each ends, and each one's colour by
   row, made once rather than at every pixel */
struct bar {
    int n;
    int end[KINDS];
    int w;
    unsigned colour[KINDS][BAR_H];
};

static unsigned bar_fill(int px, int py, const void *data)
{
    const struct bar *b = data;
    const int column = rtl ? b->w - 1 - px : px; /* from the right in RTL */
    int i = 0;
    while (i < b->n - 1 && column >= b->end[i])
        i++;
    return b->colour[i][py];
}

static unsigned dot_colour;
static unsigned dot_fill(int px, int py, const void *data)
{
    (void)px; (void)py; (void)data;
    return dot_colour;
}

/** text **/

static int font_of(enum ui_font role)
{
    const int font = font_find(ui_font_file(role));
    return font >= 0 ? font : screens[SCREEN_MAIN].getuifont();
}

static int text_width(int font, const char *s)
{
    int w, h;
    font_getstringsize((const unsigned char *)s, &w, &h, font);
    return w;
}

/* a place x from the viewport's start, of something w wide, as the screen
   has it: mirrored in a language written from the right */
static int place(int x, int w)
{
    return vp.x + (rtl ? vp.width - x - w : x);
}

/* the text's cell from x (from the viewport's start), y (the screen's) */
static void text(int font, int x, int y, const char *s, unsigned colour)
{
    struct screen *display = &screens[SCREEN_MAIN];
    vp.font = font;
    display->set_drawmode(DRMODE_FG);
    display->set_foreground(colour);
    display->putsxy(place(x, text_width(font, s)) - vp.x, y - vp.y, s);
    display->set_drawmode(DRMODE_SOLID);
}

/* "38.2 GB": in units of 1000, as the Mac shows the same disk; tenths
   under 100 GB, MB under 1 GB */
static void size_text(char *buf, size_t size, uint64_t bytes)
{
    const uint64_t tenths = (bytes + 50000000) / 100000000;
    if (bytes >= 1000000000 && tenths >= 1000)
        snprintf(buf, size, str(LANG_ABOUT_GB), (int)((tenths + 5) / 10));
    else if (bytes >= 1000000000 || (bytes + 500000) / 1000000 >= 1000)
        snprintf(buf, size, str(LANG_ABOUT_GB_TENTHS), (int)(tenths / 10),
                 (int)(tenths % 10));
    else
        snprintf(buf, size, str(LANG_ABOUT_MB), (int)((bytes + 500000) / 1000000));
}

/* the disk's size as the list had it: whole GB, cut, MB under 1 GB */
static void capacity_text(char *buf, size_t size, uint64_t bytes)
{
    if (bytes >= 1000000000)
        snprintf(buf, size, str(LANG_ABOUT_GB), (int)(bytes / 1000000000));
    else
        snprintf(buf, size, str(LANG_ABOUT_MB), (int)(bytes / 1000000));
}

/** the cards **/

struct row {
    const char *name;
    char value[40];
};

static int add_row(struct row *rows, int n, const char *name, const char *value)
{
    if (n >= MAX_ROWS)
        return n;
    rows[n].name = name;
    strlcpy(rows[n].value, value, sizeof(rows[n].value));
    return n + 1;
}

static int add_number(struct row *rows, int n, int lang, int number)
{
    char value[16];
    if (number < 0)
        return n; /* not known, as the list left it out */
    snprintf(value, sizeof(value), "%d", number);
    return add_row(rows, n, str(lang), value);
}

/* rows of a name and its value, all n from top: in the list's font and
   row height, closer where they wouldn't all fit above bottom */
static void draw_rows(const struct row *rows, int n, int top, int bottom)
{
    if (n <= 0)
        return;
    const int name_font = font_of(UI_FONT_LIST);
    const int value_font = font_of(UI_FONT_MENU_VALUE);
    const struct font *nf = font_get(name_font), *vf = font_get(value_font);
    const int name_h = nf->height;
    const int row_h = ui_metric(UI_METRIC_ROW_HEIGHT) > 0
                      ? ui_metric(UI_METRIC_ROW_HEIGHT) : name_h;
    const int pitch = MIN(row_h, (bottom - top) / n);
    const int inset = ui_metric(UI_METRIC_TEXT_INSET);
    const int margin = UI_END_MARGIN(&vp, ui_metric(UI_METRIC_VALUE_MARGIN));
    const int gap = ui_metric(UI_METRIC_VALUE_GAP);
    const unsigned text_c = ui_colour(UI_COLOUR_TEXT);
    const unsigned value_c = ui_colour(UI_COLOUR_VALUE);
    for (int i = 0; i < n; i++)
    {
        const int y = top + i * pitch + (pitch - name_h) / 2
                      + ui_metric(UI_METRIC_ROW_TEXT_DY);
        /* the value whole, the name cut short before it */
        const int value_w = text_width(value_font, rows[i].value);
        const int value_x = vp.width - margin - value_w;
        char fitted[MAX_PATH];
        const char *name = line_fit(rows[i].name, name_font,
                                    value_x - gap - inset, fitted,
                                    sizeof(fitted));
        if (name)
            text(name_font, inset, y, name, text_c);
        text(value_font, value_x, y + nf->ascent - vf->ascent,
             rows[i].value, value_c);
    }
}

/* the band at the top with the card's title in its middle: Classic's a
   gradient as its status line's with a hairline at its foot, the others'
   their groups' bar */
static int draw_band(const char *title)
{
    struct screen *display = &screens[SCREEN_MAIN];
    const int y0 = vp.y;
    display->set_drawmode(DRMODE_SOLID);
    if (classic())
    {
        const unsigned top = dark() ? rgb(0x2a, 0x2c, 0x31) : rgb(0xf7, 0xf9, 0xfb);
        const unsigned end = dark() ? rgb(0x1d, 0x1e, 0x22) : rgb(0xdf, 0xe4, 0xe9);
        for (int i = 0; i < BAND_H - 1; i++)
        {
            display->set_foreground(mix(top, end, i * 100 / (BAND_H - 2)));
            display->hline(0, vp.width - 1, i);
        }
        display->set_foreground(dark() ? rgb(0x3a, 0x3d, 0x44) : rgb(0xb9, 0xc0, 0xc7));
    }
    else
    {
        display->set_foreground(ui_colour(UI_COLOUR_GROUP_BAR));
        display->fillrect(0, 0, vp.width, BAND_H - 1);
        display->set_foreground(ui_colour(UI_COLOUR_GROUP_RULE));
    }
    display->hline(0, vp.width - 1, BAND_H - 1);

    const int font = font_of(UI_FONT_LIST);
    const int inset = ui_metric(UI_METRIC_TEXT_INSET);
    char fitted[MAX_PATH];
    const char *s = line_fit(title, font, vp.width - 2 * inset, fitted,
                             sizeof(fitted));
    if (s)
    {
        const int w = text_width(font, s);
        text(font, (vp.width - w) / 2, y0 + (BAND_H - (int)font_get(font)->height) / 2,
             s, ui_colour(UI_COLOUR_TEXT));
    }
    return y0 + BAND_H;
}

/* the first card's bar and legend under the band, and the foot of the
   legend */
static int draw_capacity(int y)
{
    struct kind k[KINDS];
    int n = 0;
    const uint64_t size = (uint64_t)about.size_kib * 1024;
    const uint64_t free_bytes = (uint64_t)about.free_kib * 1024;
    const uint64_t used = size > free_bytes ? size - free_bytes : 0;
    kind_colours(k);
    if (about.kinds)
    {
        k[KIND_AUDIO].lang = LANG_ABOUT_AUDIO;
        k[KIND_AUDIO].bytes = MIN(about.audio, used);
        k[KIND_PHOTOS].lang = LANG_ABOUT_PHOTOS;
        k[KIND_PHOTOS].bytes = MIN(about.photo_bytes, used - k[KIND_AUDIO].bytes);
        k[KIND_OTHER].lang = LANG_ABOUT_OTHER;
        k[KIND_OTHER].bytes = used - k[KIND_AUDIO].bytes - k[KIND_PHOTOS].bytes;
        k[KIND_FREE].lang = LANG_ABOUT_FREE;
        k[KIND_FREE].bytes = free_bytes;
        n = KINDS;
    }
    else
    {
        /* not counted yet, as after USB until Updating Library: the used
           space whole, in the accent */
        k[0].lang = LANG_ABOUT_USED;
        k[0].bytes = used;
        k[1] = k[KIND_FREE];
        k[1].lang = LANG_ABOUT_FREE;
        k[1].bytes = free_bytes;
        n = 2;
    }

    /* the bar, each kind as wide as its share, at least 2 columns where it
       has any, which the last, the free space, gives */
    struct bar b = { .n = n, .w = vp.width - 2 * BAR_X };
    for (int i = 0; i < n; i++)
        for (int row = 0; row < BAR_H; row++)
            b.colour[i][row] = mix(k[i].top, k[i].foot, row * 100 / (BAR_H - 1));
    int x = 0;
    for (int i = 0; i < n - 1; i++)
    {
        int w = size ? (int)((k[i].bytes * b.w + size / 2) / size) : 0;
        if (k[i].bytes && w < 2)
            w = 2;
        x = MIN(x + w, b.w);
        b.end[i] = x;
    }
    b.end[n - 1] = b.w;
    const int bar_y = y + BAR_DY;
    draw_shape(vp.x + BAR_X, bar_y, b.w, BAR_H, 4 * BAR_H, bar_fill, &b,
               classic(), classic());

    /* the legend: a swatch, the kind's name and its size, in columns */
    const int font = font_of(UI_FONT_LEAD);
    const struct font *pf = font_get(font);
    /* the two of the used space whole and the free in a column, Used's
       word longer than the kinds' in some languages */
    const int columns = n == KINDS ? LEGEND_COLUMNS : 1;
    const int column_w = (b.w + COLUMN_GAP) / columns;
    const int legend_y = bar_y + BAR_H + LEGEND_DY;
    const unsigned text_c = ui_colour(UI_COLOUR_TEXT);
    const unsigned value_c = ui_colour(UI_COLOUR_VALUE);
    for (int i = 0; i < n; i++)
    {
        const int cx = BAR_X + (i % columns) * column_w;
        const int ty = legend_y + (i / columns) * LEGEND_PITCH;
        const int right = cx + column_w - COLUMN_GAP; /* the sizes' end */
        /* the swatch's foot a row under the baseline, as the mockup's */
        draw_shape(place(cx, SWATCH), ty + pf->ascent + 2 - SWATCH, SWATCH,
                   SWATCH, 8 * SWATCH_R, swatch_fill, &k[i], classic(), false);
        char value[24], fitted[MAX_PATH];
        size_text(value, sizeof(value), k[i].bytes);
        const int value_w = text_width(font, value);
        const int name_x = cx + SWATCH + SWATCH_GAP;
        const char *name = line_fit(str(k[i].lang), font,
                                    right - value_w - SWATCH_GAP - name_x,
                                    fitted, sizeof(fitted));
        if (name)
            text(font, name_x, ty, name, text_c);
        text(font, right - value_w, ty, value, value_c);
    }
    return legend_y + (n + columns - 1) / columns * LEGEND_PITCH;
}

static int dots_top(void)
{
    return vp.y + vp.height - DOTS_UP;
}

static void draw_dots(int card)
{
    const int y = dots_top();
    const int x0 = (vp.width - (CARDS - 1) * DOT_PITCH - DOT) / 2;
    unsigned on, off;
    if (classic())
    {
        on = dark() ? rgb(0xe0, 0xe2, 0xe6) : rgb(0x4a, 0x50, 0x56);
        off = dark() ? rgb(0x4a, 0x4e, 0x56) : rgb(0xc3, 0xc9, 0xcf);
    }
    else
    {
        on = ui_colour(UI_COLOUR_VALUE);
        off = mix(ui_colour(UI_COLOUR_GROUND), on, 30);
    }
    for (int i = 0; i < CARDS; i++)
    {
        dot_colour = i == card ? on : off;
        draw_shape(place(x0 + i * DOT_PITCH, DOT), y, DOT, DOT, 4 * DOT,
                   dot_fill, NULL, false, false);
    }
}

static void draw(int card)
{
    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *last = display->set_viewport(&vp);
    display->clear_viewport();

    struct row rows[MAX_ROWS];
    int n = 0;
    char value[40];
    const int foot = dots_top() - ROWS_FOOT_GAP;
    switch (card)
    {
        case 0:
        {
            const int y = draw_capacity(draw_band(about.name));
            n = add_number(rows, n, LANG_SONGS, about.songs);
            n = add_number(rows, n, LANG_PHOTOS, about.photos);
            draw_rows(rows, n, y + ROWS_DY, foot);
            break;
        }
        case 1:
        {
            const int y = draw_band(str(LANG_MUSIC));
            n = add_number(rows, n, LANG_SONGS, about.songs);
            n = add_number(rows, n, LANG_ALBUMS, about.albums);
            n = add_number(rows, n, LANG_ARTISTS, about.artists);
            n = add_number(rows, n, LANG_PHOTOS, about.photos);
            if (battery_level() >= 0)
            {
                snprintf(value, sizeof(value), "%d %%", battery_level());
                n = add_row(rows, n, str(LANG_BATTERY_MENU), value);
            }
            if (!charger_inserted())
            {
                update_runtime();
                snprintf(value, sizeof(value), "%d:%02d",
                         global_status.runtime / 3600,
                         global_status.runtime / 60 % 60);
                n = add_row(rows, n, str(LANG_ABOUT_ON_BATTERY), value);
            }
            if (about.synced)
            {
                format_date_text(value, sizeof(value), DATE_DAY_MONTH_YEAR,
                                 about.sync.tm_year + 1900,
                                 about.sync.tm_mon + 1, about.sync.tm_mday);
                n = add_row(rows, n, str(LANG_ABOUT_LAST_SYNC), value);
            }
            draw_rows(rows, n, y + LIST_DY, foot);
            break;
        }
        default:
        {
#ifdef SHANLING_Q2
            const int y = draw_band(MODEL_NAME);
#else
            const int y = draw_band("iPod");
#endif
            n = add_row(rows, n, str(LANG_ABOUT_VERSION), rbversion);
            n = add_row(rows, n, "Rockbox", ABOUT_ROCKBOX);
            if (about.serial[0])
                n = add_row(rows, n, str(LANG_ABOUT_SERIAL), about.serial);
            if (about.model[0])
                n = add_row(rows, n, str(LANG_ABOUT_MODEL), about.model);
            capacity_text(value, sizeof(value),
                          (uint64_t)about.size_kib * 1024);
            n = add_row(rows, n, str(LANG_ABOUT_CAPACITY), value);
#ifndef SHANLING_Q2
            /* the iPod's disk is FAT32, which a stock iPod calls so */
            n = add_row(rows, n, str(LANG_ABOUT_FORMAT), "Windows");
#endif
            draw_rows(rows, n, y + LIST_DY, foot);
            break;
        }
    }
    draw_dots(card);
    display->set_viewport(&vp);
    display->update_viewport();
    display->set_viewport(last);
}

#ifdef ABOUT_7G
/** Classic (7G)'s cards **/

/* stock 2.0.5's places (settings/about-1..3 of its screens): the used and
   free space's capitals' foot, each in the middle of the band beside the
   logo, as wide as A7_SPACE_ROOM at most */
#define A7_SPACE_FOOT   83
#define A7_USED_MID     67
#define A7_FREE_MID     253
#define A7_SPACE_ROOM   118
/* the capacity bar, a capsule; its rows light to A7_GLOSS_ROWS, a step
   darker under them */
#define A7_BAR_X        14
#define A7_BAR_Y        139
#define A7_BAR_W        292
#define A7_BAR_H        18
#define A7_GLOSS_ROWS   9
/* the legend: a swatch at the start of each third from A7_SWATCH_X, its
   name A7_SWATCH_GAP after it, the capitals' foot on A7_LEGEND_FOOT */
#define A7_SWATCH_X     14
#define A7_SWATCH_Y     176
#define A7_SWATCH       12
#define A7_SWATCH_GAP   5
#define A7_LEGEND_FOOT  186
/* the rows: the last's capitals' foot on A7_ROWS_FOOT, A7_ROW_PITCH apart,
   closer where they wouldn't fit with the first's on A7_ROWS_TOP; the
   second card's two columns, names from _NAME, values ending at _END; the
   third's names from A7_NAME_X, values from A7_VALUE_X */
#define A7_ROWS_FOOT    199
#define A7_ROW_PITCH    18
#define A7_ROWS_TOP     114
#define A7_LEFT_NAME    20
#define A7_LEFT_END     153
#define A7_RIGHT_NAME   175
#define A7_RIGHT_END    306
#define A7_NAME_X       19
#define A7_VALUE_X      193
#define A7_VALUE_GAP    8
/* the dots */
#define A7_DOT          6
#define A7_DOT_PITCH    13
#define A7_DOT_Y        220

static bool about_7g(void)
{
    return global_settings.ui_theme == UI_THEME_CLASSIC;
}

/* Inter Bold 17, as near as Inter is to stock's names and figures (their
   capitals 9 rows high): the theme's title bar's, which its skin loads */
static int font_7g(void)
{
    return font_of(UI_FONT_HEADER_ARTIST);
}

/* A kind's colours as stock's: its swatch's outline, its inside's light
   rows from top to foot and the darker under them. Audio's, Photos' and
   Other's are stock's swatches'; Used, for the kinds not counted yet,
   Audio's */
struct kind_7g {
    int lang;
    uint64_t bytes;
    unsigned outline, light[2], dark[2];
};

static const unsigned char kinds_7g[3][5][3] = {
    { { 41, 77, 115 }, { 148, 190, 231 }, { 140, 178, 222 },
      { 99, 162, 222 }, { 90, 142, 206 } },
    { { 99, 73, 8 }, { 239, 199, 107 }, { 231, 186, 90 },
      { 231, 170, 49 }, { 206, 158, 41 } },
    { { 115, 56, 16 }, { 239, 166, 123 }, { 231, 156, 115 },
      { 222, 121, 66 }, { 198, 109, 57 } },
};

static unsigned rgb_of(const unsigned char *c)
{
    return rgb(c[0], c[1], c[2]);
}

static void kind_7g(struct kind_7g *k, int which, int lang, uint64_t bytes)
{
    const unsigned char (*c)[3] = kinds_7g[which];
    k->lang = lang;
    k->bytes = bytes;
    k->outline = rgb_of(c[0]);
    k->light[0] = rgb_of(c[1]);
    k->light[1] = rgb_of(c[2]);
    k->dark[0] = rgb_of(c[3]);
    k->dark[1] = rgb_of(c[4]);
}

/* a kind's colour on a row of rows, light above half and darker under: in
   the bar the light's top 15% whiter and the dark's foot 8% darker than the
   swatch's, as Audio's are in stock's */
static unsigned kind_row(const struct kind_7g *k, int row, int rows, bool bar)
{
    const int half = rows / 2;
    if (row < half)
    {
        const unsigned top = bar ? mix(k->light[0], LCD_WHITE, 15) : k->light[0];
        return mix(top, k->light[1], half > 1 ? row * 100 / (half - 1) : 0);
    }
    const unsigned foot = bar ? mix(k->dark[1], LCD_BLACK, 8) : k->dark[1];
    return mix(k->dark[0], foot, rows - half > 1 ? (row - half) * 100 / (rows - half - 1) : 0);
}

/* the free space's: a light grey going darker down, its last row darker */
static unsigned free_row(int row)
{
    if (row == A7_BAR_H - 1)
        return rgb(189, 190, 189);
    return mix(rgb(247, 243, 247), rgb(206, 207, 206), row * 100 / (A7_BAR_H - 2));
}

static unsigned colour_fill(int px, int py, const void *data)
{
    (void)px; (void)py;
    return *(const unsigned *)data;
}

/* text in the cards' font from x, its capitals' foot on foot, in white */
static void text_7g(int x, int foot, const char *s)
{
    const int font = font_7g();
    text(font, x, foot + 1 - (int)font_get(font)->ascent, s, LCD_WHITE);
}

/* s fitted to room, then drawn in the middle of mid */
static void text_7g_centred(int mid, int foot, const char *s, int room)
{
    char fitted[MAX_PATH];
    const int font = font_7g();
    const char *t = line_fit(s, font, room, fitted, sizeof(fitted));
    if (t)
        text_7g(mid - text_width(font, t) / 2, foot, t);
}

/* the used space and the free, in the band */
static void band_7g(void)
{
    char value[24], s[64];
    const uint64_t size = (uint64_t)about.size_kib * 1024;
    const uint64_t free_bytes = (uint64_t)about.free_kib * 1024;
    size_text(value, sizeof(value), size > free_bytes ? size - free_bytes : 0);
    snprintf(s, sizeof(s), "%s %s", value, str(LANG_ABOUT_USED));
    text_7g_centred(A7_USED_MID, A7_SPACE_FOOT, s, A7_SPACE_ROOM);
    size_text(value, sizeof(value), free_bytes);
    snprintf(s, sizeof(s), "%s %s", value, str(LANG_ABOUT_FREE));
    text_7g_centred(A7_FREE_MID, A7_SPACE_FOOT, s, A7_SPACE_ROOM);
}

/* the first card: the bar, each kind as wide as its share, at least 2
   columns where it has any, the free space the rest; the legend of the
   kinds under it, a third each */
static void capacity_7g(void)
{
    struct kind_7g k[3];
    int n;
    const uint64_t size = (uint64_t)about.size_kib * 1024;
    const uint64_t free_bytes = (uint64_t)about.free_kib * 1024;
    const uint64_t used = size > free_bytes ? size - free_bytes : 0;
    if (about.kinds)
    {
        const uint64_t audio = MIN(about.audio, used);
        const uint64_t photos = MIN(about.photo_bytes, used - audio);
        kind_7g(&k[0], 0, LANG_ABOUT_AUDIO, audio);
        kind_7g(&k[1], 1, LANG_ABOUT_PHOTOS, photos);
        kind_7g(&k[2], 2, LANG_ABOUT_OTHER, used - audio - photos);
        n = 3;
    }
    else
    {
        /* not counted yet, as after USB until Updating Library: the used
           space whole */
        kind_7g(&k[0], 0, LANG_ABOUT_USED, used);
        n = 1;
    }
    struct bar b = { .n = n + 1, .w = A7_BAR_W };
    for (int row = 0; row < A7_BAR_H; row++)
    {
        for (int i = 0; i < n; i++)
            b.colour[i][row] = kind_row(&k[i], row, 2 * A7_GLOSS_ROWS, true);
        b.colour[n][row] = free_row(row);
    }
    int x = 0;
    for (int i = 0; i < n; i++)
    {
        int w = size ? (int)((k[i].bytes * b.w + size / 2) / size) : 0;
        if (k[i].bytes && w < 2)
            w = 2;
        x = MIN(x + w, b.w);
        b.end[i] = x;
    }
    b.end[n] = b.w;
    draw_shape(A7_BAR_X, A7_BAR_Y, b.w, A7_BAR_H, 4 * A7_BAR_H, bar_fill, &b,
               false, false);

    struct screen *display = &screens[SCREEN_MAIN];
    const int third = (LCD_WIDTH - A7_SWATCH_X) / 3;
    const int font = font_7g();
    for (int i = 0; i < n; i++)
    {
        const int sx = A7_SWATCH_X + i * third;
        const int px = place(sx, A7_SWATCH);
        display->set_drawmode(DRMODE_SOLID);
        display->set_foreground(k[i].outline);
        display->drawrect(px, A7_SWATCH_Y, A7_SWATCH, A7_SWATCH);
        for (int r = 0; r < A7_SWATCH - 2; r++)
        {
            display->set_foreground(kind_row(&k[i], r, A7_SWATCH - 2, false));
            display->hline(px + 1, px + A7_SWATCH - 2, A7_SWATCH_Y + 1 + r);
        }
        const int name_x = sx + A7_SWATCH + A7_SWATCH_GAP;
        char fitted[MAX_PATH];
        const char *name = line_fit(str(k[i].lang), font,
                                    A7_SWATCH_X + (i + 1) * third - A7_SWATCH_GAP - name_x,
                                    fitted, sizeof(fitted));
        if (name)
            text_7g(name_x, A7_LEGEND_FOOT, name);
    }
}

/* a row's name from x, cut short before its value, which ends at end, or
   starts at value_x if it fits so */
static void row_7g(int x, int foot, const struct row *r, int value_x, int end)
{
    const int font = font_7g();
    const int value_w = text_width(font, r->value);
    const int vx = value_x >= 0 && value_x + value_w <= end ? value_x : end - value_w;
    char fitted[MAX_PATH];
    const char *name = line_fit(r->name, font, vx - A7_VALUE_GAP - x, fitted,
                                sizeof(fitted));
    if (name)
        text_7g(x, foot, name);
    text_7g(vx, foot, r->value);
}

/* the capitals' foot of the first of n rows, and their pitch */
static int rows_7g(int n, int *pitch)
{
    *pitch = n > 1 ? MIN(A7_ROW_PITCH, (A7_ROWS_FOOT - A7_ROWS_TOP) / (n - 1))
                   : A7_ROW_PITCH;
    return A7_ROWS_FOOT - (n - 1) * *pitch;
}

/* the second card: two columns as stock's, the left's rows then the
   right's at the same places from the top; Last Sync across both under
   them, its date too wide for a column */
static void counts_7g(void)
{
    struct row left[3], right[3], wide[1];
    int nl = 0, nr = 0, nw = 0;
    char value[40];
    nl = add_number(left, nl, LANG_SONGS, about.songs);
    nl = add_number(left, nl, LANG_ALBUMS, about.albums);
    nl = add_number(left, nl, LANG_ARTISTS, about.artists);
    nr = add_number(right, nr, LANG_PHOTOS, about.photos);
    if (battery_level() >= 0)
    {
        snprintf(value, sizeof(value), "%d %%", battery_level());
        nr = add_row(right, nr, str(LANG_BATTERY_MENU), value);
    }
    if (!charger_inserted())
    {
        update_runtime();
        snprintf(value, sizeof(value), "%d:%02d", global_status.runtime / 3600,
                 global_status.runtime / 60 % 60);
        nr = add_row(right, nr, str(LANG_ABOUT_ON_BATTERY), value);
    }
    if (about.synced)
    {
        format_date_text(value, sizeof(value), DATE_DAY_MONTH_YEAR,
                         about.sync.tm_year + 1900, about.sync.tm_mon + 1,
                         about.sync.tm_mday);
        nw = add_row(wide, nw, str(LANG_ABOUT_LAST_SYNC), value);
    }
    int pitch;
    const int first = rows_7g(MAX(nl, nr) + nw, &pitch);
    for (int i = 0; i < nl; i++)
        row_7g(A7_LEFT_NAME, first + i * pitch, &left[i], -1, A7_LEFT_END);
    for (int i = 0; i < nr; i++)
        row_7g(A7_RIGHT_NAME, first + i * pitch, &right[i], -1, A7_RIGHT_END);
    if (nw)
        row_7g(A7_LEFT_NAME, first + MAX(nl, nr) * pitch, &wide[0], -1,
               A7_RIGHT_END);
}

/* the third card: stock's three, then ours */
static void ipod_7g(void)
{
    struct row rows[6];
    int n = 0;
    char value[40];
    if (about.serial[0])
        n = add_row(rows, n, str(LANG_ABOUT_SERIAL), about.serial);
    if (about.model[0])
        n = add_row(rows, n, str(LANG_ABOUT_MODEL), about.model);
    n = add_row(rows, n, str(LANG_ABOUT_VERSION), rbversion);
    n = add_row(rows, n, "Rockbox", ABOUT_ROCKBOX);
    capacity_text(value, sizeof(value), (uint64_t)about.size_kib * 1024);
    n = add_row(rows, n, str(LANG_ABOUT_CAPACITY), value);
    /* the iPod's disk is FAT32, which a stock iPod calls so */
    n = add_row(rows, n, str(LANG_ABOUT_FORMAT), "Windows");
    /* the values' column from stock's place, or further left for one that
       would not fit there, as the version's long one */
    int value_x = A7_VALUE_X;
    for (int i = 0; i < n; i++)
        value_x = MIN(value_x, A7_RIGHT_END - text_width(font_7g(), rows[i].value));
    int pitch;
    const int first = rows_7g(n, &pitch);
    for (int i = 0; i < n; i++)
        row_7g(A7_NAME_X, first + i * pitch, &rows[i], MAX(value_x, 0), A7_RIGHT_END);
}

/* the dots, white the card's */
static void dots_7g(int card)
{
    const int x0 = (LCD_WIDTH - (CARDS - 1) * A7_DOT_PITCH - A7_DOT) / 2;
    for (int i = 0; i < CARDS; i++)
    {
        const unsigned c = i == card ? LCD_WHITE : rgb(33, 40, 41);
        draw_shape(place(x0 + i * A7_DOT_PITCH, A7_DOT), A7_DOT_Y, A7_DOT, A7_DOT,
                   4 * A7_DOT, colour_fill, &c, false, false);
    }
}

/* The card whole, or its title bar alone for a change of what the bar
   shows; the bar's state drawn returned */
static int draw_7g(int card, bool bar_only)
{
    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *last = display->set_viewport(&vp);
    const int state = classic5g_title_bar_state();
    classic7g_settings_bar(about.name, FONT_UI);
    if (!bar_only)
    {
        classic7g_settings_ground(0, 0, LCD_WIDTH, LCD_HEIGHT, CLASSIC7G_GROUND_ABOUT);
        const struct bitmap *logo = skin_image("aboutlogo");
        if (logo)
            display->bmp(logo, CLASSIC7G_ABOUT_LOGO_X - logo->width / 2,
                         CLASSIC7G_ABOUT_LOGO_Y - logo->height / 2);
        band_7g();
        if (card == 0)
            capacity_7g();
        else if (card == 1)
            counts_7g();
        else
            ipod_7g();
        dots_7g(card);
    }
    display->set_drawmode(DRMODE_SOLID);
    if (bar_only)
        display->update_rect(0, 0, LCD_WIDTH, CLASSIC7G_SETTINGS_TOP);
    else
        display->update();
    display->set_viewport(last);
    return state;
}
#endif

/** the list **/

/* the list's rows, the name's first with no value */
static int list_rows(struct row *rows)
{
    int n = 0;
    char value[40];
    const uint64_t size = (uint64_t)about.size_kib * 1024;
    const uint64_t free_bytes = (uint64_t)about.free_kib * 1024;
    const uint64_t used = size > free_bytes ? size - free_bytes : 0;
    n = add_row(rows, n, about.name, "");
    n = add_number(rows, n, LANG_SONGS, about.songs);
    n = add_number(rows, n, LANG_PHOTOS, about.photos);
    capacity_text(value, sizeof(value), size);
    n = add_row(rows, n, str(LANG_ABOUT_CAPACITY), value);
    size_text(value, sizeof(value), free_bytes);
    n = add_row(rows, n, str(LANG_ABOUT_FREE), value);
    n = add_row(rows, n, str(LANG_ABOUT_VERSION), rbversion);
    if (about.serial[0])
        n = add_row(rows, n, str(LANG_ABOUT_SERIAL), about.serial);
    if (about.model[0])
        n = add_row(rows, n, str(LANG_ABOUT_MODEL), about.model);
    /* the iPod's disk is FAT32, which a stock iPod calls so */
    n = add_row(rows, n, str(LANG_ABOUT_FORMAT), "Windows");
    n = add_number(rows, n, LANG_ARTISTS, about.artists);
    n = add_number(rows, n, LANG_ALBUMS, about.albums);
    if (about.kinds)
    {
        /* as the cards' bar has them: the photos' space in neither */
        const uint64_t audio = MIN(about.audio, used);
        const uint64_t photos = MIN(about.photo_bytes, used - audio);
        size_text(value, sizeof(value), audio);
        n = add_row(rows, n, str(LANG_ABOUT_AUDIO), value);
        size_text(value, sizeof(value), used - audio - photos);
        n = add_row(rows, n, str(LANG_ABOUT_OTHER), value);
    }
    if (battery_level() >= 0)
    {
        snprintf(value, sizeof(value), "%d %%", battery_level());
        n = add_row(rows, n, str(LANG_BATTERY_MENU), value);
    }
    if (!charger_inserted())
    {
        update_runtime();
        snprintf(value, sizeof(value), "%d:%02d",
                 global_status.runtime / 3600, global_status.runtime / 60 % 60);
        n = add_row(rows, n, str(LANG_ABOUT_ON_BATTERY), value);
    }
    if (about.synced)
    {
        format_date_text(value, sizeof(value), DATE_DAY_MONTH_YEAR,
                         about.sync.tm_year + 1900, about.sync.tm_mon + 1,
                         about.sync.tm_mday);
        n = add_row(rows, n, str(LANG_ABOUT_LAST_SYNC), value);
    }
    n = add_row(rows, n, "Rockbox", ABOUT_ROCKBOX);
    return n;
}

/* the first row the list can start at, that leaves none empty under it,
   kept by draw_list() for the wheel's click */
static int list_last_first;

/* the rows from first that fit, in the list's font and row height, each a
   name and its value as the theme's settings: the value whole at the end
   in their colour, the name cut short before it; the theme's scrollbar
   beside them where they don't all fit, as a list's. Mirrored right to
   left in the rows' columns, the bar where the setting has it. The first
   row drawn, which a row gone (On Battery's on a charger) may have moved */
static int draw_list(int first)
{
    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *last = display->set_viewport(&vp);
    display->clear_viewport();

    struct row rows[MAX_ROWS];
    const int n = list_rows(rows);
    const int name_font = font_of(UI_FONT_LIST);
    const int value_font = font_of(UI_FONT_MENU_VALUE);
    const struct font *nf = font_get(name_font), *vf = font_get(value_font);
    const int row_h = ui_metric(UI_METRIC_ROW_HEIGHT) > 0
                      ? ui_metric(UI_METRIC_ROW_HEIGHT) : (int)nf->height;
    const int shown = MAX(vp.height / row_h, 1);
    list_last_first = MAX(n - shown, 0);
    first = MAX(MIN(first, list_last_first), 0);
    const bool bar = n > shown && global_settings.list_scrollbar
                     && global_settings.scrollbar != SCROLLBAR_OFF
                     && !ui_metric(UI_METRIC_SCROLLBAR_CAPSULE)
                     && !ui_metric(UI_METRIC_SCROLLBAR_LINE);
    const bool bar_left = global_settings.scrollbar == SCROLLBAR_LEFT;
    const int rows_w = vp.width - (bar ? SCROLLBAR_WIDTH : 0);
    const int rows_x = bar && bar_left ? SCROLLBAR_WIDTH : 0;
    /* a place in the rows' columns as text() takes it, which mirrors it in
       the viewport's */
    const int from = rtl ? vp.width - rows_x - rows_w : rows_x;
    const int inset = ui_metric(UI_METRIC_TEXT_INSET);
    const int margin = ui_metric(UI_METRIC_VALUE_MARGIN);
    const int gap = ui_metric(UI_METRIC_VALUE_GAP);
    const unsigned text_c = ui_colour(UI_COLOUR_TEXT);
    const unsigned value_c = ui_theme_settings_value();
    char fitted[MAX_PATH];
    for (int i = 0; i < shown && first + i < n; i++)
    {
        const struct row *r = &rows[first + i];
        const int y = vp.y + i * row_h + (row_h - (int)nf->height) / 2
                      + ui_metric(UI_METRIC_ROW_TEXT_DY);
        if (first + i == 0)
        {
            /* the name in the middle */
            const char *name = line_fit(r->name, name_font, rows_w - 2 * inset,
                                        fitted, sizeof(fitted));
            if (name)
                text(name_font,
                     from + (rows_w - text_width(name_font, name)) / 2, y,
                     name, text_c);
            continue;
        }
        const int value_x = rows_w - margin - text_width(value_font, r->value);
        const char *name = line_fit(r->name, name_font, value_x - gap - inset,
                                    fitted, sizeof(fitted));
        if (name)
            text(name_font, from + inset, y, name, text_c);
        text(value_font, from + value_x, y + nf->ascent - vf->ascent,
             r->value, value_c);
    }
    if (bar)
    {
        struct viewport b = vp;
        b.x = vp.x + (bar_left ? 0 : rows_w);
        b.width = SCROLLBAR_WIDTH;
        list_draw_scrollbar_in(display, &b, bar_left, n, first, first + shown);
    }
    display->set_viewport(&vp);
    display->update_viewport();
    display->set_viewport(last);
    return first;
}

static void read_about(void)
{
    memset(&about, 0, sizeof(about));
#ifdef HAVE_TAGCACHE
    strlcpy(about.name, itunesdb_device_name(), sizeof(about.name));
    about.songs = tagcache_get_song_count();
    about.albums = tagcache_get_tag_count(tag_album);
    about.artists = tagcache_get_tag_count(tag_artist);
    about.synced = itunesdb_sync_date(&about.sync);
#else
    strlcpy(about.name, "iPod", sizeof(about.name));
    about.songs = about.albums = about.artists = -1;
#endif
    about.photos = photos_count();
    volume_size(IF_MV(0,) &about.size_kib, &about.free_kib);
    about.kinds = disk_use_get(&about.audio, &about.photo_bytes);
#if defined(USB_IPOD_IDENTITY) && !defined(SIMULATOR) \
    && (defined(IPOD_VIDEO) || defined(IPOD_COLOR) || defined(IPOD_6G))
    usb_storage_ipod_syscfg_text("SrNm", about.serial, sizeof(about.serial));
    usb_storage_ipod_syscfg_text("Mod#", about.model, sizeof(about.model));
#elif defined(SIMULATOR)
    /* no flash: an iPod's of their lengths, for the card's look */
    strlcpy(about.serial, "XX6123ABCDE", sizeof(about.serial));
    strlcpy(about.model, "MA448", sizeof(about.model));
#endif
}

/* the cards' wheel clicks for nothing, as it does nothing; the list's
   where it moves the rows, the first now at data */
static bool click(int action, void *data)
{
    const int *first = data;
    switch (action)
    {
        case ACTION_STD_NEXT:
        case ACTION_STD_NEXTREPEAT:
            return first && *first < list_last_first;
        case ACTION_STD_PREV:
        case ACTION_STD_PREVREPEAT:
            return first && *first > 0;
        default:
            return true;
    }
}

/* what the second card shows that changes while it's open */
static int battery_seen(void)
{
    update_runtime();
    return battery_level() * 2 + charger_inserted()
           + (int)(global_status.runtime / 60) * 512;
}

bool about_screen(void)
{
    read_about();
    rtl = lang_is_rtl();
    const bool was_wide = menu_wide();
    if (!was_wide)
        menu_set_wide(true);
    sb_set_persistent_title(str(LANG_ABOUT), Icon_NOICON, SCREEN_MAIN);
#ifdef ABOUT_7G
    /* Classic (7G)'s draws its own title bar in the whole screen */
    const bool own = about_7g();
    int bar_shown = 0;
#else
    const bool own = false;
#endif
    viewportmanager_theme_enable(SCREEN_MAIN, !own, &vp);
    /* every place set here, mirrored by place() right to left */
    vp.flags &= ~VP_FLAG_ALIGNMENT_MASK;

    const bool list = ui_metric(UI_METRIC_ABOUT_LIST);
    int card = 0, first = 0;
    int seen = battery_seen();
    bool done = false, usb = false, redraw = true;
    while (!done)
    {
#ifdef ABOUT_7G
        if (own)
        {
            /* the bar alone for a change of what it shows */
            if (redraw || classic5g_title_bar_state() != bar_shown)
                bar_shown = draw_7g(card, !redraw);
        }
        else
#endif
        if (redraw)
        {
            if (list)
                first = draw_list(first);
            else
                draw(card);
        }
        redraw = false;
        keyclick_set_callback(click, list ? &first : NULL);
        const int action = get_action(CONTEXT_TREE | ALLOW_SOFTLOCK, HZ / 2);
        /* a remote's Next and Previous, a dock's or the Radio Remote's, the
           music's as in a list: its user isn't looking at the screen */
        if ((get_action_statuscode(NULL) & ACTION_REMOTE)
            && gui_list_skip_track(action))
            continue;
        switch (action)
        {
            /* Select and the iPod's own Next the next card, its Previous the
               one before, round as Select goes, as the iPod classic's later
               software has them. Not the music's previous and next here, as
               in a list */
            case ACTION_STD_OK:
            case ACTION_LIST_SKIPNEXT:
                if (!list)
                {
                    card = (card + 1) % CARDS;
                    redraw = true;
                }
                /* the list's Next and Previous the music's, as a list's;
                   its Select nothing, as a stock 5G's */
                else if (action == ACTION_LIST_SKIPNEXT)
                    gui_list_skip_track(action);
                break;
            case ACTION_LIST_SKIPPREV:
                if (!list)
                {
                    card = (card + CARDS - 1) % CARDS;
                    redraw = true;
                }
                else
                    gui_list_skip_track(action);
                break;
            case ACTION_STD_CANCEL:
                done = true;
                break;
            case ACTION_STD_MENU:
                menu_request_root();
                done = true;
                break;
            case ACTION_LIST_PLAYPAUSE:
                /* a remote's Play with the radio on: the radio paused or
                   played on in place, as in the lists (list.c) */
                if ((get_action_statuscode(NULL) & ACTION_REMOTE)
                    && radio_play_pause())
                    do_sbs_update_callback(0, NULL);
                else if (audio_status() & AUDIO_STATUS_PLAY)
                {
                    wps_do_playpause(false);
                    do_sbs_update_callback(0, NULL);
                }
                break;
            case ACTION_REDRAW:
                redraw = true;
                break;
            case ACTION_NONE:
                /* the battery's level, its time on it, a charger: the
                   second card's rows, the list's */
                if ((list || card == 1) && battery_seen() != seen)
                    redraw = true;
                seen = battery_seen();
                break;
            case ACTION_STD_NEXT:
            case ACTION_STD_NEXTREPEAT:
                /* the list a row on, the cards nothing */
                if (list && first < list_last_first)
                {
                    first++;
                    redraw = true;
                }
                break;
            case ACTION_STD_PREV:
            case ACTION_STD_PREVREPEAT:
                if (list && first > 0)
                {
                    first--;
                    redraw = true;
                }
                break;
            default:
                if (default_event_handler(action) == SYS_USB_CONNECTED)
                    done = usb = true;
                break;
        }
    }

    viewportmanager_theme_undo(SCREEN_MAIN, false);
    if (!was_wide)
        menu_set_wide(false);
    return usb;
}
