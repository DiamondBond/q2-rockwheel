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
                                      update_screen ? TIMEOUT_NOBLOCK : HZ/5);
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
 * background the skin gives it (%Vb), the skin's backdrop being under all. */

#if LCD_HEIGHT >= 240
#define UNIT_GAP        5   /* from the digits to "MHz" */
#define MARK_W          11  /* the favourite's triangle beside the digits */
#define MARK_X          14  /* its middle, left of the digits */
#define MARK_UP         6   /* its top over the digits' baseline */
#define DIAL_LABEL_Y    2   /* the numbers' row */
#define DIAL_LINE_Y     27  /* the scale's line */
#define DIAL_TICKS      { 7, 5, 3 } /* a numbered MHz's, a MHz's, a half's */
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
#define DIAL_TICKS      { 5, 4, 2 }
#define DIAL_MARK_GAP   3
#define DIAL_MARK_W     5
#define NEEDLE_W        2
#define NEEDLE_Y        1
#endif
#define DIAL_STEP 500000 /* a tick each half MHz */
#define DIAL_LABEL_EVERY 4 /* MHz */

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
    const int width = w_digits + (unit ? UNIT_GAP + w_unit : 0);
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
        put_ltr(display, vp, x + w_digits + UNIT_GAP, base - unit_base, mhz);
        vp->font = font;
    }
    if (radio_current_preset() >= 0)
    {
        display->set_foreground(radio_colour(fav ? fav : svp, standby));
        triangle_up(display, x - MARK_X, base - MARK_UP, MARK_W);
    }
    display->set_drawmode(DRMODE_SOLID);
}

/* the band as the dial shows it: whole half MHz round the region's */
static void dial_band(int *lo, int *hi)
{
    const struct fm_region_data *fmr = &fm_region_data[global_settings.fm_region];
    *lo = fmr->freq_min / DIAL_STEP * DIAL_STEP;
    *hi = (fmr->freq_max + DIAL_STEP - 1) / DIAL_STEP * DIAL_STEP;
}

static int dial_x(int freq, int lo, int hi, int x0, int x1)
{
    /* rounded, in kHz so as not to overflow */
    const int span = (hi - lo) / 1000;
    return x0 + ((freq - lo) / 1000 * (x1 - x0) + span / 2) / span;
}

static void draw_dial(struct screen *display, struct wps_data *data,
                      struct skin_viewport *svp, bool standby)
{
    struct viewport *vp = &svp->vp;
    struct skin_viewport *needle = radio_vp(data, "needle");
    struct skin_viewport *fav = radio_vp(data, "fav");
    static const int ticks[] = DIAL_TICKS;
    const unsigned ink = radio_colour(svp, standby);
    const int freq = radio_get_current_frequency();
    int lo, hi, w;
    char label[8];
    dial_band(&lo, &hi);

    /* the ends' numbers within the viewport: as far in as half the widest */
    display->getstringsize("108", &w, NULL);
    const int pad = w / 2 + 1;
    const int x0 = pad, x1 = vp->width - 1 - pad;

    display->set_drawmode(DRMODE_FG);
    display->set_foreground(ink);
    for (int f = lo; f <= hi; f += DIAL_STEP)
    {
        const int x = dial_x(f, lo, hi, x0, x1);
        const bool whole = f % 1000000 == 0;
        const bool numbered = whole && (f / 1000000) % DIAL_LABEL_EVERY == 0;
        const int len = ticks[numbered ? 0 : whole ? 1 : 2];
        display->vline(x, DIAL_LINE_Y - len, DIAL_LINE_Y - 1);
        if (numbered)
        {
            snprintf(label, sizeof label, "%d", f / 1000000);
            display->getstringsize(label, &w, NULL);
            put_ltr(display, vp, x + 1 - w / 2, DIAL_LABEL_Y, label);
        }
    }
    display->hline(x0, x1, DIAL_LINE_Y);

    /* the favourites, the one tuned in the favourite's colour */
    const int count = radio_preset_count();
    for (int i = 0; i < count; i++)
    {
        const int f = radio_get_preset_freq(i);
        if (f < lo || f > hi)
            continue;
        display->set_foreground(f == freq && fav ? radio_colour(fav, standby) : ink);
        triangle_up(display, dial_x(f, lo, hi, x0, x1),
                    DIAL_LINE_Y + DIAL_MARK_GAP, DIAL_MARK_W);
    }

    /* the needle, the strip's height */
    display->set_foreground(needle ? radio_colour(needle, standby) : ink);
    display->fillrect(dial_x(freq, lo, hi, x0, x1) - NEEDLE_W / 2, NEEDLE_Y,
                      NEEDLE_W, vp->height - 2 * NEEDLE_Y);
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
#else
    const void *backdrop = NULL;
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
