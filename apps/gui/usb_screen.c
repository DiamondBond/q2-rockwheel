/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 Björn Stenberg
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

#include <stdio.h>
#include "night_mode.h"
#include <stdbool.h>
#include "action.h"
#include "font.h"
#ifdef HAVE_REMOTE_LCD
#include "lcd-remote.h"
#endif
#include "lang.h"
#include "usb.h"
#if defined(HAVE_USBSTACK)
#include "usb_core.h"
#ifdef USB_ENABLE_HID
#include "usb_keymaps.h"
#endif
#endif
#include "settings.h"
#include "led.h"
#include "appevents.h"
#include "usb_screen.h"
#include "skin_engine/skin_engine.h"
#include "playlist.h"
#include "misc.h"
#include "bidi.h"
#include "icons.h"
#include "skin_engine/cover_palette.h"

#ifdef USB_IPOD_IDENTITY
#include "bitmaps/nodisconnect.h"
#include "bitmaps/usbok.h"
#include "bitmaps/usbbattery.h"
#include "power.h"
#include "itunesdb.h"
#include "transition.h"
#include "string-extra.h"
#include "gui/ui_theme.h"
#include "skin_engine/skin_display.h"
#include "line.h"
#else
#include "bitmaps/usblogo.h"
#endif

#ifdef HAVE_REMOTE_LCD
#include "bitmaps/remote_usblogo.h"
#endif

#if (CONFIG_STORAGE & STORAGE_MMC)
#include "ata_mmc.h"
#endif
#include "health_log.h"
#ifdef HAVE_USB_ASK
#include "charge_glyphs.h"
#include "root_menu.h"
#include "list.h"
#include "menu.h"
#endif

struct usb_screen_vps_t
{
    struct viewport parent;
    struct viewport logo;
#ifndef USB_ENABLE_HID
};
#else
    struct viewport title;
};

int usb_keypad_mode;
static void draw_usb_keypad_mode(struct viewport *title)
{
    struct screen *screen = &screens[SCREEN_MAIN];
    struct viewport *last_vp = screen->set_viewport(title);
    screen->clear_viewport();
    title->flags |= VP_FLAG_ALIGN_CENTER;
    if (title->width > 1)
        screen->puts_scroll(0, 0, str(keypad_mode_name_get(usb_keypad_mode)));
    screen->set_viewport(last_vp);
}
#endif /* USB_ENABLE_HID */

#ifdef USB_IPOD_IDENTITY
static void ipod_usb_update(void);
#endif

static void handle_usb_events(struct viewport *title)
{
#if (CONFIG_STORAGE & STORAGE_MMC) && !defined(SIMULATOR)
    int next_update = 0;
#endif /* STORAGE_MMC */
    int button;

    /* Don't return until we get SYS_USB_DISCONNECTED */
    while(1)
    {
#ifndef USB_ENABLE_HID
        (void)title;
#else
        if (global_settings.usb_hid)
        {
            button = get_hid_usb_action();
            if (button == ACTION_USB_HID_MODE_SWITCH_NEXT ||
                button == ACTION_USB_HID_MODE_SWITCH_PREV)
                draw_usb_keypad_mode(title);
        }
        else
#endif
        {
            /* hid emits the event in get_action */
            send_event(GUI_EVENT_ACTIONUPDATE, NULL);
            button = button_get_w_tmo(HZ/2);
        }
        if (button == SYS_USB_DISCONNECTED)
            return;
        if (button == SYS_CHARGER_DISCONNECTED)
            reset_runtime();
#ifdef USB_IPOD_IDENTITY
        ipod_usb_update();
#endif

/* USB-MMC bridge can report activity */
#if (CONFIG_STORAGE & STORAGE_MMC) && !defined(SIMULATOR)
        if(TIME_AFTER(current_tick,next_update))
        {
            if(usb_inserted()) {
                led(mmc_usb_active(HZ));
            }
            next_update=current_tick+HZ/2;
        }
#endif /* STORAGE_MMC */
    }
}

#ifdef USB_IPOD_IDENTITY
/* The screen of a stock iPod in this mode. It's all drawn here and not by the
   theme, which has the screen split in two, and can't read its files by then. */
#define IPOD_USB_SIGN_X     ((LCD_WIDTH - BMPWIDTH_nodisconnect) / 2)
#ifdef UI_220X176
/* The iPod photo's: the title bar is Classic's status bar there, its battery
   where the skin has it, and the sign as large as on the iPod Video, as the
   theme's glyphs are; the sign and the words are a block in the middle of
   the rows under the bar */
#define IPOD_USB_SIGN_Y     34
#define IPOD_USB_TEXT_Y     149 /* the middle of it */
#define IPOD_USB_BATTERY_X  191
#define IPOD_USB_BATTERY_Y  3
#else
#define IPOD_USB_SIGN_Y     71
#define IPOD_USB_TEXT_Y     186 /* the middle of it */
#define IPOD_USB_BATTERY_X  288
#define IPOD_USB_BATTERY_Y  6
#endif
#define IPOD_USB_BATTERY_H  (BMPHEIGHT_usbbattery / 2)

/* Colours of the title bar, for each row */
static const unsigned long ipod_usb_title_bar[] = {
#ifdef UI_220X176
    /* Classic's 220x176 skin's (iClassic_bg.bmp, its 16 rows), the last of
       them its dark line */
    0xf6f6ff, 0xedf6ff, 0xeef4fb, 0xe6eff6, 0xe6edf4, 0xe5e9ed, 0xe1e7ef, 0xdfe5ec,
    0xd5dce1, 0xd4d9dd, 0xcfd7df, 0xcdd4d9, 0xc5cfd5, 0xc4ccd2, 0xd1d5d8, 0x6c737b,
#else
    0xe6e7e5, 0xe4e5e3, 0xe2e3e3, 0xdfe1e3, 0xdde1e4, 0xdadfe2, 0xd7dce0, 0xd4dade,
    0xd5dde0, 0xd5dde0, 0xd4dcdf, 0xd2dadd, 0xced7da, 0xc7d1d5, 0xc3ced4, 0xc4d0d7,
    0xc2cfd8, 0xbbc9d4, 0xb6c4d0, 0xb3c2cf, 0xb1c1cd, 0xacbcc7, 0xa7b7c0, 0x8d9b9e,
#endif
};
#define IPOD_USB_TITLE_H ((int)ARRAYLEN(ipod_usb_title_bar))

static const char *ipod_usb_name = "iPod";
static bool ipod_usb_charging;
static bool ipod_usb_ejected;
static struct viewport *ipod_usb_parent;

/* There's no ejecting in the simulator, which has no USB storage: the screen
   after it shows if RBSIM_USB_EJECTED is set */
#ifdef SIMULATOR
#include <stdlib.h>
#define ipod_usb_is_ejected() (getenv("RBSIM_USB_EJECTED") != NULL)
#else
#define ipod_usb_is_ejected() usb_storage_ejected()
#endif

#ifdef HAVE_USB_ASK
static bool ipod_usb_session;   /* gui_usb_screen_run(): the host has the disk */
static long ipod_usb_handback;  /* the eject seen and the disk asked back; 0 not */
static bool ipod_usb_handed_back; /* this session asked it */

/* Ejected, the cable still in: the disk given back to the player, which ends
   the session as an unplug does (usb_hand_back()), and the charging screen
   follows (usb_charge_after_session()). "OK to disconnect." only if that
   hasn't come in 3 s. Not outside a session: what was ejected is of the last
   one until the host chooses a configuration again. */
static bool ipod_usb_ejected_now(void)
{
    if (!ipod_usb_session || !ipod_usb_is_ejected())
        return false;
    if (!ipod_usb_handback)
    {
        ipod_usb_handback = current_tick | 1;
        ipod_usb_handed_back = true;
        usb_hand_back();
    }
    return TIME_AFTER(current_tick, ipod_usb_handback + 3 * HZ);
}
#else
#define ipod_usb_ejected_now() ipod_usb_is_ejected()
#endif

/* In the dark theme, as themes/tools/make_dark_theme.py does for the others: the title
   bar stays a gradient in dark grey */
static inline int ipod_usb_dark_tone(int channel)
{
    return MAX(MIN(34 + (channel - 196) * 3 / 10, 255), 0);
}

static inline unsigned ipod_usb_colour(unsigned long rgb)
{
    const int r = (rgb >> 16) & 0xff, g = (rgb >> 8) & 0xff, b = rgb & 0xff;
    if (global_settings.dark_theme)
        return LCD_RGBPACK(ipod_usb_dark_tone(r), ipod_usb_dark_tone(g), ipod_usb_dark_tone(b));
    return LCD_RGBPACK(r, g, b);
}

/* A pixel of the battery on the title bar: its dark parts turn light, and colours stay */
static fb_data ipod_usb_dark_battery(fb_data pixel)
{
    const unsigned v = FB_UNPACK_SCALAR_LCD(pixel);
    const int r = RGB_UNPACK_RED(v), g = RGB_UNPACK_GREEN(v), b = RGB_UNPACK_BLUE(v);
    const int hi = MAX(MAX(r, g), b), lo = MIN(MIN(r, g), b), sum = hi + lo;
    const int luma = (54 * r + 183 * g + 19 * b) >> 8;

    if (pixel == FB_SCALARPACK(TRANSPARENT_COLOR) || (hi - lo > 25
        && (hi - lo) * 1000 / (sum > 255 ? 510 - sum : sum) > 400))
        return pixel;
    if (luma >= 191)
        return FB_SCALARPACK(LCD_RGBPACK(ipod_usb_dark_tone(r), ipod_usb_dark_tone(g),
                                         ipod_usb_dark_tone(b)));
    const int alpha = MIN((191 - luma) * 256 / 121, 256), back = ipod_usb_dark_tone(191);
    const int level = back + (242 - back) * alpha / 256;
    return FB_SCALARPACK(LCD_RGBPACK(level, level, level));
}

/* A pixel of the sign, which is drawn on white with a soft shadow */
static fb_data ipod_usb_dark_sign(fb_data pixel)
{
    const unsigned v = FB_UNPACK_SCALAR_LCD(pixel);
    const int r = RGB_UNPACK_RED(v), g = RGB_UNPACK_GREEN(v), b = RGB_UNPACK_BLUE(v);
    const int lo = MIN(MIN(r, g), b);
    const int t = MAX(MIN((lo - 140) * 256 / 115, 256), 0);
    return FB_SCALARPACK(LCD_RGBPACK(r + (THEME_DARK_BG_R - r) * t / 256,
                                     g + (THEME_DARK_BG_G - g) * t / 256,
                                     b + (THEME_DARK_BG_B - b) * t / 256));
}

/* A bitmap of this screen, line by line through one of those */
static void ipod_usb_dark_bitmap(struct screen *screen, const fb_data *data, int width,
                                 int src_y, int x, int y, int height, bool transparent,
                                 fb_data (*map)(fb_data))
{
    static fb_data line[100];
    for (int i = 0; i < height && width <= (int)ARRAYLEN(line); i++)
    {
        const fb_data *row = data + (src_y + i) * width;
        for (int k = 0; k < width; k++)
            line[k] = map(row[k]);
        if (transparent)
            screen->transparent_bitmap_part(line, 0, 0, STRIDE(screen->screen_type, width, 1),
                                            x, y + i, width, 1);
        else
            screen->bitmap_part(line, 0, 0, STRIDE(screen->screen_type, width, 1),
                                x, y + i, width, 1);
    }
}

/* While files can still be read: what's measured stays in the font's cache */
/* The fonts' files are closed during USB, so what's shown has to be in their caches by
   then. Arabic is drawn with other letters than its text has, in their joined forms. */
static void ipod_usb_cache_letters(const char *text, int font)
{
    struct font *pf = font_get(font);
    const ucschar_t *ucs = bidi_l2v(text, 1);
    const int form = font_han_form(ucs);
    for (; *ucs; ucs++)
    {
        ucschar_t glyph;
        font_get_width(font_for_char(pf, *ucs, form, &glyph), glyph);
    }
}

static void ipod_usb_draw_centred(struct screen *screen, const char *text,
                                  int middle)
{
    int width, height;
    screen->getstringsize(text, &width, &height);
    screen->putsxy((LCD_WIDTH - width) / 2, middle - height / 2, text);
}

#ifdef UI_220X176
/* The words under the sign in the theme's font, or in its smaller one where
   either is wider than the screen leaves them (Japanese's "Do not
   disconnect."), so both are the same size */
#define IPOD_USB_WORDS_ROOM (LCD_WIDTH - 2 * 6)
static int ipod_usb_words_font = FONT_UI;
#define IPOD_USB_WORDS_FONT ipod_usb_words_font
#else
#define IPOD_USB_WORDS_FONT FONT_UI
#endif

/* Neo's: its status line with the name and the battery over a hairline, a
   bold sign in the notes' two tones and the words under it, on the theme's
   ground. The places are its skins' (themes/tools/make_neo_theme.py) and its
   mockup's. */
#include "neo_usb_glyphs.h"
#ifdef UI_220X176
/* The iPod photo's: its 220x176 skin's status line, the Video's glyphs as
   they are, as everywhere in the theme there, and the sign and the words a
   block in the middle of the rows under the hairline */
#define NEO_USB_STATUS  16  /* the status line's rows; the hairline is the next */
#define NEO_USB_MARGIN  10
#define NEO_USB_NAME_Y  2
#define NEO_USB_FOOT    13  /* the row under the battery's feet */
#define NEO_USB_GAP     6   /* between the name and the battery */
#define NEO_USB_SIGN_X  ((LCD_WIDTH - NEO_USB_USB_W) / 2)
#define NEO_USB_SIGN_Y  39
#define NEO_USB_TEXT_Y  145 /* the middle of it */
#define NEO_USB_FONT    FONT_DIR "/14-Inter-SemiBold.fnt"
#else
#define NEO_USB_STATUS  20  /* the status line's rows; the hairline is the next */
#define NEO_USB_MARGIN  14
#define NEO_USB_NAME_Y  2
#define NEO_USB_FOOT    14  /* the row under the battery's feet */
#define NEO_USB_GAP     6   /* between the name and the battery */
#define NEO_USB_SIGN_X  118
#define NEO_USB_SIGN_Y  56
#define NEO_USB_TEXT_Y  162 /* the middle of it */
#define NEO_USB_FONT    FONT_DIR "/15-Inter-SemiBold.fnt"
#endif
#define NEO_USB_BATTERY_X (LCD_WIDTH - NEO_USB_MARGIN - NEO_USB_BATTERY_W)

extern void lcd_alpha_bitmap_part(const unsigned char *src, int src_x,
                                  int src_y, int stride, int x, int y,
                                  int width, int height);

static char neo_usb_name[64];
static int neo_usb_font;

/* the name in the status line's font, whole letters of it and an ellipsis if
   it is wider than the room left of the battery: fitted now, for the cache */
static void neo_usb_prepare(void)
{
    neo_usb_font = font_find(NEO_USB_FONT);
    if (neo_usb_font < 0)
        neo_usb_font = font_find(ui_font_file(UI_FONT_HINT));
    if (neo_usb_font < 0)
        neo_usb_font = FONT_UI;
    const int room = NEO_USB_BATTERY_X - NEO_USB_GAP - NEO_USB_MARGIN;
    int width;
    strmemccpy(neo_usb_name, ipod_usb_name, sizeof(neo_usb_name));
    font_getstringsize(neo_usb_name, &width, NULL, neo_usb_font);
    if (width > room)
        skin_fit_with_ellipsis(neo_usb_name, strlen(neo_usb_name), sizeof(neo_usb_name),
                               neo_usb_font, room);
    ipod_usb_cache_letters(neo_usb_name, neo_usb_font);
}

static void neo_usb_draw(struct screen *screen)
{
    /* the surfaces in the theme's tone, as on every screen */
    ipod_usb_charging = charging_state();
    screen->set_drawmode(DRMODE_SOLID);
    screen->set_foreground(ui_colour(UI_COLOUR_GROUND));
    screen->fillrect(0, 0, LCD_WIDTH, LCD_HEIGHT);
    /* the hairlines' */
    screen->set_foreground(ui_colour(UI_COLOUR_SEARCH_RULE));
    screen->hline(0, LCD_WIDTH - 1, NEO_USB_STATUS);

    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(ui_colour(UI_COLOUR_VALUE));
    lcd_alpha_bitmap_part(neo_usb_battery_alpha, 0,
                          ipod_usb_charging ? 0 : NEO_USB_BATTERY_H, NEO_USB_BATTERY_W,
                          NEO_USB_BATTERY_X, NEO_USB_FOOT - NEO_USB_BATTERY_H,
                          NEO_USB_BATTERY_W, NEO_USB_BATTERY_H);
    /* the sign, one mask a state, as a missing cover's note is drawn: its
       rows from the note's top colour to its foot's, over the ground just
       filled */
    if (ipod_usb_ejected)
        line_draw_note(neo_usb_usb_check_alpha, NEO_USB_USB_CHECK_W,
                       NEO_USB_USB_CHECK_H, NEO_USB_SIGN_X, NEO_USB_SIGN_Y);
    else
        line_draw_note(neo_usb_usb_alpha, NEO_USB_USB_W, NEO_USB_USB_H,
                       NEO_USB_SIGN_X, NEO_USB_SIGN_Y);
    screen->set_drawmode(DRMODE_FG);

    screen->set_foreground(ui_colour(UI_COLOUR_TEXT));
    screen->setfont(neo_usb_font);
    screen->putsxy(NEO_USB_MARGIN, NEO_USB_NAME_Y, neo_usb_name);
    screen->setfont(IPOD_USB_WORDS_FONT);
    ipod_usb_draw_centred(screen, str(ipod_usb_ejected ? LANG_USB_OK_TO_DISCONNECT
                                                       : LANG_USB_DO_NOT_DISCONNECT),
                          NEO_USB_TEXT_Y);
    screen->set_drawmode(DRMODE_SOLID);
}

/* Modern's: its status bar, a band over a hairline, with the name in its
   middle, or from the left where it is too wide for that, and the battery;
   on the theme's ground a computer in the quiet grey, on its screen a
   prohibition mark in the theme's accent or, once it may be unplugged, a check in the
   green of a switch that is on, and the words under it. The sign and the
   words are one block in the middle of the rows under the bar: as much
   ground over the sign as under the words' baseline.
   The places and the bar's two colours are its skins'
   (themes/tools/make_modern_theme.py). */
#include "modern_usb_glyphs.h"
#ifdef UI_220X176
/* the iPod photo's: its 220x176 skin's bar, and the Video's glyphs as they
   are, as everywhere in the theme there */
#define MODERN_USB_STATUS  16  /* the bar's rows; the hairline is the next */
#define MODERN_USB_MARGIN  9
#define MODERN_USB_NAME_Y  1
#define MODERN_USB_BATTERY_Y 3
#else
#define MODERN_USB_STATUS  23  /* the bar's rows; the hairline is the next */
#define MODERN_USB_MARGIN  12
#define MODERN_USB_NAME_Y  5
#define MODERN_USB_BATTERY_Y 7
#endif
#define MODERN_USB_GAP     6   /* between the name and the battery */
#define MODERN_USB_TEXT_GAP 16 /* from the sign's foot to the words' cell */
#define MODERN_USB_BATTERY_X (LCD_WIDTH - MODERN_USB_MARGIN - MODERN_USB_BATTERY_FRAME_W)

static char modern_usb_name[64];
static int modern_usb_font, modern_usb_name_x;

/* fitted and measured now, for the cache, as Neo's */
static void modern_usb_prepare(void)
{
    modern_usb_font = font_find(FONT_DIR "/14-Inter-SemiBold.fnt");
    if (modern_usb_font < 0)
        modern_usb_font = FONT_UI;
    const int room = MODERN_USB_BATTERY_X - MODERN_USB_GAP - MODERN_USB_MARGIN;
    int width;
    strmemccpy(modern_usb_name, ipod_usb_name, sizeof(modern_usb_name));
    font_getstringsize(modern_usb_name, &width, NULL, modern_usb_font);
    if (width > room)
    {
        skin_fit_with_ellipsis(modern_usb_name, strlen(modern_usb_name),
                               sizeof(modern_usb_name), modern_usb_font, room);
        font_getstringsize(modern_usb_name, &width, NULL, modern_usb_font);
    }
    /* in the middle if that is clear of the battery */
    modern_usb_name_x = (LCD_WIDTH - width) / 2;
    if (modern_usb_name_x + width > MODERN_USB_BATTERY_X - MODERN_USB_GAP)
        modern_usb_name_x = MODERN_USB_MARGIN;
    ipod_usb_cache_letters(modern_usb_name, modern_usb_font);
}

static void modern_usb_draw(struct screen *screen)
{
    const bool dark = global_settings.dark_theme;
    const struct ui_theme_look *const look = ui_theme_look(dark);
    ipod_usb_charging = charging_state();
    screen->set_drawmode(DRMODE_SOLID);
    screen->set_foreground(look->colour[UI_COLOUR_GROUND]);
    screen->fillrect(0, MODERN_USB_STATUS, LCD_WIDTH, LCD_HEIGHT - MODERN_USB_STATUS);
    screen->set_foreground(dark ? LCD_RGBPACK(0x10, 0x10, 0x10)
                                : LCD_RGBPACK(0xf7, 0xf7, 0xf7));
    screen->fillrect(0, 0, LCD_WIDTH, MODERN_USB_STATUS);
    screen->set_foreground(dark ? LCD_RGBPACK(0x20, 0x24, 0x29)
                                : LCD_RGBPACK(0xe6, 0xe7, 0xef));
    screen->hline(0, LCD_WIDTH - 1, MODERN_USB_STATUS);

    /* the battery's frame, and its charge in the green of a switch that is on */
    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(look->colour[UI_COLOUR_QUIET]);
    lcd_alpha_bitmap_part(modern_usb_battery_frame_alpha, 0, 0,
                          MODERN_USB_BATTERY_FRAME_W, MODERN_USB_BATTERY_X,
                          MODERN_USB_BATTERY_Y, MODERN_USB_BATTERY_FRAME_W,
                          MODERN_USB_BATTERY_FRAME_H);
    /* the sign's three masks are of one canvas, each kept as its ink's box */
    const int ascent = font_get(IPOD_USB_WORDS_FONT)->ascent;
    const int ground = LCD_HEIGHT - (MODERN_USB_STATUS + 1);
    const int sign_x = (LCD_WIDTH - MODERN_USB_SIGN_W) / 2;
    const int sign_y = MODERN_USB_STATUS + 1 - MODERN_USB_USB_Y
        + (ground - (MODERN_USB_USB_H + MODERN_USB_TEXT_GAP + ascent)) / 2;
    const int text_y = sign_y + MODERN_USB_USB_Y + MODERN_USB_USB_H + MODERN_USB_TEXT_GAP;
    lcd_alpha_bitmap_part(modern_usb_usb_alpha, 0, 0, MODERN_USB_USB_W,
                          sign_x + MODERN_USB_USB_X, sign_y + MODERN_USB_USB_Y,
                          MODERN_USB_USB_W, MODERN_USB_USB_H);
    screen->set_foreground(look->colour[UI_COLOUR_ACCENT]);
    if (!ipod_usb_ejected)
        lcd_alpha_bitmap_part(modern_usb_usb_stop_alpha, 0, 0, MODERN_USB_USB_STOP_W,
                              sign_x + MODERN_USB_USB_STOP_X,
                              sign_y + MODERN_USB_USB_STOP_Y,
                              MODERN_USB_USB_STOP_W, MODERN_USB_USB_STOP_H);
    screen->set_foreground(look->colour[UI_COLOUR_SWITCH_ON]);
    if (ipod_usb_ejected)
        lcd_alpha_bitmap_part(modern_usb_usb_check_alpha, 0, 0, MODERN_USB_USB_CHECK_W,
                              sign_x + MODERN_USB_USB_CHECK_X,
                              sign_y + MODERN_USB_USB_CHECK_Y,
                              MODERN_USB_USB_CHECK_W, MODERN_USB_USB_CHECK_H);
    lcd_alpha_bitmap_part(modern_usb_battery_charge_alpha, 0,
                          ipod_usb_charging ? 0 : MODERN_USB_BATTERY_CHARGE_H,
                          MODERN_USB_BATTERY_CHARGE_W, MODERN_USB_BATTERY_X,
                          MODERN_USB_BATTERY_Y, MODERN_USB_BATTERY_CHARGE_W,
                          MODERN_USB_BATTERY_CHARGE_H);

    screen->set_foreground(look->colour[UI_COLOUR_TEXT]);
    screen->setfont(modern_usb_font);
    screen->putsxy(modern_usb_name_x, MODERN_USB_NAME_Y, modern_usb_name);
    screen->setfont(IPOD_USB_WORDS_FONT);
    const char *const words = str(ipod_usb_ejected ? LANG_USB_OK_TO_DISCONNECT
                                                   : LANG_USB_DO_NOT_DISCONNECT);
    int width;
    screen->getstringsize(words, &width, NULL);
    screen->putsxy((LCD_WIDTH - width) / 2, text_y, words);
    screen->set_drawmode(DRMODE_SOLID);
}

/* Dieter's: its status line's strip and hairline with the name in its
   middle, or from the margin where it is too wide for that, and the battery
   at the margin; the sync sign in ink on the ground, grey once it may be
   unplugged, as Now Playing's needle is while nothing moves; the words
   under it. Flat, built in: no picture of the theme can be read now. The
   places are its skins' (themes/tools/make_dieter_theme.py) */
#include "dieter_glyphs.h"
#define DIETER_USB_GAP 6 /* between the name and the battery */
#define DIETER_USB_BATTERY_X (LCD_WIDTH - DIETER_MARGIN - DIETER_USB_BATTERY_W)

static char dieter_usb_name[64];
static int dieter_usb_name_x;

static void dieter_usb_prepare(void)
{
    const int room = DIETER_USB_BATTERY_X - DIETER_USB_GAP - DIETER_MARGIN;
    const int font = font_find(ui_font_file(UI_FONT_GROUP));
    int width;
    strmemccpy(dieter_usb_name, ipod_usb_name, sizeof(dieter_usb_name));
    font_getstringsize(dieter_usb_name, &width, NULL, font >= 0 ? font : FONT_UI);
    if (width > room)
    {
        skin_fit_with_ellipsis(dieter_usb_name, strlen(dieter_usb_name),
                               sizeof(dieter_usb_name), font >= 0 ? font : FONT_UI, room);
        font_getstringsize(dieter_usb_name, &width, NULL, font >= 0 ? font : FONT_UI);
    }
    dieter_usb_name_x = (LCD_WIDTH - width) / 2;
    if (dieter_usb_name_x + width > DIETER_USB_BATTERY_X - DIETER_USB_GAP)
        dieter_usb_name_x = DIETER_MARGIN;
    ipod_usb_cache_letters(dieter_usb_name, font >= 0 ? font : FONT_UI);
}

static void dieter_usb_draw(struct screen *screen)
{
    const bool dark = global_settings.dark_theme;
    ipod_usb_charging = charging_state();
    screen->set_drawmode(DRMODE_SOLID);
    screen->set_foreground(ui_colour(UI_COLOUR_GROUND));
    screen->fillrect(0, 0, LCD_WIDTH, LCD_HEIGHT);
    /* the strip and its hairline, the skins' STRIP and HAIR as the screen
       has them, flat */
    screen->set_foreground(dark ? LCD_RGBPACK(0x21, 0x20, 0x21) : LCD_RGBPACK(0xef, 0xeb, 0xe7));
    screen->fillrect(0, 0, LCD_WIDTH, DIETER_STATUS);
    screen->set_foreground(dark ? LCD_RGBPACK(0x08, 0x08, 0x08) : LCD_RGBPACK(0xc6, 0xc3, 0xbd));
    screen->hline(0, LCD_WIDTH - 1, DIETER_STATUS);

    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(ui_colour(UI_COLOUR_TEXT));
    lcd_alpha_bitmap_part(dieter_usb_battery_alpha, 0,
                          ipod_usb_charging ? 0 : DIETER_GLYPH_H, DIETER_USB_BATTERY_W,
                          DIETER_USB_BATTERY_X, DIETER_STATUS / 2 - DIETER_GLYPH_MID,
                          DIETER_USB_BATTERY_W, DIETER_GLYPH_H);
    const int font = font_find(ui_font_file(UI_FONT_GROUP));
    screen->setfont(font >= 0 ? font : FONT_UI);
    int name_h;
    screen->getstringsize(dieter_usb_name, NULL, &name_h);
    screen->putsxy(dieter_usb_name_x, (DIETER_STATUS - name_h) / 2, dieter_usb_name);
    /* the sign a little over the middle, the words under it */
    screen->set_foreground(ipod_usb_ejected ? ui_colour(UI_COLOUR_VALUE)
                                            : ui_colour(UI_COLOUR_TEXT));
    lcd_alpha_bitmap_part(dieter_usb_alpha, 0, 0, DIETER_USB_W,
                          (LCD_WIDTH - DIETER_USB_W) / 2,
                          LCD_HEIGHT * 44 / 100 - DIETER_USB_H / 2,
                          DIETER_USB_W, DIETER_USB_H);
    screen->set_foreground(ui_colour(UI_COLOUR_TEXT));
    screen->setfont(IPOD_USB_WORDS_FONT);
    int words_h;
    screen->getstringsize("H", NULL, &words_h);
    ipod_usb_draw_centred(screen, str(ipod_usb_ejected ? LANG_USB_OK_TO_DISCONNECT
                                                       : LANG_USB_DO_NOT_DISCONNECT),
                          LCD_HEIGHT * 72 / 100 + words_h / 2);
    screen->set_drawmode(DRMODE_SOLID);
}

/* a theme's own look of the screen, where it has one: Classic's is below */
static bool theme_usb_look(void)
{
    return global_settings.ui_theme == UI_THEME_NEO
        || global_settings.ui_theme == UI_THEME_MODERN
        || global_settings.ui_theme == UI_THEME_DIETER;
}

static void theme_usb_draw(struct screen *screen)
{
    if (global_settings.ui_theme == UI_THEME_MODERN)
        modern_usb_draw(screen);
    else if (global_settings.ui_theme == UI_THEME_DIETER)
        dieter_usb_draw(screen);
    else
        neo_usb_draw(screen);
}

/* Classic's name: whole letters of it and an ellipsis where it is wider than
   the room left of the battery, as Neo's and Modern's, fitted now for the
   cache; where it fits, as it is */
static char classic_usb_name[64];

static void classic_usb_prepare(void)
{
    const int room = IPOD_USB_BATTERY_X - 4 - 6;
    int width;
    strmemccpy(classic_usb_name, ipod_usb_name, sizeof(classic_usb_name));
    font_getstringsize(classic_usb_name, &width, NULL, FONT_UI);
    if (width > room)
        skin_fit_with_ellipsis(classic_usb_name, strlen(classic_usb_name),
                               sizeof(classic_usb_name), FONT_UI, room);
    ipod_usb_cache_letters(classic_usb_name, FONT_UI);
}

static void ipod_usb_prepare(void)
{
#ifdef HAVE_TAGCACHE
    ipod_usb_name = itunesdb_device_name();
#endif
    font_getstringsize(ipod_usb_name, NULL, NULL, FONT_UI);
    font_getstringsize(str(LANG_USB_DO_NOT_DISCONNECT), NULL, NULL, FONT_UI);
    font_getstringsize(str(LANG_USB_OK_TO_DISCONNECT), NULL, NULL, FONT_UI);
    ipod_usb_cache_letters(str(LANG_USB_DO_NOT_DISCONNECT), FONT_UI);
    ipod_usb_cache_letters(str(LANG_USB_OK_TO_DISCONNECT), FONT_UI);
#ifdef UI_220X176
    int widest, width;
    font_getstringsize(str(LANG_USB_DO_NOT_DISCONNECT), &widest, NULL, FONT_UI);
    font_getstringsize(str(LANG_USB_OK_TO_DISCONNECT), &width, NULL, FONT_UI);
    ipod_usb_words_font = FONT_UI;
    if (MAX(widest, width) > IPOD_USB_WORDS_ROOM)
    {
        const int small = font_find(ui_font_file(UI_FONT_HINT));
        if (small >= 0)
        {
            ipod_usb_words_font = small;
            ipod_usb_cache_letters(str(LANG_USB_DO_NOT_DISCONNECT), small);
            ipod_usb_cache_letters(str(LANG_USB_OK_TO_DISCONNECT), small);
        }
    }
#endif
    if (global_settings.ui_theme == UI_THEME_NEO)
        neo_usb_prepare();
    else if (global_settings.ui_theme == UI_THEME_MODERN)
        modern_usb_prepare();
    else if (global_settings.ui_theme == UI_THEME_DIETER)
        dieter_usb_prepare();
    else
        classic_usb_prepare();
}

/* The two frames of the bitmap: charging, and on power but not charging */
static void ipod_usb_draw_battery(struct screen *screen)
{
    ipod_usb_charging = charging_state();

    for (int y = IPOD_USB_BATTERY_Y;
         y < IPOD_USB_BATTERY_Y + IPOD_USB_BATTERY_H; y++)
    {
        screen->set_foreground(ipod_usb_colour(ipod_usb_title_bar[y]));
        screen->hline(IPOD_USB_BATTERY_X,
                      IPOD_USB_BATTERY_X + BMPWIDTH_usbbattery - 1, y);
    }

    if (global_settings.dark_theme)
    {
        ipod_usb_dark_bitmap(screen, (const fb_data *)bm_usbbattery.data, BMPWIDTH_usbbattery,
                             ipod_usb_charging ? 0 : IPOD_USB_BATTERY_H,
                             IPOD_USB_BATTERY_X, IPOD_USB_BATTERY_Y, IPOD_USB_BATTERY_H,
                             true, ipod_usb_dark_battery);
        return;
    }
    screen->transparent_bitmap_part((const fb_data *)bm_usbbattery.data, 0,
                                    ipod_usb_charging ? 0 : IPOD_USB_BATTERY_H,
                                    STRIDE(screen->screen_type,
                                           BMPWIDTH_usbbattery,
                                           BMPHEIGHT_usbbattery),
                                    IPOD_USB_BATTERY_X, IPOD_USB_BATTERY_Y,
                                    BMPWIDTH_usbbattery, IPOD_USB_BATTERY_H);
}

static void ipod_usb_draw(struct screen *screen, struct viewport *parent)
{
    struct viewport *last_vp = screen->set_viewport(parent);

    ipod_usb_parent = parent;
    ipod_usb_ejected = ipod_usb_ejected_now();
    screen->backlight_on();
    screen->set_drawmode(DRMODE_SOLID);

    if (theme_usb_look())
    {
        theme_usb_draw(screen);
        screen->update();
        screen->set_viewport(last_vp);
        return;
    }

    for (int y = 0; y < IPOD_USB_TITLE_H; y++)
    {
        screen->set_foreground(ipod_usb_colour(ipod_usb_title_bar[y]));
        screen->hline(0, LCD_WIDTH - 1, y);
    }
    const bool dark = global_settings.dark_theme;
    screen->set_foreground(dark ? LCD_RGBPACK(THEME_DARK_BG_R, THEME_DARK_BG_G, THEME_DARK_BG_B)
                                : LCD_WHITE);
    screen->fillrect(0, IPOD_USB_TITLE_H, LCD_WIDTH,
                     LCD_HEIGHT - IPOD_USB_TITLE_H);

    const struct bitmap *const sign = ipod_usb_ejected ? &bm_usbok : &bm_nodisconnect;
    if (dark)
        ipod_usb_dark_bitmap(screen, (const fb_data *)sign->data, sign->width, 0,
                             IPOD_USB_SIGN_X, IPOD_USB_SIGN_Y, sign->height, false,
                             ipod_usb_dark_sign);
    else
        screen->bmp(sign, IPOD_USB_SIGN_X, IPOD_USB_SIGN_Y);
    ipod_usb_draw_battery(screen);

    /* The letters blend with what's under them, here the title bar */
    screen->setfont(FONT_UI);
    screen->set_foreground(dark ? LCD_RGBPACK(0xf2, 0xf2, 0xf6) : LCD_BLACK);
    screen->set_drawmode(DRMODE_FG);
    /* in the middle if it's clear of the battery, and otherwise from the left */
    int name_width, name_height;
    screen->getstringsize(classic_usb_name, &name_width, &name_height);
    if (name_width <= 2 * (IPOD_USB_BATTERY_X - 4) - LCD_WIDTH)
    {
        ipod_usb_draw_centred(screen, classic_usb_name, IPOD_USB_TITLE_H / 2);
    }
    else
    {
        struct viewport title_vp = *parent;
        title_vp.width = IPOD_USB_BATTERY_X - 4;
        screen->set_viewport(&title_vp);
        screen->set_drawmode(DRMODE_FG);
        screen->putsxy(6, IPOD_USB_TITLE_H / 2 - name_height / 2, classic_usb_name);
        screen->set_viewport(parent);
    }
#ifdef UI_220X176
    screen->setfont(ipod_usb_words_font);
#endif
    ipod_usb_draw_centred(screen, str(ipod_usb_ejected ?
                                      LANG_USB_OK_TO_DISCONNECT :
                                      LANG_USB_DO_NOT_DISCONNECT),
                          IPOD_USB_TEXT_Y);
    screen->set_drawmode(DRMODE_SOLID);

    screen->update();
    screen->set_viewport(last_vp);
}

static void ipod_usb_update(void)
{
    struct screen *screen = &screens[SCREEN_MAIN];

    if (ipod_usb_ejected_now() != ipod_usb_ejected)
    {
        ipod_usb_draw(screen, ipod_usb_parent);
        return;
    }

    if (charging_state() == ipod_usb_charging)
        return;
    if (theme_usb_look())
    {
        /* all of it, a few fills, and as Classic's battery without the
           backlight coming on */
        struct viewport *last_vp = screen->set_viewport(ipod_usb_parent);
        theme_usb_draw(screen);
        screen->update();
        screen->set_viewport(last_vp);
        return;
    }

    struct viewport *last_vp = screen->set_viewport(ipod_usb_parent);
    screen->set_drawmode(DRMODE_SOLID);
    ipod_usb_draw_battery(screen);
    screen->update_rect(IPOD_USB_BATTERY_X, IPOD_USB_BATTERY_Y,
                        BMPWIDTH_usbbattery, IPOD_USB_BATTERY_H);
    screen->set_viewport(last_vp);
}
#endif /* USB_IPOD_IDENTITY */

static void usb_screen_fix_viewports(struct screen *screen,
        struct usb_screen_vps_t *usb_screen_vps)
{
#ifdef USB_IPOD_IDENTITY
    /* The whole of the screen, without the theme */
    viewportmanager_theme_enable(screen->screen_type, false,
                                 &usb_screen_vps->parent);
    ipod_usb_prepare();
#ifdef USB_ENABLE_HID
    if (global_settings.usb_hid)
    {
        /* Below the text, if the keypad mode has been turned on */
        struct viewport *title = &usb_screen_vps->title;
        *title = usb_screen_vps->parent;
        int char_height = font_get(title->font)->height;
        title->y = LCD_HEIGHT - char_height;
        title->height = char_height;

        int i = 0, langid = LANG_USB_KEYPAD_MODE;
        while (langid >= 0) /* ensure the USB mode strings get cached */
        {
            font_getstringsize(str(langid), NULL, NULL, title->font);
            langid = keypad_mode_name_get(i++);
        }
    }
#endif
#else
    int logo_width, logo_height;
    struct viewport *parent = &usb_screen_vps->parent;
    struct viewport *logo = &usb_screen_vps->logo;

#ifdef HAVE_REMOTE_LCD
    if (screen->screen_type == SCREEN_REMOTE)
    {
        logo_width = BMPWIDTH_remote_usblogo;
        logo_height = BMPHEIGHT_remote_usblogo;
    }
    else
#endif
    {
        logo_width = BMPWIDTH_usblogo;
        logo_height = BMPHEIGHT_usblogo;
    }

    viewportmanager_theme_enable(screen->screen_type, true, parent);

    if (logo_width  > parent->width)
        logo_width  = parent->width;
    if (logo_height > parent->height)
        logo_height = parent->height;

    *logo = *parent;
    logo->x = parent->x + parent->width - logo_width;
#ifdef HAVE_LCD_SPLIT
    switch (statusbar_position(screen))
    {
         /* start beyond split */
         case STATUSBAR_OFF:
             logo->y = parent->y + LCD_SPLIT_POS;
             break;
         case STATUSBAR_TOP:
             logo->y = parent->y + LCD_SPLIT_POS - STATUSBAR_HEIGHT;
             break;
         /* start at the top for maximum space */
         default:
             logo->y = parent->y;
             break;
    }
#else
    logo->y = parent->y + (parent->height - logo_height) / 2;
#endif
    logo->width = logo_width;
    logo->height = logo_height;

#ifdef USB_ENABLE_HID
    if (global_settings.usb_hid)
    {
        struct viewport *title = &usb_screen_vps->title;
        int char_height = font_get(parent->font)->height;
        *title = *parent;
        title->y = logo->y + logo->height + char_height;
        title->height = char_height;
        /* try to fit logo and title to parent */
        if (parent->y + parent->height < title->y + title->height)
        {
            logo->y = parent->y;
            title->y = parent->y + logo->height;
        }

        int i =0, langid = LANG_USB_KEYPAD_MODE;
        while (langid >= 0) /* ensure the USB mode strings get cached */
        {
            font_getstringsize(str(langid), NULL, NULL, title->font);
            langid = keypad_mode_name_get(i++);
        }
    }
#endif
#endif /* USB_IPOD_IDENTITY */
}

static void usb_screens_draw(struct usb_screen_vps_t *usb_screen_vps_ar)
{
#ifdef USB_IPOD_IDENTITY
    ipod_usb_draw(&screens[SCREEN_MAIN], &usb_screen_vps_ar[SCREEN_MAIN].parent);
#else
    struct viewport *last_vp;
    static const struct bitmap* logos[NB_SCREENS] = {
        &bm_usblogo,
#ifdef HAVE_REMOTE_LCD
        &bm_remote_usblogo,
#endif
    };
    FOR_NB_SCREENS(i)
    {
        struct screen *screen = &screens[i];
        struct usb_screen_vps_t *usb_screen_vps = &usb_screen_vps_ar[i];
        struct viewport *parent = &usb_screen_vps->parent;
        struct viewport *logo = &usb_screen_vps->logo;

        last_vp = screen->set_viewport(parent);
        screen->clear_viewport();
        screen->backlight_on();
        screen->set_viewport(logo);
        screen->bmp(logos[i], 0, 0);
        screen->set_viewport(last_vp);
    }
#endif /* USB_IPOD_IDENTITY */
#ifdef USB_ENABLE_HID
    if (global_settings.usb_hid)
        draw_usb_keypad_mode(&usb_screen_vps_ar[SCREEN_MAIN].title);
#endif
}

void gui_usb_screen_run(bool early_usb, intptr_t seqnum)
{
#ifdef SIMULATOR /* the sim allows toggling USB fast enough to overflow viewportmanagers stack */
    static bool in_usb_screen = false;
    if (in_usb_screen)
        return;
    in_usb_screen = true;
#endif
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    /* over Now Playing, which is left only after this: not in its cover's tone */
    cover_palette_leave();
#endif

    struct usb_screen_vps_t usb_screen_vps_ar[NB_SCREENS];
    struct viewport *title = NULL;
#if defined HAVE_TOUCHSCREEN
    enum touchscreen_mode old_mode = touchscreen_get_mode();

    /* TODO: Paint buttons on screens OR switch to point mode and use
     * touchscreen as a touchpad to move the host's mouse cursor */
    touchscreen_set_mode(TOUCHSCREEN_BUTTON);
#endif

    push_current_activity(ACTIVITY_USBSCREEN);
#ifdef HAVE_USB_ASK
    ipod_usb_session = true;
    ipod_usb_handback = 0;
    ipod_usb_handed_back = false;
#endif

#ifdef USB_ENABLE_HID
    usb_keypad_mode = global_settings.usb_keypad_mode;
    title = &usb_screen_vps_ar[SCREEN_MAIN].title;
#else
    title = NULL;
#endif

    FOR_NB_SCREENS(i)
    {
        struct screen *screen = &screens[i];
        /* we might be coming from anywhere, and the originating screen
         * can't be practically expected to cleanup the UI because
         * we're invoked via default_event_handler(), therefore we make a
         * generic cleanup here */
        screen->set_viewport(NULL);
        screen->scroll_stop();
        usb_screen_fix_viewports(screen, &usb_screen_vps_ar[i]);
    }

#if 0 /* handled in usb_screen_fix_viewports() */
    /* update the UI before disabling fonts, this maximizes the propability
     * that font cache lookups succeed during USB */
    send_event(GUI_EVENT_ACTIONUPDATE, NULL);
#endif

    if(!early_usb)
    {
        /* The font system leaves the .fnt fd's open, so we need for force close them all */
        font_disable_all();
    }
    usb_acknowledge(SYS_USB_CONNECTED_ACK, seqnum);
    usb_screens_draw(usb_screen_vps_ar);
    handle_usb_events(title);
#ifdef HAVE_USB_ASK
    ipod_usb_session = false;
#endif
    health_usb_ended();

#if defined(USB_ENABLE_HID)
    if (global_settings.usb_hid)
        screens[SCREEN_MAIN].scroll_stop_viewport(title);
    if (global_settings.usb_keypad_mode != usb_keypad_mode)
    {
        global_settings.usb_keypad_mode = usb_keypad_mode;
        settings_save();
    }
#endif

#ifdef HAVE_TOUCHSCREEN
    touchscreen_set_mode(old_mode);
#endif

    if(!early_usb)
    {
        font_enable_all();
        /* Not pretty, reload all settings so fonts are loaded again correctly */
        settings_apply(true);
        /* Reload playlist */
        playlist_resume();
    }

    FOR_NB_SCREENS(i)
    {
        screens[i].backlight_on();
        viewportmanager_theme_undo(i, false);
    }

    pop_current_activity();
#ifdef SIMULATOR
    in_usb_screen = false;
#endif
}

#ifdef HAVE_USB_ASK
/* The charging screen, as a stock 5G's (mockup sheet 3 v2, "3S"): the state
   in the middle of the title bar and no icons, a big battery in the middle,
   green whole, a black bolt while charging or a plug once charged, and no
   words but Charge Only's line, in "Do not disconnect."'s row. Shown after an
   eject the cable still in, in Charge Only, and after Ask Every Time's
   question answered Charge Only, or not at all. Each theme draws it in its
   USB screen's frame: Classic's battery glossy over a soft shadow, the
   others' flat in their own colours. Any button, or the cable out, goes to
   the main menu. */
#define CHARGE_RGB(v) LCD_RGBPACK((v) >> 16, ((v) >> 8) & 0xff, (v) & 0xff)
#ifdef UI_220X176
/* the body's top left in Classic: as the Video's, a little right of the
   middle and above it, on the iPod photo's screen */
#define CHARGE_CLASSIC_X 75
#define CHARGE_CLASSIC_Y 71
#else
/* stock's, measured on the 5G guide's screenshots */
#define CHARGE_CLASSIC_X 110
#define CHARGE_CLASSIC_Y 97
#endif
#define CHARGE_TERMINAL_Y ((CHARGE_BODY_H - CHARGE_TERMINAL_H + 3) / 2)

static unsigned int charge_shown;  /* usb_charge_host()'s number shown last */
static bool charge_up;             /* the question or its screen up */
static int charge_words;           /* the line under the battery, -1 none */
static bool charge_charging;       /* as drawn: a bolt, or a plug */

/* A row of the body, its edge or its shine: the ends from their mask, the
   middle at the row's one alpha */
static void charge_capped_row(const unsigned char *caps, const unsigned char *mid,
                              int row, int x0, int y0)
{
    static unsigned char middle[(CHARGE_BODY_W - 2 * CHARGE_CAP_W + 1) / 2];
    const int w = CHARGE_BODY_W - 2 * CHARGE_CAP_W;
    lcd_alpha_bitmap_part(caps, 0, row, 2 * CHARGE_CAP_W, x0, y0 + row,
                          CHARGE_CAP_W, 1);
    lcd_alpha_bitmap_part(caps, CHARGE_CAP_W, row, 2 * CHARGE_CAP_W,
                          x0 + CHARGE_CAP_W + w, y0 + row, CHARGE_CAP_W, 1);
    if (mid[row] == 15)
        return;
    memset(middle, mid[row] | mid[row] << 4, sizeof(middle));
    lcd_alpha_bitmap_part(middle, 0, 0, w, x0 + CHARGE_CAP_W, y0 + row, w, 1);
}

/* The battery, the body's top left at x0, y0: Classic's glossy, with the
   colours of its own battery glyph; flat, body and terminal in a colour
   each. The sign black. */
static void charge_battery(struct screen *screen, int x0, int y0, bool glossy,
                           unsigned body, unsigned terminal)
{
    const int tx = x0 + CHARGE_BODY_W - 2, ty = y0 + CHARGE_TERMINAL_Y;
    screen->set_drawmode(DRMODE_FG);
    if (glossy)
    {
        screen->set_foreground(LCD_BLACK);
        lcd_alpha_bitmap_part(charge_shadow_alpha, 0, 0, CHARGE_SHADOW_W,
                              x0 + 3, y0 + CHARGE_BODY_H, CHARGE_SHADOW_W,
                              CHARGE_SHADOW_H);
    }
    for (int row = 0; row < CHARGE_TERMINAL_H; row++)
    {
        screen->set_foreground(glossy ? CHARGE_RGB(charge_terminal_rgb[row]) : terminal);
        lcd_alpha_bitmap_part(charge_terminal_alpha, 0, row, CHARGE_TERMINAL_W,
                              tx, ty + row, CHARGE_TERMINAL_W, 1);
    }
    for (int row = 0; row < CHARGE_BODY_H; row++)
    {
        screen->set_foreground(glossy ? CHARGE_RGB(charge_body_rgb[row]) : body);
        charge_capped_row(charge_body_caps_alpha, charge_body_mid, row, x0, y0);
        if (!glossy)
            continue;
        screen->set_foreground(CHARGE_RGB(charge_rim_rgb[row]));
        charge_capped_row(charge_rim_caps_alpha, charge_rim_mid, row, x0, y0);
        screen->set_foreground(LCD_WHITE);
        charge_capped_row(charge_gloss_caps_alpha, charge_gloss_mid, row, x0, y0);
    }
    screen->set_foreground(LCD_BLACK);
    if (charge_charging)
        lcd_alpha_bitmap_part(charge_bolt_alpha, 0, 0, CHARGE_BOLT_W,
                              x0 + (CHARGE_BODY_W - CHARGE_BOLT_W) / 2,
                              y0 + (CHARGE_BODY_H - CHARGE_BOLT_H) / 2,
                              CHARGE_BOLT_W, CHARGE_BOLT_H);
    else
        lcd_alpha_bitmap_part(charge_plug_alpha, 0, 0, CHARGE_PLUG_W,
                              x0 + (CHARGE_BODY_W - CHARGE_PLUG_W) / 2,
                              y0 + (CHARGE_BODY_H - CHARGE_PLUG_H) / 2,
                              CHARGE_PLUG_W, CHARGE_PLUG_H);
    screen->set_drawmode(DRMODE_SOLID);
}

/* the battery with its middle at cx, cy, as the theme's sign has it */
static void charge_battery_at(struct screen *screen, int cx, int cy, bool glossy,
                              unsigned body, unsigned terminal)
{
    charge_battery(screen, cx - CHARGE_BODY_W / 2, cy - CHARGE_BODY_H / 2,
                   glossy, body, terminal);
}

static const char *charge_title(void)
{
    return str(charge_charging ? LANG_CHARGE_SCREEN_CHARGING : LANG_CHARGE_SCREEN_CHARGED);
}

/* the line under the battery, in "Do not disconnect."'s font and row */
static void charge_draw_words(struct screen *screen, int middle, unsigned colour)
{
    if (charge_words < 0)
        return;
    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(colour);
    screen->setfont(IPOD_USB_WORDS_FONT);
    ipod_usb_draw_centred(screen, str(charge_words), middle);
    screen->set_drawmode(DRMODE_SOLID);
}

static void charge_draw_classic(struct screen *screen)
{
    const bool dark = global_settings.dark_theme;
    screen->set_drawmode(DRMODE_SOLID);
    for (int y = 0; y < IPOD_USB_TITLE_H; y++)
    {
        screen->set_foreground(ipod_usb_colour(ipod_usb_title_bar[y]));
        screen->hline(0, LCD_WIDTH - 1, y);
    }
    screen->set_foreground(dark ? LCD_RGBPACK(THEME_DARK_BG_R, THEME_DARK_BG_G, THEME_DARK_BG_B)
                                : LCD_WHITE);
    screen->fillrect(0, IPOD_USB_TITLE_H, LCD_WIDTH, LCD_HEIGHT - IPOD_USB_TITLE_H);
    const unsigned ink = dark ? LCD_RGBPACK(0xf2, 0xf2, 0xf6) : LCD_BLACK;
    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(ink);
    screen->setfont(FONT_UI);
    ipod_usb_draw_centred(screen, charge_title(), IPOD_USB_TITLE_H / 2);
    charge_battery(screen, CHARGE_CLASSIC_X, CHARGE_CLASSIC_Y, true, 0, 0);
    charge_draw_words(screen, IPOD_USB_TEXT_Y, ink);
}

static void charge_draw_neo(struct screen *screen)
{
    screen->set_drawmode(DRMODE_SOLID);
    screen->set_foreground(ui_colour(UI_COLOUR_GROUND));
    screen->fillrect(0, 0, LCD_WIDTH, LCD_HEIGHT);
    screen->set_foreground(ui_colour(UI_COLOUR_SEARCH_RULE));
    screen->hline(0, LCD_WIDTH - 1, NEO_USB_STATUS);
    /* the state where the status line has the name */
    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(ui_colour(UI_COLOUR_TEXT));
    screen->setfont(neo_usb_font);
    screen->putsxy(NEO_USB_MARGIN, NEO_USB_NAME_Y, charge_title());
    /* Neo has no green of its own: Modern's, a switch's that is on; the
       terminal in its battery glyph's grey */
    charge_battery_at(screen, LCD_WIDTH / 2, NEO_USB_SIGN_Y + NEO_USB_USB_H / 2, false,
                      LCD_RGBPACK(0x34, 0xc7, 0x59), ui_colour(UI_COLOUR_VALUE));
    charge_draw_words(screen, NEO_USB_TEXT_Y, ui_colour(UI_COLOUR_TEXT));
}

static void charge_draw_modern(struct screen *screen)
{
    const bool dark = global_settings.dark_theme;
    const struct ui_theme_look *const look = ui_theme_look(dark);
    screen->set_drawmode(DRMODE_SOLID);
    screen->set_foreground(look->colour[UI_COLOUR_GROUND]);
    screen->fillrect(0, MODERN_USB_STATUS, LCD_WIDTH, LCD_HEIGHT - MODERN_USB_STATUS);
    screen->set_foreground(dark ? LCD_RGBPACK(0x10, 0x10, 0x10)
                                : LCD_RGBPACK(0xf7, 0xf7, 0xf7));
    screen->fillrect(0, 0, LCD_WIDTH, MODERN_USB_STATUS);
    screen->set_foreground(dark ? LCD_RGBPACK(0x20, 0x24, 0x29)
                                : LCD_RGBPACK(0xe6, 0xe7, 0xef));
    screen->hline(0, LCD_WIDTH - 1, MODERN_USB_STATUS);
    /* the state in the bar's middle, where the name is; the battery and the
       words a block as the sign and its words are (modern_usb_draw()) */
    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(look->colour[UI_COLOUR_TEXT]);
    screen->setfont(modern_usb_font);
    int width;
    screen->getstringsize(charge_title(), &width, NULL);
    screen->putsxy((LCD_WIDTH - width) / 2, MODERN_USB_NAME_Y, charge_title());
    const int ascent = font_get(IPOD_USB_WORDS_FONT)->ascent;
    const int ground = LCD_HEIGHT - (MODERN_USB_STATUS + 1);
    const int sign_y = MODERN_USB_STATUS + 1 - MODERN_USB_USB_Y
        + (ground - (MODERN_USB_USB_H + MODERN_USB_TEXT_GAP + ascent)) / 2;
    charge_battery_at(screen, LCD_WIDTH / 2, sign_y + MODERN_USB_USB_Y + MODERN_USB_USB_H / 2,
                      false, look->colour[UI_COLOUR_SWITCH_ON], look->colour[UI_COLOUR_QUIET]);
    if (charge_words >= 0)
    {
        const char *const words = str(charge_words);
        screen->set_drawmode(DRMODE_FG);
        screen->set_foreground(look->colour[UI_COLOUR_TEXT]);
        screen->setfont(IPOD_USB_WORDS_FONT);
        screen->getstringsize(words, &width, NULL);
        screen->putsxy((LCD_WIDTH - width) / 2,
                       sign_y + MODERN_USB_USB_Y + MODERN_USB_USB_H + MODERN_USB_TEXT_GAP,
                       words);
    }
    screen->set_drawmode(DRMODE_SOLID);
}

static void charge_draw_dieter(struct screen *screen)
{
    const bool dark = global_settings.dark_theme;
    screen->set_drawmode(DRMODE_SOLID);
    screen->set_foreground(ui_colour(UI_COLOUR_GROUND));
    screen->fillrect(0, 0, LCD_WIDTH, LCD_HEIGHT);
    screen->set_foreground(dark ? LCD_RGBPACK(0x21, 0x20, 0x21) : LCD_RGBPACK(0xef, 0xeb, 0xe7));
    screen->fillrect(0, 0, LCD_WIDTH, DIETER_STATUS);
    screen->set_foreground(dark ? LCD_RGBPACK(0x08, 0x08, 0x08) : LCD_RGBPACK(0xc6, 0xc3, 0xbd));
    screen->hline(0, LCD_WIDTH - 1, DIETER_STATUS);
    const int font = font_find(ui_font_file(UI_FONT_GROUP));
    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(ui_colour(UI_COLOUR_TEXT));
    screen->setfont(font >= 0 ? font : FONT_UI);
    int width, height;
    screen->getstringsize(charge_title(), &width, &height);
    screen->putsxy((LCD_WIDTH - width) / 2, (DIETER_STATUS - height) / 2, charge_title());
    /* its signal colour in a warm grey terminal, as its knobs are */
    charge_battery_at(screen, LCD_WIDTH / 2, LCD_HEIGHT * 44 / 100, false,
                      ui_colour(UI_COLOUR_SIGNAL), ui_colour(UI_COLOUR_VALUE));
    screen->setfont(IPOD_USB_WORDS_FONT);
    int words_h;
    screen->getstringsize("H", NULL, &words_h);
    charge_draw_words(screen, LCD_HEIGHT * 72 / 100 + words_h / 2, ui_colour(UI_COLOUR_TEXT));
}

static void charge_draw(struct viewport *parent)
{
    struct screen *screen = &screens[SCREEN_MAIN];
    struct viewport *last_vp = screen->set_viewport(parent);
    charge_charging = charging_state();
    if (global_settings.ui_theme == UI_THEME_NEO)
        charge_draw_neo(screen);
    else if (global_settings.ui_theme == UI_THEME_MODERN)
        charge_draw_modern(screen);
    else if (global_settings.ui_theme == UI_THEME_DIETER)
        charge_draw_dieter(screen);
    else
        charge_draw_classic(screen);
    screen->setfont(FONT_UI);
    screen->update();
    screen->set_viewport(last_vp);
}

/* 3S, with the words given or none (-1), until a button or the cable out */
static void charge_screen_run(int words)
{
    struct viewport parent[NB_SCREENS];
    /* a slide's held display would hide the screen's first frame; dropped,
       not cancelled, so the slide's own end isn't shown for an instant */
    transition_drop();
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    cover_palette_leave();
#endif
    push_current_activity(ACTIVITY_USBSCREEN);
    FOR_NB_SCREENS(i)
    {
        screens[i].set_viewport(NULL);
        screens[i].scroll_stop();
        viewportmanager_theme_enable(i, false, &parent[i]);
        screens[i].backlight_on();
    }
    /* the theme's fonts and the words' as "Do not disconnect." has them */
    ipod_usb_prepare();
    charge_words = words;
#ifdef UI_220X176
    if (words >= 0)
    {
        /* the photo's smaller font where the line is wider than the screen */
        int width;
        font_getstringsize(str(words), &width, NULL, FONT_UI);
        if (width > IPOD_USB_WORDS_ROOM)
        {
            const int small = font_find(ui_font_file(UI_FONT_HINT));
            if (small >= 0)
                ipod_usb_words_font = small;
        }
    }
#endif
    charge_draw(&parent[SCREEN_MAIN]);
    /* the buttons themselves, as the USB screen reads them: get_action()
       would have the theme draw its status bar over this one */
    long button;
    while (usb_inserted())
    {
        button = button_get_w_tmo(HZ / 2);
        if (button == SYS_USB_CONNECTED)
        {
            default_event_handler(button);
            break;
        }
        if (IS_SYSEVENT(button))
            default_event_handler(button);
        /* a press, not the release of one before nor a turn of the wheel */
        else if (button != BUTTON_NONE
                 && !(button & (BUTTON_REL | BUTTON_REPEAT))
#ifdef BUTTON_SCROLL_FWD
                 && !(button & (BUTTON_SCROLL_FWD | BUTTON_SCROLL_BACK))
#endif
                )
            break;
        if (charging_state() != charge_charging)
            charge_draw(&parent[SCREEN_MAIN]);
    }
    /* its release and repeats aren't the menu's. A connection with the
       button still held, which is Sync's, is answered at once: the USB
       thread waits for this thread's acknowledgement */
    do
    {
        button = button_get_w_tmo(HZ / 50);
        if (button == SYS_USB_CONNECTED)
        {
            default_event_handler(button);
            break;
        }
        if (IS_SYSEVENT(button))
            default_event_handler(button);
    }
    while (button != BUTTON_NONE || button_status() != BUTTON_NONE);
    FOR_NB_SCREENS(i)
    {
        screens[i].backlight_on();
        viewportmanager_theme_undo(i, false);
    }
    pop_current_activity();
}

static const char *charge_question_name(int item, void *data, char *buffer,
                                        size_t buffer_len)
{
    (void)data; (void)buffer; (void)buffer_len;
    return str(item == 0 ? LANG_USB_SYNC : LANG_USB_CHARGE_ONLY);
}

enum { ANSWER_NONE, ANSWER_SYNC, ANSWER_CHARGE, ANSWER_USB };

/* Ask Every Time's question, as a stock iPod asks one (its confirmation
   lists): a list in the theme, Sync first and selected, as drawn. Menu is no
   answer, which charges; the cable out, or the host gone, none at all */
static int charge_question(unsigned int seq)
{
    struct gui_synclist lists;
    int answer = ANSWER_NONE;
    /* as in charge_screen_run() */
    transition_drop();
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    cover_palette_leave();
#endif
    FOR_NB_SCREENS(i)
    {
        screens[i].set_viewport(NULL);
        screens[i].scroll_stop();
        viewportmanager_theme_enable(i, true, NULL);
        screens[i].backlight_on();
    }
    /* the whole width, over the main menu's pane too, as a menu over Now
       Playing has it (onplay.c) */
    const bool was_wide = menu_wide();
    menu_set_wide(true);
    push_current_activity(ACTIVITY_OPTIONSELECT);
    gui_synclist_init(&lists, charge_question_name, NULL, false, 1, NULL);
    gui_synclist_set_title(&lists, str(LANG_USB_ASK_TITLE), Icon_NOICON);
    gui_synclist_set_nb_items(&lists, 2);
    gui_synclist_select_item(&lists, 0);
    gui_synclist_draw(&lists);
    while (answer == ANSWER_NONE)
    {
        int action;
        if (list_do_action(CONTEXT_LIST|ALLOW_SOFTLOCK, HZ / 2, &lists, &action))
            continue;
        if (action == ACTION_STD_OK || action == ACTION_STD_CONTEXT)
            answer = gui_synclist_get_sel_pos(&lists) == 0 ? ANSWER_SYNC : ANSWER_CHARGE;
        else if (action == ACTION_STD_CANCEL || action == ACTION_STD_MENU)
            answer = ANSWER_CHARGE;
        else if (action != ACTION_NONE
                 && default_event_handler(action) == SYS_USB_CONNECTED)
            answer = ANSWER_USB;
        else if (usb_charge_host() != seq)
            break;
    }
    action_wait_for_release();
    pop_current_activity();
    /* the screen after it, the main menu, drawn whole anyway */
    menu_set_wide_later(was_wide);
    FOR_NB_SCREENS(i)
        viewportmanager_theme_undo(i, false);
    return answer;
}

/* After Sync: "Do not disconnect." at once, as the iPod shows itself to the
   computer again with its disk (usb_offer_disk()), until that session begins
   (default_event_handler()), 10 s pass or the cable comes out */
static void charge_wait_for_disk(void)
{
    struct usb_screen_vps_t vps[NB_SCREENS];
    FOR_NB_SCREENS(i)
    {
        screens[i].set_viewport(NULL);
        screens[i].scroll_stop();
        usb_screen_fix_viewports(&screens[i], &vps[i]);
    }
    usb_screens_draw(vps);
    usb_offer_disk();
    const long end = current_tick + 10 * HZ;
    while (usb_inserted() && TIME_BEFORE(current_tick, end))
    {
        const long button = button_get_w_tmo(HZ / 2);
        if (button == SYS_USB_CONNECTED)
        {
            default_event_handler(button);
            break;
        }
        if (IS_SYSEVENT(button))
            default_event_handler(button);
    }
    FOR_NB_SCREENS(i)
        viewportmanager_theme_undo(i, false);
}

bool usb_charge_screen_due(void)
{
    const unsigned int seq = usb_charge_host();
    /* none, or shown, or up now; not during the boot's steps nor Updating
       Library's, whose loops pass events on: the main menu's loop shows it
       as they end */
    return seq && seq != charge_shown && !charge_up && root_menu_playlist_ready();
}

long usb_charge_screen(void)
{
    const unsigned int seq = usb_charge_host();
    if (!usb_charge_screen_due())
        return 0;
    charge_shown = seq;
    charge_up = true;
    int answer = usb_charge_host_asks() ? charge_question(seq) : ANSWER_CHARGE;
    if (answer == ANSWER_SYNC)
        charge_wait_for_disk();
    else if (answer == ANSWER_CHARGE && usb_charge_host() == seq)
        charge_screen_run(LANG_USB_NOT_SYNCING);
    charge_up = false;
    return SYS_USB_CONNECTED;
}

void usb_charge_after_session(void)
{
    if (!ipod_usb_handed_back)
        return;
    ipod_usb_handed_back = false;
    /* the cable still in: the disk was given back, the host never had it
       again. A new connection's screen, the cable out and in meanwhile,
       waits for this one to end */
    if (usb_inserted())
    {
        const bool was_up = charge_up;
        charge_up = true;
        charge_screen_run(-1);
        charge_up = was_up;
    }
}
#endif /* HAVE_USB_ASK */
