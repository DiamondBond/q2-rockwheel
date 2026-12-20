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
#include "system.h"
#include "kernel.h"
#include "lcd.h"
#include "font.h"
#include "rbunicode.h"
#include "action.h"
#include "radio.h"
#include "audio.h"
#include "sound.h"
#include "settings.h"
#include "lang.h"
#include "language.h"
#include "misc.h"
#include "menu.h"
#include "screen_access.h"
#include "viewport.h"
#include "statusbar-skinned.h"
#include "ui_theme.h"
#include "wheel_policy.h"
#include "wps.h"
#include "list.h"
#include "usb.h"
#include "backlight.h"
#include "skin_engine/skin_engine.h"
#include "menus/exported_menus.h"
#include "volume_limit.h"
#include "classic5g_power.h"
#if defined(UI_CLASSIC_7G) && defined(USB_IPOD_IDENTITY) \
    && defined(UI_CLASSIC_5G_POWER)
/* Classic (7G)'s screen as stock 2.0.5's (draw_7g()) */
#define VOLUME_LIMIT_7G
#endif

/* Settings > Volume Limit as a stock 5G has it (the 2.2.0 mockups' sheet 5
   v2): bold text in the middle of the upper half, Now Playing's volume bar
   in its own row, filled to the volume, and a triangle under it, the limit
   to be. It opens at the volume, not at the limit in force, which the
   screen doesn't show (Settings' row does), so that the first step is heard
   a step from the volume, never a jump. The wheel moves the triangle by the
   bar's own steps, 1% each, as it moves the volume in Now Playing, Play
   plays or pauses to listen, Select sets it, Menu leaves it as it was. The
   right end is no limit: there is no Off.
   No combination lock. From the wheel's first step the music is heard at the
   triangle's volume, up and down, so that a limit is heard before it is set,
   as a stock iPod lets one listen while choosing; until then nothing changes.
   It is the codec's alone (sound_set_volume_heard()): the volume itself
   (global_status.volume) stays as set, whoever sets it meanwhile, an
   accessory's mute stays one, and the setting changes only as Select keeps
   it. So nothing written meanwhile has the volume heard or the limit chosen.
   Select puts the volume back as it was, under the new limit; any other way
   out, the volume and the limit as they were.
   The triangle's limit over the bar as Settings' row will show it once set,
   "62%" or Off, whatever Volume Number is. Classic (5G) shows none, as 1.3.
   With VOLUME_LIMIT_7G, Classic has stock 2.0.5's screen (draw_7g()), the
   triangle its pin, no number; its words say that Select sets the limit,
   where stock's say that Play locks it. */

#ifdef UI_220X176
#define TEXT_MARGIN   10
#define TEXT_RAISE    4     /* over the middle of the room above the row */
/* Classic's bar wider than Now Playing's, its speakers nearer it, as the
   mockup has it on the Video (CLASSIC_BAR_*) */
#define CLASSIC_BAR_X 26
#define CLASSIC_BAR_W 168
/* a theme with no bar in Now Playing (Dieter's knob): a plain one in the
   row of its progress window */
#define PLAIN_X       4
#define PLAIN_Y       146
#define PLAIN_W       212
#define PLAIN_ROWS    6
#define NUMBER_GAP    2     /* the limit's line's foot to the row's top */
#else
#define TEXT_MARGIN   15
#define TEXT_RAISE    6
#ifdef UI_375X320
/* clear of the glass over the Shanling Q2's corners (ui_theme.h) */
#define CLASSIC_BAR_X 46
#define CLASSIC_BAR_W 281
#else
#define CLASSIC_BAR_X 30
#define CLASSIC_BAR_W 254
#endif
#define PLAIN_X       16
#define PLAIN_Y       195
#define PLAIN_W       288
#define PLAIN_ROWS    8
#define NUMBER_GAP    4
#endif
#define CLASSIC_LEFT_GAP  8   /* from the left speaker to the bar */
#define CLASSIC_RIGHT_GAP 4   /* from the bar to the right speaker */
/* a bar's body: a taller one has its reflection under it, as Classic's
   (PB.bmp's rows 14-22), which the triangle stands on and the theme's bar
   leaves out (theme_bar_rows()) */
#define BODY_ROWS     14
#define MAX_LINES     6

static struct viewport vp;
static int limit;        /* the triangle's place, a step of the limit's: 1 to
                            VOLUME_LIMIT_NONE, the right end (misc.h) */
static bool moved;       /* the triangle moved since the screen opened */
static int seen_volume;  /* the volume as last drawn */

static bool classic(void)
{
    return ui_theme_classic_family();
}

/* Classic (5G)'s, as 1.3's frames have it: the text's lines 19 apart, two
   of them with their capitals from y 77, their block's middle at
   STOCK5G_MIDDLE of the screen; the row 6 px above Now Playing's bar, its
   speakers with it; no number over it; the limit marked by a blue glass
   triangle under the track (glass_triangle()). The photo's scaled from the
   Video's, as there are no stock frames of it there */
#ifdef UI_220X176
#define STOCK5G_PITCH  15
#define STOCK5G_MIDDLE 66
#define STOCK5G_RAISE  4
#else
#define STOCK5G_PITCH  19
#define STOCK5G_MIDDLE 90
#define STOCK5G_RAISE  6
#endif
#define GLASS_HALF     5   /* the triangle's rows under its apex, its half width */

static bool stock5g(void)
{
#ifdef UI_THEME_HAS_CLASSIC_5G
    return global_settings.ui_theme == UI_THEME_CLASSIC_5G;
#else
    return false;
#endif
}

/* the row as Now Playing has it: its bar there, its speakers ("v" and "V")
   at its ends; Classic's wider, Dieter's a plain bar (volume_limit.h) */
void volume_limit_row(struct volume_limit_row *r)
{
    int np_x, np_width;
    memset(r, 0, sizeof(*r));
    r->plain = !skin_volume_bar_place(&np_x, &r->y, &np_width, &r->rows);
    if (r->plain)
    {
        r->x = PLAIN_X;
        r->y = PLAIN_Y;
        r->width = PLAIN_W;
        r->rows = PLAIN_ROWS;
    }
    else if (classic())
    {
        r->x = CLASSIC_BAR_X;
        r->width = CLASSIC_BAR_W;
    }
    else
    {
        r->x = np_x;
        r->width = np_width;
    }
    r->top = r->y;
    r->triangle = r->rows > BODY_ROWS ? 9 : 7;
    r->bottom = r->y + MIN(r->rows, BODY_ROWS) + 1 + (r->triangle + 1) / 2;
    r->bottom = MAX(r->bottom, r->y + r->rows);
    static const char *const labels[2] = { "v", "V" };
    for (int i = 0; i < 2; i++)
    {
        int x, y;
        const struct bitmap *bm = skin_volume_image(labels[i], &x, &y);
        if (!bm)
            continue;
        if (classic() && !r->plain)
            x = i ? r->x + r->width + CLASSIC_RIGHT_GAP
                  : r->x - CLASSIC_LEFT_GAP - bm->width;
        r->speaker[i] = bm;
        r->speaker_x[i] = x;
        r->speaker_y[i] = y;
        r->top = MIN(r->top, y);
        r->bottom = MAX(r->bottom, y + bm->height);
    }
}

/* the triangle's colour, as Settings' values have it: Classic's blue or its
   user's colour, Classic (5G)'s black; another theme's bar's fill's, Dieter's
   signal */
static unsigned triangle_colour(const struct volume_limit_row *r)
{
    unsigned colour;
    if (classic())
        return ui_theme_settings_value();
    if (!r->plain && skin_volume_bar_colour(&colour))
        return colour;
    return ui_colour(UI_COLOUR_SIGNAL);
}

/* Classic (5G)'s plain bar, where its Now Playing has no volume bar (the
   iPod photo's): its progress bar's glass in the plain bar's rows, six of
   the 15 rows of its pictures (Bar Fill.bmp, the track in Now Playing.bmp),
   their dark middle kept; the fill's blue in either look */
#define STOCK5G_GLASS_ROWS 6
static const unsigned stock5g_fill[STOCK5G_GLASS_ROWS] = {
    0x52a2ff, 0x7bbeff, 0x6bb2ff, 0x3196ff, 0x6bb6ff, 0x8cd3ff,
};
static const unsigned stock5g_track[2][STOCK5G_GLASS_ROWS] = {
    { 0xd5d6d5, 0xeeeeee, 0xdedede, 0xc5c6c5, 0xe6e6e6, 0xf6f6f6 },
    { 0x292c29, 0x393839, 0x313031, 0x202420, 0x313431, 0x393c39 },
};

static unsigned rgb_of(unsigned rgb)
{
    return UI_RGB(rgb >> 16, (rgb >> 8) & 0xff, rgb & 0xff);
}

static void stock5g_plain_bar(const struct volume_limit_row *r, int fill)
{
    struct screen *display = &screens[SCREEN_MAIN];
    const unsigned *track = stock5g_track[UI_DARK_THEME ? 1 : 0];
    for (int i = 0; i < r->rows; i++)
    {
        const int k = i * STOCK5G_GLASS_ROWS / r->rows;
        display->set_foreground(rgb_of(stock5g_fill[k]));
        display->fillrect(r->x, r->y + i, fill, 1);
        display->set_foreground(rgb_of(track[k]));
        display->fillrect(r->x + fill, r->y + i, r->width - fill, 1);
    }
}

/* the bar, Now Playing's, or a plain one in the theme's colours: Dieter's
   signal for its fill; Classic (5G)'s its glass. In the whole screen's
   coordinates */
void volume_limit_bar(const struct volume_limit_row *r, int fill)
{
    struct screen *display = &screens[SCREEN_MAIN];
    if (r->plain || !skin_volume_bar_draw(r->x, r->y, r->width, r->rows, fill))
    {
        display->set_drawmode(DRMODE_SOLID);
        if (stock5g())
        {
            stock5g_plain_bar(r, fill);
            return;
        }
        display->set_foreground(ui_colour(UI_COLOUR_SIGNAL));
        display->fillrect(r->x, r->y, fill, r->rows);
        display->set_foreground(ui_colour(UI_COLOUR_RING_TRACK));
        display->fillrect(r->x + fill, r->y, r->width - fill, r->rows);
    }
}

/* the theme's bar's rows where Now Playing has no bar (Dieter's knob) */
#define THEME_BAR_PLAIN_ROWS 8

int theme_bar_rows(int width)
{
    const int rows = skin_volume_bar_rows(width);
    if (rows <= 0)
        return THEME_BAR_PLAIN_ROWS;
    return MIN(rows, BODY_ROWS);
}

void theme_bar_draw(int x, int y, int width, int rows, int fill)
{
    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *last = display->set_viewport(NULL);
    const unsigned fg = display->get_foreground();
    const int mode = lcd_get_drawmode();
    fill = MAX(MIN(fill, width), 0);
    if (!skin_volume_bar_draw(x, y, width, rows, fill))
    {
        const struct volume_limit_row plain = {
            .x = x, .y = y, .width = width, .rows = rows, .plain = true,
        };
        volume_limit_bar(&plain, fill);
    }
    else if (classic())
    {
        display->set_drawmode(DRMODE_SOLID);
        display->set_foreground(ui_theme_dark()
                                ? UI_RGB(0x4a, 0x4e, 0x55)
                                : UI_RGB(0x9c, 0xa2, 0xa5));
        display->drawrect(x - 1, y - 1, width + 2, rows + 2);
    }
    display->set_foreground(fg);
    display->set_drawmode(mode);
    display->set_viewport(last);
}

/* the mark's top: under the bar's body, on its reflection */
static int mark_y(const struct volume_limit_row *r)
{
    return r->y + MIN(r->rows, BODY_ROWS) + 1;
}

/* Classic (5G)'s mark of the limit, a model of 1.3's: a triangle 11 px wide
   and 7 high, its apex at (cx, y), outlined in a dark blue, its foot a row of
   it; inside, each row lighter from its sides to its middle, as glass, the
   middle rows the lightest; on the light look's ground a grey shadow under
   it */
static void glass_triangle(int cx, int y)
{
    /* inside each row under the apex: its colour by the sides, and from two
       pixels in */
    static const unsigned char side[GLASS_HALF][3] = {
        { 0x5a, 0x9a, 0xe7 }, { 0x73, 0xae, 0xef }, { 0x73, 0xb2, 0xef },
        { 0x6b, 0xae, 0xef }, { 0x52, 0x96, 0xe7 },
    };
    static const unsigned char inner[GLASS_HALF][3] = {
        { 0x5a, 0x9a, 0xe7 }, { 0x84, 0xba, 0xf7 }, { 0x94, 0xc7, 0xff },
        { 0x8c, 0xc7, 0xff }, { 0x73, 0xb2, 0xf7 },
    };
    struct screen *display = &screens[SCREEN_MAIN];
    const unsigned outline = UI_RGB(0x29, 0x69, 0xc6);
    display->set_foreground(outline);
    display->drawpixel(cx, y);
    display->hline(cx - GLASS_HALF, cx + GLASS_HALF, y + GLASS_HALF + 1);
    for (int i = 1; i <= GLASS_HALF; i++)
    {
        display->set_foreground(outline);
        display->drawpixel(cx - i, y + i);
        display->drawpixel(cx + i, y + i);
        const unsigned char *s = side[i - 1], *m = inner[i - 1];
        const int most = MIN(i - 1, 2);
        for (int x = 1 - i; x < i; x++)
        {
            /* in from the nearer side, by halves to two pixels */
            const int in = MIN(i - 1 - (x < 0 ? -x : x), 2);
            int c[3];
            for (int k = 0; k < 3; k++)
                c[k] = most ? s[k] + (m[k] - s[k]) * in / most : s[k];
            display->set_foreground(UI_RGB(c[0], c[1], c[2]));
            display->drawpixel(cx + x, y + i);
        }
    }
    if (!UI_DARK_THEME)
    {
        /* its two rows, the second faint, their ends lighter */
        static const unsigned char shade[2][2][3] = {
            { { 0xde, 0xdb, 0xde }, { 0xe7, 0xe3, 0xe7 } },
            { { 0xf7, 0xf3, 0xf7 }, { 0xf7, 0xf7, 0xf7 } },
        };
        for (int i = 0; i < 2; i++)
        {
            const int row = y + GLASS_HALF + 2 + i;
            const unsigned char *in = shade[i][0], *end = shade[i][1];
            display->set_foreground(UI_RGB(in[0], in[1], in[2]));
            display->hline(cx - GLASS_HALF + 1, cx + GLASS_HALF - 1, row);
            display->set_foreground(UI_RGB(end[0], end[1], end[2]));
            display->drawpixel(cx - GLASS_HALF, row);
            display->drawpixel(cx + GLASS_HALF, row);
        }
    }
}

/* the row, made now, over its rows of the screen's width, cleared first:
   its pictures are in the skin's memory, which moves, taken again for it.
   The limit's line over the row is the row's too */
static void draw_row(struct volume_limit_row *r)
{
    volume_limit_row(r);
    const bool number = !stock5g();
    if (!number)
    {
        r->y -= STOCK5G_RAISE;
        r->top -= STOCK5G_RAISE;
        r->bottom -= STOCK5G_RAISE;
        for (int i = 0; i < 2; i++)
            r->speaker_y[i] -= STOCK5G_RAISE;
        /* the triangle's shadow in it too */
        r->bottom = MAX(r->bottom, mark_y(r) + GLASS_HALF + 4);
    }
    else
        r->top -= font_get(vp.font)->height + NUMBER_GAP;
    const int number_y = r->top;
    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *last = display->set_viewport(&vp);
    display->set_drawmode(DRMODE_SOLID | DRMODE_INVERSEVID);
    display->fillrect(0, r->top - vp.y, vp.width, r->bottom - r->top);
    display->set_drawmode(DRMODE_SOLID);
    display->set_viewport(NULL);
    const unsigned fg = display->get_foreground();
    display->set_drawmode(DRMODE_SOLID);

    /* filled to the volume heard: the triangle's, once the wheel moved it;
       before, the volume, which the triangle is at */
    seen_volume = global_status.volume;
    const int share = moved ? limit * 10 : skin_volume_share();
    volume_limit_bar(r, (share * r->width + 500) / 1000);
    for (int i = 0; i < 2; i++)
    {
        const struct bitmap *bm = r->speaker[i];
        if (bm)
            display->bmp_part(bm, 0, 0, r->speaker_x[i], r->speaker_y[i],
                              bm->width, bm->height);
    }

    /* pointing up at the limit, the right end with none */
    const int cx = r->x + (limit * (r->width - 1) + 50) / 100;
    const int top = mark_y(r);
    if (!number)
        glass_triangle(cx, top);
    else
    {
        display->set_foreground(triangle_colour(r));
        for (int i = 0; i < (r->triangle + 1) / 2; i++)
            display->hline(cx - i, cx + i, top + i);
    }
    display->set_foreground(fg);
    if (!number)
    {
        display->set_viewport(last);
        return;
    }

    /* the triangle's limit, centred as the text is and in its font: last,
       as its glyphs may wait on the disk (draw()) */
    char buf[16];
    const char *text = format_volume_limit_step(buf, sizeof(buf), limit);
    int w, h;
    font_getstringsize((const unsigned char *)text, &w, &h, vp.font);
    display->set_viewport(&vp);
    display->set_drawmode(DRMODE_FG);
    display->set_foreground(ui_colour(UI_COLOUR_TEXT));
    display->putsxy((vp.width - w) / 2, number_y - vp.y, text);
    display->set_drawmode(DRMODE_SOLID);
    display->set_viewport(last);
}

/* the row again as the limit or the volume changed, and only it put on the
   display */
static void update_row(void)
{
    struct volume_limit_row r;
    draw_row(&r);
    screens[SCREEN_MAIN].update_rect(0, r.top, LCD_WIDTH, r.bottom - r.top);
}

/* the text in lines that fit, broken at spaces, or anywhere in a word too
   long for a line, as the lyrics are: their starts and lengths; how many */
static int wrap(const char *text, int width, int font,
                const char *line[MAX_LINES], int len[MAX_LINES])
{
    int n = 0;
    const char *p = text, *pend = text + strlen(text);
    while (p < pend && n < MAX_LINES)
    {
        const char *q = p + font_measurestring((const unsigned char *)p, pend - p,
                                               width, NULL, NULL, font);
        const char *space = NULL, *e, *next;
        if (q < pend && *q == ' ')
            space = q; /* all before it fits */
        else if (q < pend)
        {
            for (const char *c = q; c > p; c--)
            {
                if (c[-1] == ' ')
                {
                    space = c - 1;
                    break;
                }
            }
        }
        if (q >= pend)
            e = next = pend;
        else if (space && space > p)
        {
            e = space;
            next = space + 1;
        }
        else /* a long word, but at least a character a line */
            e = next = q > p ? q : p + utf8seek((const unsigned char *)p, 1);
        line[n] = p;
        len[n++] = e - p;
        p = next;
        while (p < pend && *p == ' ')
            p++;
    }
    return n;
}

/* the text in vp, which is set: in the middle of the room above the row, a
   little higher, a line a font's height; Classic (5G)'s Volume Limit's
   (stock) as 1.3's */
static void text_lines(const struct viewport *vp, const char *text,
                       const struct volume_limit_row *r, bool stock)
{
    struct screen *display = &screens[SCREEN_MAIN];
    const int font = vp->font;
    const char *line[MAX_LINES];
    int len[MAX_LINES];
    const int n = wrap(text, vp->width - 2 * TEXT_MARGIN, font, line, len);
    int pitch = font_get(font)->height;
    int y = MAX((r->top - vp->y - n * pitch) / 2 - TEXT_RAISE, 0);
    if (stock)
    {
        pitch = STOCK5G_PITCH;
        y = MAX(STOCK5G_MIDDLE - n * pitch / 2 - vp->y, 0);
    }
    display->set_drawmode(DRMODE_FG);
    display->set_foreground(ui_colour(UI_COLOUR_TEXT));
    for (int i = 0; i < n; i++, y += pitch)
    {
        char buf[256];
        const int l = MIN(len[i], (int)sizeof(buf) - 1);
        memcpy(buf, line[i], l);
        buf[l] = '\0';
        int w, h;
        font_getstringsize((const unsigned char *)buf, &w, &h, font);
        display->putsxy((vp->width - w) / 2, y, buf);
    }
    display->set_drawmode(DRMODE_SOLID);
}

/* volume_limit.h */
void volume_limit_text(const struct viewport *vp, const char *text,
                       const struct volume_limit_row *r)
{
    text_lines(vp, text, r, false);
}

/* the screen whole: the text, then the row, put on the display at once */
static void draw(void)
{
    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *last = display->set_viewport(&vp);
    display->clear_viewport();

    struct volume_limit_row r;
    volume_limit_row(&r);
    text_lines(&vp, str(LANG_VOLUME_LIMIT_PROMPT), &r, stock5g());
    /* made again: the text's drawing may have waited on the disk for its
       glyphs, and the skin's memory moved meanwhile */
    draw_row(&r);
    display->set_viewport(&vp);
    display->update_viewport();
    display->set_viewport(last);
}

#ifdef VOLUME_LIMIT_7G
static bool own_7g(void)
{
    return global_settings.ui_theme == UI_THEME_CLASSIC;
}

/* Classic (7G)'s, as stock 2.0.5's, in the whole screen without the skin:
   Brightness's dark title bar and ground, its box with the speakers, the
   track filled as draw_row() fills the bar and the limit's pin under it at
   the triangle's place (classic5g_power.c), the words under the box in
   lines that fit, centred. Whole, or the box alone for a step, or the bar
   alone for a change of what it shows */
enum { PART_WHOLE, PART_BOX, PART_BAR };
static int bar_shown;
static void draw_7g(int part)
{
    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *last = display->set_viewport(&vp);
    const unsigned fg = display->get_foreground();
    if (part != PART_BOX)
    {
        bar_shown = classic5g_title_bar_state();
        classic7g_settings_bar(str(LANG_VOLUME_LIMIT), FONT_UI);
    }
    if (part == PART_WHOLE)
    {
        classic7g_settings_ground(0, 0, LCD_WIDTH, LCD_HEIGHT, CLASSIC7G_GROUND_BRIGHT);
        const char *line[MAX_LINES];
        int len[MAX_LINES];
        const int n = wrap(str(LANG_VOLUME_LIMIT_PRESS_SELECT),
                           LCD_WIDTH - 2 * TEXT_MARGIN, FONT_UI, line, len);
        for (int i = 0; i < n; i++)
        {
            char buf[256];
            const int l = MIN(len[i], (int)sizeof(buf) - 1);
            memcpy(buf, line[i], l);
            buf[l] = '\0';
            classic7g_volume_line(buf, FONT_UI, i, n);
        }
    }
    if (part != PART_BAR)
    {
        seen_volume = global_status.volume;
        classic7g_volume_draw(moved ? limit * 10 : skin_volume_share(), 1000,
                              limit, VOLUME_LIMIT_NONE);
    }
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
    if (part == PART_WHOLE)
        display->update();
    else if (part == PART_BAR)
        display->update_rect(0, 0, LCD_WIDTH, CLASSIC7G_SETTINGS_TOP);
    else
        display->update_rect(0, CLASSIC7G_BRIGHT_TOP, LCD_WIDTH,
                             CLASSIC7G_VOLUME_FOOT - CLASSIC7G_BRIGHT_TOP);
    display->set_viewport(last);
}
#endif

/* The limit at a step, and the music heard at its volume at once, louder or
   quieter than the volume set, the codec's alone */
static void preview(int step)
{
    limit = step;
    sound_set_volume_heard(volume_limit_volume(step));
}

/* the wheel's click, as a list's: none for a step past either end */
static bool click(int action, void *data)
{
    (void)data;
    switch (action)
    {
        case ACTION_STD_NEXT:
        case ACTION_STD_NEXTREPEAT:
            return limit < VOLUME_LIMIT_NONE;
        case ACTION_STD_PREV:
        case ACTION_STD_PREVREPEAT:
            return limit > 1;
        default:
            return true;
    }
}

/* the wheel's steps, up or down: false if it was at the end already */
static bool step(int steps)
{
    const int to = MAX(MIN(limit + steps, VOLUME_LIMIT_NONE), 1);
    if (to == limit)
        return false;
    moved = true;
    preview(to);
    return true;
}

/* the volume's step of the bar, the triangle's place before the wheel moves
   it: 1% at the least, as the lowest limit; the limit itself at it, which a
   bar of other than 100 steps would map back a step lower */
static int volume_place(void)
{
#ifdef HAVE_PERCEPTUAL_VOLUME
    if (volume_at_limit())
        return volume_limit_step();
    int count;
    const int step = volume_get_step(&count);
    return MAX(step * VOLUME_LIMIT_NONE / MAX(count, 1), 1);
#else
    return volume_limit_step(); /* no bar's steps to place it by */
#endif
}

/* the wheel's steps as Now Playing's volume takes them: its fine ones, six at
   most, those the screen was too busy for included; a button's one */
static int wheel_steps(void)
{
#ifdef HAVE_WHEEL_ACCELERATION
    const unsigned int data = get_action_data();
    if (wheel_data_is_wheel(data))
        return MIN(wheel_event_steps(data), 6);
#endif
    return 1;
}

void volume_limit_screen(void)
{
    limit = volume_place();
    moved = false;
    /* the wheel's steps half as far, as in Now Playing, and a remote's
       volume buttons this screen's while it's lit */
    action_volume_screen(true);

    const bool was_wide = menu_wide();
    if (!was_wide)
        menu_set_wide(true);
    push_current_activity(ACTIVITY_OPTIONSELECT);
    sb_set_persistent_title(str(LANG_VOLUME_LIMIT), Icon_NOICON, SCREEN_MAIN);
#ifdef VOLUME_LIMIT_7G
    const bool own = own_7g();
#else
    const bool own = false;
#endif
    /* Classic (7G)'s draws its own title bar in the whole screen */
    viewportmanager_theme_enable(SCREEN_MAIN, !own, &vp);
    /* the text centred and the bar left to right in every language, as Now
       Playing's is */
    vp.flags &= ~VP_FLAG_ALIGNMENT_MASK;

    bool done = false, set = false, redraw = true, dirty = false;
    while (!done)
    {
        if (redraw)
        {
#ifdef VOLUME_LIMIT_7G
            if (own)
                draw_7g(PART_WHOLE);
            else
#endif
            draw();
            redraw = dirty = false;
        }
        /* the wheel's next steps first, then the row once */
        else if (dirty && button_queue_empty())
        {
#ifdef VOLUME_LIMIT_7G
            if (own)
                draw_7g(PART_BOX);
            else
#endif
            update_row();
            dirty = false;
        }
#ifdef VOLUME_LIMIT_7G
        else if (own && classic5g_title_bar_state() != bar_shown)
            draw_7g(PART_BAR);
#endif
        keyclick_set_callback(click, NULL);
        const int action = get_action(CONTEXT_TREE | ALLOW_SOFTLOCK, HZ / 2);
        /* the music's previous and next, as in the list of values it
           replaces */
        if (gui_list_skip_track(action))
            continue;
        switch (action)
        {
            case ACTION_STD_NEXT:
            case ACTION_STD_NEXTREPEAT:
                dirty |= step(wheel_steps());
                break;
            case ACTION_STD_PREV:
            case ACTION_STD_PREVREPEAT:
                dirty |= step(-wheel_steps());
                break;
            /* a remote's volume buttons: the triangle, heard at once, two of
               the hundred steps a press as they set the volume elsewhere */
            case ACTION_SETTINGS_INC:
            case ACTION_SETTINGS_INCREPEAT:
                dirty |= step(2);
                break;
            case ACTION_SETTINGS_DEC:
            case ACTION_SETTINGS_DECREPEAT:
                dirty |= step(-2);
                break;
            case ACTION_STD_OK:
                set = done = true;
                break;
            case ACTION_STD_CANCEL:
                done = true;
                break;
            case ACTION_STD_MENU:
                menu_request_root();
                done = true;
                break;
            case ACTION_LIST_PLAYPAUSE:
                /* to listen while choosing: what is loaded plays or pauses;
                   a remote's Play with the radio on, the radio, in place, as
                   in the lists (list.c) */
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
#ifdef HAVE_BACKLIGHT
                /* the screen gone dark: out as by Menu, so that the volume
                   heard isn't left playing unseen, nor a press that wakes it
                   kept as a limit unseen */
                if (!is_backlight_on(false))
                {
                    done = true;
                    break;
                }
#endif
                /* the volume set meanwhile, as by Night Mode or an accessory:
                   the fill showing it, and the triangle at it if it wasn't
                   moved */
                if (global_status.volume != seen_volume)
                {
                    if (!moved)
                        limit = volume_place();
                    dirty = true;
                }
                break;
            default:
                done = default_event_handler(action) == SYS_USB_CONNECTED;
                break;
        }
    }

    /* kept by Select, the limit the triangle is at, moved or not: the one
       the screen shows. The volume as it was set again under it, which
       sound_set_volume() caps and keeps, before the one heard goes, so that a
       louder one is never heard for a moment. Any other way out, the volume
       and the limit as they were: the volume heard was the codec's alone */
    if (set && limit != volume_limit_step())
    {
        volume_limit_set(limit);
        settings_save();
        setvol();
    }
    sound_set_volume_heard(SOUND_VOLUME_AS_SET);
    action_volume_screen(false);
    viewportmanager_theme_undo(SCREEN_MAIN, false);
    pop_current_activity();
    if (!was_wide)
        menu_set_wide(false);
}
