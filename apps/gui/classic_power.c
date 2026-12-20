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

/* Classic's charging, USB and low-battery screens in the iPod classic's
   form, our own art (the mockups of charge-classic, round 3): a slate
   ground under a dark bar of the status bar's height, a glass battery
   between chrome caps with its reflection, an amber warning triangle, an
   orange disc with a dock connector. The same in light and dark Classic, as
   stock's are dark. Classic (7G)'s are these, with a stock iPod classic's
   sync arrows on the disc while the computer moves data, and its bar on
   the eject's, the car's and Updating Library's screens. Updating Library
   has those arrows on its disc, turning as its work goes on, in Classic
   and Classic (5G) too, and Classic's has that bar.

   All of it is drawn here into the frame buffer from classic_charge_art.h
   (themes/tools/make_classic_charge.py) but the bolts and the plug, its only
   masks: nothing is allocated, as these screens show while music plays,
   and the art reads nothing from the disk. Their text may read a glyph
   missing from a font's cache, but for the USB session, whose callers read
   each one in before the computer takes the disk, and Connect to Power,
   which reads none. A reflection reads back the rows just drawn. The
   triangle's, the "!"'s and the disc's edges are anti-aliased by their
   distance from a pixel's middle, the caps' and the terminal's corners by
   sampled tables. */

#include "config.h"

#ifdef USB_IPOD_IDENTITY
#include <stdbool.h>
#include <limits.h>
#include "system.h"
#include "lcd.h"
#include "font.h"
#include "lang.h"
#include "language.h"
#include "settings.h"
#include "viewport.h"
#include "ui_theme.h"
#include "usb_screen.h"
#include "volume_limit.h"
#include "classic_power.h"
#include "classic5g_power.h"
#include "power.h"
#include "classic_charge_art.h"
#include "fixedpoint.h"
#include <stdio.h>

extern void lcd_alpha_bitmap_part(const unsigned char *src, int src_x,
                                  int src_y, int stride, int x, int y,
                                  int width, int height);

/* a colour in sixteenths of its 8-bit levels, 0..4080 */
struct col { int r, g, b; };

static const struct col WHITE = { 4080, 4080, 4080 };
static const struct col BLACK = { 0, 0, 0 };

static struct col rgb(unsigned long v)
{
    return (struct col){ (int)((v >> 16) & 0xff) * 16, (int)((v >> 8) & 0xff) * 16,
                         (int)(v & 0xff) * 16 };
}

static inline int clamp(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static inline int iabs(int v)
{
    return v < 0 ? -v : v;
}

/* t of 4096 of the way from a to b */
static struct col mix(struct col a, struct col b, int t)
{
    t = clamp(t, 0, 4096);
    return (struct col){ (a.r * (4096 - t) + b.r * t + 2048) >> 12,
                         (a.g * (4096 - t) + b.g * t + 2048) >> 12,
                         (a.b * (4096 - t) + b.b * t + 2048) >> 12 };
}

/* c darkened to k of 256 */
static struct col darker(struct col c, int k)
{
    return (struct col){ (c.r * k + 128) >> 8, (c.g * k + 128) >> 8, (c.b * k + 128) >> 8 };
}

/* the colour at p of 4096 down a table of stops, linear between them */
static struct col stop_at(const struct cc_stop *s, int n, int p)
{
    const int x = clamp(p, 0, 4096) * 255; /* of 255 * 4096 */
    if (x <= s[0].p * 4096)
        return (struct col){ s[0].r * 16, s[0].g * 16, s[0].b * 16 };
    for (int i = 1; i < n; i++)
    {
        if (x <= s[i].p * 4096)
        {
            const struct col a = { s[i - 1].r * 16, s[i - 1].g * 16, s[i - 1].b * 16 };
            const struct col b = { s[i].r * 16, s[i].g * 16, s[i].b * 16 };
            return mix(a, b, (x - s[i - 1].p * 4096) / (s[i].p - s[i - 1].p));
        }
    }
    return (struct col){ s[n - 1].r * 16, s[n - 1].g * 16, s[n - 1].b * 16 };
}
#define STOP(table, p) stop_at(table, ARRAYLEN(table), p)

/* x of 4096 to one of cc_pow's powers, of 4096 */
static int power(int which, int x)
{
    const unsigned short *t = cc_pow[which];
    x = clamp(x, 0, 4096);
    const int i = x >> 8;
    if (i >= 16)
        return t[16];
    return t[i] + (((t[i + 1] - t[i]) * (x & 255) + 128) >> 8);
}

static unsigned int isqrt(unsigned int v)
{
    unsigned int r = 0, bit = 1u << 30;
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

/* n / 255 for any n, by the multiply GCC uses for it but at -Os, where it
   calls the library's division: three of those a pixel were a good part of
   these screens' time on the iPod */
static FORCE_INLINE unsigned int div255(unsigned int n)
{
    return (unsigned int)(((unsigned long long)n * 0x80808081u) >> 39);
}

/* clamp(n / (255 << shift), 0, max): a negative n's quotient is 0 or less */
static FORCE_INLINE int level565(int n, int shift, int max)
{
    if (n < 0)
        return 0;
    const int q = (int)div255((unsigned int)n >> shift);
    return q < max ? q : max;
}

/* the screen's colour nearest: of 4080, 255 << 4 */
static fb_data near565(struct col c)
{
    return FB_RGBPACK_LCD(level565(c.r * 31 + 2040, 4, 31),
                          level565(c.g * 63 + 2040, 4, 63),
                          level565(c.b * 31 + 2040, 4, 31));
}

/* or by a 4x4 ordered dither, a slow gradient without bands: of 130560,
   255 << 9 */
static const unsigned char bayer[16] = { 0, 8, 2, 10, 12, 4, 14, 6,
                                         3, 11, 1, 9, 15, 7, 13, 5 };

/* the threshold of pixel x, y's cell, of 130560 */
static inline int dither_at(int x, int y)
{
    return (2 * bayer[((y & 3) << 2) | (x & 3)] + 1) * 4080;
}

/* levels r, g, b of 4080 by threshold d */
static FORCE_INLINE fb_data dithered(int r, int g, int b, int d)
{
    return FB_RGBPACK_LCD(level565(r * 992 + d, 9, 31), level565(g * 2016 + d, 9, 63),
                          level565(b * 992 + d, 9, 31));
}

static fb_data dither565(struct col c, int x, int y)
{
    return dithered(c.r, c.g, c.b, dither_at(x, y));
}

static struct col unpack565(fb_data p)
{
    return (struct col){ FB_UNPACK_RED(p) * 16, FB_UNPACK_GREEN(p) * 16,
                         FB_UNPACK_BLUE(p) * 16 };
}

static struct col pixel(int x, int y)
{
    return unpack565(*FBADDR(x, y));
}

/* c over the pixel, a of 4096 of it */
static void blend(int x, int y, struct col c, int a)
{
    if (a <= 0 || x < 0 || y < 0 || x >= LCD_WIDTH || y >= LCD_HEIGHT)
        return;
    *FBADDR(x, y) = near565(a >= 4096 ? c : mix(pixel(x, y), c, a));
}

static void fill(int x, int y, int w, int h, struct col c)
{
    const fb_data v = near565(c);
    for (int r = y; r < y + h; r++)
    {
        fb_data *p = FBADDR(x, r);
        for (int i = 0; i < w; i++)
            p[i] = v;
    }
}

/* ---------------------------------------------------------------- frame */

/* The slate ground, under a bar of top rows or none: the middle column's
   colour, the sides darker toward the top, by up to 25 levels there and 3
   at the foot, the more the nearer the edge; dithered. A row's part worked
   out once (ground_row()), then each pixel's (ground_px()) */
struct ground_row
{
    struct col mid;
    int levels;
    int d[4]; /* the dither's thresholds of its columns, by x & 3 */
};

/* 1 - (1 - d^2)^1.5 of 4096, d a column's distance from the middle, of
   LCD_WIDTH - 1 half columns; made at the first ground's first row */
static short ground_side[LCD_WIDTH / 2];
static bool ground_side_made;

static void ground_row(struct ground_row *g, int top, int y)
{
    if (!ground_side_made)
    {
        const int half = LCD_WIDTH - 1;
        for (int i = 0; i < LCD_WIDTH / 2; i++)
        {
            const int a = 2 * i + 1;
            ground_side[i] = 4096 - power(CC_POW_1_5, 4096 - a * a * 4096 / (half * half));
        }
        ground_side_made = true;
    }
    const int v = (y - top) * 4096 / (LCD_HEIGHT - 1 - top);
    g->mid = STOP(cc_ground, v);
    g->levels = 16 * CC_GROUND_SIDE_FOOT
        + ((16 * (CC_GROUND_SIDE_TOP - CC_GROUND_SIDE_FOOT)
            * power(CC_POW_1_6, 4096 - v) + 2048) >> 12);
    for (int i = 0; i < 4; i++)
        g->d[i] = dither_at(i, y);
}

static FORCE_INLINE fb_data ground_px(const struct ground_row *g, int x)
{
    const int k = (g->levels * ground_side[(iabs(2 * x - (LCD_WIDTH - 1)) - 1) >> 1]
                   + 2048) >> 12;
    return dithered(g->mid.r - ((k * 243 + 128) >> 8), g->mid.g - k,
                    g->mid.b - ((k * 269 + 128) >> 8), g->d[x & 3]);
}

/* the ground of the rectangle */
static void ground(int top, int x0, int y0, int w, int h)
{
    for (int y = y0; y < y0 + h; y++)
    {
        struct ground_row g;
        ground_row(&g, top, y);
        fb_data *p = FBADDR(x0, y);
        for (int x = x0; x < x0 + w; x++)
            *p++ = ground_px(&g, x);
    }
}

/* the bar's rows across the columns given: a light top row, a gradient
   down to a dark foot row */
static void bar(int x0, int w)
{
    for (int y = 0; y < CC_BAR_H; y++)
    {
        const struct col c = y == 0 ? rgb(CC_BAR_TOP)
            : y == CC_BAR_H - 1 ? rgb(CC_BAR_FOOT)
            : mix(rgb(CC_BAR_FROM), rgb(CC_BAR_TO), (y - 1) * 4096 / MAX(1, CC_BAR_H - 3));
        fill(x0, y, w, 1, c);
    }
}

/* at x, y as given in every language: the whole screen's viewport is
   aligned right in Arabic and Hebrew, which would mirror x, and the art
   isn't mirrored */
static void text(const char *s, int font, int x, int y, unsigned long ink)
{
    struct viewport *vp = lcd_current_viewport;
    const unsigned int flags = vp->flags;
    vp->flags &= ~VP_FLAG_ALIGNMENT_MASK;
    lcd_setfont(font);
    lcd_set_drawmode(DRMODE_FG);
    lcd_set_foreground(LCD_RGBPACK((ink >> 16) & 0xff, (ink >> 8) & 0xff, ink & 0xff));
    lcd_putsxy(x, y, (const unsigned char *)s);
    lcd_set_drawmode(DRMODE_SOLID);
    vp->flags = flags;
}

/* about the screen's middle, as the mockups placed it */
static void text_centred(const char *s, int font, int y, unsigned long ink)
{
    int width;
    font_getstringsize(s, &width, NULL, font);
    text(s, font, LCD_WIDTH / 2 - width / 2, y, ink);
}

/* a reflection's row: the source row's pixels from x0 to x1 over the
   destination row's, a of 4096 of them */
static void mirror_row(int src, int dst, int x0, int x1, int a)
{
    if (dst >= LCD_HEIGHT)
        return;
    for (int x = MAX(0, x0); x <= MIN(LCD_WIDTH - 1, x1); x++)
        *FBADDR(x, dst) = dither565(mix(pixel(x, dst), pixel(x, src), a), x, dst);
}

/* the strength of a reflection's row k of rows: from a0 of 4096 to none */
static int fade(int a0, int k, int rows)
{
    return (a0 * power(CC_POW_1_25, 4096 - (2 * k + 1) * 2048 / rows) + 2048) >> 12;
}

/* -------------------------------------------------------------- battery */

enum sign { SIGN_NONE, SIGN_BOLT, SIGN_PLUG };

#define GLASS_X0 (CC_BX + CC_CAP)            /* the glass seen between the caps */
#define GLASS_X1 (CC_BX + CC_BW - CC_CAP - 1)
#define TERM_Y   (CC_BY + (CC_BH - CC_TH) / 2)
#define REFL_END (CC_BY + CC_BH + CC_REFL_GAP + CC_REFL_ROWS) /* the row under it */

/* the first column past the fill, of 3 columns at least; a full one green
   under the caps too, an empty one grey */
static int fill_end(int level, bool low)
{
    const int room = GLASS_X1 - GLASS_X0 + 1;
    int end = GLASS_X0 + (low ? CC_SLIVER
                          : level > 0 ? MAX(3, (MIN(level, 100) * room + 50) / 100) : 0);
    end = MIN(end, GLASS_X1 + 1);
    if (end == GLASS_X1 + 1)
        return CC_BX + CC_BW;
    if (end == GLASS_X0)
        return CC_BX;
    return end;
}

/* coverage, of 64, of pixel lx, ly of a w x h box, its corners rounded by
   the table's radius r; its left ones square where left is false */
static int rounded(int lx, int ly, int w, int h, int r, const unsigned char *corner, bool left)
{
    int cx, cy;
    if (lx < r && left)
        cx = lx;
    else if (lx >= w - r)
        cx = w - 1 - lx;
    else
        return 64;
    if (ly < r)
        cy = ly;
    else if (ly >= h - r)
        cy = h - 1 - ly;
    else
        return 64;
    return corner[cy * r + cx];
}

/* The battery: the glass a row at a time, green or the red sliver to end
   with a lit edge and its shadow, then grey; chrome caps, their columns
   shaded and corners rounded, and the terminal; its reflection, then the
   sign, which isn't reflected */
static void battery(int end, bool red, enum sign sign)
{
    const int X = CC_BX, Y = CC_BY, BW = CC_BW, BH = CC_BH;
    const bool edge = GLASS_X0 < end && end <= GLASS_X1;
    for (int i = 0; i < BH; i++)
    {
        const int p = i * 4096 / (BH - 1);
        const struct col g = red ? STOP(cc_red_glass, p) : STOP(cc_green, p);
        const struct col e = STOP(cc_grey, p);
        fb_data *row = FBADDR(0, Y + i);
        for (int x = X + 2; x < X + BW - 2; x++)
        {
            struct col c = x < end ? g : e;
            if (edge && x == end - 1)
                c = mix(c, WHITE, 901);    /* 0.22 toward white */
            else if (edge && x == end)
                c = darker(c, 189);        /* 0.74 */
            row[x] = near565(c);
        }
    }
    const int cy0 = Y + 1, ch = BH - 2;
    for (int i = 0; i < ch; i++)
    {
        const struct col c = STOP(cc_chrome, i * 4096 / (ch - 1));
        for (int k = 0; k < CC_CAP; k++)
        {
            /* the left cap's column k and the right's mirrored */
            const int a = rounded(k, i, CC_CAP, ch, CC_CAP_R, cc_cap_corner, true) << 6;
            const struct col s = darker(c, cc_cap_shade[k]);
            blend(X + k, cy0 + i, s, a);
            blend(X + BW - 1 - k, cy0 + i, s, a);
        }
    }
    for (int i = 0; i < CC_TH; i++)
    {
        const struct col c = STOP(cc_chrome, i * 4096 / (CC_TH - 1));
        for (int k = 0; k < CC_TW; k++)
            blend(X + BW + k, TERM_Y + i, darker(c, cc_term_shade[k]),
                  rounded(k, i, CC_TW, CC_TH, CC_TERM_R, cc_term_corner, false) << 6);
    }
    const int foot = Y + BH - 1;
    for (int k = 0; k < CC_REFL_ROWS; k++)
    {
        const int src = foot - k;
        const bool term = src >= TERM_Y && src < TERM_Y + CC_TH;
        mirror_row(src, foot + 1 + CC_REFL_GAP + k, X, X + BW - 1 + (term ? CC_TW : 0),
                   fade(CC_REFL_A, k, CC_REFL_ROWS));
    }
    if (sign == SIGN_NONE)
        return;
    lcd_set_drawmode(DRMODE_FG);
    lcd_set_foreground(LCD_BLACK);
    if (sign == SIGN_BOLT)
        lcd_alpha_bitmap_part(cc_bolt_alpha, 0, 0, CC_BOLT_W, CC_BOLT_X, CC_BOLT_Y,
                              CC_BOLT_W, CC_BOLT_H);
    else
        lcd_alpha_bitmap_part(cc_plug_alpha, 0, 0, CC_PLUG_W, CC_PLUG_X, CC_PLUG_Y,
                              CC_PLUG_W, CC_PLUG_H);
    lcd_set_drawmode(DRMODE_SOLID);
}

/* -------------------------------------------------------------- warning */

/* The distance, in 64ths of a pixel, from a point's to a triangle grown
   by r, negative inside: t its corners (Q6) each with its edge's outward
   normal (of 16384) to the next */
static int tri_distance(const int *t, int r, int px, int py)
{
    int d[3];
    bool out = false;
    for (int i = 0; i < 3; i++)
    {
        const int *e = t + 4 * i;
        d[i] = (e[2] * (px - e[0]) + e[3] * (py - e[1])) / 16384;
        out |= d[i] > 0;
    }
    if (!out)
        return MAX(MAX(d[0], d[1]), d[2]) - r;
    int best = INT_MAX;
    for (int i = 0; i < 3; i++)
    {
        const int *e = t + 4 * i, *f = t + 4 * ((i + 1) % 3);
        const int ex = f[0] - e[0], ey = f[1] - e[1], wx = px - e[0], wy = py - e[1];
        const int along = ex * wx + ey * wy;
        int dist;
        if (along <= 0)
            dist = isqrt(wx * wx + wy * wy);
        else if (along >= ex * ex + ey * ey)
            dist = isqrt((px - f[0]) * (px - f[0]) + (py - f[1]) * (py - f[1]));
        else
            dist = iabs(d[i]);
        best = MIN(best, dist);
    }
    return best - r;
}

/* the "!": a bar narrowing down with round ends, and a dot */
static int mark_distance(int px, int py)
{
    const int dx = iabs(px - CC_TRI_CX), bar_top = CC_MARK_TOP - CC_MARK_WT / 2;
    int s;
    if (py < CC_MARK_TOP)
        s = (int)isqrt(dx * dx + (py - CC_MARK_TOP) * (py - CC_MARK_TOP)) - CC_MARK_WT / 2;
    else if (py > CC_MARK_FOOT)
        s = (int)isqrt(dx * dx + (py - CC_MARK_FOOT) * (py - CC_MARK_FOOT)) - CC_MARK_WB / 2;
    else
    {
        const int f = (py - bar_top) * 4096 / (CC_MARK_FOOT - bar_top);
        s = dx - (CC_MARK_WT * 4096 + (CC_MARK_WB - CC_MARK_WT) * f) / 8192;
    }
    const int dy = py - CC_MARK_DOT_Y;
    return MIN(s, (int)isqrt(dx * dx + dy * dy) - CC_MARK_DOT_R);
}

/* a pixel's coverage, of 64, by what is d (Q6) from its middle */
static inline int covered(int d)
{
    return clamp(32 - d, 0, 64);
}

/* The amber warning triangle in front of the battery's left end: a dark
   outline round it, a pale gloss over its upper left, golden yellow under
   it to a dark gold base, a light bevel down its left side, a white "!"
   over a golden-brown halo; then its reflection, ending before the row
   limit */
static void warning(int limit)
{
    const int x0 = (CC_TRI_CX - CC_TRI_W / 2) / 64 - 3, x1 = (CC_TRI_CX + CC_TRI_W / 2) / 64 + 3;
    const int y0 = CC_TRI_APEX / 64 - 2, y1 = CC_TRI_BASE + 2;
    const int foot = CC_TRI_BASE + 1; /* the reflection's first source row */
    const int rows = MAX(0, MIN(CC_TRI_REFL_ROWS, limit - (foot + 1)));
    short left[CC_TRI_REFL_ROWS], right[CC_TRI_REFL_ROWS];
    const struct col outline = rgb(CC_TRI_OUTLINE), bevel = rgb(CC_TRI_BEVEL);
    for (int i = 0; i < CC_TRI_REFL_ROWS; i++)
        left[i] = right[i] = -1;
    for (int y = y0; y <= y1; y++)
    {
        const int py = y * 64 + 32;
        const int p = (py - CC_TRI_TOP) * 4096 / CC_TRI_HEIGHT;
        const struct col gloss = STOP(cc_tri_gloss, p), body = STOP(cc_tri_body, p);
        const int k = foot - y; /* this row's in the reflection */
        for (int x = x0; x <= x1; x++)
        {
            const int px = x * 64 + 32;
            const int ao = covered(tri_distance(cc_tri_outer, CC_TRI_OUTER_R, px, py));
            if (!ao)
                continue;
            if (k >= 0 && k < CC_TRI_REFL_ROWS)
            {
                if (left[k] < 0)
                    left[k] = x;
                right[k] = x;
            }
            blend(x, y, outline, ao * 48); /* 0.75 */
            const int a = covered(tri_distance(cc_tri_inner, CC_TRI_INNER_R, px, py));
            if (!a)
                continue;
            /* the gloss over the line from the left side at 0.66 of the
               height to the right side at 0.33 */
            struct col c = (py - CC_GLOSS_Y0) * (CC_GLOSS_X1 - CC_GLOSS_X0)
                           < (CC_GLOSS_Y1 - CC_GLOSS_Y0) * (px - CC_GLOSS_X0) ? gloss : body;
            /* within 1.6 px of the sharp outline's left side, under its
               top 0.15 */
            if (p > 614 && ((px - CC_TRI_CX) * 2 * CC_TRI_H + (py - CC_TRI_APEX) * CC_TRI_W) * 10
                           < 1024 * 2 * CC_TRI_H)
                c = mix(c, bevel, 2253); /* 0.55 */
            blend(x, y, c, a << 6);
        }
    }
    const struct col halo = rgb(CC_MARK_HALO);
    const int mx0 = (CC_TRI_CX - CC_MARK_WT) / 64 - 3, mx1 = (CC_TRI_CX + CC_MARK_WT) / 64 + 3;
    for (int y = (CC_MARK_TOP - CC_MARK_WT) / 64 - 3;
         y <= (CC_MARK_DOT_Y + CC_MARK_DOT_R) / 64 + 3; y++)
    {
        for (int x = mx0; x <= mx1; x++)
        {
            const int s = mark_distance(x * 64 + 32, y * 64 + 32);
            blend(x, y, halo, covered(s - 64) * 24); /* grown by 1 px, 0.38 */
            blend(x, y, WHITE, covered(s) << 6);
        }
    }
    /* shortened, it fades out over its own rows */
    for (int k = 0; k < rows; k++)
    {
        if (left[k] >= 0)
            mirror_row(foot - k, foot + 1 + k, left[k], right[k],
                       fade(CC_TRI_REFL_A, k, rows));
    }
}

/* ------------------------------------------------------------ USB parts */

/* the disc's colour at p of 4096 down it: the gloss, eased into the
   orange over 0.21..0.27 */
static struct col disc_colour(int p)
{
    const int lo = 860, hi = 1106;
    if (p < lo)
        return STOP(cc_disc_gloss, p);
    if (p > hi)
        return STOP(cc_orange, p);
    return mix(STOP(cc_disc_gloss, p), STOP(cc_orange, p), (p - lo) * 4096 / (hi - lo));
}

/* row y's of the disc whose middle is at row middle */
static struct col disc_at(int middle, int y)
{
    return disc_colour((y * 64 + 32 - (middle - CC_DISC_R) * 64) * 4096
                       / (2 * CC_DISC_R * 64));
}

/* The orange disc, its middle at mx, my: a soft shadow a little low, a thin
   dark line round it, a colour a row, a light ring at its edge and a rim
   light round its lower half. A distance d is isqrt(q), q its square, so
   d <= k exactly where q < (k + 1)^2: q alone tells the pixels each part
   leaves alone, and those that are their row's colour alone, the root
   taken only for the rest */
static void disc(int mx, int my)
{
    const int cx = mx * 64, cy = my * 64, r = CC_DISC_R * 64;
    const int x0 = mx - CC_DISC_R - 9, x1 = mx + CC_DISC_R + 9;
    const int y0 = my - CC_DISC_R - 4, y1 = my + CC_DISC_R + 10;
    const struct col edge = rgb(CC_DISC_EDGE), ring = rgb(CC_RING_LIGHT), rim = rgb(CC_RIM_LIGHT);
    /* the shadow's ring, past r - 128 and short of r + its spread */
    const int shadow_in = (r - 127) * (r - 127);
    const int shadow_out = (r + CC_DISC_SPREAD) * (r + CC_DISC_SPREAD);
    for (int y = y0; y <= y1; y++)
    {
        for (int x = x0; x <= x1; x++)
        {
            const int dx = x * 64 + 32 - cx, dy = y * 64 + 32 - cy - CC_DISC_DROP;
            const int q = dx * dx + dy * dy;
            if (q < shadow_in || q >= shadow_out)
                continue;
            const int d = isqrt(q);
            const int f = 4096 - (d - r + 64) * 4096 / (CC_DISC_SPREAD + 64);
            blend(x, y, BLACK, (1393 * power(CC_POW_1_6, f) + 2048) >> 12); /* 0.34 */
        }
    }
    /* none of it from r + 96 out; from deep in, at least 32 and the ring's
       and in the lower half the rim's widths inside the edge, nothing but
       the row's colour: no line, the whole pixel, the lights' powers of 0 */
    const int outside = (r + 96) * (r + 96);
    for (int y = y0; y <= y1; y++)
    {
        const int dy = y * 64 + 32 - cy;
        const struct col row = disc_at(my, y);
        const int low = dy * 4096 / r; /* 0 at the middle, 4096 at the foot */
        const int deep = r - MAX(32, MAX(CC_DISC_RING, low > 0 ? CC_DISC_RIM : 0)) + 1;
        const int inside = deep * deep;
        const fb_data plain = near565(row);
        for (int x = x0; x <= x1; x++)
        {
            const int dx = x * 64 + 32 - cx;
            const int q = dx * dx + dy * dy;
            if (q >= outside)
                continue;
            if (q < inside)
            {
                if (x >= 0 && y >= 0 && x < LCD_WIDTH && y < LCD_HEIGHT)
                    *FBADDR(x, y) = plain;
                continue;
            }
            const int d = isqrt(q);
            /* the line: 1 px outside the edge */
            blend(x, y, edge, (covered(MAX(r - d, d - r - 64)) * 1843) >> 6); /* 0.45 */
            const int a = covered(d - r);
            if (!a)
                continue;
            struct col c = mix(row, ring, (2458 * power(CC_POW_1_2,
                                   4096 - (r - d) * 4096 / CC_DISC_RING) + 2048) >> 12);
            if (low > 0)
                c = mix(c, rim, (int)((2540LL * power(CC_POW_1_5, 4096 - (r - d) * 4096 / CC_DISC_RIM)
                                       * MIN(4096, low * 13 / 10)) >> 24));
            blend(x, y, c, a << 6);
        }
    }
}

static void conn_fill(int x, int y, int w, int h)
{
    fill(x, y, w, h, rgb(CC_CONN_INK));
}

/* The 30-pin dock connector seen from above, in black on the disc: its tip
   with a lit top edge and its sides drawn in, the head with its slot, the
   collar, and the cable or, once it may be unplugged, an arrow down */
static void connector(bool arrow)
{
    const struct col ink = rgb(CC_CONN_INK);
    conn_fill(CC_TIP_X, CC_TIP_Y, CC_TIP_W, CC_TIP_H);
    for (int x = CC_TIP_X + 1; x < CC_TIP_X + CC_TIP_W - 1; x++)
        blend(x, CC_TIP_Y - 1, mix(disc_at(CC_DISC_CY, CC_TIP_Y - 1), WHITE, 2253), 3277); /* .55, .8 */
    for (int y = CC_TIP_Y + 1; y < CC_TIP_Y + CC_TIP_H; y++)
    {
        const fb_data side = near565(mix(ink, disc_at(CC_DISC_CY, y), 1638)); /* 0.40 */
        *FBADDR(CC_TIP_X + CC_TIP_SIDE, y) = side;
        *FBADDR(CC_TIP_X + CC_TIP_W - 1 - CC_TIP_SIDE, y) = side;
    }
    conn_fill(CC_HEAD_X, CC_HEAD_Y, CC_HEAD_W, CC_HEAD_H);
    /* the slot: an outline without corners in the disc's colour half
       through, a line in its middle */
    const struct col line = mix(disc_at(CC_DISC_CY, CC_SLOT_Y + CC_SLOT_H / 2), ink, 1434); /* 0.35 */
    fill(CC_SLOT_X + 1, CC_SLOT_Y, CC_SLOT_W - 2, 1, line);
    fill(CC_SLOT_X + 1, CC_SLOT_Y + CC_SLOT_H - 1, CC_SLOT_W - 2, 1, line);
    fill(CC_SLOT_X, CC_SLOT_Y + 1, 1, CC_SLOT_H - 2, line);
    fill(CC_SLOT_X + CC_SLOT_W - 1, CC_SLOT_Y + 1, 1, CC_SLOT_H - 2, line);
    fill(CC_DISC_CX - CC_SLOT_MID_W / 2, CC_SLOT_Y + CC_SLOT_H / 2, CC_SLOT_MID_W, 1,
         mix(line, ink, 1229)); /* 0.3 */
    conn_fill(CC_COLLAR_X, CC_COLLAR_Y, CC_COLLAR_W, CC_COLLAR_H);
    if (!arrow)
    {
        conn_fill(CC_CABLE_X, CC_CABLE_Y, CC_CABLE_W, CC_CABLE_H);
        return;
    }
    conn_fill(CC_SHAFT_X, CC_SHAFT_Y, CC_SHAFT_W, CC_SHAFT_H);
    /* the arrow's head, 4x4 samples a pixel: its axis the middle of the
       connector's column */
    const int axis = CC_DISC_CX * 64 + 32, h6 = CC_ARROW_H * 64;
    for (int y = CC_ARROW_Y; y < CC_ARROW_Y + CC_ARROW_H; y++)
    {
        for (int x = (axis - CC_ARROW_W / 2) / 64 - 1; x <= (axis + CC_ARROW_W / 2) / 64 + 1; x++)
        {
            int n = 0;
            for (int sy = 0; sy < 4; sy++)
            {
                const int t = y * 64 + sy * 16 + 8 - CC_ARROW_Y * 64;
                for (int sx = 0; sx < 4; sx++)
                    n += iabs(x * 64 + sx * 16 + 8 - axis) * 2 * h6 <= CC_ARROW_W * (h6 - t);
            }
            blend(x, y, ink, n << 8);
        }
    }
}

/* Classic (7G)'s sync arrows, a stock iPod classic's, measured on its user
   guide's picture and the owner's video of one (2849): two arcs of a ring,
   each with its tail cut square and a right-angled head, the one the other
   turned half round, flat in the connector's black, turned clockwise by
   CLASSIC_SYNC_STEPS steps a half turn. On the Video, as the guide's disc
   of 47.5 px: the ring 20 to 28.3 px from the middle; the upper arrow's
   tail cut 2.2 px over the middle's row; its head's corner 27.5 px right
   and 5.2 px up, its legs along the row and the column, its base along a
   line 1.68 px from the middle, its normal (0.653, 0.757). In Q6, scaled
   to the disc's radius on the photo */
#define SYNC_PX(hundredths) ((hundredths) * 64 * CC_DISC_R / 4700)
#define SYNC_R_IN   SYNC_PX(2000)
#define SYNC_R_OUT  SYNC_PX(2830)
#define SYNC_TAIL   SYNC_PX(220)
#define SYNC_HEAD_U SYNC_PX(2750)
#define SYNC_HEAD_V SYNC_PX(-520)
#define SYNC_BASE   SYNC_PX(168)
#define SYNC_NU     2675 /* Q12 */
#define SYNC_NV     3101
/* the columns and rows from the middle that the arrows, and the dock
   connector, keep within, and the anti-aliasing's pixel */
#define SYNC_REACH  ((37 * CC_DISC_R + 46) / 47)

/* The coverage, of 64, of the pixel whose middle is a point Q6 from the
   middle in the arrows' own turn: covered() of its distance from the arrows
   (Q6, negative inside), the lesser of the upper arrow's and the lower's,
   which is the upper's at the point turned half round. An arrow's distance
   is the lesser of its head's and its body's, the body a pixel past the
   head's base, which the head meets there without a seam, and the greater
   of the ring's and its two ends', the tail and that base. As covered()
   goes down with the distance, the coverage is the greater of the heads'
   and the lesser of the ring's and the ends', each worked out alone: the
   ring's, the only root, only where the others leave it to matter, and
   there by rho's square but where the ring's edges cross the pixel (as in
   disc()) */
#define SYNC_RING_IN0  ((SYNC_R_IN - 31) * (SYNC_R_IN - 31))   /* rho <= R_IN - 32 under it */
#define SYNC_RING_IN1  ((SYNC_R_IN + 32) * (SYNC_R_IN + 32))   /* rho >= R_IN + 32 from it */
#define SYNC_RING_OUT0 ((SYNC_R_OUT - 31) * (SYNC_R_OUT - 31)) /* rho <= R_OUT - 32 under it */
#define SYNC_RING_OUT1 ((SYNC_R_OUT + 32) * (SYNC_R_OUT + 32)) /* rho >= R_OUT + 32 from it */

static int sync_arrows_cover(int u, int v)
{
    /* past the upper arrow's head's base by t - SYNC_BASE, the lower's by
       -t - SYNC_BASE: C's division of a sum negated is the quotient negated */
    const int t = (SYNC_NU * u + SYNC_NV * v) / 4096;
    const int heads = MIN(MAX(MAX(u - SYNC_HEAD_U, v - SYNC_HEAD_V), SYNC_BASE - t),
                          MAX(MAX(-u - SYNC_HEAD_U, -v - SYNC_HEAD_V), SYNC_BASE + t));
    const int by_heads = covered(heads);
    if (by_heads >= 64)
        return 64;
    const int ends = MIN(MAX(v + SYNC_TAIL, t - SYNC_BASE - 64),
                         MAX(-v + SYNC_TAIL, -t - SYNC_BASE - 64));
    const int by_ends = covered(ends);
    if (by_ends <= by_heads)
        return by_heads;
    const int q = u * u + v * v;
    int by_ring;
    if (q < SYNC_RING_IN0 || q >= SYNC_RING_OUT1)
        by_ring = 0;
    else if (q >= SYNC_RING_IN1 && q < SYNC_RING_OUT0)
        by_ring = 64;
    else
    {
        const int rho = isqrt(q);
        by_ring = covered(MAX(SYNC_R_IN - rho, rho - SYNC_R_OUT));
    }
    return MAX(by_heads, MIN(by_ring, by_ends));
}

/* both arrows turned clockwise to the step, over the middle of the disc
   whose middle is at mx, my; each pixel's point turned summed from the one
   before it in the row, the same sums as its own products */
static void sync_arrows(int mx, int my, int step)
{
    const int deg = step * 180 / CLASSIC_SYNC_STEPS;
    const long c = fp14_cos(deg), s = fp14_sin(deg);
    const struct col ink = rgb(CC_CONN_INK);
    const fb_data solid = near565(ink);
    const int x0 = MAX(0, mx - SYNC_REACH), x1 = MIN(LCD_WIDTH, mx + SYNC_REACH);
    const int y1 = MIN(LCD_HEIGHT, my + SYNC_REACH);
    for (int y = MAX(0, my - SYNC_REACH); y < y1; y++)
    {
        const int dy = y * 64 + 32 - my * 64, dx = x0 * 64 + 32 - mx * 64;
        long along = dx * c + dy * s, down = dy * c - dx * s;
        fb_data *p = FBADDR(x0, y);
        for (int x = x0; x < x1; x++, p++, along += 64 * c, down -= 64 * s)
        {
            const int a = sync_arrows_cover((int)(along >> 14), (int)(down >> 14));
            if (a >= 64)
                *p = solid;
            else if (a > 0)
                *p = near565(mix(unpack565(*p), ink, a << 6));
        }
    }
}

/* The middle of the disc whose middle is at mx, my, as disc() draws it,
   each row its colour, the ring and rim lights far from there: within
   SYNC_REACH of the middle, what the connector and the arrows draw over */
static void disc_middle(int mx, int my)
{
    const int r = SYNC_REACH * 64;
    for (int y = my - SYNC_REACH; y < my + SYNC_REACH; y++)
    {
        const int dy = y * 64 + 32 - my * 64;
        const int half = ((int)isqrt(r * r - dy * dy) + 32) / 64;
        fill(mx - half, y, 2 * half, 1, disc_at(my, y));
    }
}

/* the middle of the disc of the last of Classic's USB screens, its car's
   and its Updating Library's drawn here, which may be raised or Classic
   (5G)'s, for classic_usb_disc_redraw() to draw again: not of a screen drawn
   since without it, as Classic (5G)'s USB screen or the charging screen */
static int disc_mx = CC_DISC_CX, disc_my = CC_DISC_CY;

bool classic7g_power(void)
{
#ifdef UI_CLASSIC_7G
    return global_settings.ui_theme == UI_THEME_CLASSIC;
#else
    return false;
#endif
}

/* Battery Percentage's level left of the bar's battery, as Classic's
   skins have it beside theirs (make_classic7g_theme.py bar_lines()): its
   last column PCT_GAP before the battery's first, its digits' ink in the
   middle of the battery's rows, in the title's ink; 14-Inter-Bold's digits
   on its rows 3-10, 12-Inter-SemiBold's, the photo's, on 2-8. As
   classic_usb_pct() set it: the text, "" none, its font and its room's
   left, the battery's without the setting */
#define PCT_GAP 3
#ifdef UI_220X176
#define PCT_Y (CC_ICON_Y + (CC_ICON_H - 7) / 2 - 2)
#else
#define PCT_Y (CC_ICON_Y + (CC_ICON_H - 8) / 2 - 3)
#endif
static char pct_text[12];
static int pct_font = FONT_UI, pct_left = CC_ICON_X;

int classic_usb_pct_left(int font)
{
    int width;
    font_getstringsize("100%", &width, NULL, font);
    return CC_ICON_X - PCT_GAP - width;
}

void classic_usb_pct(int level, int font)
{
    pct_text[0] = '\0';
    pct_left = CC_ICON_X;
    if (font < 0)
        return;
    pct_font = font;
    pct_left = classic_usb_pct_left(font);
    if (level >= 0)
        snprintf(pct_text, sizeof(pct_text), "%d%%", MIN(level, 100));
}

/* the bar's light battery: its outline, its terminal, the level; on the
   charger as the menus' bar has it (ipod_battery_frame()): charging, its
   inside to the level's step of twenty with the bolt cut out of it and,
   past it, the bolt, as Classic (7G)'s Settings bar's battery, the last
   step full with the bolt till the charge is done; charged, full */
#define ICON_IN_W   (CC_ICON_W - 4)
#define ICON_IN_H   (CC_ICON_H - 4)
#define ICON_STEPS  20

int classic_usb_icon_left(void)
{
    return CC_ICON_X;
}

/* the columns the level fills off the charger */
static int icon_fill(int level)
{
    return MAX(1, (ICON_IN_W * clamp(level, 0, 100) + 50) / 100);
}

int classic_usb_icon_look(int level)
{
    return charger_inserted() ? ICON_IN_W + 1 + ipod_battery_frame() : icon_fill(level);
}

static void icon_charging(int step)
{
    const int cols = MIN(step, ICON_STEPS) * ICON_IN_W / ICON_STEPS;
    const struct col ink = rgb(CC_ICON_FILL);
    for (int y = 0; y < ICON_IN_H; y++)
    {
        for (int x = 0; x < ICON_IN_W; x++)
        {
            const int i = y * ICON_IN_W + x;
            const unsigned char *m = x < cols ? cc_icon_charge_alpha : cc_icon_bolt_alpha;
            const int a = 15 - ((m[i >> 1] >> ((i & 1) << 2)) & 15);
            blend(CC_ICON_X + 2 + x, CC_ICON_Y + 2 + y, ink, a * 4096 / 15);
        }
    }
}

/* and the percentage left of it, if any */
static void icon(int level)
{
    const struct col line = rgb(CC_ICON_LINE);
    fill(CC_ICON_X, CC_ICON_Y, CC_ICON_W, 1, line);
    fill(CC_ICON_X, CC_ICON_Y + CC_ICON_H - 1, CC_ICON_W, 1, line);
    fill(CC_ICON_X, CC_ICON_Y, 1, CC_ICON_H, line);
    fill(CC_ICON_X + CC_ICON_W - 1, CC_ICON_Y, 1, CC_ICON_H, line);
    fill(CC_ICON_X + CC_ICON_W, CC_ICON_Y + (CC_ICON_H - CC_ICON_TH) / 2, CC_ICON_TW,
         CC_ICON_TH, line);
    const int frame = charger_inserted() ? ipod_battery_frame() : -1;
    if (frame > 0)
        icon_charging(frame - 1);
    else
        fill(CC_ICON_X + 2, CC_ICON_Y + 2, frame == 0 ? ICON_IN_W : icon_fill(level), ICON_IN_H,
             rgb(CC_ICON_FILL));
    if (pct_text[0])
    {
        int width;
        font_getstringsize(pct_text, &width, NULL, pct_font);
        text(pct_text, pct_font, CC_ICON_X - PCT_GAP - width, PCT_Y, CC_TITLE_INK);
    }
}

/* ------------------------------------------------------------- screens */

void classic_charge_draw(const char *title, int title_font, bool charging, int level,
                         bool low, const char *words, int words_font)
{
    cpu_boost(true);
    ground(CC_BAR_H, 0, CC_BAR_H, LCD_WIDTH, LCD_HEIGHT - CC_BAR_H);
    bar(0, LCD_WIDTH);
    text_centred(title, title_font, CC_TITLE_Y, CC_TITLE_INK);
    const int words_top = words ? CC_WORDS_MID - font_get(words_font)->height / 2 : LCD_HEIGHT;
    if (low)
    {
        battery(fill_end(0, true), true, SIGN_NONE);
        warning(words_top);
    }
    else if (charging)
        battery(fill_end(level, false), false, SIGN_BOLT);
    else
        battery(fill_end(100, false), false, SIGN_PLUG);
    if (words)
        text_centred(words, words_font, words_top, CC_WORDS_INK);
    cpu_boost(false);
}

void classic_charge_redraw(int level)
{
    ground(CC_BAR_H, CC_BX, CC_BY, CC_BW + CC_TW, REFL_END - CC_BY);
    battery(fill_end(level, false), false, SIGN_BOLT);
    lcd_update_rect(CC_BX, CC_BY, CC_BW + CC_TW, REFL_END - CC_BY);
}

void classic_usb_draw(const char *name, int name_font, int name_x, int level, bool ejected,
                      int arrows, const char *head, int head_font, const char *sub,
                      int sub_font)
{
    cpu_boost(true);
    ground(CC_BAR_H, 0, CC_BAR_H, LCD_WIDTH, LCD_HEIGHT - CC_BAR_H);
    bar(0, LCD_WIDTH);
    text(name, name_font, name_x, CC_TITLE_Y, CC_TITLE_INK);
    icon(level);
    disc_mx = CC_DISC_CX;
    disc_my = CC_DISC_CY;
    disc(CC_DISC_CX, CC_DISC_CY);
    if (arrows >= 0)
        sync_arrows(CC_DISC_CX, CC_DISC_CY, arrows);
    else
        connector(ejected);
    text_centred(head, head_font, CC_HEAD_TOP, CC_WORDS_INK);
    if (sub)
        text_centred(sub, sub_font, CC_SUB_TOP, CC_SUB_INK);
    cpu_boost(false);
}

void classic_usb_disc_redraw(int arrows)
{
    disc_middle(disc_mx, disc_my);
    if (arrows >= 0)
        sync_arrows(disc_mx, disc_my, arrows);
    else
        connector(false);
    lcd_update_rect(disc_mx - SYNC_REACH, disc_my - SYNC_REACH, 2 * SYNC_REACH,
                    2 * SYNC_REACH);
}

void classic_usb_icon_redraw(int level)
{
    bar(pct_left, CC_ICON_X + CC_ICON_W + CC_ICON_TW - pct_left);
    icon(level);
    lcd_update_rect(pct_left, 0, CC_ICON_X + CC_ICON_W + CC_ICON_TW - pct_left, CC_BAR_H);
}

/* -------------------------------------------------------------- the car */

/* The car's screens (usb_screen.c's car_screen_show()): Classic's, its USB
   screen with the car on the disc and a bar under the words; Classic
   (5G)'s on its USB screen's title bar and ground, in its look's
   (classic5g_power.c's classic5g_car_frame()), the battery at its level in
   that bar, or on the charger as the menus' bar has it (c5g_battery()),
   the same disc and car, the theme's bar (theme_bar_draw()). The
   car's masks and Classic (5G)'s numbers are themes/tools/make_car_signs.py's
   (they still hold its old bar's, unused now).
   Updating Library's screens (usb_screen.c's library_screen_show()) are
   the same with Classic (7G)'s sync arrows on the disc, turning as the
   work goes on (owner, 2026-12-05: a stock iPod's two arrows), and, under
   the bar, the count of a step that counts covers, its room kept on every
   step */
#include "car_signs.h"
#if CLASSIC_CAR_DISC_R != CC_DISC_R
#error "car_signs.h's car is for another disc: make_car_signs.py anew"
#endif
#include "library_signs.h"
#if CLASSIC_FULL_DISC_R != CC_DISC_R
#error "library_signs.h's sign is for another disc: make_library_signs.py anew"
#endif

/* a mask's pixels over the screen at x0, y0 in c, each by its alpha; lit,
   each pixel's own colour lightened instead, as the connector's tip */
static void mask_over(const unsigned char *m, int w, int h, int x0, int y0,
                      struct col c, bool lit)
{
    for (int y = 0; y < h; y++)
    {
        for (int x = 0; x < w; x++)
        {
            const int i = y * w + x, px = x0 + x, py = y0 + y;
            const int a = 15 - ((m[i >> 1] >> ((i & 1) << 2)) & 15);
            if (!a || px < 0 || py < 0 || px >= LCD_WIDTH || py >= LCD_HEIGHT)
                continue;
            blend(px, py, lit ? mix(pixel(px, py), WHITE, 2253) : c, a * 4096 / 15);
        }
    }
}

/* the car on the disc whose middle is at mx, my, front on: the line of
   light over its roof, then its body in the connector's black; or the
   library's sign, the sync arrows at step arrows; or the dock connector's
   arrow, in its own place on the disc in its own. The disc's middle kept
   for classic_usb_disc_redraw() */
static void car(int mx, int my, enum classic_sign sign, int arrows)
{
    disc_mx = mx;
    disc_my = my;
    if (sign == CLASSIC_SIGN_EJECTED)
    {
        connector(true);
        return;
    }
    if (sign == CLASSIC_SIGN_LIBRARY)
    {
        sync_arrows(mx, my, arrows);
        return;
    }
    mask_over(classic_car_lit_alpha, CLASSIC_CAR_LIT_W, CLASSIC_CAR_LIT_H,
              mx + CLASSIC_CAR_LIT_DX, my + CLASSIC_CAR_LIT_DY, WHITE, true);
    mask_over(classic_car_alpha, CLASSIC_CAR_W, CLASSIC_CAR_H,
              mx + CLASSIC_CAR_DX, my + CLASSIC_CAR_DY, rgb(CC_CONN_INK), false);
}

/* Updating Library's count line as last drawn: its cell's top, the box
   its words took, which is drawn over as it changes, and whether it is on
   Classic (5G)'s screen, and there that screen's look's ground and grey */
static int count_y, count_x, count_w, count_h;
static bool count_5g;
static unsigned long count_5g_ground, count_5g_grey;

/* the count under the bar in its font, in the ground's place of the last
   one: in the USB screen's line under its bold one's ink, on Classic
   (5G)'s ground in its lists' values' grey */
static void count_line(const char *count, int font)
{
    if (count_w > 0)
    {
        if (count_5g)
            fill(count_x, count_y, count_w, count_h, rgb(count_5g_ground));
        else
            ground(CC_BAR_H, count_x, count_y, count_w, count_h);
    }
    count_w = 0;
    if (!count || !*count)
        return;
    int width;
    font_getstringsize(count, &width, NULL, font);
    width = MIN(width, LCD_WIDTH);
    count_x = MAX(0, LCD_WIDTH / 2 - width / 2);
    count_w = MIN(width, LCD_WIDTH - count_x);
    count_h = font_get(font)->height;
    text_centred(count, font, count_y, count_5g ? count_5g_grey : CC_SUB_INK);
}

void classic_car_count(const char *count, int font)
{
    const int x = count_x, w = count_w, h = count_h;
    count_line(count, font);
    /* the rows of both, the last and the new */
    const int x0 = w > 0 ? MIN(x, count_x) : count_x;
    const int x1 = w > 0 ? MAX(x + w, count_x + count_w) : count_x + count_w;
    if (x1 > x0)
        lcd_update_rect(x0, count_y, x1 - x0, MAX(h, count_h));
}

static int car_bar_y;

/* The bar of every screen of classic_car_draw(): Classic (7G)'s, a stock
   iPod classic's after an eject (measured on its user guide's picture):
   200 x 12 with round ends at 60, 207 under its words' cell at 170, a
   glossy light fill over a dark track to the end, each a colour a row, its
   edge where the fill ends square. On the photo as much of the screen's
   width, two thirds as high, the rows' colours taken from those. The
   owner's, 2026-12-05: Classic's Updating Library's, the bar of his photos
   of "OK to disconnect", and its car screen's too. Its gap from the words'
   cell */
#ifdef UI_220X176
#define STOCK_BAR_H   8
#define STOCK_BAR_GAP 9
#else
#define STOCK_BAR_H   12
#define STOCK_BAR_GAP 13
#endif
#define STOCK_BAR_W   (LCD_WIDTH * 5 / 8)
#define STOCK_BAR_X   ((LCD_WIDTH - STOCK_BAR_W) / 2)
static const unsigned long stock_bar_fill[12] = {
    0xf7feff, 0xf2f6fa, 0xeff1f4, 0xebecee, 0xe5e6e8, 0xdfdfdf,
    0xd7d7d7, 0xcdcdcc, 0xc5c5c4, 0xc0c1c1, 0xb9bcbc, 0xb3b7b9,
};
static const unsigned long stock_bar_track[12] = {
    0x2a323c, 0x323942, 0x363d45, 0x3b424a, 0x3d434b, 0x3c424a,
    0x3a4149, 0x3a4149, 0x3b424a, 0x3a4048, 0x3c434b, 0x383e46,
};
/* the ground, then each pixel by its distance from the capsule's middle
   line, the fill's colour left of its end and the track's from there. A
   pixel the capsule covers whole is its colour alone, as the round ends'
   columns aside are in each row: the ground is worked out for the others */
static void stock_bar(int percent)
{
    const int y0 = car_bar_y, r = STOCK_BAR_H * 32; /* Q6 */
    const int end = STOCK_BAR_X + (STOCK_BAR_W * clamp(percent, 0, 100) + 50) / 100;
    const int left = STOCK_BAR_X * 64 + r, right = (STOCK_BAR_X + STOCK_BAR_W) * 64 - r;
    for (int y = 0; y < STOCK_BAR_H; y++)
    {
        const int row = y * 12 / STOCK_BAR_H, dy = y * 64 + 32 - r;
        const struct col f = rgb(stock_bar_fill[row]), t = rgb(stock_bar_track[row]);
        const fb_data f565 = near565(f), t565 = near565(t);
        /* between the ends, dx 0 */
        const int middle = covered((int)isqrt(dy * dy) - r) << 6;
        struct ground_row g;
        ground_row(&g, CC_BAR_H, y0 + y);
        fb_data *p = FBADDR(STOCK_BAR_X, y0 + y);
        for (int x = STOCK_BAR_X; x < STOCK_BAR_X + STOCK_BAR_W; x++, p++)
        {
            const int px = x * 64 + 32;
            const int dx = px < left ? left - px : px > right ? px - right : 0;
            if (!dx && middle >= 4096)
            {
                *p = x < end ? f565 : t565;
                continue;
            }
            *p = ground_px(&g, x);
            blend(x, y0 + y, x < end ? f : t,
                  dx ? covered((int)isqrt(dx * dx + dy * dy) - r) << 6 : middle);
        }
    }
}

void classic_car_draw(const char *name, int name_font, int name_x, int level,
                      enum classic_sign sign, int arrows, const char *line0,
                      const char *line1, int font, int percent, const char *count,
                      int count_font)
{
    cpu_boost(true);
    ground(CC_BAR_H, 0, CC_BAR_H, LCD_WIDTH, LCD_HEIGHT - CC_BAR_H);
    bar(0, LCD_WIDTH);
    text(name, name_font, name_x, CC_TITLE_Y, CC_TITLE_INK);
    icon(level);
    /* the words in the USB screens' bold line's place, all of it raised
       where the count's room would reach the foot; with no count (the
       car's screen), where the bar would, as its words on two lines would
       on the Video: ground() and the bar don't clip */
    const int h = font_get(font)->height;
    const int bar_y = CC_HEAD_TOP + (line1 ? 2 : 1) * h + STOCK_BAR_GAP;
    const int lift = MAX(library_count_lift(bar_y + STOCK_BAR_H, count_font),
                         bar_y + STOCK_BAR_H - (LCD_HEIGHT - LIBRARY_COUNT_FOOT));
    disc(CC_DISC_CX, CC_DISC_CY - lift);
    car(CC_DISC_CX, CC_DISC_CY - lift, sign, arrows);
    text_centred(line0, font, CC_HEAD_TOP - lift, CC_WORDS_INK);
    if (line1)
        text_centred(line1, font, CC_HEAD_TOP - lift + h, CC_WORDS_INK);
    car_bar_y = bar_y - lift;
    stock_bar(percent);
    count_5g = false;
    count_w = 0;
    count_y = car_bar_y + STOCK_BAR_H + LIBRARY_COUNT_GAP;
    if (count_font >= 0)
        count_line(count, count_font);
    cpu_boost(false);
}

void classic_car_bar(int percent)
{
    stock_bar(percent);
    lcd_update_rect(STOCK_BAR_X, car_bar_y, STOCK_BAR_W, STOCK_BAR_H);
}

/* Not Enough Space's sign on the disc whose middle is at mx, my: the light
   over the drive's top, then the drive in the connector's black */
static void full_sign(int mx, int my)
{
    mask_over(classic_full_lit_alpha, CLASSIC_FULL_LIT_W, CLASSIC_FULL_LIT_H,
              mx + CLASSIC_FULL_LIT_DX, my + CLASSIC_FULL_LIT_DY, WHITE, true);
    mask_over(classic_full_alpha, CLASSIC_FULL_W, CLASSIC_FULL_H,
              mx + CLASSIC_FULL_DX, my + CLASSIC_FULL_DY, rgb(CC_CONN_INK), false);
}

/* the rows the text's foot keeps clear of the screen's */
#define FULL_FOOT 4

void classic_full_draw(const char *name, int name_font, int name_x, int level,
                       const char *line0, const char *line1, int font,
                       const char *const *body, int lines, int body_font)
{
    cpu_boost(true);
    ground(CC_BAR_H, 0, CC_BAR_H, LCD_WIDTH, LCD_HEIGHT - CC_BAR_H);
    bar(0, LCD_WIDTH);
    text(name, name_font, name_x, CC_TITLE_Y, CC_TITLE_INK);
    icon(level);
    /* the USB screens' places, all of it raised where the text would reach
       the foot */
    const int h = font_get(font)->height, th = font_get(body_font)->height;
    const int text_top = CC_SUB_TOP + (line1 ? h : 0);
    const int lift = MAX(0, text_top + lines * th - (LCD_HEIGHT - FULL_FOOT));
    disc(CC_DISC_CX, CC_DISC_CY - lift);
    full_sign(CC_DISC_CX, CC_DISC_CY - lift);
    text_centred(line0, font, CC_HEAD_TOP - lift, CC_WORDS_INK);
    if (line1)
        text_centred(line1, font, CC_HEAD_TOP - lift + h, CC_WORDS_INK);
    for (int i = 0; i < lines; i++)
        text_centred(body[i], body_font, text_top - lift + i * th, CC_SUB_INK);
    cpu_boost(false);
}

#ifdef UI_CLASSIC_5G_POWER
/* Classic (5G)'s: the block of the disc, the words and the bar in the
   middle of the rows under the title bar, as its mockup (classic-5g
   round 2) placed it; the foot of the words' capitals 17 rows under their
   cells' tops, as its rows' */
#define C5G_TOP        (C5G_BAR_ROWS + 1) /* the first row under the bar's line */
#define C5G_WORDS_GAP  14   /* from the disc's foot to the words' cell */
#define C5G_TRACK_GAP  10   /* from the words' cells to the bar */
#define C5G_CAPS_FOOT  17
/* the bar the theme's (theme_bar_draw()), THEME_BAR_WIDTH wide, in a
   hairline: its rows and the hairline's two */
#define C5G_TRACK_W    THEME_BAR_WIDTH
#define C5G_TRACK_X    ((LCD_WIDTH - C5G_TRACK_W) / 2)
#define C5G_TRACK_ROWS (theme_bar_rows(C5G_TRACK_W) + 2)

static int c5g_track_y; /* the hairline's top row */
/* the look the screen was drawn in, light or dark (c5g_looks), as Dark
   Theme was then and classic5g_car_frame() took it: the count's redraws
   keep it */
static const struct c5g_look *c5g_look = &c5g_looks[0];

static void put(int x, int y, const unsigned char *c)
{
    *FBADDR(x, y) = near565((struct col){ c[0] * 16, c[1] * 16, c[2] * 16 });
}

static void put_rgb(int x, int y, unsigned long v)
{
    *FBADDR(x, y) = near565(rgb(v));
}

/* its battery at the level, 0..100, as its skin's frame for it, in the
   look's greys; on the charger, charging or charged, the skins' frame of
   that, classic5g_power.c's */
static void c5g_battery(int level)
{
    if (charger_inserted())
    {
        classic5g_bar_battery_charging(ipod_battery_frame());
        return;
    }
    const struct c5g_look *const l = c5g_look;
    const int X = C5G_BATT_X, Y = C5G_BATT_Y;
    const int frame = level < 0 ? 0 : MIN(20, 22 * MIN(level, 100) / 100);
    const int cols = frame >= 20 ? 21 : frame;
    for (int x = 0; x < 23; x++)
    {
        put(X + x, Y, &l->top[3 * x]);
        put(X + x, Y + 11, &l->foot[3 * x]);
    }
    for (int i = 0; i < 10; i++)
    {
        put(X, Y + 1 + i, &l->left[3 * i]);
        put(X + 22, Y + 1 + i, &l->right[3 * i]);
        for (int x = 0; x < 21; x++)
        {
            const unsigned char *t = x >= cols ? l->empty
                : cols == 21 && (x == 0 || x == 20) ? c5g_batt_green_end
                : frame <= 2 ? c5g_batt_red : c5g_batt_green;
            put(X + 1 + x, Y + 1 + i, &t[3 * i]);
        }
    }
    for (int i = 0; i < 6; i++)
    {
        put(X + 23, Y + 3 + i, &l->term[6 * i]);
        put(X + 24, Y + 3 + i, &l->term[6 * i + 3]);
    }
    for (int x = 0; x < 24; x++)
        put_rgb(X + x, Y + 12, x > 0 && x < 23 ? l->under : l->under_end);
}

/* the bar filled to percent, inside its hairline */
static void c5g_track(int percent)
{
    theme_bar_draw(C5G_TRACK_X, c5g_track_y + 1, C5G_TRACK_W,
                   theme_bar_rows(C5G_TRACK_W),
                   (C5G_TRACK_W * MIN(MAX(percent, 0), 100) + 50) / 100);
}

void classic5g_car_draw(int level, int arrows, const char *line0, const char *line1,
                        int font, int percent, const char *count, int count_font)
{
    cpu_boost(true);
    c5g_look = &c5g_looks[ui_theme_dark() ? 1 : 0];
    c5g_battery(level);
    const struct font *pf = font_get(font);
    const int lines = line1 ? 2 : 1;
    const int block = 2 * CC_DISC_R + C5G_WORDS_GAP + lines * pf->height + C5G_TRACK_GAP
                      + C5G_TRACK_ROWS;
    int top = C5G_TOP + (LCD_HEIGHT - C5G_TOP - block) / 2;
    top -= library_count_lift(top + block, count_font);
    disc(LCD_WIDTH / 2, top + CC_DISC_R);
    car(LCD_WIDTH / 2, top + CC_DISC_R, arrows >= 0 ? CLASSIC_SIGN_LIBRARY : CLASSIC_SIGN_CAR,
        arrows);
    const int words = top + 2 * CC_DISC_R + C5G_WORDS_GAP + C5G_CAPS_FOOT + 1 - pf->ascent;
    text_centred(line0, font, words, c5g_look->ink);
    if (line1)
        text_centred(line1, font, words + pf->height, c5g_look->ink);
    c5g_track_y = top + 2 * CC_DISC_R + C5G_WORDS_GAP + lines * pf->height + C5G_TRACK_GAP;
    c5g_track(percent);
    count_5g = true;
    count_5g_ground = c5g_look->ground;
    count_5g_grey = c5g_look->grey;
    count_w = 0;
    count_y = c5g_track_y + C5G_TRACK_ROWS + LIBRARY_COUNT_GAP;
    if (count_font >= 0)
        count_line(count, count_font);
    cpu_boost(false);
}

void classic5g_car_bar(int percent)
{
    c5g_track(percent);
    lcd_update_rect(C5G_TRACK_X - 1, c5g_track_y, C5G_TRACK_W + 2, C5G_TRACK_ROWS);
}

void classic5g_full_draw(int level, const char *line0, const char *line1, int font,
                         const char *const *body, int lines, int body_font)
{
    cpu_boost(true);
    c5g_look = &c5g_looks[ui_theme_dark() ? 1 : 0];
    c5g_battery(level);
    const struct font *pf = font_get(font);
    const int th = font_get(body_font)->height;
    const int words_h = (line1 ? 2 : 1) * pf->height;
    const int block = 2 * CC_DISC_R + C5G_WORDS_GAP + words_h + LIBRARY_COUNT_GAP + lines * th;
    const int top = MAX(C5G_TOP, C5G_TOP + (LCD_HEIGHT - C5G_TOP - block) / 2);
    disc(LCD_WIDTH / 2, top + CC_DISC_R);
    full_sign(LCD_WIDTH / 2, top + CC_DISC_R);
    const int words = top + 2 * CC_DISC_R + C5G_WORDS_GAP + C5G_CAPS_FOOT + 1 - pf->ascent;
    text_centred(line0, font, words, c5g_look->ink);
    if (line1)
        text_centred(line1, font, words + pf->height, c5g_look->ink);
    const int text_top = top + 2 * CC_DISC_R + C5G_WORDS_GAP + words_h + LIBRARY_COUNT_GAP;
    for (int i = 0; i < lines; i++)
        text_centred(body[i], body_font, text_top + i * th, c5g_look->grey);
    cpu_boost(false);
}
#endif /* UI_CLASSIC_5G_POWER */

void classic_power_prime(void)
{
    if (ui_theme_classic_family())
        ipod_usb_cache_letters(str(LANG_CONNECT_TO_POWER), FONT_UI);
}

bool classic_power_empty_screen(void)
{
    if (!ui_theme_classic_family())
        return false;
    /* the theme off, the whole screen this one's: nothing of the theme's,
       nor the shadow over the main menu's pane (menu_cover.c), comes over
       it. The power goes off next, the theme with it */
    struct viewport vp;
    viewportmanager_theme_enable(SCREEN_MAIN, false, &vp);
    struct viewport *last = lcd_set_viewport(&vp);
    /* no font's file read from here: each glyph looked up in memory, the
       words drawn only if every one is there */
    font_set_cache_only(true);
    const char *words = str(LANG_CONNECT_TO_POWER);
    const unsigned int missed = font_cache_misses();
    ipod_usb_cache_letters(words, FONT_UI);
    const bool all = font_cache_misses() == missed;
    const int top = CC_POWER_MID - font_get(FONT_UI)->height / 2;
    ground(0, 0, 0, LCD_WIDTH, LCD_HEIGHT);
    battery(fill_end(0, false), false, SIGN_NONE);
    warning(all ? top : LCD_HEIGHT);
    if (all)
        text_centred(words, FONT_UI, top, CC_WORDS_INK);
    font_set_cache_only(false);
    lcd_update();
    lcd_set_viewport(last);
    return true;
}

#endif /* USB_IPOD_IDENTITY */
