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

#ifdef HAVE_BACKLIGHT_BRIGHTNESS
#include <string.h>
#include "system.h"
#include "kernel.h"
#include "lcd.h"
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

extern void lcd_alpha_bitmap_part(const unsigned char *src, int src_x,
                                  int src_y, int stride, int x, int y,
                                  int width, int height);

/* The strip's places, as the 2.2.0 mockups have them (sheet 10): where the
   mini player is to dock, a hairline over it; the bar in the middle, Now
   Playing's own on the Video, as wide as the photo's; the suns so far from
   it. The slider screen is laid out as Volume Limit's (slider_draw()) */
#ifdef UI_220X176
#define STRIP_ROWS 20
#define BAR_WIDTH  140
#else
#define STRIP_ROWS 36
#define BAR_WIDTH  204
#endif
#define STRIP_TOP  (LCD_HEIGHT - STRIP_ROWS)
#define BAR_X      ((LCD_WIDTH - BAR_WIDTH) / 2)
#define SMALL_GAP  9   /* from the small sun's right to the bar */
#define LARGE_GAP  10  /* from the bar's end to the large sun */
/* a bar's body on the strip: a taller bar has its reflection under it, as
   Classic's (PB.bmp's rows 14-22), which the strip leaves out */
#define BODY_ROWS  14
/* the bar of a theme whose Now Playing has none, as Dieter's knob */
#define PLAIN_ROWS 8
/* it goes so long after the last turn, or the last button up */
#define CLOSE_TICKS (2 * HZ)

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
    return global_settings.ui_theme == UI_THEME_CLASSIC;
}

/* a bar's fill for the brightness: its share of the most, as the volume's
   bar, so that the least still shows a little */
static int bar_fill(int width)
{
    return (global_settings.brightness * width + MAX_BRIGHTNESS_SETTING / 2)
           / MAX_BRIGHTNESS_SETTING;
}

/* the strip's bar's rows: Now Playing's volume bar's body, or the plain
   one's */
static int bar_rows(void)
{
    const int rows = skin_volume_bar_rows(BAR_WIDTH);
    if (rows <= 0)
        return PLAIN_ROWS;
    return MIN(rows, BODY_ROWS);
}

/* The strip's bar from y, with the brightness's fill: Now Playing's volume
   bar, or a plain one in the theme's colours, Dieter's signal for its fill.
   Classic's in a hairline, so that its light track holds on the status
   line's grey */
static void draw_bar(int y, int rows)
{
    const int fill = bar_fill(BAR_WIDTH);
    struct screen *display = &screens[SCREEN_MAIN];
    if (!skin_volume_bar_draw(BAR_X, y, BAR_WIDTH, rows, fill))
    {
        display->set_drawmode(DRMODE_SOLID);
        display->set_foreground(ui_colour(UI_COLOUR_SIGNAL));
        display->fillrect(BAR_X, y, fill, rows);
        display->set_foreground(ui_colour(UI_COLOUR_RING_TRACK));
        display->fillrect(BAR_X + fill, y, BAR_WIDTH - fill, rows);
        return;
    }
    if (classic())
    {
        display->set_drawmode(DRMODE_SOLID);
        display->set_foreground(global_settings.dark_theme
                                ? LCD_RGBPACK(0x4a, 0x4e, 0x55)
                                : LCD_RGBPACK(0x9c, 0xa2, 0xa5));
        display->drawrect(BAR_X - 1, y - 1, BAR_WIDTH + 2, rows + 2);
    }
}

/* a sun with its top at y, its colour from top to foot: Classic's the
   speakers' greys, as its Now Playing's, another theme's its grey */
static void draw_sun(const unsigned char *alpha, int size, int x, int y)
{
    unsigned top, foot;
    if (classic())
    {
        top = global_settings.dark_theme ? LCD_RGBPACK(0xf2, 0xf2, 0xf6)
                                         : LCD_RGBPACK(0x5a, 0x5d, 0x63);
        foot = global_settings.dark_theme ? LCD_RGBPACK(0xb8, 0xbc, 0xc4)
                                          : LCD_RGBPACK(0x1e, 0x20, 0x24);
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

/* both, beside the strip's bar from y, rows high: in the middle of its
   height */
static void draw_suns(int y, int rows)
{
    const int small = BRIGHTNESS_SUN_SMALL, large = BRIGHTNESS_SUN_LARGE;
    draw_sun(brightness_sun_small_alpha, small, BAR_X - SMALL_GAP - small,
             (2 * y + rows - 1 - small) / 2);
    draw_sun(brightness_sun_large_alpha, large, BAR_X + BAR_WIDTH + LARGE_GAP,
             (2 * y + rows - 1 - large) / 2);
}

/* The strip's ground, from the row over it, its hairline, to the foot. In
   Classic the status line's own, as its skin's backdrop has it, drawn out
   to the strip's height, its hairline on top. In another theme, without
   that backdrop, or under a status skin or a backdrop not Classic's own
   (one picked in the file browser), the theme's band grey (a group's bar,
   UI_COLOUR_GROUP_BAR) under a hairline a little toward the text's colour */
static void draw_ground(void)
{
    const fb_data *backdrop = classic() && ui_theme_status_own() ?
                              skin_status_backdrop() : NULL;
    const int status = UI_CLASSIC_STATUS_ROWS;
    if (backdrop)
    {
        /* a dither of 8 columns, from a place of it no glyph is over */
        const fb_data *line = backdrop + (status - 1) * LCD_WIDTH + 100;
        for (int x = 0; x < LCD_WIDTH; x++)
            *FBADDR(x, STRIP_TOP - 1) = line[x & 7];
        for (int i = 0; i < STRIP_ROWS; i++)
        {
            const int r = MIN(status - 2, i * (status - 1) / (STRIP_ROWS - 1));
            line = backdrop + r * LCD_WIDTH + 100;
            fb_data *dst = FBADDR(0, STRIP_TOP + i);
            for (int x = 0; x < LCD_WIDTH; x++)
                dst[x] = line[x & 7];
        }
        return;
    }
    const unsigned ground = ui_colour(UI_COLOUR_GROUP_BAR);
    lcd_set_drawmode(DRMODE_SOLID);
    lcd_set_foreground(mix(ground, ui_colour(UI_COLOUR_TEXT), 15));
    lcd_hline(0, LCD_WIDTH - 1, STRIP_TOP - 1);
    lcd_set_foreground(ground);
    lcd_fillrect(0, STRIP_TOP, LCD_WIDTH, STRIP_ROWS);
}

/* the strip whole, in the framebuffer and on the display; the screen's
   viewport's colours as they were */
static void strip_draw(void)
{
    const unsigned fg = lcd_get_foreground();
    const int rows = bar_rows();
    const int y = STRIP_TOP + (STRIP_ROWS - rows) / 2;
    draw_ground();
    draw_bar(y, rows);
    draw_suns(y, rows);
    lcd_set_foreground(fg);
    lcd_set_drawmode(DRMODE_SOLID);
    lcd_update_rect(0, STRIP_TOP - 1, LCD_WIDTH, STRIP_ROWS + 1);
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

/* the click wheel's buttons held, not its turns */
static int buttons_down(void)
{
    return button_status() & ~(BUTTON_SCROLL_BACK | BUTTON_SCROLL_FWD);
}

/* a remote's volume button: it closes the strip and sets the volume */
static bool remote_volume(int keys)
{
#if defined(BUTTON_RC_VOL_UP) && defined(BUTTON_RC_VOL_DOWN)
    return keys == BUTTON_RC_VOL_UP || keys == BUTTON_RC_VOL_DOWN;
#else
    (void)keys;
    return false;
#endif
}

/* the clicker's click for a press or a step that changed the brightness,
   as a list's, which doesn't click past its end */
static void click(int button)
{
    keyclick_click(true, button);
}

/* a system event, which closes the strip and goes on to the caller */
static bool system_event(int button)
{
    return button != BUTTON_REDRAW && (button & (SYS_EVENT | BUTTON_MULTIMEDIA));
}

int brightness_strip_run(int held, int *pass)
{
    *pass = BUTTON_NONE;
    fb_data *keep = transition_spare();
    if (!keep)
        return ACTION_NONE;
    /* a list's rule for its clicks, set for the list's own wheel, isn't
       the strip's */
    keyclick_set_callback(NULL, NULL);
    if (held)
        click(held);
    const int top = STRIP_TOP - 1, rows = STRIP_ROWS + 1;
    /* the pane's cover, a frame on its way to the display from the COP */
    menu_cover_wait();
    struct viewport *last = lcd_set_viewport(NULL);
    for (int r = 0; r < rows; r++)
        memcpy(keep + r * LCD_WIDTH, FBADDR(0, top + r), LCD_WIDTH * sizeof(fb_data));
    lcd_own_updates(true);
#ifdef HAVE_WHEEL_ACCELERATION
    /* a step of the wheel a step of the brightness, as in Now Playing too */
    button_wheel_fine(false);
#endif
    const int old = global_settings.brightness;
    strip_draw();

    int ret = ACTION_NONE;
    bool dirty = false, redraw = false;
    long due = current_tick + CLOSE_TICKS;
    while (true)
    {
        if (dirty && button_queue_empty())
        {
            strip_draw();
            dirty = false;
        }
        /* held, the time counts from when it's let go */
        if (held & buttons_down())
            due = current_tick + CLOSE_TICKS;
        const long wait = due - current_tick;
        if (wait <= 0)
            break;
        const int button = button_get_w_tmo(MAX(MIN(wait, HZ / 10), 1));
        if (button == BUTTON_NONE)
            continue;
        if (button == BUTTON_REDRAW)
        {
            redraw = true;
            continue;
        }
        if (system_event(button))
        {
            ret = button;
            break;
        }
        const int keys = button & ~(BUTTON_REL | BUTTON_REPEAT);
        if (keys & (BUTTON_SCROLL_BACK | BUTTON_SCROLL_FWD))
        {
            const int steps = wheel_event_steps(button_get_data());
            if (step(keys & BUTTON_SCROLL_FWD ? steps : -steps))
            {
                click(button);
                dirty = true;
            }
            due = current_tick + CLOSE_TICKS;
            continue;
        }
        /* the opening buttons' repeats and releases, and any release */
        if (button & (BUTTON_REL | BUTTON_REPEAT))
        {
            if (button & BUTTON_REL)
                held &= ~keys;
            continue;
        }
        /* a press closes it and does nothing else; a remote's volume, with
           the strip's own buttons up, goes on to set the volume */
        if (remote_volume(keys) && !(held & buttons_down()))
            *pass = button;
        else
            click(button);
        break;
    }

    /* the rows under it as they were */
    for (int r = 0; r < rows; r++)
        memcpy(FBADDR(0, top + r), keep + r * LCD_WIDTH, LCD_WIDTH * sizeof(fb_data));
    lcd_update_rect(0, top, LCD_WIDTH, rows);
    /* what other threads drew meanwhile, as a scrolling line's steps */
    if (lcd_own_updates(false))
        lcd_update();
    lcd_set_viewport(last);
    if (global_settings.brightness != old)
        settings_save();

    /* the remote's volume press, taken by get_action() as it came: its
       repeats and its release after it as ever */
    if (*pass != BUTTON_NONE)
        return ret;
    /* the buttons still down let go before anything else is read: their
       repeats and releases, and the closing press's, go nowhere */
    while (ret == ACTION_NONE && (buttons_down() || !button_queue_empty()))
    {
        const int button = buttons_down() ? button_get_w_tmo(HZ / 10)
                                          : button_get(false);
        if (button == BUTTON_REDRAW)
            redraw = true;
        else if (system_event(button))
            ret = button;
    }
    /* a brightness the screen may show, as Settings' row its number: drawn
       again, whole, as it was but for that */
    if (ret == ACTION_NONE && (redraw || global_settings.brightness != old))
        ret = ACTION_REDRAW;
    return ret;
}

static long asked_at;
static bool asked;

void brightness_strip_ask(void)
{
    asked = true;
    asked_at = current_tick;
}

bool brightness_strip_due(bool wps)
{
    if (!asked)
        return false;
    if (TIME_AFTER(current_tick, asked_at + CLOSE_TICKS))
        asked = false;
    if (!asked || !wps)
        return false;
    asked = false;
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

/* The slider screen in its viewport under the status line, whole, laid
   out as Volume Limit's (the owner, 2026-11-29; volume_limit.h): its text
   over the row, the bar in Volume Limit's place filled to the brightness,
   the suns at its speakers' places */
static void slider_draw(struct viewport *vp)
{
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
    if (!was_wide)
        menu_set_wide(true);
    push_current_activity(ACTIVITY_OPTIONSELECT);
    sb_set_persistent_title(str(LANG_BRIGHTNESS), Icon_NOICON, SCREEN_MAIN);
    viewportmanager_theme_enable(SCREEN_MAIN, true, &vp);
    /* the text centred and the bar left to right in every language, as
       Volume Limit's */
    vp.flags &= ~VP_FLAG_ALIGNMENT_MASK;
    slider_shows = true;

    bool done = false, redraw = true;
    while (!done)
    {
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
#endif /* HAVE_BACKLIGHT_BRIGHTNESS */
