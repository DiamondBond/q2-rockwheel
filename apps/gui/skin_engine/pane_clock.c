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
#include <string.h>
#include "config.h"
#include "system.h"
#include "lcd.h"
#include "timefuncs.h"
#include "fixedpoint.h"
#include "settings.h"
#include "gui/ui_theme.h"
#include "pane_clock.h"
#include "classic7g_clock.h"

/* The hands, in sixteenths of a pixel from the corner of the viewport
   labelled paneclock: Classic (7G)'s on the Video (classic7g_clock.h). On
   the iPod photo as its pane is to the Video's, 176 rows of 240: 11/15 as
   long and as broad, about a pivot at the middle of the viewport's pixel
   (55, 57), as its skins' faces have it (themes/tools/
   make_pane_art_220x176.py) */
#ifdef UI_220X176
#define PHOTO16(v)          (((v) * 11 + 7) / 15)
#define CLOCK_PIVOT_X16     (55 * 16 + 8)
#define CLOCK_PIVOT_Y16     (57 * 16 + 8)
#define CLOCK_HOUR_W16      PHOTO16(CLASSIC7G_CLOCK_HOUR_W16)
#define CLOCK_HOUR_TIP16    PHOTO16(CLASSIC7G_CLOCK_HOUR_TIP16)
#define CLOCK_MINUTE_W16    PHOTO16(CLASSIC7G_CLOCK_MINUTE_W16)
#define CLOCK_MINUTE_TIP16  PHOTO16(CLASSIC7G_CLOCK_MINUTE_TIP16)
#define CLOCK_HUB16         PHOTO16(CLASSIC7G_CLOCK_HUB16)
#define CLOCK_HUB_WHITE16   PHOTO16(CLASSIC7G_CLOCK_HUB_WHITE16)
#else
#define CLOCK_PIVOT_X16     CLASSIC7G_CLOCK_PIVOT_X16
#define CLOCK_PIVOT_Y16     CLASSIC7G_CLOCK_PIVOT_Y16
#define CLOCK_HOUR_W16      CLASSIC7G_CLOCK_HOUR_W16
#define CLOCK_HOUR_TIP16    CLASSIC7G_CLOCK_HOUR_TIP16
#define CLOCK_MINUTE_W16    CLASSIC7G_CLOCK_MINUTE_W16
#define CLOCK_MINUTE_TIP16  CLASSIC7G_CLOCK_MINUTE_TIP16
#define CLOCK_HUB16         CLASSIC7G_CLOCK_HUB16
#define CLOCK_HUB_WHITE16   CLASSIC7G_CLOCK_HUB_WHITE16
#endif

#define LABEL "paneclock"
/* Modern's and Neo's clock: the time in digits, the skin's own text, drawn
   whole as the minute turns and in a full redraw, as the hands are; a part
   update between leaves it alone */
#define TIME_LABEL "panetime"
/* a pixel's coverage by 4 x 4 samples, at its sixteenths 2, 6, 10 and 14 */
#define SUB 4

/* the time the clock's viewport was last drawn whole for, taken before it
   was drawn (pane_clock_begin()), and its minute of the day */
static struct tm drawn_tm;
static int drawn_minute = -1;

static int minute_of_day(void)
{
    const struct tm *tm = get_time();
    return tm->tm_hour * 60 + tm->tm_min;
}

bool pane_clock_due(const char *label)
{
    return pane_clock_is(label) && minute_of_day() != drawn_minute;
}

bool pane_clock_is(const char *label)
{
    return label && (!strcmp(label, LABEL) || !strcmp(label, TIME_LABEL));
}

/* Taken before the text and the hands are drawn. The time get_time() gives
   only moves on meanwhile, so a minute that turns while the viewport is drawn
   shows in its text and leaves the viewport due: the next part update draws
   it again. Taken after, it could record the new minute over the old one's
   text, which would then stay until the minute after. The hands are drawn at
   this time, so they always show the minute recorded */
void pane_clock_begin(struct screen *display, const char *label)
{
    if (display->screen_type != SCREEN_MAIN || !pane_clock_is(label))
        return;
    drawn_tm = *get_time();
    drawn_minute = drawn_tm.tm_hour * 60 + drawn_tm.tm_min;
}

/* in sixteenths of a pixel, on the screen */
struct pt { int x, y; };

struct tri
{
    struct pt v[3];
    int x0, y0, x1, y1; /* its pixels' box */
};

/* a hand: a wedge from the pivot, w wide there, to its tip at length len,
   turned by phase (a whole turn 2^32) clockwise from 12 */
static void hand(struct tri *t, struct pt p, unsigned long phase, int w, int len)
{
    long c;
    const long s = fp_sincos(phase, &c);
    /* sin and cos of 2^31 times 2^-16 */
    const long ux = s >> 15, uy = -(c >> 15), nx = c >> 15, ny = s >> 15;
    t->v[0] = (struct pt){ p.x + (int)((nx * w / 2) >> 16), p.y + (int)((ny * w / 2) >> 16) };
    t->v[1] = (struct pt){ p.x + (int)((ux * len) >> 16), p.y + (int)((uy * len) >> 16) };
    t->v[2] = (struct pt){ p.x - (int)((nx * w / 2) >> 16), p.y - (int)((ny * w / 2) >> 16) };
    t->x0 = t->x1 = t->v[0].x;
    t->y0 = t->y1 = t->v[0].y;
    for (int i = 1; i < 3; i++)
    {
        t->x0 = MIN(t->x0, t->v[i].x); t->x1 = MAX(t->x1, t->v[i].x);
        t->y0 = MIN(t->y0, t->v[i].y); t->y1 = MAX(t->y1, t->v[i].y);
    }
    t->x0 >>= 4; t->y0 >>= 4; t->x1 >>= 4; t->y1 >>= 4;
}

static int edge(struct pt a, struct pt b, int x, int y)
{
    return (x - a.x) * (b.y - a.y) - (y - a.y) * (b.x - a.x);
}

static bool in_tri(const struct tri *t, int x, int y)
{
    const int e0 = edge(t->v[0], t->v[1], x, y);
    const int e1 = edge(t->v[1], t->v[2], x, y);
    const int e2 = edge(t->v[2], t->v[0], x, y);
    return (e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0);
}

static bool in_box(const struct tri *t, int px, int py)
{
    return px >= t->x0 && px <= t->x1 && py >= t->y0 && py <= t->y1;
}

/* The hands' colour, and the hub's middle's: black and white over a light
   face, Classic (7G)'s and Classic's in either look and Dieter's light one.
   Over the dark face of Dieter's dark skin the hands are its text's colour,
   the middle its signal colour */
static void hand_colours(unsigned *hand, unsigned *middle)
{
    *hand = LCD_RGBPACK(0, 0, 0);
    *middle = LCD_RGBPACK(255, 255, 255);
    if (!global_settings.dark_theme || global_settings.ui_theme != UI_THEME_DIETER)
        return;
    *middle = ui_theme_signal();
    *hand = ui_colour(UI_COLOUR_TEXT);
}

void pane_clock_draw(struct screen *display, const struct viewport *vp,
                     const char *label)
{
    /* the time in digits is the skin's text, drawn already */
    if (display->screen_type != SCREEN_MAIN || !label || strcmp(label, LABEL))
        return;
    /* the hands at the minute recorded as drawn */
    const struct tm *tm = &drawn_tm;
#if CONFIG_RTC
    /* the clock never set: the face without hands, as the date's line is
       empty then */
    if (!valid_time(tm))
        return;
#endif

    const struct pt p = { vp->x * 16 + CLOCK_PIVOT_X16,
                          vp->y * 16 + CLOCK_PIVOT_Y16 };
    /* the hour hand by half degrees, the minute hand by 6 degrees */
    const unsigned long half_degree = 0xffffffffu / 720 + 1;
    struct tri hands[2];
    hand(&hands[0], p, half_degree * ((tm->tm_hour % 12) * 60 + tm->tm_min),
         CLOCK_HOUR_W16, CLOCK_HOUR_TIP16);
    hand(&hands[1], p, half_degree * 12 * tm->tm_min,
         CLOCK_MINUTE_W16, CLOCK_MINUTE_TIP16);
    const int black = CLOCK_HUB16, white = CLOCK_HUB_WHITE16;
    unsigned hand_c, middle_c;
    hand_colours(&hand_c, &middle_c);
    const int hand_rgb[3] = { RGB_UNPACK_RED(hand_c), RGB_UNPACK_GREEN(hand_c),
                              RGB_UNPACK_BLUE(hand_c) };
    const int middle_rgb[3] = { RGB_UNPACK_RED(middle_c), RGB_UNPACK_GREEN(middle_c),
                                RGB_UNPACK_BLUE(middle_c) };

    /* the pixels the hands and the hub may touch, within the viewport */
    int x0 = (p.x - black) >> 4, y0 = (p.y - black) >> 4;
    int x1 = (p.x + black) >> 4, y1 = (p.y + black) >> 4;
    for (int i = 0; i < 2; i++)
    {
        x0 = MIN(x0, hands[i].x0); y0 = MIN(y0, hands[i].y0);
        x1 = MAX(x1, hands[i].x1); y1 = MAX(y1, hands[i].y1);
    }
    x0 = MAX(x0, MAX(vp->x, 0));
    y0 = MAX(y0, MAX(vp->y, 0));
    x1 = MIN(x1, MIN(vp->x + vp->width, LCD_WIDTH) - 1);
    y1 = MIN(y1, MIN(vp->y + vp->height, LCD_HEIGHT) - 1);

    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++)
        {
            const bool near_hub = x >= (p.x - black) >> 4 && x <= (p.x + black) >> 4
                                  && y >= (p.y - black) >> 4 && y <= (p.y + black) >> 4;
            const bool near[2] = { in_box(&hands[0], x, y), in_box(&hands[1], x, y) };
            if (!near_hub && !near[0] && !near[1])
                continue;
            /* of 16: the samples in the hands or the hub, and in its middle */
            int ink = 0, light = 0;
            for (int j = 0; j < SUB; j++)
                for (int i = 0; i < SUB; i++)
                {
                    const int sx = x * 16 + 2 + 4 * i, sy = y * 16 + 2 + 4 * j;
                    const int dx = sx - p.x, dy = sy - p.y;
                    const int d2 = dx * dx + dy * dy;
                    if (near_hub && d2 <= white * white)
                    {
                        ink++;
                        light++;
                    }
                    else if ((near_hub && d2 <= black * black)
                             || (near[0] && in_tri(&hands[0], sx, sy))
                             || (near[1] && in_tri(&hands[1], sx, sy)))
                        ink++;
                }
            if (!ink)
                continue;
            /* the hands over the face by the ink, the hub's middle over
               them */
            fb_data *fb = FBADDR(x, y);
            const unsigned under = FB_UNPACK_SCALAR_LCD(*fb);
            const int keep = 16 - ink, dark = ink - light;
            const int was[3] = { RGB_UNPACK_RED(under), RGB_UNPACK_GREEN(under),
                                 RGB_UNPACK_BLUE(under) };
            int c[3];
            for (int k = 0; k < 3; k++)
                c[k] = (was[k] * keep + hand_rgb[k] * dark
                        + middle_rgb[k] * light + 8) / 16;
            *fb = FB_RGBPACK(c[0], c[1], c[2]);
        }
}
