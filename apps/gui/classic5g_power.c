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

/* Classic (5G)'s USB and charging screens as a stock 5G's: on the white
   ground under 1.3's title bar, the red prohibition sign over "Do not
   disconnect.", the check mark in the words' ink over "OK to disconnect.",
   or the big battery, green to its level with its bolt while charging and
   whole with its plug once charged; with Dark Theme on
   the dark look's ground under its dark bar. And that title
   bar alone, as the theme's skin has it, for Cover Flow
   (classic5g_title_bar()); in Classic (7G), that theme's bar
   (classic7g_bar_art.h, themes/tools/make_classic7g_theme.py), and the
   dark bar, the ground and Brightness's box of its screens of Settings
   that stock 2.0.5 draws on a ground of their own (classic7g_settings_art.h),
   and that bar in the darker gradient of stock's over Photos' grid.

   The bar's gradient is dithered here as the theme's backdrop has it; the
   pictures are classic5g_power_art.h's runs of pixels
   (themes/tools/make_classic5g_theme.py), written into the frame buffer
   as they are, each look's its own. Nothing is allocated, as these screens
   show while music plays, and nothing is read from the disk, which the
   computer may have: the callers read the words' glyphs into their fonts'
   caches before. */

#include "config.h"
#include "classic5g_power.h"

#if defined(USB_IPOD_IDENTITY) && defined(UI_CLASSIC_5G_POWER)
#include <stdio.h>
#include "system.h"
#include "lcd.h"
#include "font.h"
#include "settings.h"
#include "viewport.h"
#include "power.h"
#include "powermgmt.h"
#include "status.h"
#include "string-extra.h"
#include "skin_engine/skin_display.h"
#include "usb_screen.h"
#include "classic5g_power_art.h"
#ifdef UI_CLASSIC_7G
#include "language.h"
#include "classic7g_bar_art.h"
#include "classic7g_settings_art.h"
extern void lcd_alpha_bitmap_part(const unsigned char *src, int src_x,
                                  int src_y, int stride, int x, int y,
                                  int width, int height);
#endif

/* 1.3's title bar: rows 0-22 its gradient (bar()), row 23 its line; the
   battery's place in it is the art's */
#define BAR_ROWS        23
/* the title's capitals end on this row: as 1.3's, 5 of the gradient's rows
   above them and 5 under. The list's font's cell then starts a row above
   the screen, which lcd_putsxy() clips, as the skin's title's (%ny(-1)) */
#define TITLE_CAPS_FOOT 17
/* the words' caps end on this row, the sign's and the battery's under
   them alike */
#define WORDS_CAPS_FOOT 191

/* the look drawn in, light or dark (classic5g_looks): Dark Theme's as a
   screen is drawn, Cover Flow's bar's as the plugin started (bar_dark) */
static const struct classic5g_look *look = &classic5g_looks[0];

/* the theme's look as the plugin started, dark or light, as Cover Flow takes
   its ground then (pf_light) and keeps it: Night Mode's schedule can turn
   Dark Theme over while it shows, and the theme waits for it to be left */
static bool bar_dark;

static void look_now(void)
{
    look = &classic5g_looks[ui_theme_dark() ? 1 : 0];
}

static unsigned colour(unsigned long rgb)
{
    return LCD_RGBPACK(rgb >> 16, (rgb >> 8) & 0xff, rgb & 0xff);
}

bool classic5g_power(void)
{
    return ui_metric(UI_METRIC_POWER_5G);
}

/* the 4x4 ordered dither of the theme's backdrop and selection (line.c's
   gradient_dithered(), classic_power.c's dither565()) */
static const unsigned char bayer[16] = { 0, 8, 2, 10, 12, 4, 14, 6,
                                         3, 11, 1, 9, 15, 7, 13, 5 };

/* level of a channel on a bar's row, in sixteenths: from top to foot,
   rounded */
static int bar_level(int top, int foot, int row)
{
    return (16 * top * (BAR_ROWS - 1) + 16 * (foot - top) * row
            + (BAR_ROWS - 1) / 2) / (BAR_ROWS - 1);
}

/* the light look's gradient: each row's two tones, the second in the columns
   its mask names, as classic5g_power_art.h says */
static void bar_mixed(void)
{
    for (int y = 0; y < BAR_ROWS; y++)
    {
        fb_data period[CLASSIC5G_BAR_PERIOD];
        for (int c = 0; c < CLASSIC5G_BAR_PERIOD; c++)
        {
            const unsigned long rgb = look->tones[y][(look->mask[y] >> c) & 1];
            period[c] = FB_RGBPACK(rgb >> 16, (rgb >> 8) & 0xff, rgb & 0xff);
        }
        fb_data *p = FBADDR(0, y);
        for (int x = 0; x < LCD_WIDTH; x++)
            p[x] = period[x % CLASSIC5G_BAR_PERIOD];
    }
}

/* the dark look's: from its top to its foot by the ordered dither */
static void bar_linear(void)
{
    const unsigned long top = look->top, foot = look->foot;
    for (int y = 0; y < BAR_ROWS; y++)
    {
        const int r = bar_level(top >> 16, foot >> 16, y);
        const int g = bar_level((top >> 8) & 0xff, (foot >> 8) & 0xff, y);
        const int b = bar_level(top & 0xff, foot & 0xff, y);
        fb_data four[4];
        for (int q = 0; q < 4; q++)
        {
            const int d = (2 * bayer[((y & 3) << 2) | q] + 1) * 4080;
            four[q] = FB_RGBPACK_LCD(MIN((r * 992 + d) / 130560, 31),
                                     MIN((g * 2016 + d) / 130560, 63),
                                     MIN((b * 992 + d) / 130560, 31));
        }
        fb_data *p = FBADDR(0, y);
        for (int x = 0; x < LCD_WIDTH; x++)
            p[x] = four[x & 3];
    }
}

static void bar(void)
{
    if (look->mask)
        bar_mixed();
    else
        bar_linear();
    lcd_set_drawmode(DRMODE_SOLID);
    lcd_set_foreground(colour(look->line));
    lcd_hline(0, LCD_WIDTH - 1, BAR_ROWS);
}

static void ground(void)
{
    lcd_set_drawmode(DRMODE_SOLID);
    lcd_set_foreground(colour(look->ground));
    lcd_fillrect(0, BAR_ROWS + 1, LCD_WIDTH, LCD_HEIGHT - BAR_ROWS - 1);
}

/* a picture's runs over what is there */
static void draw_runs(const unsigned short *w)
{
    while (w[0] != CLASSIC5G_RUN_END)
    {
        const int n = w[2] & ~CLASSIC5G_RUN_REPEAT;
        fb_data *p = FBADDR(w[0], w[1]);
        if (w[2] & CLASSIC5G_RUN_REPEAT)
        {
            const fb_data c = FB_RGBPACK_LCD(w[3] >> 11, (w[3] >> 5) & 63,
                                             w[3] & 31);
            for (int i = 0; i < n; i++)
                p[i] = c;
            w += 4;
        }
        else
        {
            for (int i = 0; i < n; i++)
                p[i] = FB_RGBPACK_LCD(w[3 + i] >> 11, (w[3 + i] >> 5) & 63,
                                      w[3 + i] & 31);
            w += 3 + n;
        }
    }
}

/* in the ink given, with its cell's top left at x, y, in every language: the
   whole screen's viewport is aligned right in Arabic and Hebrew, which would
   mirror x, and the art isn't mirrored */
static void text_in(const char *s, int font, int x, int y, unsigned ink)
{
    struct viewport *vp = lcd_current_viewport;
    const unsigned int flags = vp->flags;
    vp->flags &= ~VP_FLAG_ALIGNMENT_MASK;
    lcd_setfont(font);
    lcd_set_drawmode(DRMODE_FG);
    lcd_set_foreground(ink);
    lcd_putsxy(x, y, (const unsigned char *)s);
    lcd_set_drawmode(DRMODE_SOLID);
    vp->flags = flags;
}

/* in the look's ink, black in the light one */
static void text_at(const char *s, int font, int x, int y)
{
    text_in(s, font, x, y, colour(look->ink));
}

/* with its middle at the screen's */
static void text_centred(const char *s, int font, int y)
{
    int width;
    font_getstringsize(s, &width, NULL, font);
    text_at(s, font, (LCD_WIDTH - width) / 2, y);
}

/* s into fitted, cut with an ellipsis to room px if it's wider */
static void fit(char *fitted, size_t size, const char *s, int font, int room)
{
    int width;
    strmemccpy(fitted, s, size);
    font_getstringsize(fitted, &width, NULL, font);
    if (width > room)
        skin_fit_with_ellipsis(fitted, strlen(fitted), size, font, room);
}

static void bar_charging(int frame);

/* in the title bar, the capitals' foot on TITLE_CAPS_FOOT */
static void title(const char *s, int font)
{
    text_centred(s, font, TITLE_CAPS_FOOT + 1 - font_get(font)->ascent);
}

/* under the picture, the caps' foot on WORDS_CAPS_FOOT */
static void words(const char *s, int font)
{
    if (s)
        text_centred(s, font, WORDS_CAPS_FOOT + 1 - font_get(font)->ascent);
}

void classic5g_usb_draw(const char *name, int name_font, int battery,
                        bool ejected, const char *s, int words_font)
{
    look_now();
    bar();
    bar_charging(battery);
    title(name, name_font);
    ground();
    draw_runs(ejected ? look->check : look->sign);
    words(s, words_font);
}

void classic5g_car_frame(const char *name, int name_font)
{
    look_now();
    bar();
    title(name, name_font);
    ground();
}

/* Battery Percentage's level as the skins have it (make_classic5g_theme.py
   bar_lines()): right-aligned in their viewport of the level, which ends
   on column 286 and puts the "%" ink 3 px before the battery, its cell
   from row 1, in the look's ink */
#define PCT_RIGHT 287
#define PCT_Y     1

void classic5g_bar_pct(int level, int font)
{
    if (level < 0)
        return;
    char s[12];
    int width;
    snprintf(s, sizeof(s), "%d%%", MIN(level, 100));
    font_getstringsize(s, &width, NULL, font);
    text_at(s, font, PCT_RIGHT - width, PCT_Y);
}

static void draw_runs_in(const unsigned short *w, int x0, int x1);

/* the look of the charging screen drawn last, which its battery's steps keep:
   Night Mode may turn Dark Theme over meanwhile */
static const struct classic5g_look *charge_look = &classic5g_looks[0];

/* the big battery charging: green to the level, the rest empty, the bolt over
   both */
static void big_battery(int level)
{
    const int end = CLASSIC5G_BIG_X0
        + (MIN(MAX(level, 0), 100) * (CLASSIC5G_BIG_X1 - CLASSIC5G_BIG_X0) + 50) / 100;
    draw_runs_in(look->battery, 0, end);
    draw_runs_in(look->battery_empty, end, LCD_WIDTH);
    draw_runs_in(look->bolt, 0, end);
    draw_runs_in(look->bolt_empty, end, LCD_WIDTH);
}

void classic5g_charge_draw(const char *s, int title_font, bool charging, int level,
                           const char *line, int words_font)
{
    look_now();
    charge_look = look;
    bar();
    title(s, title_font);
    ground();
    if (charging)
        big_battery(level);
    else
    {
        draw_runs(look->battery);
        draw_runs(look->plug);
    }
    words(line, words_font);
}

void classic5g_charge_battery(int level)
{
    look = charge_look;
    /* the ground first: the runs leave out what matches it */
    lcd_set_drawmode(DRMODE_SOLID);
    lcd_set_foreground(colour(look->ground));
    lcd_fillrect(CLASSIC5G_BIG_BOX_X, CLASSIC5G_BIG_BOX_Y, CLASSIC5G_BIG_BOX_W, CLASSIC5G_BIG_BOX_H);
    big_battery(level);
    lcd_update_rect(CLASSIC5G_BIG_BOX_X, CLASSIC5G_BIG_BOX_Y, CLASSIC5G_BIG_BOX_W,
                    CLASSIC5G_BIG_BOX_H);
}

/* What the skin's bar shows (Classic-5G.sbs): with the charger in, the
   battery charged or charging at its level; else the level of its frames'
   21 (%bl: the first for an unknown level, the last two of 100 % alike), in
   columns of the battery; and play or pause, nothing when stopped (%mp) */
#define BAR_PLAYING     1
#define BAR_PAUSED      2
#define BAR_CHARGING    (1 << 2)
#define BAR_CHARGED     (2 << 2)
#define BAR_LEVEL_SHIFT 4
#define BAR_LEVELS      20

int classic5g_title_bar_state(void)
{
    int state;
    const int mode = current_playmode();
    if (mode == STATUS_STOP)
        state = 0;
    else if (mode == STATUS_PAUSE || mode == STATUS_RECORD_PAUSE
             || mode == STATUS_RADIO_PAUSE)
        state = BAR_PAUSED;
    else
        state = BAR_PLAYING;
#if CONFIG_CHARGING
    if (charger_input_state == CHARGER)
        return state | (charging_state()
                        ? BAR_CHARGING | (ipod_battery_frame() << BAR_LEVEL_SHIFT)
                        : BAR_CHARGED);
#endif
    const int level = battery_level();
    if (level > 0)
        state |= MIN(BAR_LEVELS, (BAR_LEVELS + 2) * level / 100)
                 << BAR_LEVEL_SHIFT;
    return state;
}

/* the battery's level in its columns: all of them full, in the ends'
   green at the ends; red at 2 and less but charging */
static void bar_battery(int level, bool charging)
{
    const int cols = level >= BAR_LEVELS ? BAR_LEVELS + 1 : level;
    const unsigned short *tone = level <= 2 && !charging ? CLASSIC5G_BATTERY_RED
                                                         : CLASSIC5G_BATTERY_GREEN;
    for (int row = 0; row < 10; row++)
    {
        fb_data *p = FBADDR(CLASSIC5G_BATTERY_X, CLASSIC5G_BATTERY_Y + row);
        for (int x = 0; x < cols; x++)
        {
            const unsigned short c = cols == BAR_LEVELS + 1
                                     && (x == 0 || x == BAR_LEVELS)
                                     ? CLASSIC5G_BATTERY_GREEN_END[row]
                                     : tone[row];
            p[x] = FB_RGBPACK_LCD(c >> 11, (c >> 5) & 63, c & 31);
        }
    }
}

/* runs' pixels in the columns from x0 up to x1 alone */
static void draw_runs_in(const unsigned short *w, int x0, int x1)
{
    while (w[0] != CLASSIC5G_RUN_END)
    {
        const int n = w[2] & ~CLASSIC5G_RUN_REPEAT;
        const bool repeat = w[2] & CLASSIC5G_RUN_REPEAT;
        fb_data *p = FBADDR(0, w[1]);
        for (int x = MAX(x0, w[0]); x < MIN(x1, w[0] + n); x++)
        {
            const unsigned short c = w[3 + (repeat ? 0 : x - w[0])];
            p[x] = FB_RGBPACK_LCD(c >> 11, (c >> 5) & 63, c & 31);
        }
        w += repeat ? 4 : 3 + n;
    }
}

/* the bar's battery on the charger, the skins' frame (usb_screen.h's
   ipod_battery_frame()) over the bar: 0 charged, full with the plug; 1 + n
   charging at level n of twenty, green to it (all its columns at 20), the
   bolt over it, on the charge as on a full one and past it as on the empty
   battery */
static void bar_charging(int frame)
{
    if (frame <= 0)
    {
        draw_runs(look->bar_charged);
        return;
    }
    const int level = MIN(frame - 1, BAR_LEVELS);
    const int cols = level >= BAR_LEVELS ? BAR_LEVELS + 1 : level;
    draw_runs(look->bar_battery);
    bar_battery(level, true);
    draw_runs_in(look->bar_bolt_charge, 0, CLASSIC5G_BATTERY_X + cols);
    draw_runs_in(look->bar_bolt_empty, CLASSIC5G_BATTERY_X + cols, LCD_WIDTH);
}

void classic5g_bar_battery_charging(int frame)
{
    look_now();
    bar_charging(frame);
}

#ifdef UI_CLASSIC_7G
static fb_data rgb565(unsigned short c)
{
    return FB_RGBPACK_LCD(c >> 11, (c >> 5) & 63, c & 31);
}

/* Classic (7G)'s, as its skin has it across the screen, in the look the
   plugin started with (Classic-7G-Dark.sbs's when dark): its rows, the
   battery, play or pause and the title from the left of its room, or from
   the right in Arabic and Hebrew, in the skin's font, which it has loaded
   (or the one given). The viewport's font as it was after: Cover Flow
   writes its names in it */
static void title_bar_7g(const char *s, int font, int state)
{
    const struct classic7g_bar *look = &classic7g_bar_looks[bar_dark ? 1 : 0];
    for (int y = 0; y < CLASSIC7G_BAR_ROWS; y++)
    {
        fb_data four[4];
        for (int q = 0; q < 4; q++)
            four[q] = rgb565(look->rows[y][q]);
        fb_data *p = FBADDR(0, y);
        for (int x = 0; x < LCD_WIDTH; x++)
            p[x] = four[x & 3];
    }
    /* charging, the frame of ipod_battery_frame(): the level's step 1
       under it, the bolt over its columns; 0, charged, as charged */
    const bool charging = state & BAR_CHARGING;
    if (state & BAR_CHARGED || (charging && !(state >> BAR_LEVEL_SHIFT)))
        draw_runs(look->charged);
    else
    {
        const int level = (state >> BAR_LEVEL_SHIFT) - (charging ? 1 : 0);
        const int fill = classic7g_battery_fill[level];
        const unsigned short *tone = level <= 2 && !charging ? look->red : look->green;
        draw_runs(look->battery);
        for (int row = 0; row < 10; row++)
        {
            fb_data *p = FBADDR(CLASSIC7G_BATTERY_X, CLASSIC7G_BATTERY_Y + row);
            for (int x = 0; x < CLASSIC7G_BATTERY_COLS; x++)
            {
                const int kind = x < fill ? 0 : x == fill ? 1 : 2;
                const int b = x - CLASSIC7G_BOLT_X;
                p[x] = rgb565(charging && b >= 0 && b < CLASSIC7G_BOLT_COLS
                              ? look->bolt[kind][row][b]
                              : kind == 0 ? tone[row]
                              : kind == 1 ? look->end[row]
                              : look->empty[row]);
            }
        }
    }
    if (state & BAR_PLAYING)
        draw_runs(look->play);
    else if (state & BAR_PAUSED)
        draw_runs(look->pause);
    const int own = font_find(FONT_DIR "/" CLASSIC7G_TITLE_FONT);
    if (own >= 0)
        font = own;
    char fitted[64];
    int width;
    fit(fitted, sizeof(fitted), s, font, CLASSIC7G_TITLE_ROOM);
    font_getstringsize(fitted, &width, NULL, font);
    const int vp_font = lcd_current_viewport->font;
    text_in(fitted, font, lang_is_rtl() ? CLASSIC7G_TITLE_X + CLASSIC7G_TITLE_ROOM - width
                                        : CLASSIC7G_TITLE_X,
            CLASSIC7G_TITLE_Y,
            LCD_RGBPACK((look->ink >> 11) * 255 / 31, ((look->ink >> 5) & 63) * 255 / 63,
                        (look->ink & 31) * 255 / 31));
    lcd_setfont(vp_font);
}

#if CLASSIC7G_SETTINGS_BAR_ROWS != CLASSIC7G_SETTINGS_TOP
#error "classic5g_power.h's CLASSIC7G_SETTINGS_TOP is not the art's bar"
#endif
#if CLASSIC7G_BRIGHT_BOX_TOP != CLASSIC7G_BRIGHT_TOP
#error "classic5g_power.h's CLASSIC7G_BRIGHT_TOP is not the art's box"
#endif
#if CLASSIC7G_ABOUT_BAND_FROM != CLASSIC7G_ABOUT_BAND_TOP \
    || CLASSIC7G_ABOUT_BAND_TO != CLASSIC7G_ABOUT_BAND_FOOT
#error "classic5g_power.h's About band is not the art's"
#endif
#if CLASSIC7G_ABOUT_LOGO_MIDDLE_X != CLASSIC7G_ABOUT_LOGO_X \
    || CLASSIC7G_ABOUT_LOGO_MIDDLE_Y != CLASSIC7G_ABOUT_LOGO_Y
#error "classic5g_power.h's About logo's middle is not the art's"
#endif

/* The dark bar of Classic (7G)'s screens of Settings as stock 2.0.5's: its
   rows; the play glyph or pause from x 272 and the battery from x 290 in
   the title's grey over rows 5-15, the battery's inside to its level as
   the skin's 20 steps, full charged; charging, to the level with the bolt
   cut out of it and, past it, the bolt, as the radio's screen's battery
   (classic7g_bar_art.h); the title in the middle, its
   capitals' foot on row 14, fitted between the glyphs */
#define SETTINGS_GLYPH_X   272
#define SETTINGS_BATTERY_X 290
#define SETTINGS_ICON_Y    5
#define SETTINGS_ICON_ROWS 11
#define SETTINGS_CAPS_FOOT 14
/* the bar's grey, its title's and its glyphs' */
static unsigned settings_ink(void)
{
    const unsigned c = CLASSIC7G_SETTINGS_INK;
    return LCD_RGBPACK((c >> 11) * 255 / 31, ((c >> 5) & 63) * 255 / 63,
                       (c & 31) * 255 / 31);
}

/* that bar in a gradient: each of its rows four colours, again and again
   across the screen */
static void dark_bar(const unsigned short (*rows)[4], const char *s, int font)
{
    for (int y = 0; y < CLASSIC7G_SETTINGS_BAR_ROWS; y++)
    {
        fb_data four[4];
        for (int q = 0; q < 4; q++)
            four[q] = rgb565(rows[y][q]);
        fb_data *p = FBADDR(0, y);
        for (int x = 0; x < LCD_WIDTH; x++)
            p[x] = four[x & 3];
    }
    const unsigned ink = settings_ink();
    classic7g_bar_glyphs();
    const int own = font_find(FONT_DIR "/" CLASSIC7G_TITLE_FONT);
    if (own >= 0)
        font = own;
    char fitted[64];
    int width;
    fit(fitted, sizeof(fitted), s, font, 2 * (SETTINGS_GLYPH_X - 8 - LCD_WIDTH / 2));
    font_getstringsize(fitted, &width, NULL, font);
    text_in(fitted, font, (LCD_WIDTH - width) / 2,
            SETTINGS_CAPS_FOOT + 1 - font_get(font)->ascent, ink);
}

void classic7g_settings_bar(const char *s, int font)
{
    dark_bar(classic7g_settings_bar_rows, s, font);
}

/* Photos' grid's bar in stock 2.0.5: the same title and glyphs over a
   darker gradient, from #292829 to black, in steps of the screen's 16 bits
   and undithered (measured in the emulator's frames of its All Photos) */
#define ROW4(c) { c, c, c, c }
static const unsigned short photos_bar_rows[CLASSIC7G_SETTINGS_BAR_ROWS][4] = {
    ROW4(0x2945), ROW4(0x2945), ROW4(0x2124), ROW4(0x2124), ROW4(0x2104),
    ROW4(0x2104), ROW4(0x2104), ROW4(0x18e3), ROW4(0x18e3), ROW4(0x18c3),
    ROW4(0x18c3), ROW4(0x10a2), ROW4(0x10a2), ROW4(0x1082), ROW4(0x1082),
    ROW4(0x0861), ROW4(0x0861), ROW4(0x0841), ROW4(0x0841), ROW4(0x0841),
    ROW4(0x0020), ROW4(0x0000),
};
#undef ROW4

void classic7g_photos_bar(const char *s, int font)
{
    dark_bar(photos_bar_rows, s, font);
}

void classic7g_bar_glyphs(void)
{
    const unsigned ink = settings_ink();
    const int state = classic5g_title_bar_state();
    const int top = SETTINGS_ICON_Y, rows = SETTINGS_ICON_ROWS;
    lcd_set_drawmode(DRMODE_SOLID);
    lcd_set_foreground(ink);
    if (state & BAR_PLAYING)
    {
        /* a triangle 9 wide, its point in the middle of its rows */
        for (int r = 0; r < rows; r++)
        {
            const int half = rows / 2, from_tip = half - abs(r - half);
            lcd_hline(SETTINGS_GLYPH_X, SETTINGS_GLYPH_X + from_tip * 8 / half, top + r);
        }
    }
    else if (state & BAR_PAUSED)
    {
        lcd_fillrect(SETTINGS_GLYPH_X, top, 3, rows);
        lcd_fillrect(SETTINGS_GLYPH_X + 6, top, 3, rows);
    }
    const int bx = SETTINGS_BATTERY_X;
    lcd_drawrect(bx, top, 22, rows);
    lcd_hline(bx + 22, bx + 23, top + 3);
    lcd_vline(bx + 23, top + 4, top + rows - 5);
    lcd_hline(bx + 22, bx + 23, top + rows - 4);
    const int frame = state >> BAR_LEVEL_SHIFT;
    if (state & BAR_CHARGING && frame > 0)
    {
        /* the level's step 1 under the frame (ipod_battery_frame()) */
        const int cols = (frame - 1) * CLASSIC7G_SETTINGS_BOLT_W / BAR_LEVELS;
        const int w = CLASSIC7G_SETTINGS_BOLT_W, h = CLASSIC7G_SETTINGS_BOLT_H;
        lcd_set_drawmode(DRMODE_FG);
        if (cols > 0)
            lcd_alpha_bitmap_part(classic7g_settings_charge_alpha, 0, 0, w, bx + 2, top + 2,
                                  cols, h);
        if (cols < w)
            lcd_alpha_bitmap_part(classic7g_settings_bolt_alpha, cols, 0, w, bx + 2 + cols,
                                  top + 2, w - cols, h);
        lcd_set_drawmode(DRMODE_SOLID);
        return;
    }
    const int level = state & (BAR_CHARGING | BAR_CHARGED) ? BAR_LEVELS : frame;
    if (level > 0)
        lcd_fillrect(bx + 2, top + 2, level * 18 / BAR_LEVELS, rows - 4);
}

/* the ground's rows y0 to y1 - 1, columns x0 to x1 - 1: its three channels
   by the art's terms, darkened under Brightness's box or in About's band by
   kind, then dithered as the theme's backdrop is (classic7g_settings.py
   ground16()) */
void classic7g_settings_ground(int x0, int y0, int x1, int y1, int kind)
{
    y0 = MAX(y0, CLASSIC7G_SETTINGS_BAR_ROWS);
    x0 = MAX(x0, 0);
    y1 = MIN(y1, LCD_HEIGHT);
    x1 = MIN(x1, LCD_WIDTH);
    for (int y = y0; y < y1; y++)
    {
        const short (*k)[3] = classic7g_ground[y - CLASSIC7G_SETTINGS_BAR_ROWS];
        const int shade_row = y - CLASSIC7G_BRIGHT_SHADE_TOP;
        const bool shaded = kind == CLASSIC7G_GROUND_BRIGHT && shade_row >= 0
                            && shade_row < (int)ARRAYLEN(classic7g_bright_shade);
        const bool band = kind == CLASSIC7G_GROUND_ABOUT && y >= CLASSIC7G_ABOUT_BAND_FROM
                          && y < CLASSIC7G_ABOUT_BAND_TO;
        fb_data *p = FBADDR(0, y);
        for (int x = x0; x < x1; x++)
        {
            const int s = classic7g_ground_s[x < LCD_WIDTH / 2 ? x : LCD_WIDTH - 1 - x];
            const int s2 = (s * s) >> 12;
            int shade = 0;
            if (shaded && x >= CLASSIC7G_BRIGHT_BOX_LEFT && x <= CLASSIC7G_BRIGHT_BOX_RIGHT)
                shade = classic7g_bright_shade[shade_row]
                        * MIN(MIN(x - CLASSIC7G_BRIGHT_BOX_LEFT + 1,
                                  CLASSIC7G_BRIGHT_BOX_RIGHT - x + 1),
                              CLASSIC7G_BRIGHT_SHADE_RAMP)
                        / CLASSIC7G_BRIGHT_SHADE_RAMP;
            int c[3];
            for (int ch = 0; ch < 3; ch++)
            {
                int v = k[ch][0] + ((k[ch][1] * s) >> 12) + ((k[ch][2] * s2) >> 12);
                v = MIN(MAX(v, 0), 4080);
                c[ch] = (v * (256 - (band ? classic7g_about_shade[ch] : shade))) >> 8;
            }
            const int d = (2 * bayer[((y & 3) << 2) | (x & 3)] + 1) * 4080;
            p[x] = FB_RGBPACK_LCD(MIN((c[0] * 992 + d) / 130560, 31),
                                  MIN((c[1] * 2016 + d) / 130560, 63),
                                  MIN((c[2] * 992 + d) / 130560, 31));
        }
    }
}

/* Brightness's box over its ground, the ground under the track again first,
   which the box's runs leave where they match it; the track filled to value
   of most from its left, the filled track's rounded end there too when
   full */
static void bright_box(int value, int most)
{
    const int tx = CLASSIC7G_BRIGHT_TRACK_X, ty = CLASSIC7G_BRIGHT_TRACK_Y;
    const int tw = CLASSIC7G_BRIGHT_TRACK_W, cap = CLASSIC7G_BRIGHT_CAP;
    classic7g_settings_ground(tx, ty, tx + tw, ty + CLASSIC7G_BRIGHT_TRACK_ROWS,
                              CLASSIC7G_GROUND_BRIGHT);
    draw_runs(classic7g_bright_box);
    const int fill = most > 0 ? MIN(tw, (value * tw + most / 2) / most) : 0;
    for (int r = 0; r < CLASSIC7G_BRIGHT_TRACK_ROWS; r++)
    {
        fb_data *p = FBADDR(tx, ty + r);
        for (int x = 0; x < fill; x++)
            p[x] = rgb565(x < cap ? classic7g_bright_fill_ends[r][x]
                          : x >= tw - cap ? classic7g_bright_fill_ends[r][x - (tw - cap) + cap]
                          : classic7g_bright_fill_middle[r][(tx + x) & 3]);
    }
}

/* the box; text under it, its capitals' foot on the art's row, in the
   middle, white, over the ground of its rows drawn again */
void classic7g_bright_draw(int value, int most, const char *text, int font)
{
    bright_box(value, most);
    const struct font *pf = font_get(font);
    const int y = CLASSIC7G_BRIGHT_TEXT_FOOT + 1 - pf->ascent;
    classic7g_settings_ground(0, y, LCD_WIDTH, y + pf->height, CLASSIC7G_GROUND_BRIGHT);
    int width;
    font_getstringsize(text, &width, NULL, font);
    text_in(text, font, (LCD_WIDTH - width) / 2, y, LCD_WHITE);
}

#if CLASSIC7G_VOLUME_PIN_Y + 5 != CLASSIC7G_VOLUME_FOOT
#error "classic5g_power.h's CLASSIC7G_VOLUME_FOOT is not under the art's pin"
#endif

/* Volume Limit's box: Brightness's with the speakers, the track filled to
   value of most; under it the limit's pin at mark of mark_most along the
   track, as stock's: a triangle 9 wide from its apex down 5 rows, white
   going light grey in its last two, each row's ends half white over the
   box's black, the foot's a quarter of its grey */
void classic7g_volume_draw(int value, int most, int mark, int mark_most)
{
    static const unsigned char tone[5] = { 255, 255, 255, 239, 231 };
    bright_box(value, most);
    draw_runs(classic7g_volume_speakers);
    const int cx = CLASSIC7G_BRIGHT_TRACK_X
                   + (mark * (CLASSIC7G_BRIGHT_TRACK_W - 1) + mark_most / 2)
                     / MAX(mark_most, 1);
    for (int i = 0; i < 5; i++)
    {
        fb_data *p = FBADDR(cx, CLASSIC7G_VOLUME_PIN_Y + i);
        for (int x = -i; x <= i; x++)
        {
            const bool end = x == -i || x == i;
            const int share = end ? (i < 4 ? 2 : 1) : 4;
            const int t = end && i < 4 ? 255 : tone[i];
            const unsigned under = FB_UNPACK_SCALAR_LCD(p[x]);
            p[x] = FB_SCALARPACK_LCD(LCD_RGBPACK(
                (RGB_UNPACK_RED(under) * (4 - share) + t * share) / 4,
                (RGB_UNPACK_GREEN(under) * (4 - share) + t * share) / 4,
                (RGB_UNPACK_BLUE(under) * (4 - share) + t * share) / 4));
        }
    }
}

/* line i of n of its words, white in the middle of the screen over the
   ground there, the lines' middle where one line's is */
void classic7g_volume_line(const char *text, int font, int i, int n)
{
    const int foot = CLASSIC7G_VOLUME_TEXT_FOOT
                     + (2 * i - (n - 1)) * CLASSIC7G_VOLUME_TEXT_PITCH / 2;
    int width;
    font_getstringsize(text, &width, NULL, font);
    text_in(text, font, (LCD_WIDTH - width) / 2, foot + 1 - font_get(font)->ascent,
            LCD_WHITE);
}
#endif

void classic5g_title_bar_start(void)
{
    bar_dark = RGB_UNPACK_GREEN(ui_colour(UI_COLOUR_GROUND)) < 128;
}

void classic5g_title_bar(const char *s, int font)
{
    const int state = classic5g_title_bar_state();
#ifdef UI_CLASSIC_7G
    if (global_settings.ui_theme == UI_THEME_CLASSIC)
    {
        title_bar_7g(s, font, state);
        return;
    }
#endif
    look = &classic5g_looks[bar_dark ? 1 : 0];
    bar();
    if (state & BAR_CHARGING)
        bar_charging(state >> BAR_LEVEL_SHIFT);
    else if (state & BAR_CHARGED)
        draw_runs(look->bar_charged);
    else
    {
        draw_runs(look->bar_battery);
        bar_battery(state >> BAR_LEVEL_SHIFT, false);
    }
    if (state & BAR_PLAYING)
        draw_runs(look->bar_play);
    else if (state & BAR_PAUSED)
        draw_runs(look->bar_pause);
    /* in the room between the icons, as the skin's title */
    char fitted[64];
    fit(fitted, sizeof(fitted), s, font, CLASSIC5G_TITLE_ROOM);
    title(fitted, font);
}

#endif
