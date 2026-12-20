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

/* Popups in the middle of the screen for splash(), splash_progress() and
   the yes/no question: in the Classic themes as GlossySlate, a Rockbox
   fork for the iPod classic, draws them (its apps/gui/popup.c and
   docs/ipod6g-popups.md, GPLv2 or later, adapted), a dark glossy panel
   with a soft shadow; in Modern, Neo and Dieter in each one's own look, of
   its colours and shapes (style_make()). Every part is drawn here by code,
   the two symbols from the masks tools/make_popup_symbols.py makes; none
   of GlossySlate's pictures is used.

   The screen under a popup is the caller's, as under the splashes before:
   nothing of it is kept, and the caller draws it again after. No memory is
   taken: the frame buffer is drawn into, and its rectangle goes to the LCD
   once a popup is drawn. A popup drawn while the one before is on the
   screen untouched (a progress, a question's time left, a message after
   another) is drawn again only inside: its shadow and the corners'
   rounding, mixed with what was under them, stay as they are, as mixing
   them again would darken them. Untouched is the sum of those pixels as
   they were left. A popup of another size there takes the size of both, as
   the splashes kept the largest they had, and its shadow goes only where
   there was none. */

#include "config.h"
#include <stdio.h>
#include <string.h>
#include "system.h"
#include "lcd.h"
#include "font.h"
#include "screen_access.h"
#include "viewport.h"
#include "lang.h"
#include "rbunicode.h"
#include "string-extra.h"
#include "gui/ui_theme.h"
#include "gui/line.h"
#include "settings.h"
#include "popup.h"

#ifdef HAVE_POPUPS
#include "popup_symbols.h"

/* the panel's widest, and its text's inside it */
#if LCD_WIDTH >= 320
#define MAX_W        256
#define MIN_W        120
#define MIN_W_SYMBOL 150
#define MIN_W_BAR    216
#else
#define MAX_W        196
#define MIN_W        100
#define MIN_W_SYMBOL 120
#define MIN_W_BAR    168
#endif
#define PAD_X        16
#define PAD_Y        12
#define TEXT_W       (MAX_W - 2 * PAD_X)
#define MAX_LINES    8    /* a popup's text's most, as the screen's height lets it have */
#define GAP          12   /* the text to the keys, and between them */
#define BAR_GAP      8
#define SYMBOL_TOP   16
#define SYMBOL_GAP   8
/* the shadow, in a theme that has one: a box under the panel, its sides
   SHADOW_IN_X inside the panel's, its top SHADOW_IN_T under the panel's and
   its foot SHADOW_OUT_B under it, blurred BLUR each way, at most the
   style's shadow of 256 dark */
#define SHADOW_IN_X  3
#define SHADOW_IN_T  5
#define SHADOW_OUT_B 3
#define BLUR         12
/* how far it goes past the panel, none without it */
#define REACH_X      (style.shadow ? BLUR - SHADOW_IN_X : 0)
#define REACH_T      (style.shadow ? BLUR - SHADOW_IN_T : 0)
#define REACH_B      (style.shadow ? BLUR + SHADOW_OUT_B : 0)
/* the screen's height a popup can have with its shadow */
#define ROOM_H       (LCD_HEIGHT - REACH_T - REACH_B)

/* colours of 8 bits a channel, 0xRRGGBB */
#define RGB8(r, g, b) (((unsigned)(r) << 16) | ((unsigned)(g) << 8) | (unsigned)(b))
#define R8(c) ((int)((c) >> 16) & 255)
#define G8(c) ((int)((c) >> 8) & 255)
#define B8(c) ((int)(c) & 255)
#define WHITE        RGB8(255, 255, 255)
#define BLACK        RGB8(0, 0, 0)
#define NO_OUTLINE   0xffffffffu
/* the Classic themes' */
#define OUTLINE      RGB8(0x0a, 0x0b, 0x0e)
#define TEXT         RGB8(0xff, 0xff, 0xff)
#define HINT         RGB8(0xb4, 0xbe, 0xcc)
#define SYMBOL       RGB8(0xf2, 0xf5, 0xfa)

/* ---------------------------------------------------------------- pixels */

/* The screen's own frame buffer, whatever viewport the caller has set: the
   popup is the screen's, the menus' covers' pane drawn as much so
   (menu_cover.c) */
extern struct frame_buffer_t lcd_framebuffer_default;
static inline fb_data *pixel(int x, int y)
{
    return lcd_framebuffer_default.fb_ptr + y * LCD_FBWIDTH + x;
}

/* a 4 x 4 ordered dither's thresholds, in sixteenths of a level */
static const unsigned char bayer[4][4] = {
    {  0,  8,  2, 10 }, { 12,  4, 14,  6 }, {  3, 11,  1,  9 }, { 15,  7, 13,  5 },
};

/* c in RGB565 at x, y: each channel in sixteenths of its levels, rounded
   up by the threshold of the pixel's place */
static inline fb_data pack(unsigned c, int x, int y)
{
    const int t = bayer[y & 3][x & 3];
    const int r = (R8(c) * (31 * 16) / 255 + t) >> 4;
    const int g = (G8(c) * (63 * 16) / 255 + t) >> 4;
    const int b = (B8(c) * (31 * 16) / 255 + t) >> 4;
    return (fb_data)((r << 11) | (g << 5) | b);
}

static inline unsigned unpack(fb_data p)
{
    const int r = p >> 11, g = (p >> 5) & 63, b = p & 31;
    return RGB8((r * 527 + 23) >> 6, (g * 259 + 33) >> 6, (b * 527 + 23) >> 6);
}

/* c1 moved k of 256 of the way to c2 */
static inline unsigned mix(unsigned c1, unsigned c2, int k)
{
    return RGB8(R8(c1) + (R8(c2) - R8(c1)) * k / 256,
                G8(c1) + (G8(c2) - G8(c1)) * k / 256,
                B8(c1) + (B8(c2) - B8(c1)) * k / 256);
}

static unsigned native_to_rgb8(unsigned c)
{
    return RGB8(RGB_UNPACK_RED(c), RGB_UNPACK_GREEN(c), RGB_UNPACK_BLUE(c));
}

/* how much of the pixel at col, row of a rectangle w x h rounded to r is
   inside it, in sixteenths */
static int shape_cover(int col, int row, int w, int h, int r)
{
    if (col < 0 || row < 0 || col >= w || row >= h)
        return 0;
    const int cx = col < r ? col : w - 1 - col;
    const int cy = row < r ? row : h - 1 - row;
    if (cx >= r || cy >= r)
        return 16;
    return line_corner_cover(r, cx, cy);
}

/* ----------------------------------------------------------------- parts */

/* A part: a rectangle rounded to a radius, with an outline a pixel wide or
   none, its rows inside in the colours of shade() */
struct part {
    unsigned outline;
    unsigned (*shade)(int row, int rows, const struct part *part);
    unsigned top, foot;   /* the colours shade() makes its rows of */
    unsigned first, last; /* edge_shade()'s top row and foot row */
};

/* a part of one colour, or with a row of another at its top and at its
   foot: a lit edge, a shaded one, a slot's wall and its lip */
static unsigned edge_shade(int row, int rows, const struct part *part)
{
    if (row == 0)
        return part->first;
    if (row == rows - 1)
        return part->last;
    return part->top;
}

static struct part flat_part(unsigned colour, unsigned outline)
{
    struct part part = { outline, edge_shade, colour, colour, colour, colour };
    return part;
}

static struct part edged_part(unsigned colour, unsigned first, unsigned last)
{
    struct part part = { NO_OUTLINE, edge_shade, colour, colour, first, last };
    return part;
}

/* The Classic themes' parts, GlossySlate's */

/* the panel's: a lit top row, a slate half that darkens to its foot, a
   short fall into the dark half, which darkens to the panel's foot */
static unsigned panel_shade(int row, int rows, const struct part *part)
{
    (void)part;
    const int split = rows * 46 / 100, fall = MAX(rows / 12, 3);
    if (row == 0)
        return RGB8(0x9c, 0xa7, 0xb6);
    if (row < split)
        return mix(RGB8(0x70, 0x7c, 0x8d), RGB8(0x3b, 0x44, 0x52),
                   (row - 1) * 256 / MAX(split - 2, 1));
    if (row < split + fall)
        return mix(RGB8(0x3b, 0x44, 0x52), RGB8(0x1c, 0x20, 0x27),
                   (row - split) * 256 / fall);
    return mix(RGB8(0x1c, 0x20, 0x27), RGB8(0x0c, 0x0e, 0x11),
               (row - split - fall) * 256 / MAX(rows - split - fall - 1, 1));
}

/* a key's or the bar's, glass: its top half lit from its top colour, its
   foot half from its foot colour lighter to its foot */
static unsigned gloss_shade(int row, int rows, const struct part *part)
{
    const int half = rows / 2;
    if (row < half)
        return mix(mix(part->top, WHITE, 112), mix(part->top, WHITE, 28),
                   row * 256 / MAX(half - 1, 1));
    return mix(part->foot, mix(part->foot, part->top, 140),
               (row - half) * 256 / MAX(rows - half - 1, 1));
}

/* the bar's track, sunk: dark, lit at its foot */
static unsigned track_shade(int row, int rows, const struct part *part)
{
    (void)part;
    if (row == rows - 1)
        return RGB8(0x48, 0x50, 0x5d);
    return mix(RGB8(0x03, 0x04, 0x05), RGB8(0x16, 0x19, 0x1e),
               row * 256 / MAX(rows - 2, 1));
}

static const struct part panel = { OUTLINE, panel_shade, 0, 0, 0, 0 };
static const struct part track = { NO_OUTLINE, track_shade, 0, 0, 0, 0 };
/* the No key's slate */
static const struct part key_no = { OUTLINE, gloss_shade,
                                    RGB8(0x4c, 0x56, 0x64), RGB8(0x20, 0x25, 0x2c),
                                    0, 0 };

/* the Yes key's, and the bar's: the theme's selection made glass */
static struct part accent_part(bool lined)
{
    struct part part = { lined ? OUTLINE : NO_OUTLINE, gloss_shade,
                         native_to_rgb8(ui_colour(UI_COLOUR_SELECTOR_START)),
                         native_to_rgb8(ui_colour(UI_COLOUR_SELECTOR_END)), 0, 0 };
    return part;
}

/* --------------------------------------------------------------- style */

/* The theme's popups, made at each (style_make()) */
static struct {
    int radius;           /* the panel's corners */
    int shadow;           /* its shadow's darkest, of 256; 0 for none */
    struct part panel;
    unsigned text, hint, symbol;
    struct part yes, no;  /* the keys */
    unsigned yes_text, no_text;
    int key_radius;       /* 0 for a capsule */
    struct part track, fill;
    int bar_h, bar_radius, bar_inset; /* the fill so far inside the track */
    int font, small;      /* the text's font and the hints' */
} style;

/* The part at x, y, w x h rounded to r; again, drawn again in place: then
   only its pixels it covers whole, the others mixed with what was under
   them already */
static void draw_part(int x, int y, int w, int h, int r,
                      const struct part *part, bool again)
{
    const bool lined = part->outline != NO_OUTLINE;
    const int in = lined ? 1 : 0;
    r = MIN(r, MIN(w, h) / 2);
    for (int row = 0; row < h; row++)
    {
        const int sy = y + row;
        if (sy < 0 || sy >= LCD_HEIGHT)
            continue;
        const bool edge_row = lined && (row == 0 || row == h - 1);
        const unsigned fill = edge_row ? part->outline
                                       : part->shade(row - in, h - 2 * in, part);
        fb_data four[4], line_four[4];
        for (int q = 0; q < 4; q++)
        {
            four[q] = pack(fill, q, sy);
            line_four[q] = lined ? pack(part->outline, q, sy) : four[q];
        }
        const bool corner_row = row < r || row >= h - r;
        const int x0 = MAX(x, 0), x1 = MIN(x + w, LCD_WIDTH);
        fb_data *px = pixel(x0, sy);
        for (int sx = x0; sx < x1; sx++, px++)
        {
            const int col = sx - x;
            if (corner_row && (col < r || col >= w - r))
            {
                const int outer = shape_cover(col, row, w, h, r);
                const int inner = lined ? shape_cover(col - 1, row - 1, w - 2,
                                                      h - 2, r - 1)
                                        : outer;
                if (inner == 16)
                    *px = four[sx & 3];
                else if (outer == 16 && inner == 0)
                    *px = line_four[sx & 3];
                else if (!again && outer > 0)
                {
                    unsigned c = unpack(*px);
                    if (lined)
                        c = mix(c, part->outline, outer * 16);
                    if (inner > 0)
                        c = mix(c, fill, inner * 16);
                    *px = pack(c, sx, sy);
                }
            }
            else if (lined && (col == 0 || col == w - 1))
                *px = line_four[sx & 3];
            else
                *px = four[sx & 3];
        }
    }
}

/* --------------------------------------------------------------- shadow */

/* the shadow's strength, of 256, at d half pixels outside its box's edge */
static int falloff(int d)
{
    const int t = (2 * BLUR - d) * 256 / (4 * BLUR);
    if (t <= 0)
        return 0;
    if (t >= 256)
        return 256;
    return t * t * (768 - 2 * t) >> 16;
}

/* The columns of the screen's row sy that are a panel's edge, its shadow
   and its corners' squares, as runs from to past: none outside its shadow,
   the whole row of it over and under the panel, and beside it */
static int edge_runs(int x, int y, int w, int h, int sy, int run[2][2])
{
    if (sy < MAX(y - REACH_T, 0) || sy >= MIN(y + h + REACH_B, LCD_HEIGHT))
        return 0;
    const int x0 = MAX(x - REACH_X, 0), x1 = MIN(x + w + REACH_X, LCD_WIDTH);
    if (sy < y || sy >= y + h)
    {
        run[0][0] = x0;
        run[0][1] = x1;
        return 1;
    }
    const int r = style.radius;
    const int in = (sy < y + r || sy >= y + h - r) ? r : 0;
    run[0][0] = x0;
    run[0][1] = MAX(x0, MIN(x + in, x1));
    run[1][0] = MIN(x1, MAX(x + w - in, x0));
    run[1][1] = x1;
    return 2;
}

/* the shadow under the panel at x, y, w x h; none where the popup before,
   on the screen untouched, had its own (its panel and shadow's rectangle
   from before[0], before[1] to past before[2], before[3]) */
static void draw_shadow(int x, int y, int w, int h, const int *before)
{
    static unsigned short across[LCD_WIDTH];
    const int bx0 = 2 * (x + SHADOW_IN_X), bx1 = 2 * (x + w - SHADOW_IN_X);
    const int by0 = 2 * (y + SHADOW_IN_T), by1 = 2 * (y + h + SHADOW_OUT_B);
    for (int sx = MAX(x - REACH_X, 0); sx < MIN(x + w + REACH_X, LCD_WIDTH); sx++)
        across[sx] = falloff(MAX(bx0 - 2 * sx - 1, 2 * sx + 1 - bx1));
    for (int sy = MAX(y - REACH_T, 0); sy < MIN(y + h + REACH_B, LCD_HEIGHT); sy++)
    {
        const int down = falloff(MAX(by0 - 2 * sy - 1, 2 * sy + 1 - by1));
        const bool kept = before && sy >= before[1] && sy < before[3];
        int run[2][2];
        const int runs = edge_runs(x, y, w, h, sy, run);
        for (int i = 0; i < runs; i++)
        {
            fb_data *px = pixel(run[i][0], sy);
            for (int sx = run[i][0]; sx < run[i][1]; sx++, px++)
            {
                if (kept && sx >= before[0] && sx < before[2])
                    continue;
                const int a = style.shadow * across[sx] * down >> 16;
                if (a > 0)
                    *px = pack(mix(unpack(*px), 0, a), sx, sy);
            }
        }
    }
}

/* the sum of the panel's edge as it is on the screen */
static uint32_t edge_sum(int x, int y, int w, int h)
{
    uint32_t sum = 0;
    for (int sy = MAX(y - REACH_T, 0); sy < MIN(y + h + REACH_B, LCD_HEIGHT); sy++)
    {
        int run[2][2];
        const int runs = edge_runs(x, y, w, h, sy, run);
        for (int i = 0; i < runs; i++)
        {
            const fb_data *px = pixel(run[i][0], sy);
            for (int sx = run[i][0]; sx < run[i][1]; sx++)
                sum = sum * 33 + *px++;
        }
    }
    return sum;
}

/* ---------------------------------------------------------------- panel */

/* the panel on the screen, as its last popup left it */
static struct {
    int x, y, w, h;
    uint32_t sum;
    bool valid;
    bool beside; /* past the list's viewport */
} shown;

/* The panel for a popup of *w x *h, placed and drawn: as large as the one
   before too, if that's on the screen untouched; returns whether it's
   drawn again in place */
static bool panel_begin(int *x, int *y, int *w, int *h)
{
    screens[SCREEN_MAIN].scroll_stop();
    const bool intact = shown.valid
        && edge_sum(shown.x, shown.y, shown.w, shown.h) == shown.sum;
    if (intact)
    {
        *w = MAX(*w, shown.w);
        *h = MAX(*h, shown.h);
    }
    *w = MIN(*w, LCD_WIDTH - 2 * REACH_X);
    *h = MIN(*h, LCD_HEIGHT - REACH_T - REACH_B);
    *x = (LCD_WIDTH - *w) / 2;
    *y = MAX((LCD_HEIGHT - *h) / 2, REACH_T);
    const bool again = intact && *x == shown.x && *y == shown.y
                       && *w == shown.w && *h == shown.h;
    if (!again)
    {
        const int before[4] = { shown.x - REACH_X, shown.y - REACH_T,
                                shown.x + shown.w + REACH_X,
                                shown.y + shown.h + REACH_B };
        if (style.shadow)
            draw_shadow(*x, *y, *w, *h, intact ? before : NULL);
    }
    draw_part(*x, *y, *w, *h, style.radius, &style.panel, again);
    /* past the list's viewport, beside it as over the main menu's pane or
       above it over the status line: what's outside the list is put back
       before a list is drawn next, and the theme holds its pane's frames
       and its status line off the popup meanwhile (viewport.c, as a
       splash's; popup_over_theme()) */
    struct viewport user;
    viewport_set_defaults(&user, SCREEN_MAIN);
    shown.beside = *x - REACH_X < user.x
                   || *x + *w + REACH_X > user.x + user.width
                   || *y - REACH_T < user.y
                   || *y + *h + REACH_B > user.y + user.height;
    if (shown.beside)
        viewportmanager_outside_dirty(SCREEN_MAIN);
    shown.x = *x;
    shown.y = *y;
    shown.w = *w;
    shown.h = *h;
    shown.valid = true;
    return again;
}

bool popup_over_theme(void)
{
    if (!shown.valid || !shown.beside)
        return false;
    /* not once what's outside the list is put back for the list drawn next
       (viewportmanager_outside_restore()), which draws over the popup: the
       status line then drawn whole with it, as nothing of it is cleared
       before, as the columns beside the list are */
    if (!viewportmanager_theme_shown(SCREEN_MAIN)
        && edge_sum(shown.x, shown.y, shown.w, shown.h) == shown.sum)
        return true;
    shown.valid = false;
    return false;
}

/* The popup to the LCD, the panel's inside or all of it; the caller's
   viewport and the screen's own marked dirty, if dirty, as a splash marked
   them: Now Playing clears the screen in its next full update then */
static void panel_end(bool again, bool dirty)
{
    shown.sum = edge_sum(shown.x, shown.y, shown.w, shown.h);
    int x0 = shown.x, y0 = shown.y;
    int x1 = shown.x + shown.w, y1 = shown.y + shown.h;
    if (!again)
    {
        x0 = MAX(x0 - REACH_X, 0);
        y0 = MAX(y0 - REACH_T, 0);
        x1 = MIN(x1 + REACH_X, LCD_WIDTH);
        y1 = MIN(y1 + REACH_B, LCD_HEIGHT);
    }
    struct screen *display = &screens[SCREEN_MAIN];
    const int flags = dirty ? VP_FLAG_VP_DIRTY : 0;
    struct viewport *last = display->set_viewport_ex(NULL, flags);
    display->update_rect(x0, y0, x1 - x0, y1 - y0);
    display->set_viewport_ex(last, flags);
}

/* ------------------------------------------------------------------ text */

/* The text's fonts, of those the theme's skins load: a bold of its own
   where it has one */
static int find_font(const char *const *files, int count, int otherwise)
{
    for (int i = 0; i < count; i++)
    {
        const int font = font_find(files[i]);
        if (font >= 0)
            return font;
    }
    return otherwise;
}

static int text_font(void)
{
    static const char *const files[] = {
        FONT_DIR "/17-Inter-Bold.fnt", FONT_DIR "/19-RockWheel-Sans-Bold.fnt",
        FONT_DIR "/18-Inter-SemiBold.fnt", FONT_DIR "/17-Inter-SemiBold.fnt",
        FONT_DIR "/15-Inter-SemiBold.fnt",
    };
    return find_font(files, ARRAYLEN(files), FONT_UI);
}

static int hint_font(void)
{
    static const char *const files[] = {
        FONT_DIR "/14-Inter-Bold.fnt", FONT_DIR "/14-Inter-SemiBold.fnt",
        FONT_DIR "/14-Inter-Medium.fnt",
    };
    return find_font(files, ARRAYLEN(files), text_font());
}

/* a role's font of the theme's (ui_font_file()), loaded with it */
static int role_font(enum ui_font role, int otherwise)
{
    const char *const file = ui_font_file(role);
    const int font = file ? font_find(file) : -1;
    return font >= 0 ? font : otherwise;
}

/* ---------------------------------------------------------------- style */

#define C(role) native_to_rgb8(ui_colour(role))
/* c1 p percent of the way to c2 */
#define PCT(c1, c2, p) mix(c1, c2, (p) * 256 / 100)

/* The theme's popups, of its own parts: Classic's family GlossySlate's
   glass; Modern a card of the ground's white with a soft shadow, in the
   dark look Quick Scroll's box, its keys of its selection's colour and of
   Search's field's grey with Search's corners; Neo its message's plaque
   with keys of its rounded selection; Dieter its plaque with the lit top
   edge, keys as its Quick Scroll key, flat with a hairline round them, Yes
   in the signal colour, and the bar in a slot as Search's field */
static void style_make(void)
{
    style.shadow = 0;
    style.bar_inset = 0;
    if (ui_theme_classic_family())
    {
        style.radius = 9;
        style.shadow = 190;
        style.panel = panel;
        style.text = TEXT;
        style.hint = HINT;
        style.symbol = SYMBOL;
        style.yes = accent_part(true);
        style.no = key_no;
        style.yes_text = style.no_text = TEXT;
        style.key_radius = 0;
        style.track = track;
        style.fill = accent_part(false);
        style.bar_h = 9;
        style.bar_radius = 4;
        style.font = text_font();
        style.small = hint_font();
        return;
    }
    const bool dark = ui_theme_dark();
    /* the list's font, which a message was in; on the Video a setting's
       value's, which the title is in, a size smaller */
#ifdef UI_220X176
    style.font = FONT_UI;
#else
    style.font = role_font(UI_FONT_MENU_VALUE, FONT_UI);
#endif
    style.small = role_font(UI_FONT_HINT, hint_font());
    style.yes = flat_part(C(UI_COLOUR_SELECTOR_START), NO_OUTLINE);
    style.yes_text = C(UI_COLOUR_SELECTOR_TEXT);
    style.fill = style.yes;
    if (global_settings.ui_theme == UI_THEME_MODERN)
    {
        /* the corners of Quick Scroll's box (line.c draw_initial_box());
           in the light look a card of the ground's white, which a soft
           shadow parts from the white list and the light pane, its No key
           Search's field's grey; in the dark look that box itself, whose
           grey shows on the black ground, its No key the switch's grey */
        const int r = ui_metric(UI_METRIC_INITIAL_RADIUS);
        style.radius = r > 0 ? MIN(r, 15) : 11;
        unsigned key;
        if (dark)
        {
            const unsigned face = C(UI_COLOUR_INITIAL_BOX);
            style.panel = ui_metric(UI_METRIC_INITIAL_FLAT)
                ? flat_part(face, NO_OUTLINE)
                : edged_part(face, PCT(face, WHITE, 45), PCT(face, BLACK, 35));
            key = C(UI_COLOUR_SWITCH_OFF);
        }
        else
        {
            style.panel = flat_part(C(UI_COLOUR_GROUND), NO_OUTLINE);
            style.shadow = 80;
            key = C(UI_COLOUR_SEARCH_FIELD);
        }
        style.text = C(UI_COLOUR_TEXT);
        style.hint = C(UI_COLOUR_HINT_TEXT);
        style.symbol = C(UI_COLOUR_ACCENT);
        style.no = flat_part(key, NO_OUTLINE);
        style.no_text = C(UI_COLOUR_TEXT);
        style.key_radius = ui_metric(UI_METRIC_SEARCH_RADIUS);
        style.track = style.no;
        style.bar_h = 6;
        style.bar_radius = 3;
        return;
    }
    const unsigned fill = C(UI_COLOUR_SPLASH_FILL), ink = C(UI_COLOUR_SPLASH_TEXT);
    style.radius = ui_metric(UI_METRIC_SPLASH_RADIUS);
    style.text = style.symbol = style.no_text = ink;
    if (global_settings.ui_theme == UI_THEME_DIETER)
    {
        style.panel = edged_part(fill, PCT(fill, WHITE, ui_metric(UI_METRIC_SPLASH_HIGHLIGHT)),
                                 fill);
        style.hint = PCT(fill, ink, 58);
        /* Quick Scroll's key's face and the signal's, each with its
           hairline (make_dieter_theme.py qs_key()) */
        const int hair = dark ? 14 : 9;
        const unsigned face = C(UI_COLOUR_INITIAL_BOX), signal = C(UI_COLOUR_SIGNAL);
        style.no = flat_part(face, PCT(face, BLACK, hair));
        style.no_text = C(UI_COLOUR_TEXT);
        style.yes = flat_part(signal, PCT(signal, BLACK, hair));
        style.yes_text = ink;
        style.key_radius = 0;
        /* a slot: its floor, its top wall's shade, its lit lip */
        style.track = edged_part(PCT(fill, BLACK, 45), PCT(fill, BLACK, 75),
                                 PCT(fill, WHITE, 14));
        style.fill = flat_part(signal, NO_OUTLINE);
        style.bar_h = 8;
        style.bar_radius = 2;
        style.bar_inset = 1;
        return;
    }
    /* Neo */
    style.panel = flat_part(fill, NO_OUTLINE);
    style.hint = PCT(fill, ink, 62);
    style.no = flat_part(PCT(fill, ink, 16), NO_OUTLINE);
    style.key_radius = ui_metric(UI_METRIC_SELECTION_RADIUS);
    style.track = style.no;
    style.bar_h = 6;
    style.bar_radius = 3;
}

static int string_width(const char *s, int len, int font)
{
    int w = 0;
    font_getstringnsize((const unsigned char *)s, len, &w, NULL, font);
    return w;
}

/* Text at x, y in the screen's own viewport. Static, its buffer NULL before
   it's set up: viewport_set_fullscreen() starts with init_viewport(), which
   reads the buffer and writes through it if it's set (GlossySlate's iPod
   froze with one on the stack). x from the left in any language: a
   right-to-left one's viewport, as Hebrew's, would mirror it, and put
   Yes's label under No */
static void draw_text(int x, int y, const char *s, int len, int font,
                      unsigned colour)
{
    static struct viewport vp;
    struct screen *display = &screens[SCREEN_MAIN];
    vp.buffer = NULL;
    viewport_set_fullscreen(&vp, SCREEN_MAIN);
    vp.flags &= ~VP_FLAG_ALIGNMENT_MASK;
    vp.font = font;
    vp.drawmode = DRMODE_FG;
    vp.fg_pattern = LCD_RGBPACK(R8(colour), G8(colour), B8(colour));
    struct viewport *last = display->set_viewport_ex(&vp, 0);
    display->putsxyf(x, y, "%.*s", len, s);
    display->set_viewport_ex(last, 0);
}

struct line {
    const char *s;
    int len, w;
};

/* a splash's text with its marks as splash.c reads them: a tab starts a
   line, the others a space; a form feed first, which resets a splash's
   size, left out. NULL for a text longer than buf holds, which is shown as
   before rather than cut */
static const char *clean(const char *text, char *buf, size_t size)
{
    size_t n = 0;
    if (*text == '\f')
        text++;
    for (; text[n]; n++)
    {
        if (n == size - 1)
            return NULL;
        const char c = text[n];
        buf[n] = c == '\t' ? '\n'
               : (c == '\r' || c == '\v' || c == '\b' || c == '\f') ? ' ' : c;
    }
    buf[n] = '\0';
    return buf;
}

/* The words of a text, each measured once for every wrap() of it: a line
   as wide as its words and the spaces between them. Not for a text with
   kana in a language whose ideographs aren't Japan's, whose lines' forms
   go by the kana in each, nor one with bytes the decoder makes a 0 of,
   where a line's measure stops */
#define WORDS_MAX 40
struct words {
    int n, space;
    struct {
        uint8_t at;
        int16_t w;
    } word[WORDS_MAX];
};

static bool words_make(const char *text, int font, struct words *words)
{
    if (font_text_form((const unsigned char *)text, -1)
        != font_text_form((const unsigned char *)"", 0))
        return false;
    const unsigned char *s = (const unsigned char *)text, *s_end = s + strlen(text);
    while (s < s_end)
    {
        ucschar_t ch;
        s = utf8decode(s, &ch);
        if (!ch)
            return false;
    }
    words->n = 0;
    words->space = string_width(" ", 1, font);
    for (const char *p = text; *p;)
    {
        while (*p == ' ' || *p == '\n')
            p++;
        const char *q = p;
        while (*q && *q != ' ' && *q != '\n')
            q++;
        if (q > p)
        {
            if (words->n == WORDS_MAX || q - text > 255)
                return false;
            words->word[words->n].at = p - text;
            words->word[words->n].w = string_width(p, q - p, font);
            words->n++;
        }
        p = q;
    }
    return true;
}

/* the width of the word at q, up to end; *k the next of words to look at */
static int word_width(const char *text, const char *q, const char *end,
                      int font, const struct words *words, int *k)
{
    const int at = q - text;
    while (*k < words->n && words->word[*k].at < at)
        (*k)++;
    if (*k < words->n && words->word[*k].at == at)
        return words->word[*k].w;
    return string_width(q, end - q, font); /* the rest of one cut short */
}

/* text broken into at most max lines of at most width, at spaces and at
   each line feed; a word too wide for a line cut where it fits. By words'
   widths, if given */
static int wrap(const char *text, int font, int width, struct line *lines,
                int max, int *widest, const struct words *words)
{
    int n = 0, k = 0;
    const char *p = text;
    while (*p && n < max)
    {
        const char *end = strchr(p, '\n');
        if (!end)
            end = p + strlen(p);
        while (n < max)
        {
            while (p < end && *p == ' ')
                p++;
            if (p >= end)
                break;
            const char *line_end = p, *q = p;
            int w = 0;
            while (q < end)
            {
                const char *word_end = q;
                while (word_end < end && *word_end != ' ')
                    word_end++;
                const int ww = !words ? string_width(p, word_end - p, font)
                    : (q > p ? w + (q - line_end) * words->space : 0)
                      + word_width(text, q, word_end, font, words, &k);
                if (ww > width)
                {
                    if (line_end == p)
                    {
                        int fit = font_measurestring((const unsigned char *)p,
                                                     word_end - p, width,
                                                     &w, NULL, font);
                        if (fit <= 0)
                            fit = utf8seek((const unsigned char *)p, 1);
                        line_end = p + MAX(fit, 1);
                        w = string_width(p, line_end - p, font);
                    }
                    break;
                }
                line_end = word_end;
                w = ww;
                q = word_end;
                while (q < end && *q == ' ')
                    q++;
            }
            lines[n].s = p;
            lines[n].len = line_end - p;
            lines[n].w = w;
            *widest = MAX(*widest, w);
            n++;
            p = line_end;
        }
        p = *end == '\n' ? end + 1 : end;
    }
    return n;
}

/* the width of the text's widest word */
static int widest_word(const char *text, int font, const struct words *words)
{
    if (words)
    {
        int widest = 0;
        for (int i = 0; i < words->n; i++)
            widest = MAX(widest, words->word[i].w);
        return widest;
    }
    int widest = 0;
    for (const char *p = text; *p;)
    {
        while (*p == ' ' || *p == '\n')
            p++;
        const char *q = p;
        while (*q && *q != ' ' && *q != '\n')
            q++;
        if (q > p)
            widest = MAX(widest, string_width(p, q - p, font));
        p = q;
    }
    return widest;
}

/* whether the lines hold all of the text */
static bool all_in(const struct line *lines, int n)
{
    const char *p = lines[n - 1].s + lines[n - 1].len;
    while (*p == ' ' || *p == '\n')
        p++;
    return !*p;
}

/* the text wrapped in the popup's width, in lines made as even as the same
   number of lines lets them be: no word left on a line of its own under two
   long ones */
static int wrap_even(const char *text, int font, struct line *lines, int max,
                     int *widest)
{
    /* static, as text_buf is: off the stack of the thread that splashes */
    static struct words words;
    const struct words *by = words_make(text, font, &words) ? &words : NULL;
    int n = wrap(text, font, TEXT_W, lines, max, widest, by);
    if (n < 2 || !all_in(lines, n))
        return n;
    int lo = widest_word(text, font, by), hi = *widest;
    if (lo >= hi)
        return n;
    while (lo < hi)
    {
        const int mid = (lo + hi) / 2;
        int w = 0;
        if (wrap(text, font, mid, lines, max, &w, by) == n && all_in(lines, n))
            hi = w;
        else
            lo = mid + 1;
    }
    *widest = 0;
    return wrap(text, font, hi, lines, max, widest, by);
}

static int line_pitch(int font)
{
    return font_get(font)->height + 3;
}

/* the lines centred in the panel's width from y */
static void draw_lines(int x, int y, int w, const struct line *lines, int n,
                       int font)
{
    const int pitch = line_pitch(font);
    const int dy = (pitch - font_get(font)->height + 1) / 2;
    for (int i = 0; i < n; i++)
        draw_text(x + (w - lines[i].w) / 2, y + i * pitch + dy,
                  lines[i].s, lines[i].len, font, style.text);
}

/* -------------------------------------------------------------- symbols */

/* a mask of popup_symbols.h at x, y in the symbols' colour */
static void draw_symbol(const unsigned char *mask, int x, int y)
{
    for (int row = 0; row < POPUP_SYMBOL_SIZE; row++)
    {
        const int sy = y + row;
        if (sy < 0 || sy >= LCD_HEIGHT)
            continue;
        const unsigned char *src = mask + row * (POPUP_SYMBOL_SIZE / 2);
        for (int col = 0; col < POPUP_SYMBOL_SIZE; col++)
        {
            const int sx = x + col;
            const int a = col & 1 ? src[col >> 1] & 15 : src[col >> 1] >> 4;
            if (a == 0 || sx < 0 || sx >= LCD_WIDTH)
                continue;
            fb_data *px = pixel(sx, sy);
            *px = a == 15 ? pack(style.symbol, sx, sy)
                          : pack(mix(unpack(*px), style.symbol, a * 256 / 15), sx, sy);
        }
    }
}

/* the symbol of the messages that have one, by their phrase: done for what
   was done, the warning for what failed or can't be */
static const unsigned char *symbol_of(int lang_id)
{
    switch (lang_id)
    {
        case LANG_SETTINGS_SAVED:
        case LANG_SETTINGS_LOADED:
        case LANG_RESET_DONE_CLEAR:
        case LANG_BOOKMARK_CREATE_SUCCESS:
            return popup_symbol_done;
        case LANG_FAILED:
        case LANG_TAGCACHE_BUSY:
        case LANG_BOOKMARK_CREATE_FAILURE:
        case LANG_PLAYLIST_BUFFER_FULL:
            return popup_symbol_warning;
        default:
            return NULL;
    }
}

/* --------------------------------------------------------------- popups */

static char text_buf[256];

bool popup_message(const char *text, int lang_id)
{
    style_make();
    const int font = style.font, pitch = line_pitch(font);
    struct line lines[MAX_LINES];
    int widest = 0;
    const char *const cleaned = clean(text, text_buf, sizeof(text_buf));
    if (!cleaned)
        return false;
    const int n = wrap_even(cleaned, font, lines, MAX_LINES, &widest);
    if (n == 0)
        return true;
    /* a symbol over a line or two */
    const unsigned char *symbol = n <= 2 ? symbol_of(lang_id) : NULL;
    int w = MIN(MAX(widest + 2 * PAD_X, symbol ? MIN_W_SYMBOL : MIN_W), MAX_W);
    const int block = (symbol ? POPUP_SYMBOL_SIZE + SYMBOL_GAP : 0) + n * pitch;
    int h = (symbol ? SYMBOL_TOP : PAD_Y) + block + PAD_Y;
    if (!all_in(lines, n) || h > ROOM_H)
        return false;
    int x, y;
    const bool again = panel_begin(&x, &y, &w, &h);
    /* in a panel grown to the one before, in its middle */
    int top = y + (h - block + (symbol ? SYMBOL_TOP - PAD_Y : 0)) / 2;
    if (symbol)
    {
        draw_symbol(symbol, x + (w - POPUP_SYMBOL_SIZE) / 2, top);
        top += POPUP_SYMBOL_SIZE + SYMBOL_GAP;
    }
    draw_lines(x, top, w, lines, n, font);
    panel_end(again, true);
    return true;
}

bool popup_progress(const char *text, int current, int total)
{
    style_make();
    const int font = style.font, pitch = line_pitch(font);
    struct line lines[3];
    int widest = 0;
    const char *const cleaned = clean(text, text_buf, sizeof(text_buf));
    if (!cleaned)
        return false;
    const int n = wrap_even(cleaned, font, lines, 3, &widest);
    int w = MIN(MAX(widest + 2 * PAD_X, MIN_W_BAR), MAX_W);
    const int bar_h = style.bar_h;
    const int block = n * pitch + BAR_GAP + bar_h;
    int h = PAD_Y + block + PAD_Y + 2;
    if ((n > 0 && !all_in(lines, n)) || h > ROOM_H)
        return false;
    int x, y;
    const bool again = panel_begin(&x, &y, &w, &h);
    const int top = y + (h - block) / 2 - 1;
    draw_lines(x, top, w, lines, n, font);
    const int bar_y = top + n * pitch + BAR_GAP, bar_w = w - 2 * PAD_X;
    draw_part(x + PAD_X, bar_y, bar_w, bar_h, style.bar_radius, &style.track, false);
    if (total > 0 && current > 0)
    {
        /* inside the track's edges, in a slot */
        const int in = style.bar_inset, room = bar_w - 2 * in;
        const int fill = MAX((int)((long long)room * MIN(current, total) / total),
                             bar_h - 2 * in);
        draw_part(x + PAD_X + in, bar_y + in, fill, bar_h - 2 * in,
                  MAX(style.bar_radius - in, 0), &style.fill, false);
    }
    /* not as it goes, as splash_progress()'s plaque didn't */
    panel_end(again, current >= total);
    return true;
}

/* The hints' rows, as the popup's height lets them have: up to two under
   each key, in its width and half the gap beside it; or one each, wider,
   short of the panel's edge and of the other key's; or none */
enum hint_rows { HINTS_TWO, HINTS_ONE, HINTS_NONE };

/* A key's label and its hint in those rows, with the time left if seconds
   >= 0: after the hint on its line where it goes there in two rows, else
   after the label (a longer language, the iPod photo's narrower keys).
   False for a label or a hint that doesn't go so, as one longer than its
   rows */
struct key_text {
    char label[32], hint[64];
    struct line lines[2];
    int n;
};

static bool key_text(struct key_text *k, const char *label, const char *hint,
                     int seconds, int key_w, enum hint_rows rows)
{
    const int small = style.small;
    const int room = rows == HINTS_TWO ? key_w + GAP / 2
                                       : key_w + 2 * (PAD_X - 4);
    int widest = 0;
    k->n = 0;
    if (strlcpy(k->label, label, sizeof(k->label)) >= sizeof(k->label))
        return false;
    if (rows != HINTS_NONE)
    {
        if (strlcpy(k->hint, hint, sizeof(k->hint)) >= sizeof(k->hint))
            return false;
        k->n = wrap(k->hint, small, room, k->lines, rows == HINTS_TWO ? 2 : 1,
                    &widest, NULL);
        if (k->n > 0 && !all_in(k->lines, k->n))
            return false;
    }
    if (seconds < 0)
        return true;
    char timed[sizeof(k->hint)];
    snprintf(timed, sizeof(timed), "%s (%d)", hint, seconds);
    if (rows == HINTS_TWO && k->n == 1
        && string_width(timed, strlen(timed), small) <= room)
    {
        strlcpy(k->hint, timed, sizeof(k->hint));
        widest = 0;
        k->n = wrap(k->hint, small, room, k->lines, 2, &widest, NULL);
    }
    else
        snprintf(k->label, sizeof(k->label), "%s (%d)", label, seconds);
    return true;
}

static int hint_pitch(void)
{
    return font_get(style.small)->height + 1;
}

static int key_h(void)
{
    return font_get(style.font)->height + 11;
}

/* the key w x h at x, y with its label, and its hint's lines under it */
static void draw_key(int x, int y, int w, int h, const struct part *part,
                     const struct key_text *k, unsigned colour)
{
    const int font = style.font, small = style.small;
    draw_part(x, y, w, h, style.key_radius > 0 ? style.key_radius : h / 2,
              part, false);
    const int len = strlen(k->label);
    draw_text(x + (w - string_width(k->label, len, font)) / 2,
              y + (h - font_get(font)->height + 1) / 2, k->label, len, font, colour);
    for (int i = 0; i < k->n; i++)
        draw_text(x + (w - k->lines[i].w) / 2, y + h + 4 + i * hint_pitch(),
                  k->lines[i].s, k->lines[i].len, small, style.hint);
}

#define KEY_W ((MAX_W - 2 * PAD_X - GAP) / 2)

/* The question's lines and its keys' texts with the hints in those rows:
   the popup's height, -1 for a question that doesn't go so, as one longer
   than the popup holds */
static struct key_text yes_key, no_key;
static int yesno_layout(const char *const *question, int count, int seconds,
                        bool yes_default, enum hint_rows rows,
                        struct line *lines, int *n)
{
    /* each of its lines broken on its own */
    text_buf[0] = '\0';
    for (int i = 0; i < count; i++)
    {
        if ((i && strlcat(text_buf, "\n", sizeof(text_buf)) >= sizeof(text_buf))
            || strlcat(text_buf, question[i], sizeof(text_buf)) >= sizeof(text_buf))
            return -1;
    }
    int widest = 0;
    *n = wrap_even(clean(text_buf, text_buf, sizeof(text_buf)), style.font,
                   lines, MAX_LINES, &widest);
    if (*n > 0 && !all_in(lines, *n))
        return -1;
    if (!key_text(&yes_key, str(LANG_SET_BOOL_YES), str(LANG_POPUP_YES_HINT),
                  yes_default ? seconds : -1, KEY_W, rows)
        || !key_text(&no_key, str(LANG_SET_BOOL_NO), str(LANG_POPUP_NO_HINT),
                     yes_default ? -1 : seconds, KEY_W, rows))
        return -1;
    /* in one row, wider than the keys: 4 px at least between the two */
    if (rows == HINTS_ONE && yes_key.n && no_key.n
        && yes_key.lines[0].w + no_key.lines[0].w > 2 * (KEY_W + GAP) - 8)
        return -1;
    int block = *n * line_pitch(style.font) + GAP + key_h();
    if (rows != HINTS_NONE)
        block += 4 + font_get(style.small)->height
                 + (MAX(MAX(yes_key.n, no_key.n), 1) - 1) * hint_pitch();
    return PAD_Y + block + PAD_Y;
}

/* The question laid out in the rows of hints that let it fit the screen,
   two, else one, else none: its height, -1 for one that fits in none,
   which is asked on its screen as before */
static int yesno_fit(const char *const *question, int count, int seconds,
                     bool yes_default, struct line *lines, int *n)
{
    for (int rows = HINTS_TWO; rows <= HINTS_NONE; rows++)
    {
        const int h = yesno_layout(question, count, seconds, yes_default,
                                   rows, lines, n);
        if (h > 0 && h <= ROOM_H)
            return h;
    }
    return -1;
}

bool popup_yesno_fits(const char *const *question, int count)
{
    style_make();
    struct line lines[MAX_LINES];
    int n;
    return yesno_fit(question, count, -1, true, lines, &n) > 0;
}

void popup_yesno(const char *const *question, int count, int seconds,
                 bool yes_default)
{
    style_make();
    const int font = style.font, pitch = line_pitch(font);
    struct line lines[MAX_LINES];
    int n;
    /* the rows popup_yesno_fits() found: the time left takes none */
    int h = yesno_fit(question, count, seconds, yes_default, lines, &n);
    if (h < 0)
        return;
    const int key_w = KEY_W;
    const int block = h - 2 * PAD_Y;
    int w = MAX_W, x, y;
    const bool again = panel_begin(&x, &y, &w, &h);
    const int top = y + (h - block) / 2;
    draw_lines(x, top, w, lines, n, font);
    const int key_y = top + n * pitch + GAP;
    const int key_x = x + (w - 2 * key_w - GAP) / 2;
    draw_key(key_x, key_y, key_w, key_h(), &style.yes, &yes_key, style.yes_text);
    draw_key(key_x + key_w + GAP, key_y, key_w, key_h(), &style.no, &no_key,
             style.no_text);
    panel_end(again, true);
}
#endif /* HAVE_POPUPS */
