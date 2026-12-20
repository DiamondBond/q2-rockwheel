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


#include "config.h"
#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include "skin_engine/skin_engine.h"
#include "settings.h"
#include "radio.h"
#include "tuner.h"
#include "action.h"
#include "appevents.h"
#include "statusbar-skinned.h"
#include "option_select.h"
#ifdef HAVE_TOUCHSCREEN
#include "sound.h"
#include "misc.h"
#endif
#include "skin_engine/wps_internals.h"
#include "skin_engine/skin_display.h"
#include "string-extra.h"
#include <string.h>
#include "lcd.h"
#include "presets.h"
#include "fmradio.h"
#include "font.h"
#include "gui/ui_theme.h"


char* default_radio_skin(enum screen_type screen)
{
    (void)screen;
    static char default_fms[] =
        "%s%?Ti<%Ti. |>%?Tn<%Tn|%Tf>\n"
        "%Sx(Station:) %tf MHz\n"
        "%?St(force fm mono)<%Sx(Force Mono)|%?ts<%Sx(Stereo)|%Sx(Mono)>>\n"
#ifdef HAVE_RADIO_RSSI
        "%Sx(Signal strength:) %tr dBuV\n"
#endif
        "%pb\n"
#ifdef HAVE_RDS_CAP
        "\n%s%ty\n"
        "%s%tz\n"
#endif
        ;
    return default_fms;
}

void fms_fix_displays(enum fms_exiting toggle_state)
{
    FOR_NB_SCREENS(i)
    {
        struct gui_wps *gwps = skin_get_gwps(FM_SCREEN, i);
        if (toggle_state == FMS_ENTER)
        {
            viewportmanager_theme_enable(i, skin_has_sbs(gwps), NULL);
#ifdef HAVE_BACKDROP_IMAGE
            skin_backdrop_show(gwps->data->backdrop_id);
#endif
            screens[i].clear_display();
            /* force statusbar/skin update since we just cleared the whole screen */
            send_event(GUI_EVENT_ACTIONUPDATE, (void*)1);
        }
        else
        {
            screens[i].scroll_stop();
#ifdef HAVE_BACKDROP_IMAGE
            skin_backdrop_show(sb_get_backdrop(i));
#endif
            viewportmanager_theme_undo(i, skin_has_sbs(gwps));
        }
#ifdef HAVE_TOUCHSCREEN
        if (i==SCREEN_MAIN && !gwps->data->touchregions)
            touchscreen_set_mode(toggle_state == FMS_ENTER ? 
                                 TOUCHSCREEN_BUTTON : global_settings.touch_mode);
#endif
    }
}
        

int fms_do_button_loop(bool update_screen)
{
    int button = skin_wait_for_action(FM_SCREEN, CONTEXT_FM|ALLOW_SOFTLOCK,
                                      update_screen ? TIMEOUT_NOBLOCK : HZ/5,
                                      NULL, NULL);
#ifdef HAVE_TOUCHSCREEN
    struct gui_wps *gwps = skin_get_gwps(FM_SCREEN, SCREEN_MAIN);
    int offset;
    if (button == ACTION_TOUCHSCREEN)
        button = skin_get_touchaction(gwps, &offset);
    switch (button)
    {
        case ACTION_WPS_STOP:
            return ACTION_FM_STOP;
        case ACTION_STD_CANCEL:
            return ACTION_FM_EXIT;
        case ACTION_WPS_VOLUP:
            return ACTION_SETTINGS_INC;
        case ACTION_WPS_VOLDOWN:
            return ACTION_SETTINGS_DEC;
        case ACTION_WPS_PLAY:
            return ACTION_FM_PLAY;
        case ACTION_STD_MENU:
            return ACTION_FM_MENU;
        case ACTION_TOUCH_SCROLLBAR:
            /* TODO - skin_get_touchaction has this hardcoded to seek in
             * current track, refactor it if this is ever implemented. */
            break;
    }   
#endif
    return button;
}


/* The radio screen's frequency and dial, which a skin can't draw: the
 * digits and "MHz" centred as one line in two fonts, a favourite's mark
 * beside them, and the dial's scale. The skin's viewports name them:
 *
 *  freq    the digits, in its font, on its first row; centred in its width
 *          with "MHz" after them on their baseline
 *  unit    only read: the font and colours of "MHz"
 *  fav     only read: the colours of a favourite's mark beside the digits,
 *          and of the one under the needle
 *  dial    the scale over the region's band, its numbers in its font, the
 *          favourites marked under its line
 *  needle  only read: the needle's colours
 *
 * Each is drawn as the skin clears its viewport (skin_render()). Its colours
 * are the viewport's: the foreground, and in standby, the radio paused, the
 * background the skin gives it (%Vb), the skin's backdrop being under all.
 *
 * In a theme with UI_METRIC_RADIO_7G, as a stock iPod classic draws them:
 * "MHz" closer, both mirrored under their foot (freq reaching as far down
 * as the reflection), and the dial a tick each MHz (dial_7g), its needle
 * stock's gradient whatever the "needle" viewport's colours. */

#if LCD_HEIGHT >= 240
#define UNIT_GAP        5   /* from the digits to "MHz" */
#define MARK_W          11  /* the favourite's triangle beside the digits */
#define MARK_X          14  /* its middle, left of the digits */
#define MARK_UP         6   /* its top over the digits' baseline */
#define DIAL_LABEL_Y    2   /* the numbers' row */
#define DIAL_LINE_Y     27  /* the scale's line */
#define DIAL_TICK_LABEL 7   /* the ticks' lengths: a numbered MHz's */
#define DIAL_TICK_MHZ   5   /* a MHz's */
#define DIAL_TICK_HALF  3   /* a half's */
#define DIAL_MARK_GAP   4   /* the favourites' triangles under the line */
#define DIAL_MARK_W     7
#define NEEDLE_W        2
#define NEEDLE_Y        2   /* from the viewport's top, and its foot */
#else /* the iPod photo's 220x176 */
#define UNIT_GAP        3
#define MARK_W          7
#define MARK_X          10
#define MARK_UP         4
#define DIAL_LABEL_Y    1
#define DIAL_LINE_Y     20
#define DIAL_TICK_LABEL 5
#define DIAL_TICK_MHZ   4
#define DIAL_TICK_HALF  2
#define DIAL_MARK_GAP   3
#define DIAL_MARK_W     5
#define NEEDLE_W        2
#define NEEDLE_Y        1
#endif
#define DIAL_STEP 500000 /* a tick each half MHz */
#define DIAL_LABEL_EVERY 4 /* MHz */

/* A dial's look, in rows of its viewport */
struct dial_look {
    int step;           /* Hz from a tick to the next */
    bool band_nearest;  /* the band's ends the steps nearest the region's,
                           else the steps round them */
    int end_in[2];      /* the ends' columns so far in from the left side
                           and the right; 0, 0: half the width of "108" and
                           a pixel in */
    int label_every;    /* MHz from a number to the next */
    int label_y;        /* the numbers' row */
    int line_y;         /* the line's first row */
    int line_rows;      /* its rows: 1 solid, else dotted (blend_px()) */
    int tick[3][2];     /* the rows of a numbered MHz's tick, a MHz's, a
                           half's */
    int mark_y;         /* the favourites' triangles' tips' row */
    int mark_w;
    int needle_dx;      /* the needle's first column from the frequency's */
    int needle_y;       /* and its rows, from this far down to as far up */
};

/* RockWheel's: a tick each half MHz standing on the line, the numbers over
   it, the needle in the strip's middle */
static const struct dial_look dial_rockwheel = {
    .step = DIAL_STEP, .band_nearest = false, .end_in = { 0, 0 },
    .label_every = DIAL_LABEL_EVERY, .label_y = DIAL_LABEL_Y,
    .line_y = DIAL_LINE_Y, .line_rows = 1,
    .tick = { { DIAL_LINE_Y - DIAL_TICK_LABEL, DIAL_LINE_Y - 1 },
              { DIAL_LINE_Y - DIAL_TICK_MHZ, DIAL_LINE_Y - 1 },
              { DIAL_LINE_Y - DIAL_TICK_HALF, DIAL_LINE_Y - 1 } },
    .mark_y = DIAL_LINE_Y + DIAL_MARK_GAP, .mark_w = DIAL_MARK_W,
    .needle_dx = -NEEDLE_W / 2, .needle_y = NEEDLE_Y,
};

#if defined(UI_CLASSIC_7G) && LCD_DEPTH == 16 && LCD_HEIGHT >= 240
#define RADIO_HAS_7G
/* A stock iPod classic's (firmware 2.0.5), as the owner's photos show it on
   the band's 36 rows from row 204: a tick each MHz from 88 to 108 for
   Europe's band, x 19 to 301, crossing a dotted line on rows 217-218, the
   even ones 10 rows tall and numbered under it (their digits from row 226 in
   the 14 px font), the odd ones 4 rows; the needle from the frequency's
   column, 2 px wide, the band's height */
static const struct dial_look dial_7g = {
    .step = 1000000, .band_nearest = true, .end_in = { 19, 18 },
    .label_every = 2, .label_y = 19,
    .line_y = 13, .line_rows = 2,
    .tick = { { 9, 18 }, { 12, 15 }, { 12, 15 } },
    .mark_y = 16, .mark_w = 7,
    .needle_dx = 0, .needle_y = 0,
};
#define UNIT_GAP_7G 1   /* "MHz" 5 px from a digit's ink, as stock's */
#define DOT_ALPHA   96  /* of 256 of the dial's ink: a dot on an even column,
                           the ground between */

/* The reflection: right under the foot, of 256 of the ink REFLECT_ALPHA at
   its first row, fading evenly to none after REFLECT_ROWS rows, as stock's
   (its emulator's frames) */
#define REFLECT_ALPHA 80
#define REFLECT_ROWS  40

/* The needle: stock's, each of its 2 columns an orange gradient, dark at the
   top and brightest near the foot, linear between its colours at these rows
   of a needle NEEDLE_7G_ROWS tall (within an RGB565 step of stock's) */
#define NEEDLE_7G_ROWS  36
#define NEEDLE_7G_KNOTS 4
static const unsigned char needle_7g_row[NEEDLE_7G_KNOTS] = { 0, 6, 27, 35 };
static const unsigned needle_7g[NEEDLE_W][NEEDLE_7G_KNOTS] = {
    { 0x6a4e10, 0x9d7219, 0xffc82f, 0xecba2b },
    { 0x3e2f07, 0x5a440e, 0xba9122, 0xb18a21 },
};

static bool radio_7g(void)
{
    return ui_metric(UI_METRIC_RADIO_7G) > 0;
}
#endif

static const struct dial_look *dial_look(void)
{
#ifdef RADIO_HAS_7G
    if (radio_7g())
        return &dial_7g;
#endif
    return &dial_rockwheel;
}

static struct skin_viewport *radio_vp(struct wps_data *data, const char *label)
{
    return skin_find_item(label, SKIN_FIND_VP, data);
}

/* the viewport's colour now: its foreground, or in standby its background */
static unsigned radio_colour(const struct skin_viewport *svp, bool standby)
{
    return standby ? svp->plain_bg : svp->vp.fg_pattern;
}

/* text at x of the viewport from its left whatever the language's direction:
   the frequency and the dial read left to right */
static void put_ltr(struct screen *display, const struct viewport *vp,
                    int x, int y, const char *text)
{
    int w;
    display->getstringsize(text, &w, NULL);
    display->putsxy(VP_IS_RTL(vp) ? vp->width - w - x : x, y, text);
}

/* a triangle pointing up, w wide (odd), its tip at (cx, top) */
static void triangle_up(struct screen *display, int cx, int top, int w)
{
    for (int i = 0; i < (w + 1) / 2; i++)
        display->hline(cx - i, cx + i, top + i);
}

/* in MHz, with the decimals the region's steps need */
static void format_mhz(char *buf, size_t size, int freq)
{
    const int step = fm_region_data[global_settings.fm_region].freq_step;
    const int khz = freq / 1000;
    if (step % 100000)
        snprintf(buf, size, "%d.%02d", khz / 1000, (khz % 1000) / 10);
    else
        snprintf(buf, size, "%d.%d", khz / 1000, (khz % 1000) / 100);
}

#ifdef RADIO_HAS_7G
/* a pixel a of 256 of the way to the colour */
static void blend_px(fb_data *p, unsigned colour, int a)
{
    const unsigned c = FB_UNPACK_SCALAR_LCD(*p);
    const int r = (RGB_UNPACK_RED(c) * (256 - a)
                   + RGB_UNPACK_RED(colour) * a + 128) >> 8;
    const int g = (RGB_UNPACK_GREEN(c) * (256 - a)
                   + RGB_UNPACK_GREEN(colour) * a + 128) >> 8;
    const int b = (RGB_UNPACK_BLUE(c) * (256 - a)
                   + RGB_UNPACK_BLUE(colour) * a + 128) >> 8;
    *p = FB_SCALARPACK_LCD(LCD_RGBPACK(r, g, b));
}

/* how much of the ink, of 256, a pixel drawn over the ground is: its
   colour's way from the ground's taken along the ink's, so that the
   channels of RGB565's few steps between a pale ink and a pale ground all
   count */
static int ink_share(fb_data px, fb_data ground, unsigned ink)
{
    if (px == ground)
        return 0;
    const unsigned p = FB_UNPACK_SCALAR_LCD(px), g = FB_UNPACK_SCALAR_LCD(ground);
    const int pr = RGB_UNPACK_RED(p) - RGB_UNPACK_RED(g);
    const int pg = RGB_UNPACK_GREEN(p) - RGB_UNPACK_GREEN(g);
    const int pb = RGB_UNPACK_BLUE(p) - RGB_UNPACK_BLUE(g);
    const int ir = RGB_UNPACK_RED(ink) - RGB_UNPACK_RED(g);
    const int ig = RGB_UNPACK_GREEN(ink) - RGB_UNPACK_GREEN(g);
    const int ib = RGB_UNPACK_BLUE(ink) - RGB_UNPACK_BLUE(g);
    const int den = ir * ir + ig * ig + ib * ib;
    if (den < 48) /* the ink nearly the ground: nothing to see */
        return 0;
    const int share = (pr * ir + pg * ig + pb * ib) * 256 / den;
    return MAX(0, MIN(256, share));
}

/* The digits and "MHz" mirrored under their foot (the row of a "1"'s last),
   fading, over the ground. Their ink read back from the screen against the
   backdrop under it, the font's edges too: in their colour. In the
   viewport's rows, as deep as it reaches */
static void draw_reflection(const struct viewport *vp, int foot, unsigned ink)
{
    const fb_data *const backdrop = lcd_get_backdrop();
    if (!backdrop || foot < 2)
        return;
    extern struct frame_buffer_t lcd_framebuffer_default;
    fb_data *const fb = lcd_framebuffer_default.fb_ptr;
    const int x0 = MAX(vp->x, 0), x1 = MIN(vp->x + vp->width, LCD_WIDTH);
    const int bottom = MIN(vp->y + vp->height, LCD_HEIGHT);
    const int y_foot = vp->y + foot;
    if (x0 >= x1 || y_foot < 2 || y_foot >= bottom)
        return;

    for (int d = 0; d < REFLECT_ROWS; d++)
    {
        const int from = y_foot - d, to = y_foot + 1 + d;
        if (from < vp->y || to >= bottom)
            break;
        const int alpha = REFLECT_ALPHA * (REFLECT_ROWS - d) / REFLECT_ROWS;
        for (int x = x0; x < x1; x++)
        {
            const int share = ink_share(fb[from * LCD_FBWIDTH + x],
                                        backdrop[from * LCD_FBWIDTH + x], ink);
            if (share)
                blend_px(&fb[to * LCD_FBWIDTH + x], ink, share * alpha >> 8);
        }
    }
}

/* the needle's 2 columns from x, its height rows from y0 */
static void draw_needle_7g(struct screen *display, int x, int y0, int height)
{
    for (int y = 0; y < height; y++)
    {
        /* the row in a needle NEEDLE_7G_ROWS tall, in 256ths, and the
           colours it lies between */
        const int at = height > 1 ? y * (NEEDLE_7G_ROWS - 1) * 256 / (height - 1) : 0;
        int k = 0;
        while (k < NEEDLE_7G_KNOTS - 2 && at >= needle_7g_row[k + 1] * 256)
            k++;
        const int t = (at - needle_7g_row[k] * 256)
                      / (needle_7g_row[k + 1] - needle_7g_row[k]);
        for (int c = 0; c < NEEDLE_W; c++)
        {
            const unsigned a = needle_7g[c][k], b = needle_7g[c][k + 1];
            int rgb[3];
            for (int i = 0; i < 3; i++)
            {
                const int s = 16 - 8 * i;
                rgb[i] = (((a >> s) & 0xff) * (256 - t)
                          + ((b >> s) & 0xff) * t + 128) >> 8;
            }
            display->set_foreground(LCD_RGBPACK(rgb[0], rgb[1], rgb[2]));
            display->drawpixel(x + c, y0 + y);
        }
    }
}
#endif

static void draw_frequency(struct screen *display, struct wps_data *data,
                           struct skin_viewport *svp, bool standby)
{
    struct viewport *vp = &svp->vp;
    struct skin_viewport *unit = radio_vp(data, "unit");
    struct skin_viewport *fav = radio_vp(data, "fav");
    const int freq = radio_get_current_frequency();
    char digits[12];
    const char *mhz = "MHz";
    int w_digits, w_unit = 0;
    format_mhz(digits, sizeof digits, freq);

    const struct font *pf = font_get(vp->font);
    display->getstringsize(digits, &w_digits, NULL);
    if (unit)
        font_getstringsize(mhz, &w_unit, NULL, unit->vp.font);
#ifdef RADIO_HAS_7G
    const int gap = radio_7g() ? UNIT_GAP_7G : UNIT_GAP;
#else
    const int gap = UNIT_GAP;
#endif
    const int width = w_digits + (unit ? gap + w_unit : 0);
    const int x = (vp->width - width) / 2;
    const int base = pf->ascent;

    display->set_drawmode(DRMODE_FG);
    display->set_foreground(radio_colour(svp, standby));
    put_ltr(display, vp, x, 0, digits);
    if (unit)
    {
        /* "MHz" on the digits' baseline, in its own font */
        const int font = vp->font;
        const int unit_base = font_get(unit->vp.font)->ascent;
        vp->font = unit->vp.font;
        display->set_foreground(radio_colour(unit, standby));
        put_ltr(display, vp, x + w_digits + gap, base - unit_base, mhz);
        vp->font = font;
    }
#ifdef RADIO_HAS_7G
    if (radio_7g() && display->screen_type == SCREEN_MAIN)
        draw_reflection(vp, base - 1, radio_colour(svp, standby));
#endif
    if (radio_current_preset() >= 0)
    {
        display->set_foreground(radio_colour(fav ? fav : svp, standby));
        triangle_up(display, x - MARK_X, base - MARK_UP, MARK_W);
    }
    display->set_drawmode(DRMODE_SOLID);
}

/* the band as the dial shows it: the look's steps round the region's, or
   nearest its ends */
static void dial_band(const struct dial_look *look, int *lo, int *hi)
{
    const struct fm_region_data *fmr = &fm_region_data[global_settings.fm_region];
    const int step = look->step;
    if (look->band_nearest)
    {
        *lo = (fmr->freq_min + step / 2) / step * step;
        *hi = (fmr->freq_max + step / 2) / step * step;
    }
    else
    {
        *lo = fmr->freq_min / step * step;
        *hi = (fmr->freq_max + step - 1) / step * step;
    }
}

static int dial_x(int freq, int lo, int hi, int x0, int x1)
{
    /* rounded to the nearest also left of the band's first tick, where a
       dial whose band ends at the steps nearest the region's has the
       region's lowest frequency; in kHz so as not to overflow */
    const int span = (hi - lo) / 1000;
    const int num = (freq - lo) / 1000 * (x1 - x0);
    return x0 + (num >= 0 ? (num + span / 2) / span
                          : -((span / 2 - num) / span));
}

static void draw_dial(struct screen *display, struct wps_data *data,
                      struct skin_viewport *svp, bool standby)
{
    struct viewport *vp = &svp->vp;
    struct skin_viewport *needle = radio_vp(data, "needle");
    struct skin_viewport *fav = radio_vp(data, "fav");
    const struct dial_look *look = dial_look();
    const unsigned ink = radio_colour(svp, standby);
    const int freq = radio_get_current_frequency();
    int lo, hi, w;
    char label[8];
    dial_band(look, &lo, &hi);

    /* the ends' numbers within the viewport: as far in as half the widest */
    int left = look->end_in[0], right = look->end_in[1];
    if (!left && !right)
    {
        display->getstringsize("108", &w, NULL);
        left = right = w / 2 + 1;
    }
    const int x0 = left, x1 = vp->width - 1 - right;

#ifdef RADIO_HAS_7G
    /* the dotted line under the ticks: the ground's pixels read and
       blended, on the main screen's framebuffer as the skin draws there */
    if (look->line_rows > 1 && display->screen_type == SCREEN_MAIN)
    {
        extern struct frame_buffer_t lcd_framebuffer_default;
        fb_data *const fb = lcd_framebuffer_default.fb_ptr;
        for (int y = vp->y + look->line_y;
             y < vp->y + look->line_y + look->line_rows; y++)
        {
            if (y < 0 || y >= LCD_HEIGHT)
                continue;
            for (int x = MAX(vp->x + x0, 0); x <= MIN(vp->x + x1, LCD_WIDTH - 1); x++)
                if (x % 2 == 0)
                    blend_px(&fb[y * LCD_FBWIDTH + x], ink, DOT_ALPHA);
        }
    }
#endif
    display->set_drawmode(DRMODE_FG);
    display->set_foreground(ink);
    for (int f = lo; f <= hi; f += look->step)
    {
        const int x = dial_x(f, lo, hi, x0, x1);
        const bool whole = f % 1000000 == 0;
        const bool numbered = whole && (f / 1000000) % look->label_every == 0;
        const int *tick = look->tick[numbered ? 0 : whole ? 1 : 2];
        display->vline(x, tick[0], tick[1]);
        if (numbered)
        {
            snprintf(label, sizeof label, "%d", f / 1000000);
            display->getstringsize(label, &w, NULL);
            put_ltr(display, vp, x + 1 - w / 2, look->label_y, label);
        }
    }
    if (look->line_rows == 1)
        display->hline(x0, x1, look->line_y);

    /* the favourites, the one tuned in the favourite's colour */
    const int count = radio_preset_count();
    for (int i = 0; i < count; i++)
    {
        const int f = radio_get_preset_freq(i);
        if (f < lo || f > hi)
            continue;
        display->set_foreground(f == freq && fav ? radio_colour(fav, standby) : ink);
        triangle_up(display, dial_x(f, lo, hi, x0, x1), look->mark_y,
                    look->mark_w);
    }

    /* the needle, the strip's height */
    const int needle_x = dial_x(freq, lo, hi, x0, x1) + look->needle_dx;
    const int needle_h = vp->height - 2 * look->needle_y;
#ifdef RADIO_HAS_7G
    if (look == &dial_7g)
        draw_needle_7g(display, needle_x, look->needle_y, needle_h);
    else
#endif
    {
        display->set_foreground(needle ? radio_colour(needle, standby) : ink);
        display->fillrect(needle_x, look->needle_y, NEEDLE_W, needle_h);
    }
    display->set_drawmode(DRMODE_SOLID);
}

/* A line of the main menu's pane, centred in its hidden viewport's box, in
   its font and colour, from the pane's viewport */
static void pane_line(struct screen *display, struct wps_data *data,
                      const struct viewport *pane, const char *label,
                      const char *text)
{
    struct skin_viewport *line = radio_vp(data, label);
    if (!line || !text || !text[0])
        return;
    struct viewport *vp = (struct viewport *)pane;
    const int font = vp->font;
    char fitted[72];
    int w;
    vp->font = line->vp.font;
    display->getstringsize(text, &w, NULL);
    if (w > line->vp.width)
    {
        /* one wider than its box ended with an ellipsis, not mid-word */
        skin_fit_with_ellipsis(fitted, strlcpy(fitted, text, sizeof fitted),
                               sizeof fitted, vp->font, line->vp.width);
        text = fitted;
        display->getstringsize(text, &w, NULL);
    }
    display->set_foreground(line->vp.fg_pattern);
    put_ltr(display, vp, line->vp.x - vp->x + MAX(0, (line->vp.width - w) / 2),
            line->vp.y - vp->y, text);
    vp->font = font;
}

/* Radio selected in the main menu: the frequency, the station and its text
   over the pane, without the note the backdrop has there. The pane's rows in
   the colour each has at the box's right end, past the note (a theme
   without a backdrop: its background); the list's shadow comes over it
   after, as over all that is drawn on the pane */
static void draw_pane(struct screen *display, struct wps_data *data,
                      struct skin_viewport *svp)
{
    struct viewport *vp = &svp->vp;
#if LCD_DEPTH == 16
    const fb_data *backdrop = display->screen_type == SCREEN_MAIN ?
                              lcd_get_backdrop() : NULL;
#endif
    for (int y = 0; y < vp->height; y++)
    {
#if LCD_DEPTH == 16
        if (backdrop)
            display->set_foreground(FB_UNPACK_SCALAR_LCD(
                backdrop[(vp->y + y) * LCD_WIDTH + vp->x + vp->width - 1]));
        else
#endif
            display->set_foreground(vp->bg_pattern);
        display->hline(0, vp->width - 1, y);
    }

    char freq[12], name[MAX_FMPRESET_LEN + 1] = "", text[65] = "";
    format_mhz(freq, sizeof freq, radio_get_current_frequency());
#ifdef HAVE_RDS_CAP
    tuner_get_rds_info(RADIO_RDS_NAME, name, sizeof name);
    tuner_get_rds_info(RADIO_RDS_TEXT, text, sizeof text);
#endif
    if (!name[0] && radio_current_preset() >= 0)
        radio_get_preset_name(radio_current_preset(), name, sizeof name);
    display->set_drawmode(DRMODE_FG);
    pane_line(display, data, vp, "panefreq", freq);
    pane_line(display, data, vp, "paneunit", "MHz");
    pane_line(display, data, vp, "panestation", name);
    pane_line(display, data, vp, "panetext", text);
    display->set_drawmode(DRMODE_SOLID);
}

void radio_skin_draw(struct gui_wps *gwps, struct skin_viewport *svp,
                     const char *label, bool radio_screen)
{
    const bool standby = get_radio_status() == FMRADIO_PAUSED;
    struct screen *display = gwps->display;
    const unsigned fg = display->get_foreground();
    if (radio_screen && !strcmp(label, "freq"))
        draw_frequency(display, gwps->data, svp, standby);
    else if (radio_screen && !strcmp(label, "dial"))
        draw_dial(display, gwps->data, svp, standby);
    else if (!strcmp(label, "radiopane"))
        draw_pane(display, gwps->data, svp);
    display->set_foreground(fg);
}
