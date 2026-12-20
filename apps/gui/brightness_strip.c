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

#if defined(HAVE_BACKLIGHT_BRIGHTNESS) && defined(HAVE_LCD_COLOR)
#include <string.h>
#include "system.h"
#include "kernel.h"
#include "lcd.h"
#include "font.h"
#include "button.h"
#include "backlight.h"
#include "action.h"
#include "settings.h"
#include "lang.h"
#include "language.h"
#include "misc.h"
#include "list.h"
#include "menu.h"
#include "screen_access.h"
#include "viewport.h"
#include "statusbar-skinned.h"
#include "ui_theme.h"
#include "transition.h"
#include "wheel_policy.h"
#include "skin_engine/skin_engine.h"
#include "skin_engine/menu_cover.h"
#include "brightness_strip.h"
#include "brightness_glyphs.h"
#include "volume_limit.h"
#ifdef UI_CLASSIC_5G_BRIGHTNESS
#include "classic5g_brightness_art.h"
#endif
#if defined(UI_CLASSIC_7G) && defined(USB_IPOD_IDENTITY) \
    && defined(UI_CLASSIC_5G_POWER)
#include "classic5g_power.h"
/* Classic (7G)'s slider screen as stock 2.0.5's (slider_draw_7g()) */
#define SLIDER_7G
#endif

extern void lcd_alpha_bitmap_part(const unsigned char *src, int src_x,
                                  int src_y, int stride, int x, int y,
                                  int width, int height);

/* a bar's body: a taller bar has its reflection under it, as Classic's
   (PB.bmp's rows 14-22) */
#define BODY_ROWS  14

/* a toward b by pct; the parts signed, as b's may be the smaller */
static unsigned mix(unsigned a, unsigned b, int pct)
{
    const int ar = RGB_UNPACK_RED(a), ag = RGB_UNPACK_GREEN(a), ab = RGB_UNPACK_BLUE(a);
    return LCD_RGBPACK(ar + ((int)RGB_UNPACK_RED(b) - ar) * pct / 100,
                       ag + ((int)RGB_UNPACK_GREEN(b) - ag) * pct / 100,
                       ab + ((int)RGB_UNPACK_BLUE(b) - ab) * pct / 100);
}

static bool classic(void)
{
    return ui_theme_classic_family();
}

/* a bar's fill for the brightness: its share of the most, as the volume's
   bar, so that the least still shows a little */
static int bar_fill(int width)
{
    return (global_settings.brightness * width + MAX_BRIGHTNESS_SETTING / 2)
           / MAX_BRIGHTNESS_SETTING;
}

/* a sun with its top at y, its colour from top to foot: Classic's the
   speakers' greys, as its Now Playing's, another theme's its grey */
static void draw_sun(const unsigned char *alpha, int size, int x, int y)
{
    unsigned top, foot;
    if (classic())
    {
        const bool dark = ui_theme_dark();
        top = dark ? LCD_RGBPACK(0xf2, 0xf2, 0xf6) : LCD_RGBPACK(0x5a, 0x5d, 0x63);
        foot = dark ? LCD_RGBPACK(0xb8, 0xbc, 0xc4) : LCD_RGBPACK(0x1e, 0x20, 0x24);
    }
    else
        top = foot = ui_colour(UI_COLOUR_GROUP_TEXT);
    lcd_set_drawmode(DRMODE_FG);
    for (int row = 0; row < size; row++)
    {
        lcd_set_foreground(mix(top, foot, row * 100 / (size - 1)));
        lcd_alpha_bitmap_part(alpha, 0, row, size, x, y + row, size, 1);
    }
    lcd_set_drawmode(DRMODE_SOLID);
}

/* a step of the wheel: the brightness at once */
static bool step(int steps)
{
    const int value = MAX(MIN(global_settings.brightness + steps,
                              MAX_BRIGHTNESS_SETTING), MIN_BRIGHTNESS_SETTING);
    if (value == global_settings.brightness)
        return false;
    global_settings.brightness = value;
    backlight_set_brightness(value);
    return true;
}

/* The suns on the slider screen, where Volume Limit's speakers stand:
   beside its bar, the small one's right edge on the left speaker's and the
   large one's left edge on the right one's, both on the left speaker's
   middle; where Now Playing has its speaker under the bar (Modern) or none
   (Dieter's plain bar), under the bar's ends, in the middle of the rows
   between the bar and the screen's foot */
static void row_suns(const struct volume_limit_row *r)
{
    const int small = BRIGHTNESS_SUN_SMALL, large = BRIGHTNESS_SUN_LARGE;
    const struct bitmap *left = r->speaker[0];
    int small_x, large_x, twice_middle;
    if (!r->plain && left && r->speaker_y[0] < r->y + MIN(r->rows, BODY_ROWS))
    {
        const int left_end = r->speaker_x[0] + left->width;
        small_x = left_end - small;
        large_x = r->speaker[1] ? r->speaker_x[1] : r->x + r->width + r->x - left_end;
        twice_middle = 2 * r->speaker_y[0] + left->height;
    }
    else
    {
        small_x = r->x;
        large_x = r->x + r->width - large;
        twice_middle = r->y + r->rows + LCD_HEIGHT;
    }
    draw_sun(brightness_sun_small_alpha, small, small_x, (twice_middle - small) / 2);
    draw_sun(brightness_sun_large_alpha, large, large_x, (twice_middle - large) / 2);
}

#ifdef UI_CLASSIC_5G_BRIGHTNESS
/* a colour of classic5g_brightness_art.h's */
static fb_data art_pixel(unsigned c)
{
    return FB_RGBPACK_LCD(c >> 11, (c >> 5) & 63, c & 31);
}

/* Classic (5G)'s slider screen, as a stock 5G's (UI_METRIC_BRIGHTNESS_5G):
   no text, on the look's ground, white in the light one, Now Playing's bar
   across the middle between the suns, filled to the brightness, in
   Classic's colour if it has one. The pictures are runs of pixels at their
   places on the screen, each look's its own, written into the frame buffer
   as they are, the same in every language */
static void slider_draw_5g(struct viewport *vp)
{
    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *last = display->set_viewport(vp);
    const unsigned fg = display->get_foreground();
    const int look = ui_theme_dark() ? 1 : 0;
    const unsigned long ground = classic5g_brightness_ground[look];
    display->set_drawmode(DRMODE_SOLID);
    display->set_foreground(LCD_RGBPACK(ground >> 16, (ground >> 8) & 0xff, ground & 0xff));
    display->fillrect(0, 0, vp->width, vp->height);
    display->set_foreground(fg);
    for (const unsigned short *w = classic5g_brightness_runs[look];
         w[0] != CLASSIC5G_BRIGHTNESS_END; )
    {
        const bool repeat = w[2] & CLASSIC5G_BRIGHTNESS_REPEAT;
        const int n = w[2] & ~CLASSIC5G_BRIGHTNESS_REPEAT;
        fb_data *p = FBADDR(w[0], w[1]);
        for (int i = 0; i < n; i++)
            p[i] = art_pixel(w[repeat ? 3 : 3 + i]);
        w += repeat ? 4 : 3 + n;
    }
    /* the fill's tile, in Classic's colour as Now Playing's bar takes it */
    fb_data tile[CLASSIC5G_BRIGHTNESS_ROWS][CLASSIC5G_BRIGHTNESS_TILE];
    const bool accent = ui_theme_accent_shown();
    for (int r = 0; r < CLASSIC5G_BRIGHTNESS_ROWS; r++)
        for (int c = 0; c < CLASSIC5G_BRIGHTNESS_TILE; c++)
        {
            tile[r][c] = art_pixel(classic5g_brightness_fill[r][c]);
            if (accent)
                tile[r][c] = FB_SCALARPACK(ui_theme_accent(
                    FB_UNPACK_SCALAR_LCD(tile[r][c]), false));
        }
    const int fill = bar_fill(CLASSIC5G_BRIGHTNESS_W);
    for (int r = 0; r < CLASSIC5G_BRIGHTNESS_ROWS; r++)
    {
        fb_data *p = FBADDR(CLASSIC5G_BRIGHTNESS_X, CLASSIC5G_BRIGHTNESS_Y + r);
        for (int x = 0; x < fill; x++)
            p[x] = tile[r][x % CLASSIC5G_BRIGHTNESS_TILE];
    }
    display->update_viewport();
    display->set_viewport(last);
}
#endif

#ifdef SLIDER_7G
static bool slider_7g(void)
{
    return global_settings.ui_theme == UI_THEME_CLASSIC;
}

/* Classic (7G)'s, as stock 2.0.5's, in the whole screen without the skin:
   the dark title bar, the ground, the box with the moon, the track filled
   to the brightness and the sun, the percentage under it (classic5g_power.c).
   Whole, or the box and the percentage alone for a step, or the bar alone
   for a change of what it shows */
enum { SLIDER_WHOLE, SLIDER_STEP, SLIDER_BAR };
static int slider_bar_shown;
static void slider_draw_7g(struct viewport *vp, int part)
{
    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *last = display->set_viewport(vp);
    const unsigned fg = display->get_foreground();
    if (part != SLIDER_STEP)
    {
        slider_bar_shown = classic5g_title_bar_state();
        classic7g_settings_bar(str(LANG_BRIGHTNESS), FONT_UI);
    }
    if (part == SLIDER_WHOLE)
        classic7g_settings_ground(0, 0, LCD_WIDTH, LCD_HEIGHT, CLASSIC7G_GROUND_BRIGHT);
    if (part != SLIDER_BAR)
    {
        char pct[16];
        snprintf(pct, sizeof(pct), "%d%%",
                 brightness_percent(global_settings.brightness));
        classic7g_bright_draw(global_settings.brightness, MAX_BRIGHTNESS_SETTING,
                              pct, FONT_UI);
    }
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
    if (part == SLIDER_WHOLE)
        display->update();
    else if (part == SLIDER_BAR)
        display->update_rect(0, 0, LCD_WIDTH, CLASSIC7G_SETTINGS_TOP);
    else
        display->update_rect(0, CLASSIC7G_BRIGHT_TOP, LCD_WIDTH,
                             LCD_HEIGHT - CLASSIC7G_BRIGHT_TOP);
    display->set_viewport(last);
}
#endif

/* The slider screen in its viewport under the status line, whole, laid
   out as Volume Limit's (the owner, 2026-11-29; volume_limit.h): its text
   over the row, the bar in Volume Limit's place filled to the brightness,
   the suns at its speakers' places; Classic (5G)'s as a stock 5G's */
static void slider_draw(struct viewport *vp)
{
#ifdef UI_CLASSIC_5G_BRIGHTNESS
    if (ui_metric(UI_METRIC_BRIGHTNESS_5G))
    {
        slider_draw_5g(vp);
        return;
    }
#endif
    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *last = display->set_viewport(vp);
    display->clear_viewport();
    struct volume_limit_row r;
    volume_limit_row(&r);
    volume_limit_text(vp, str(LANG_BRIGHTNESS_PROMPT), &r);
    /* made again: the text's drawing may have waited on the disk for its
       glyphs, and the skin's memory moved meanwhile */
    volume_limit_row(&r);
    display->set_viewport(NULL);
    const unsigned fg = lcd_get_foreground();
    volume_limit_bar(&r, bar_fill(r.width));
    row_suns(&r);
    lcd_set_foreground(fg);
    lcd_set_drawmode(DRMODE_SOLID);
    display->set_viewport(vp);
    display->update_viewport();
    display->set_viewport(last);
}

static bool slider_shows;

bool brightness_slider_shows(void)
{
    return slider_shows;
}

/* the slider's click, as a list's: none for a step past either end */
static bool slider_click(int action, void *data)
{
    (void)data;
    switch (action)
    {
        case ACTION_STD_NEXT:
        case ACTION_STD_NEXTREPEAT:
            return global_settings.brightness < MAX_BRIGHTNESS_SETTING;
        case ACTION_STD_PREV:
        case ACTION_STD_PREVREPEAT:
            return global_settings.brightness > MIN_BRIGHTNESS_SETTING;
        default:
            return true;
    }
}

bool brightness_slider_screen(void)
{
    struct viewport vp;
    bool usb = false;
    const int old = global_settings.brightness;
    const bool was_wide = menu_wide();
#ifdef SLIDER_7G
    const bool own = slider_7g();
    bool whole = true;
#else
    const bool own = false;
#endif
    if (!was_wide)
        menu_set_wide(true);
    push_current_activity(ACTIVITY_OPTIONSELECT);
    sb_set_persistent_title(str(LANG_BRIGHTNESS), Icon_NOICON, SCREEN_MAIN);
    /* Classic (7G)'s draws its own title bar in the whole screen */
    viewportmanager_theme_enable(SCREEN_MAIN, !own, &vp);
    /* the text centred and the bar left to right in every language, as
       Volume Limit's */
    vp.flags &= ~VP_FLAG_ALIGNMENT_MASK;
    slider_shows = true;

    bool done = false, redraw = true;
    while (!done)
    {
#ifdef SLIDER_7G
        if (own)
        {
            if (redraw)
                slider_draw_7g(&vp, whole ? SLIDER_WHOLE : SLIDER_STEP);
            else if (classic5g_title_bar_state() != slider_bar_shown)
                slider_draw_7g(&vp, SLIDER_BAR);
            whole = whole && !redraw;
        }
        else
#endif
        if (redraw)
            slider_draw(&vp);
        redraw = false;
        keyclick_set_callback(slider_click, NULL);
        const int action = get_action(CONTEXT_LIST|ALLOW_SOFTLOCK, HZ);
        /* the music's previous and next, as in the list of values it
           replaces */
        if (gui_list_skip_track(action))
            continue;
        switch (action)
        {
            case ACTION_STD_NEXT:
            case ACTION_STD_NEXTREPEAT:
                redraw = step(wheel_event_steps(get_action_data()));
                break;
            case ACTION_STD_PREV:
            case ACTION_STD_PREVREPEAT:
                redraw = step(-wheel_event_steps(get_action_data()));
                break;
            case ACTION_STD_MENU:
                menu_request_root();
                done = true;
                break;
            /* as it is now, whichever leaves: a slider's value is the one
               seen, as the list of values had it */
            case ACTION_STD_OK:
            case ACTION_STD_CONTEXT:
            case ACTION_STD_CANCEL:
                done = true;
                break;
            case ACTION_REDRAW:
                redraw = true;
#ifdef SLIDER_7G
                whole = true;
#endif
                break;
            case ACTION_NONE:
                break;
            default:
                if (default_event_handler(action) == SYS_USB_CONNECTED)
                {
                    usb = true;
                    done = true;
                }
                break;
        }
    }

    slider_shows = false;
    if (global_settings.brightness != old)
        settings_save();
    viewportmanager_theme_undo(SCREEN_MAIN, false);
    pop_current_activity();
    if (!was_wide)
        menu_set_wide(false);
    return usb;
}
#endif /* HAVE_BACKLIGHT_BRIGHTNESS && HAVE_LCD_COLOR */
