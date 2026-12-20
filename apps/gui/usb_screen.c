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
#include <stdlib.h>
#include <string.h>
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
#include "statusbar-skinned.h"
#include "playlist.h"
#include "misc.h"
#include "bidi.h"
#include "icons.h"
#include "skin_engine/cover_palette.h"

#ifdef USB_IPOD_IDENTITY
#include "power.h"
#include "powermgmt.h"
#include "itunesdb.h"
#include "transition.h"
#include "string-extra.h"
#include "gui/ui_theme.h"
#include "skin_engine/skin_display.h"
#include "line.h"
#include "classic_power.h"
#include "classic5g_power.h"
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
#include "restart_mark.h"
#ifdef HAVE_USB_ASK
#include "charge_glyphs.h"
#include "backlight.h"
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
#ifdef HAVE_USB_ASK
static bool ipod_usb_stays(long button);
#endif

static void handle_usb_events(struct viewport *title)
{
#if (CONFIG_STORAGE & STORAGE_MMC) && !defined(SIMULATOR)
    int next_update = 0;
#endif /* STORAGE_MMC */
    int button;

    /* Don't return until we get SYS_USB_DISCONNECTED, or after an eject
       with a new firmware until the cable is out (ipod_usb_stays()) */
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
#ifdef HAVE_USB_ASK
        if (!ipod_usb_stays(button))
            return;
#else
        if (button == SYS_USB_DISCONNECTED)
            return;
#endif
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
static const char *ipod_usb_name = "iPod";
static int ipod_usb_battery;
static bool ipod_usb_ejected;
static struct viewport *ipod_usb_parent;

/* the frame the USB screens' batteries show (usb_screen.h), the one drawn
   in ipod_usb_battery */
int ipod_battery_frame(void)
{
    if (!charging_state())
        return 0;
    const int level = battery_level();
    return 1 + (level < 0 ? 0 : MIN(22 * MIN(level, 100) / 100, 20));
}

/* There's no ejecting in the simulator, which has no USB storage: the screen
   after it shows if RBSIM_USB_EJECTED is set, and the computer moves data
   (Classic (7G)'s sync arrows) if RBSIM_USB_BUSY is: all the time, or for
   its number of seconds from the first look */
#ifdef SIMULATOR
#include <stdlib.h>
#define ipod_usb_is_ejected() (getenv("RBSIM_USB_EJECTED") != NULL)
static bool ipod_usb_busy(void)
{
    static long first;
    const char *busy = getenv("RBSIM_USB_BUSY");
    if (!busy)
        return false;
    if (atoi(busy) <= 0)
        return true;
    if (!first)
        first = current_tick | 1;
    return TIME_BEFORE(current_tick, first + atoi(busy) * HZ);
}
#else
#define ipod_usb_is_ejected() usb_storage_ejected()
#define ipod_usb_busy() usb_storage_moved_within(HZ)
#endif

/* Classic (7G)'s sync arrows, on its USB screen and on every Classic's
   Updating Library: the step shown, -1 the dock connector; the step they
   stopped at, from which they go on, and when it was taken */
static int sync_shown = -1;
static int sync_step;
static long sync_at;

/* the arrows' step to show now, turning: the next step each half second,
   as the screen's loop or work comes round, a stock iPod classic's pace */
static int sync_arrows_turn(void)
{
    if (sync_shown < 0 || TIME_AFTER(current_tick, sync_at + HZ / 2 - HZ / 20))
    {
        sync_step = (sync_step + 1) % CLASSIC_SYNC_STEPS;
        sync_at = current_tick;
    }
    return sync_step;
}

/* the USB screen's: the dock unless the computer moved data within the
   last second, and then the arrows turning */
static int sync_arrows_now(void)
{
    if (!classic7g_power() || ipod_usb_ejected || !ipod_usb_busy())
        return -1;
    return sync_arrows_turn();
}

#ifdef HAVE_USB_ASK
static bool ipod_usb_session;   /* gui_usb_screen_run(): the host has the disk */
static long ipod_usb_handback;  /* the eject seen and the disk asked back; 0 not */
static bool ipod_usb_handed_back; /* this session asked it */
static bool ipod_usb_unplug_wait; /* given back with a new firmware: the
                                     screen up until the cable is out */

/* Ejected, the cable still in: the disk given back to the player, which ends
   the session as an unplug does (usb_hand_back()), and the charging screen
   follows (usb_charge_after_session()). "OK to disconnect." only if that
   hasn't come in 3 s, or at once if a new firmware waits for the unplug
   (ipod_usb_stays()). Not outside a session: what was ejected is of the
   last one until the host chooses a configuration again. */
static bool ipod_usb_ejected_now(void)
{
    if (ipod_usb_unplug_wait)
        return true;
    if (!ipod_usb_session || !ipod_usb_is_ejected())
        return false;
    if (!ipod_usb_handback)
    {
        ipod_usb_handback = current_tick | 1;
        ipod_usb_handed_back = true;
        restart_mark_base();
        restart_mark_ui(RESTART_UI_EJECTED);
        usb_hand_back();
    }
    return TIME_AFTER(current_tick, ipod_usb_handback + 3 * HZ);
}

/* Another firmware file on the disk than the one found as the session began
   (misc.c's check_bootfile(false)), which misc.c starts as the session ends
   (check_bootfile(true)). The simulator has no boot file: one there if
   RBSIM_NEW_FIRMWARE is set */
#ifdef SIMULATOR
#define ipod_usb_new_firmware() (getenv("RBSIM_NEW_FIRMWARE") != NULL)
#elif defined(BOOTFILE) && !defined(USB_NONE) && !defined(USB_HANDLED_BY_OF)
#define ipod_usb_new_firmware() bootfile_changed()
#else
#define ipod_usb_new_firmware() false
#endif

/* The event the screen's loop read: false once the screen ends.
   After an eject that gave the disk back, the cable still in, with a new
   firmware on the disk: "OK to disconnect." until the cable is out, and only
   then the new firmware (misc.c), as after an unplug. Started at the eject,
   it came up with the cable in, and the computer took it for a new
   connection, which ended as the cable came out, often before its UI could
   answer it. Nor the charging screen and the work after USB under it, in
   the old firmware with the new one's files. The iPod charges meanwhile, for
   hours if the cable stays in, and the light goes by its timeout. A new
   connection meanwhile, the cable out and in again between two of the
   loop's looks at it, has the disk, as in any session; one already over
   (usb_handover_wanted()) is passed over */
static bool ipod_usb_stays(long button)
{
    if (ipod_usb_unplug_wait)
    {
        if (button == SYS_USB_CONNECTED && usb_handover_wanted())
        {
            /* the session's screen again, until its own end */
            ipod_usb_unplug_wait = false;
            ipod_usb_handback = 0;
            ipod_usb_handed_back = false;
            restart_mark_ui(RESTART_UI_SESSION);
            usb_acknowledge(SYS_USB_CONNECTED_ACK, button_get_data());
            return true;
        }
        restart_mark_look();
        return usb_inserted();
    }
    if (button != SYS_USB_DISCONNECTED)
        return true;
    /* the session's end */
    restart_mark_base();
    restart_mark_ui(RESTART_UI_ENDED);
    if (!ipod_usb_handed_back || !usb_inserted() || !ipod_usb_new_firmware())
        return false;
    ipod_usb_unplug_wait = true;
    restart_mark_ui(RESTART_UI_UNPLUG_WAIT);
    return true;
}
#else
#define ipod_usb_ejected_now() ipod_usb_is_ejected()
#endif

/* While files can still be read: what's measured stays in the font's cache */
/* The fonts' files are closed during USB, so what's shown has to be in their caches by
   then. Arabic is drawn with other letters than its text has, in their joined forms. */
void ipod_usb_cache_letters(const char *text, int font)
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

/* Settings > Battery > Battery Percentage on the status lines drawn here
   (the USB screen's, the car's, Updating Library's, Not Enough Space's), as
   each theme's skins show it (%bl, themes/tools/make_*_theme.py): the
   level and "%" right-aligned a gap before the battery, in their level's
   font and colour; nothing while the level isn't known. The name's room is
   then as for "100%", as the skins' titles' are, so that it stays as it is
   while the level changes. The digits and "%" are read into the font's
   cache with the name, before the computer has the disk. The level drawn
   last, -1 none, for the USB screen's redraw as it changes */
#define USB_PCT_ALL "0123456789%"
static int usb_pct_drawn = -1;

static int usb_pct_level(void)
{
    return global_settings.battery_percentage ? MIN(battery_level(), 100) : -1;
}

/* the left of its room, "100%" in font right-aligned gap before x: x
   itself with the setting off */
static int usb_pct_left(int font, int x, int gap)
{
    if (!global_settings.battery_percentage)
        return x;
    int width;
    font_getstringsize("100%", &width, NULL, font);
    return x - gap - width;
}

static void usb_pct_cache(int font)
{
    if (global_settings.battery_percentage)
        ipod_usb_cache_letters(USB_PCT_ALL, font);
}

/* the level now, its last column right - 1, its cell's top at y, in ink,
   over what is there; at that place in every language (the whole screen's
   viewport is aligned right in Arabic and Hebrew, which would mirror x), as
   the skins' %aR keeps it against the battery */
static void usb_pct_draw(struct screen *screen, int font, int right, int y,
                         unsigned ink)
{
    const int level = usb_pct_level();
    usb_pct_drawn = level;
    if (level < 0)
        return;
    char text[12];
    snprintf(text, sizeof(text), "%d%%", level);
    struct viewport *vp = *screen->current_viewport;
    const unsigned int flags = vp->flags;
    vp->flags &= ~VP_FLAG_ALIGNMENT_MASK;
    int width;
    font_getstringsize(text, &width, NULL, font);
    screen->setfont(font);
    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(ink);
    screen->putsxy(right - width, y, text);
    vp->flags = flags;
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

extern void lcd_alpha_bitmap_part(const unsigned char *src, int src_x,
                                  int src_y, int stride, int x, int y,
                                  int width, int height);

/* Modern's sign, its canvas's top left at x, y: a computer in the quiet
   grey, on its screen a prohibition mark in the accent or, once it may be
   unplugged, a check in the green of a switch that is on */
#include "modern_usb_glyphs.h"

static void modern_usb_sign(struct screen *screen, int x, int y)
{
    const struct ui_theme_look *const look = ui_theme_look(global_settings.dark_theme);
    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(look->colour[UI_COLOUR_QUIET]);
    lcd_alpha_bitmap_part(modern_usb_usb_alpha, 0, 0, MODERN_USB_USB_W,
                          x + MODERN_USB_USB_X, y + MODERN_USB_USB_Y,
                          MODERN_USB_USB_W, MODERN_USB_USB_H);
    if (ipod_usb_ejected)
    {
        screen->set_foreground(look->colour[UI_COLOUR_SWITCH_ON]);
        lcd_alpha_bitmap_part(modern_usb_usb_check_alpha, 0, 0, MODERN_USB_USB_CHECK_W,
                              x + MODERN_USB_USB_CHECK_X, y + MODERN_USB_USB_CHECK_Y,
                              MODERN_USB_USB_CHECK_W, MODERN_USB_USB_CHECK_H);
    }
    else
    {
        screen->set_foreground(look->colour[UI_COLOUR_ACCENT]);
        lcd_alpha_bitmap_part(modern_usb_usb_stop_alpha, 0, 0, MODERN_USB_USB_STOP_W,
                              x + MODERN_USB_USB_STOP_X, y + MODERN_USB_USB_STOP_Y,
                              MODERN_USB_USB_STOP_W, MODERN_USB_USB_STOP_H);
    }
}

/* Neo's: its status line with the name and the battery over a hairline, a
   sign and the words under it, on the theme's ground. The places are its
   skins' (themes/tools/make_neo_theme.py) and its mockup's; the sign is a
   large one (glass.h): the 30-pin connector, with its cable while the disk is in
   use and an arrow once it may be unplugged, in the middle of the signs'
   place, whose size neo_usb_glyphs.h keeps; so are Updating Library's sync,
   the car and Not Enough Space's drive. The battery is the status line's,
   in its clock's grey (neo_usb_grey()) */
#include "neo_usb_glyphs.h"
#include "glass.h"
#ifdef UI_220X176
/* The iPod photo's: its 220x176 skin's status line, the Video's glyphs as
   they are, as everywhere in the theme there, and the sign and the words a
   block in the middle of the rows under the hairline */
#define NEO_USB_STATUS  15  /* the status line's rows; the hairline is the next */
#define NEO_USB_MARGIN  10
#define NEO_USB_NAME_Y  1
#define NEO_USB_FOOT    13  /* the row under the battery's feet */
#define NEO_USB_GAP     6   /* between the name and the battery */
#define NEO_USB_PCT_GAP 2   /* Battery Percentage's level to the battery */
#define NEO_USB_SIGN_Y  39
#define NEO_USB_TEXT_Y  145 /* the middle of it */
#define NEO_USB_FONT    FONT_DIR "/14-Inter-SemiBold.fnt"
#else
#define NEO_USB_STATUS  28  /* the status line's rows; the hairline is the next */
#define NEO_USB_MARGIN  14
#define NEO_USB_NAME_Y  6
#define NEO_USB_FOOT    19  /* the row under the battery's feet */
#define NEO_USB_GAP     6   /* between the name and the battery */
#define NEO_USB_PCT_GAP 3   /* Battery Percentage's level to the battery */
#define NEO_USB_SIGN_Y  56
#define NEO_USB_TEXT_Y  162 /* the middle of it */
#define NEO_USB_FONT    FONT_DIR "/15-Inter-SemiBold.fnt"
#endif
#define NEO_USB_BATTERY_X (LCD_WIDTH - NEO_USB_MARGIN - NEO_USB_BATTERY_W)

static char neo_usb_name[64];
static int neo_usb_font;

/* the status line's marks' grey, its clock's (make_neo_theme.py's CLOCK) */
static unsigned neo_usb_grey(void)
{
    return global_settings.dark_theme ? LCD_RGBPACK(0xb5, 0xae, 0xa5)
                                      : LCD_RGBPACK(0x52, 0x4d, 0x4a);
}

/* a large sign in the middle of the signs' place, its top at y */
static void neo_sign_draw(enum glass_sign sign, int y)
{
    glass_draw_in(sign, 0, y, LCD_WIDTH, NEO_USB_USB_H);
}

/* the name in the status line's font, whole letters of it and an ellipsis if
   it is wider than the room left of the battery, or of Battery Percentage's
   level, which is in that font too: fitted now, for the cache */
static void neo_usb_prepare(void)
{
    neo_usb_font = font_find(NEO_USB_FONT);
    if (neo_usb_font < 0)
        neo_usb_font = font_find(ui_font_file(UI_FONT_HINT));
    if (neo_usb_font < 0)
        neo_usb_font = FONT_UI;
    const int room = usb_pct_left(neo_usb_font, NEO_USB_BATTERY_X, NEO_USB_PCT_GAP)
                     - NEO_USB_GAP - NEO_USB_MARGIN;
    int width;
    strmemccpy(neo_usb_name, ipod_usb_name, sizeof(neo_usb_name));
    font_getstringsize(neo_usb_name, &width, NULL, neo_usb_font);
    if (width > room)
        skin_fit_with_ellipsis(neo_usb_name, strlen(neo_usb_name), sizeof(neo_usb_name),
                               neo_usb_font, room);
    ipod_usb_cache_letters(neo_usb_name, neo_usb_font);
    usb_pct_cache(neo_usb_font);
}

/* the level left of the battery, in the clock's grey as the skins' */
static void neo_usb_pct(struct screen *screen)
{
    usb_pct_draw(screen, neo_usb_font, NEO_USB_BATTERY_X - NEO_USB_PCT_GAP, NEO_USB_NAME_Y,
                 neo_usb_grey());
}

static void neo_usb_draw(struct screen *screen)
{
    /* the surfaces in the theme's tone, as on every screen */
    ipod_usb_battery = ipod_battery_frame();
    screen->set_drawmode(DRMODE_SOLID);
    screen->set_foreground(ui_colour(UI_COLOUR_GROUND));
    screen->fillrect(0, 0, LCD_WIDTH, LCD_HEIGHT);
    /* the hairlines' */
    screen->set_foreground(ui_colour(UI_COLOUR_SEARCH_RULE));
    screen->hline(0, LCD_WIDTH - 1, NEO_USB_STATUS);

    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(neo_usb_grey());
    lcd_alpha_bitmap_part(neo_usb_battery_alpha, 0,
                          ipod_usb_battery * NEO_USB_BATTERY_H, NEO_USB_BATTERY_W,
                          NEO_USB_BATTERY_X, NEO_USB_FOOT - NEO_USB_BATTERY_H,
                          NEO_USB_BATTERY_W, NEO_USB_BATTERY_H);
    glass_draw_connector(ipod_usb_ejected, 0, NEO_USB_SIGN_Y, LCD_WIDTH, NEO_USB_USB_H);
    neo_usb_pct(screen);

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
   on the theme's ground its sign (modern_usb_sign()) and the words under
   it. The sign and the words are one block in the middle of the rows
   under the bar: as much ground over the sign as under the words'
   baseline. The places and the bar's two colours are its skins'
   (themes/tools/make_modern_theme.py). */
#ifdef UI_220X176
/* the iPod photo's: its 220x176 skin's bar, and the Video's glyphs as they
   are, as everywhere in the theme there */
#define MODERN_USB_STATUS  15  /* the bar's rows; the hairline is the next */
#define MODERN_USB_MARGIN  6   /* the name's left, as the skin's clock */
#define MODERN_USB_END     6   /* the battery's right end from the screen's */
#define MODERN_USB_NAME_Y  1
#define MODERN_USB_BATTERY_Y 3
#define MODERN_USB_PCT_GAP 2   /* Battery Percentage's level to the battery */
#else
#define MODERN_USB_STATUS  29  /* the bar's rows; the hairline is the next */
#define MODERN_USB_MARGIN  8   /* the name's left, as the skin's clock */
#define MODERN_USB_END     8   /* the battery's right end from the screen's */
#define MODERN_USB_NAME_Y  8
#define MODERN_USB_BATTERY_Y 10
#define MODERN_USB_PCT_GAP 3
#endif
#define MODERN_USB_GAP     6   /* between the name and the battery */
#define MODERN_USB_TEXT_GAP 16 /* from the sign's foot to the words' cell */
#define MODERN_USB_BATTERY_X (LCD_WIDTH - MODERN_USB_END - MODERN_USB_BATTERY_FRAME_W)

static char modern_usb_name[64];
static int modern_usb_font, modern_usb_name_x;

/* fitted and measured now, for the cache, as Neo's; Battery Percentage's
   level in the name's font too, the clock's */
static void modern_usb_prepare(void)
{
    modern_usb_font = font_find(FONT_DIR "/14-Inter-SemiBold.fnt");
    if (modern_usb_font < 0)
        modern_usb_font = FONT_UI;
    const int right = usb_pct_left(modern_usb_font, MODERN_USB_BATTERY_X, MODERN_USB_PCT_GAP)
                      - MODERN_USB_GAP;
    const int room = right - MODERN_USB_MARGIN;
    int width;
    strmemccpy(modern_usb_name, ipod_usb_name, sizeof(modern_usb_name));
    font_getstringsize(modern_usb_name, &width, NULL, modern_usb_font);
    if (width > room)
    {
        skin_fit_with_ellipsis(modern_usb_name, strlen(modern_usb_name),
                               sizeof(modern_usb_name), modern_usb_font, room);
        font_getstringsize(modern_usb_name, &width, NULL, modern_usb_font);
    }
    /* in the middle if that is clear of the battery and the level */
    modern_usb_name_x = (LCD_WIDTH - width) / 2;
    if (modern_usb_name_x + width > right)
        modern_usb_name_x = MODERN_USB_MARGIN;
    ipod_usb_cache_letters(modern_usb_name, modern_usb_font);
    usb_pct_cache(modern_usb_font);
}

/* the ground, the bar over its hairline with the name, the battery's frame
   and Battery Percentage's level: the USB screen's and the car's */
static void modern_usb_chrome(struct screen *screen, bool dark,
                              const struct ui_theme_look *look)
{
    screen->set_drawmode(DRMODE_SOLID);
    screen->set_foreground(look->colour[UI_COLOUR_GROUND]);
    screen->fillrect(0, MODERN_USB_STATUS, LCD_WIDTH, LCD_HEIGHT - MODERN_USB_STATUS);
    screen->set_foreground(dark ? LCD_RGBPACK(0x10, 0x10, 0x10)
                                : LCD_RGBPACK(0xf7, 0xf7, 0xf7));
    screen->fillrect(0, 0, LCD_WIDTH, MODERN_USB_STATUS);
    screen->set_foreground(dark ? LCD_RGBPACK(0x20, 0x24, 0x29)
                                : LCD_RGBPACK(0xe6, 0xe7, 0xef));
    screen->hline(0, LCD_WIDTH - 1, MODERN_USB_STATUS);

    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(look->colour[UI_COLOUR_QUIET]);
    lcd_alpha_bitmap_part(modern_usb_battery_frame_alpha, 0, 0,
                          MODERN_USB_BATTERY_FRAME_W, MODERN_USB_BATTERY_X,
                          MODERN_USB_BATTERY_Y, MODERN_USB_BATTERY_FRAME_W,
                          MODERN_USB_BATTERY_FRAME_H);
    /* the level left of it in the name's ink, as the skins' */
    usb_pct_draw(screen, modern_usb_font, MODERN_USB_BATTERY_X - MODERN_USB_PCT_GAP,
                 MODERN_USB_NAME_Y, look->colour[UI_COLOUR_TEXT]);
    screen->set_foreground(look->colour[UI_COLOUR_TEXT]);
    screen->setfont(modern_usb_font);
    screen->putsxy(modern_usb_name_x, MODERN_USB_NAME_Y, modern_usb_name);
}

static void modern_usb_draw(struct screen *screen)
{
    const bool dark = global_settings.dark_theme;
    const struct ui_theme_look *const look = ui_theme_look(dark);
    ipod_usb_battery = ipod_battery_frame();
    modern_usb_chrome(screen, dark, look);

    /* the sign's three masks are of one canvas, each kept as its ink's box */
    const int ascent = font_get(IPOD_USB_WORDS_FONT)->ascent;
    const int ground = LCD_HEIGHT - (MODERN_USB_STATUS + 1);
    const int sign_y = MODERN_USB_STATUS + 1 - MODERN_USB_USB_Y
        + (ground - (MODERN_USB_USB_H + MODERN_USB_TEXT_GAP + ascent)) / 2;
    const int text_y = sign_y + MODERN_USB_USB_Y + MODERN_USB_USB_H + MODERN_USB_TEXT_GAP;
    modern_usb_sign(screen, (LCD_WIDTH - MODERN_USB_SIGN_W) / 2, sign_y);
    /* the battery's charge in the green of a switch that is on */
    screen->set_foreground(look->colour[UI_COLOUR_SWITCH_ON]);
    lcd_alpha_bitmap_part(modern_usb_battery_charge_alpha, 0,
                          ipod_usb_battery * MODERN_USB_BATTERY_CHARGE_H,
                          MODERN_USB_BATTERY_CHARGE_W, MODERN_USB_BATTERY_X,
                          MODERN_USB_BATTERY_Y, MODERN_USB_BATTERY_CHARGE_W,
                          MODERN_USB_BATTERY_CHARGE_H);

    screen->set_foreground(look->colour[UI_COLOUR_TEXT]);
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
#ifdef UI_220X176
#define DIETER_USB_PCT_GAP 2 /* Battery Percentage's level to the battery */
#else
#define DIETER_USB_PCT_GAP 3
#endif
#define DIETER_USB_BATTERY_X (LCD_WIDTH - DIETER_MARGIN - DIETER_USB_BATTERY_W)

static char dieter_usb_name[64];
static int dieter_usb_name_x;

/* the name in the status line's font, which the skins load, as Battery
   Percentage's level is */
static void dieter_usb_prepare(void)
{
    const int font = font_find(ui_font_file(UI_FONT_GROUP));
    const int right = usb_pct_left(font >= 0 ? font : FONT_UI, DIETER_USB_BATTERY_X,
                                   DIETER_USB_PCT_GAP) - DIETER_USB_GAP;
    const int room = right - DIETER_MARGIN;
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
    if (dieter_usb_name_x + width > right)
        dieter_usb_name_x = DIETER_MARGIN;
    ipod_usb_cache_letters(dieter_usb_name, font >= 0 ? font : FONT_UI);
    usb_pct_cache(font >= 0 ? font : FONT_UI);
}

/* the strip, the skins' STRIP as the screen has it, flat */
static unsigned dieter_usb_strip(bool dark)
{
    return dark ? LCD_RGBPACK(0x21, 0x20, 0x21) : LCD_RGBPACK(0xef, 0xeb, 0xe7);
}

/* the ground, the strip and its hairline with the name and Battery
   Percentage's level, in the name's ink as the skins' clock: the USB
   screen's and the car's */
static void dieter_usb_chrome(struct screen *screen, bool dark)
{
    screen->set_drawmode(DRMODE_SOLID);
    screen->set_foreground(ui_colour(UI_COLOUR_GROUND));
    screen->fillrect(0, 0, LCD_WIDTH, LCD_HEIGHT);
    /* the strip and its hairline, the skins' HAIR flat too */
    screen->set_foreground(dieter_usb_strip(dark));
    screen->fillrect(0, 0, LCD_WIDTH, DIETER_STATUS);
    screen->set_foreground(dark ? LCD_RGBPACK(0x08, 0x08, 0x08) : LCD_RGBPACK(0xc6, 0xc3, 0xbd));
    screen->hline(0, LCD_WIDTH - 1, DIETER_STATUS);

    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(ui_colour(UI_COLOUR_TEXT));
    const int font = font_find(ui_font_file(UI_FONT_GROUP));
    screen->setfont(font >= 0 ? font : FONT_UI);
    int name_h;
    screen->getstringsize(dieter_usb_name, NULL, &name_h);
    screen->putsxy(dieter_usb_name_x, (DIETER_STATUS - name_h) / 2, dieter_usb_name);
    usb_pct_draw(screen, font >= 0 ? font : FONT_UI, DIETER_USB_BATTERY_X - DIETER_USB_PCT_GAP,
                 (DIETER_STATUS - name_h) / 2, ui_colour(UI_COLOUR_TEXT));
}

static void dieter_usb_draw(struct screen *screen)
{
    const bool dark = global_settings.dark_theme;
    ipod_usb_battery = ipod_battery_frame();
    dieter_usb_chrome(screen, dark);
    lcd_alpha_bitmap_part(dieter_usb_battery_alpha, 0,
                          ipod_usb_battery * DIETER_GLYPH_H, DIETER_USB_BATTERY_W,
                          DIETER_USB_BATTERY_X, DIETER_STATUS / 2 - DIETER_GLYPH_MID,
                          DIETER_USB_BATTERY_W, DIETER_GLYPH_H);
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

/* Classic's, in the iPod classic's form (classic_power.c): the bar's
   font is its status bar's, which its skin loads, the UI's without it; the
   line under the bold one in the theme's values' font, which the lists
   load, the bold one's without it */
#define CLASSIC_USB_MARGIN 6 /* the name's from the bar's left, and before its battery */

static int classic_bar_font(void)
{
    const int font = font_find(FONT_DIR "/14-Inter-Bold.fnt");
    return font >= 0 ? font : FONT_UI;
}

static int classic_sub_font(void)
{
    const int font = font_find(ui_font_file(UI_FONT_VALUE));
    return font >= 0 ? font : IPOD_USB_WORDS_FONT;
}

/* Battery Percentage's, its skins' level's: the bar's on the Video, a
   smaller one on the photo; -1 with the setting off */
static int classic_pct_font(void)
{
    if (!global_settings.battery_percentage)
        return -1;
#ifdef UI_220X176
    const int font = font_find(FONT_DIR "/12-Inter-SemiBold.fnt");
    if (font >= 0)
        return font;
#endif
    return classic_bar_font();
}

/* the level now beside the bar's battery of the screen drawn next */
static void classic_usb_pct_now(void)
{
    classic_usb_pct(usb_pct_level(), classic_pct_font());
    usb_pct_drawn = usb_pct_level();
}

/* the battery's level for the bar's battery */
static int classic_usb_level(void)
{
    return MAX(0, battery_level());
}

/* Classic's name: whole letters of it and an ellipsis where it is wider than
   the room left of the battery, or of Battery Percentage's level, as Neo's
   and Modern's, fitted now for the cache; in the middle where that is clear
   of them */
static char classic_usb_name[64];
static int classic_usb_name_x, classic_usb_fill;

static void classic_usb_prepare(void)
{
    const int font = classic_bar_font();
    const int pct_font = classic_pct_font();
    const int right = (pct_font >= 0 ? classic_usb_pct_left(pct_font) : classic_usb_icon_left())
                      - CLASSIC_USB_MARGIN;
    int width;
    strmemccpy(classic_usb_name, ipod_usb_name, sizeof(classic_usb_name));
    font_getstringsize(classic_usb_name, &width, NULL, font);
    if (width > right - CLASSIC_USB_MARGIN)
    {
        skin_fit_with_ellipsis(classic_usb_name, strlen(classic_usb_name),
                               sizeof(classic_usb_name), font, right - CLASSIC_USB_MARGIN);
        font_getstringsize(classic_usb_name, &width, NULL, font);
    }
    classic_usb_name_x = LCD_WIDTH / 2 - width / 2;
    if (classic_usb_name_x + width > right)
        classic_usb_name_x = CLASSIC_USB_MARGIN;
    ipod_usb_cache_letters(classic_usb_name, font);
    if (pct_font >= 0)
        usb_pct_cache(pct_font);
}

#ifdef UI_CLASSIC_5G_POWER
/* Classic (5G)'s: the name in the title bar's font, the UI's as its skin
   has it, whole letters of it and an ellipsis where it is wider than the
   room the bar's icons leave it, or with Battery Percentage the room its
   skins' title has beside the level, fitted now for the cache; the words
   in the same font. The level in its skins' font */
static char classic5g_usb_name[64];

static int classic5g_pct_font(void)
{
    const int font = font_find(FONT_DIR "/19-RockWheel-Sans-Bold.fnt");
    return font >= 0 ? font : FONT_UI;
}

static void classic5g_usb_prepare(void)
{
    const int room = global_settings.battery_percentage ? CLASSIC5G_TITLE_ROOM_PCT
                                                        : CLASSIC5G_TITLE_ROOM;
    int width;
    strmemccpy(classic5g_usb_name, ipod_usb_name, sizeof(classic5g_usb_name));
    font_getstringsize(classic5g_usb_name, &width, NULL, FONT_UI);
    if (width > room)
        skin_fit_with_ellipsis(classic5g_usb_name, strlen(classic5g_usb_name),
                               sizeof(classic5g_usb_name), FONT_UI, room);
    ipod_usb_cache_letters(classic5g_usb_name, FONT_UI);
    usb_pct_cache(classic5g_pct_font());
}

/* the level now over the title bar drawn */
static void classic5g_usb_pct(void)
{
    usb_pct_drawn = usb_pct_level();
    classic5g_bar_pct(usb_pct_drawn, classic5g_pct_font());
}

/* the sign and "Do not disconnect."; once ejected the check mark and "OK to
   disconnect." */
static void classic5g_usb_draw_screen(void)
{
    ipod_usb_battery = ipod_battery_frame();
    classic5g_usb_draw(classic5g_usb_name, FONT_UI, ipod_usb_battery,
                       ipod_usb_ejected,
                       str(ipod_usb_ejected ? LANG_USB_OK_TO_DISCONNECT
                                            : LANG_USB_DO_NOT_DISCONNECT),
                       IPOD_USB_WORDS_FONT);
    classic5g_usb_pct();
}
#else
static inline void classic5g_usb_prepare(void) {}
static inline void classic5g_usb_draw_screen(void) {}
#endif

static void ipod_usb_prepare(void)
{
#ifdef HAVE_TAGCACHE
    ipod_usb_name = itunesdb_device_name();
#endif
    /* the bold words of the theme's screen: Classic's own */
    const bool classic = !theme_usb_look() && !classic5g_power();
    const int busy = classic ? LANG_USB_CONNECTED : LANG_USB_DO_NOT_DISCONNECT;
    const int done = classic ? LANG_USB_OK_TO_DISCONNECT_TITLE : LANG_USB_OK_TO_DISCONNECT;
    font_getstringsize(ipod_usb_name, NULL, NULL, FONT_UI);
    ipod_usb_cache_letters(str(busy), FONT_UI);
    ipod_usb_cache_letters(str(done), FONT_UI);
#ifdef UI_220X176
    int widest, width;
    font_getstringsize(str(busy), &widest, NULL, FONT_UI);
    font_getstringsize(str(done), &width, NULL, FONT_UI);
    ipod_usb_words_font = FONT_UI;
    if (MAX(widest, width) > IPOD_USB_WORDS_ROOM)
    {
        const int small = font_find(ui_font_file(UI_FONT_HINT));
        if (small >= 0)
        {
            ipod_usb_words_font = small;
            ipod_usb_cache_letters(str(busy), small);
            ipod_usb_cache_letters(str(done), small);
        }
    }
#endif
    if (global_settings.ui_theme == UI_THEME_NEO)
        neo_usb_prepare();
    else if (global_settings.ui_theme == UI_THEME_MODERN)
        modern_usb_prepare();
    else if (global_settings.ui_theme == UI_THEME_DIETER)
        dieter_usb_prepare();
    else if (classic5g_power())
        classic5g_usb_prepare();
    else
    {
        classic_usb_prepare();
        ipod_usb_cache_letters(str(LANG_USB_EJECT_FIRST), classic_sub_font());
    }
}

/* the disc with the connector, or Classic (7G)'s sync arrows, "Connected"
   and "Eject before disconnecting."; once ejected its arrow and "OK to
   Disconnect" */
static void classic_usb_draw_screen(void)
{
    classic_usb_fill = classic_usb_icon_look(classic_usb_level());
    classic_usb_pct_now();
    sync_shown = sync_arrows_now();
    classic_usb_draw(classic_usb_name, classic_bar_font(), classic_usb_name_x,
                     classic_usb_level(), ipod_usb_ejected, sync_shown,
                     str(ipod_usb_ejected ? LANG_USB_OK_TO_DISCONNECT_TITLE : LANG_USB_CONNECTED),
                     IPOD_USB_WORDS_FONT,
                     ipod_usb_ejected ? NULL : str(LANG_USB_EJECT_FIRST), classic_sub_font());
}

/* ---- the car's screen ---------------------------------------------------- */

/* The car's screen while iPhone Mode's table is made (root_menu.c's
   library_work_shown()), as each theme's USB screen is drawn: its status
   line and ground, the car in the sign's place, "Preparing Car Connection"
   and a bar under it. The battery shows its level or, on the charger, as
   the menus' bar has it, charging or charged, with Battery Percentage's
   level beside it; the screen is drawn whole again as that changes under
   it (sign_shown), the cable in or out, the charge done or the level
   another. Classic's is
   classic_power.c's; Classic (5G)'s, where it has a USB screen of its own
   (classic5g_power()), takes that screen's title bar and ground
   (classic5g_power.c), the rest classic_power.c's, and elsewhere is
   Classic's. The cars are themes/tools/make_car_signs.py's, Modern's in a
   file of its own, for another drawing of any size to take its place
   without a change here, placed with the words; Neo's is a large sign (glass.h),
   in its USB sign's place, as the words under it stay where its USB screen
   has them.
   Updating Library's screen (library_screen_show()) is the car's with the
   library's sign in the car's place, two arrows (owner, 2026-12-05: no
   note in them): Modern's themes/tools/make_library_signs.py's, Neo's its
   large sync (glass.h), Dieter's its USB sign, the Classics' the turning sync
   arrows; the step's
   words, and under the bar the count of a step that counts
   covers, in the theme's subline font as before and its values' colour:
   the count's room kept on every step, the block raised where that room
   would reach the screen's foot, so nothing moves as a count comes or
   goes. Drawn while music may play: nothing is allocated */
#include "car_signs.h"
#include "car_modern_sign.h"
#include "library_signs.h"

/* the words in FONT_UI, on the photo in its smaller one where FONT_UI is
   wider than the room; where neither fits, two lines of FONT_UI broken at
   the space that makes them the most even. The bar's gap from their cells */
#ifdef UI_220X176
#define CAR_WORDS_ROOM (LCD_WIDTH - 2 * 6)
#define CAR_BAR_GAP    9
#define CAR_CAPSULE_W  96
#define CAR_CAPSULE_H  3
#define NEO_CAR_BAR_H  4
#else
#define CAR_WORDS_ROOM (LCD_WIDTH - 2 * 8)
#define CAR_BAR_GAP    12
#define CAR_CAPSULE_W  140
#define CAR_CAPSULE_H  4
#define NEO_CAR_BAR_H  6
#endif
#define CAR_CAPSULE_X  ((LCD_WIDTH - CAR_CAPSULE_W) / 2)

/* the words as car_words_fit() laid them out, car_screen_show()'s own */
struct car_words
{
    char line[2][160];
    int lines, font;
};

static int car_percent, car_bar_y;
/* the screen this file drew last is Updating Library's, with the library's
   sign: not the car's, nor a USB screen, the charging screen or Not Enough
   Space, whose draws clear it, as only on that screen do the polls turn its
   arrows (library_screen_turn()); or it is Classic (7G)'s after an eject
   (usb_charge_after_session_open()), its disc with the connector's arrow */
static bool sign_library, sign_ejected;
/* the car's, Updating Library's or Not Enough Space's screen as last
   shown: its words, Not Enough Space's text (NULL for the others), step
   and battery (sign_battery_now()), for it to be drawn whole again as its
   battery shows otherwise, by car_screen_bar() and library_screen_turn()
   as the work comes round and by no_space_screen_battery() as Not Enough
   Space waits for a press; each only while it is the one shown last */
struct sign_shown
{
    const char *text, *body;
    int k, n, battery;
};
static struct sign_shown sign_shown;

/* what the battery of those screens shows now: its picture, the level's
   off the charger, on it its frame, and Battery Percentage's level */
static int sign_battery_now(void)
{
    const int shown = charger_inserted() ? 101 + ipod_battery_frame() : classic_usb_level();
    return shown * 128 + usb_pct_level() + 1;
}

/* Updating Library's count: its font, -1 on the car's screen, which has
   none; its line's top, the box its words took as last drawn, which is
   drawn over as it changes, their colour and the ground's */
static int count_font = -1;
static int count_y, count_x, count_w;
static unsigned count_ink, count_ground;

int library_count_lift(int foot, int font)
{
    if (font < 0)
        return 0;
    const int height = font_get(font)->height;
    return MAX(0, foot + LIBRARY_COUNT_GAP + height - (LCD_HEIGHT - LIBRARY_COUNT_FOOT));
}

static int car_width(const char *text, int font)
{
    int width;
    font_getstringsize(text, &width, NULL, font);
    return width;
}

/* the count under the bar, in place of the last: the ground over that
   one's words, then these, if any */
static void count_draw(struct screen *screen, const char *count)
{
    screen->set_drawmode(DRMODE_SOLID);
    if (count_w > 0)
    {
        screen->set_foreground(count_ground);
        screen->fillrect(count_x, count_y, count_w, font_get(count_font)->height);
    }
    count_w = 0;
    if (count_font < 0 || !count || !*count)
        return;
    const int width = car_width(count, count_font);
    count_x = MAX(0, (LCD_WIDTH - width) / 2);
    count_w = MIN(width, LCD_WIDTH - count_x);
    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(count_ink);
    screen->setfont(count_font);
    screen->putsxy((LCD_WIDTH - width) / 2, count_y, count);
    screen->set_drawmode(DRMODE_SOLID);
}

/* Updating Library's step of its update, "(k / n)": after its words, on
   their last line; true for before them, on their first */
#define LIBRARY_STEP_FIRST false

/* a line of len bytes of words, with step before or after them if it isn't
   NULL, a space between; step alone for len 0 */
static void car_line_make(char *line, size_t size, const char *words, size_t len,
                          const char *step, bool before)
{
    len = MIN(len, size - 1 - (step ? strlen(step) + 1 : 0));
    if (!step)
        snprintf(line, size, "%.*s", (int)len, words);
    else if (!len)
        strmemccpy(line, step, size);
    else if (before)
        snprintf(line, size, "%s %.*s", step, (int)len, words);
    else
        snprintf(line, size, "%.*s %s", (int)len, words, step);
}

/* the words on two lines, the first to byte end, the second from byte
   start, the step on its line: how uneven their widths are */
static int car_words_split(struct car_words *w, const char *words, size_t end,
                           size_t start, const char *step, int step_line, bool before)
{
    car_line_make(w->line[0], sizeof(w->line[0]), words, end,
                  step_line == 0 ? step : NULL, before);
    car_line_make(w->line[1], sizeof(w->line[1]), words + start, strlen(words + start),
                  step_line == 1 ? step : NULL, before);
    return abs(car_width(w->line[0], FONT_UI) - car_width(w->line[1], FONT_UI));
}

/* the step of n as wide as it can be in font, its k as many digits as n
   has, each the font's widest: in proportional digits ('1' narrower than
   '4'), no k is wider */
static void car_step_widest(char *step, size_t size, int n, bool rtl, int font)
{
    char digit[2] = "0", widest = '0';
    int most = -1;
    for (; *digit <= '9'; (*digit)++)
    {
        const int width = car_width(digit, font);
        if (width > most)
        {
            most = width;
            widest = *digit;
        }
    }
    char k[12];
    snprintf(k, sizeof(k), "%d", n);
    memset(k, widest, strlen(k));
    if (rtl)
        snprintf(step, size, "(%d / %s)", n, k);
    else
        snprintf(step, size, "(%s / %d)", k, n);
}

/* line i of w, made with fit as its step, with step in fit's place */
static void car_step_put(struct car_words *w, int i, const char *fit, const char *step,
                         bool before)
{
    char part[sizeof(w->line[0])];
    const size_t all = strlen(w->line[i]), cut = MIN(all, strlen(fit) + 1);
    if (before)
        strmemccpy(part, w->line[i] + cut, sizeof(part));
    else
        snprintf(part, sizeof(part), "%.*s", (int)(all - cut), w->line[i]);
    car_line_make(w->line[i], sizeof(w->line[i]), part, strlen(part), step, before);
}

/* the words laid out: "Preparing Car Connection", or Updating Library's
   step's, with the update's step k of n for n > 0. The step is never cut:
   a line too wide loses letters of its words alone */
static void car_words_fit(struct car_words *w, const char *words, int k, int n)
{
    /* In Arabic and Hebrew, whose lines have their runs laid out left to
       right (bidi_l2v()), on the other side of its line's words, where a
       reader from the right comes to it, its numbers the other way round:
       as a line laid out from the right would show "(k / n)" */
    char step_text[24], fit_text[24];
    const char *step = NULL, *fit = NULL;
    bool rtl = false, before = LIBRARY_STEP_FIRST;
    if (n > 0)
    {
        rtl = text_is_rtl(words);
        snprintf(step_text, sizeof(step_text), "(%d / %d)", rtl ? n : k, rtl ? k : n);
        step = step_text;
        fit = fit_text;
        before = before != rtl;
    }
    /* The font, lines, break and cut are chosen with fit, the step at its
       widest in the font tried, and k's own step put in at the end: the
       layout stays the same through the update's steps */
    const int step_line = LIBRARY_STEP_FIRST ? 0 : 1;
    const size_t len = strlen(words);
    w->font = FONT_UI;
    w->lines = 1;
    if (fit)
        car_step_widest(fit_text, sizeof(fit_text), n, rtl, FONT_UI);
    car_line_make(w->line[0], sizeof(w->line[0]), words, len, fit, before);
    if (car_width(w->line[0], FONT_UI) <= CAR_WORDS_ROOM)
        goto step_in;
#ifdef UI_220X176
    const int small = font_find(ui_font_file(UI_FONT_HINT));
    if (small >= 0)
    {
        if (fit)
            car_step_widest(fit_text, sizeof(fit_text), n, rtl, small);
        car_line_make(w->line[0], sizeof(w->line[0]), words, len, fit, before);
        if (car_width(w->line[0], small) <= CAR_WORDS_ROOM)
        {
            w->font = small;
            goto step_in;
        }
        if (fit)
            car_step_widest(fit_text, sizeof(fit_text), n, rtl, FONT_UI);
    }
#endif
    /* two lines, broken at the space that makes them the most even; with
       the step, also between it and the words, which may have no space */
    int best_gap = -1;
    size_t best_end = 0, best_start = 0;
    for (const char *p = strchr(words, ' '); p; p = strchr(p + 1, ' '))
    {
        const size_t at = p - words;
        if (at >= sizeof(w->line[0]))
            break;
        const int gap = car_words_split(w, words, at, at + 1, fit, step_line, before);
        if (best_gap < 0 || gap < best_gap)
        {
            best_gap = gap;
            best_end = at;
            best_start = at + 1;
        }
    }
    if (fit)
    {
        const size_t at = step_line ? len : 0;
        const int gap = car_words_split(w, words, at, at, fit, step_line, before);
        if (best_gap < 0 || gap < best_gap)
        {
            best_gap = gap;
            best_end = best_start = at;
        }
    }
    if (best_gap >= 0)
    {
        car_words_split(w, words, best_end, best_start, fit, step_line, before);
        w->lines = 2;
    }
    /* a line still too wide: whole letters of it and an ellipsis; of its
       words alone beside the step */
    for (int i = 0; i < w->lines; i++)
    {
        if (car_width(w->line[i], FONT_UI) <= CAR_WORDS_ROOM)
            continue;
        if (!fit || i != step_line)
        {
            skin_fit_with_ellipsis(w->line[i], strlen(w->line[i]), sizeof(w->line[i]),
                                   FONT_UI, CAR_WORDS_ROOM);
            continue;
        }
        char part[sizeof(w->line[0])];
        if (i == 0)
            car_line_make(part, sizeof(part), words, best_end, NULL, false);
        else
            car_line_make(part, sizeof(part), words + best_start, len - best_start, NULL,
                          false);
        if (*part)
            skin_fit_with_ellipsis(part, strlen(part), sizeof(part), FONT_UI,
                                   CAR_WORDS_ROOM - car_width(fit, FONT_UI)
                                   - car_width(" ", FONT_UI));
        car_line_make(w->line[i], sizeof(w->line[i]), part, strlen(part), fit, before);
    }
step_in:
    if (step)
        car_step_put(w, w->lines == 1 ? 0 : step_line, fit, step, before);
}

/* the words' lines from top, each in the middle */
static void car_words_draw(struct screen *screen, const struct car_words *w, int top,
                           unsigned colour)
{
    const int h = font_get(w->font)->height;
    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(colour);
    screen->setfont(w->font);
    for (int n = 0; n < w->lines; n++)
        screen->putsxy((LCD_WIDTH - car_width(w->line[n], w->font)) / 2, top + n * h,
                       w->line[n]);
}

/* the cells of the words' lines */
static int car_words_h(const struct car_words *w)
{
    return w->lines * font_get(w->font)->height;
}

/* A capsule h high whose end is at end: as a mask cols wide, its columns
   from px0, each pixel's coverage by 8 x 8 samples in 16ths of a pixel, the
   ends' circles of radius h / 2 and the rows between them whole */
static void capsule_mask(unsigned char *mask, int cols, int h, int px0, int end)
{
    const int r = 8 * h, right = 16 * end - r;
    memset(mask, 0xff, (cols * h + 1) / 2);
    for (int py = 0; py < h; py++)
    {
        for (int c = 0; c < cols; c++)
        {
            const int px = px0 + c;
            int n = 0;
            for (int sy = 0; sy < 8; sy++)
            {
                const int dy = 16 * py + 2 * sy + 1 - r;
                for (int sx = 0; sx < 8; sx++)
                {
                    const int X = 16 * px + 2 * sx + 1;
                    const int dx = X < r ? X - r : X > right ? X - right : 0;
                    n += dx * dx + dy * dy <= r * r;
                }
            }
            const int i = py * cols + c, a = (n * 15 + 32) / 64;
            mask[i >> 1] &= ~(a << ((i & 1) << 2));
        }
    }
}

/* The columns at each end of a capsule h high that its circle cuts,
   CAR_CAPSULE_ENDS(h): from twice that long on, every column between them
   is whole (no sample is off the rows' middle by more than the radius), and
   each end's are the same wherever the end is. So they're made once for a
   height and kept: an update of a bar is their two masks and a fill */
#define CAR_CAPSULE_ENDS_MAX CAR_CAPSULE_ENDS(CAR_CAPSULE_MAX_H)
#define CAR_CAPSULE_END_MASK ((CAR_CAPSULE_ENDS_MAX * CAR_CAPSULE_MAX_H + 1) / 2)
static struct
{
    int h; /* the height they were made for, 0 none */
    unsigned char left[CAR_CAPSULE_END_MASK], right[CAR_CAPSULE_END_MASK];
} car_capsule_ends;

void car_capsule(int x, int y, int w, int h, int end, unsigned colour)
{
    if (w > CAR_CAPSULE_MAX_W || h > CAR_CAPSULE_MAX_H || end <= 0)
        return;
    end = MIN(MAX(end, h), w);
    const int e = CAR_CAPSULE_ENDS(h);
    lcd_set_drawmode(DRMODE_FG);
    lcd_set_foreground(colour);
    if (end < 2 * e)
    {
        /* too short for whole columns between its ends: all of it here */
        unsigned char mask[(2 * CAR_CAPSULE_ENDS_MAX * CAR_CAPSULE_MAX_H + 1) / 2];
        capsule_mask(mask, end, h, 0, end);
        lcd_alpha_bitmap_part(mask, 0, 0, end, x, y, end, h);
    }
    else
    {
        if (car_capsule_ends.h != h)
        {
            capsule_mask(car_capsule_ends.left, e, h, 0, 2 * e);
            capsule_mask(car_capsule_ends.right, e, h, e, 2 * e);
            car_capsule_ends.h = h;
        }
        lcd_alpha_bitmap_part(car_capsule_ends.left, 0, 0, e, x, y, e, h);
        lcd_alpha_bitmap_part(car_capsule_ends.right, 0, 0, e, x + end - e, y, e, h);
        /* the whole columns between: the colour itself, as a mask's
           opaque pixel is drawn */
        lcd_set_drawmode(DRMODE_SOLID);
        if (end > 2 * e)
            lcd_fillrect(x + e, y, end - 2 * e, h);
    }
    lcd_set_drawmode(DRMODE_SOLID);
}

/* a glyph mask's ink at x, y, 0..15 */
static int mask_ink(const unsigned char *a, int w, int x, int y)
{
    const int i = y * w + x;
    return 15 - ((a[i >> 1] >> ((i & 1) << 2)) & 15);
}

/* A battery at the level, 0..100: the box of a glyph's frame of rows h at
   frame, less what is inked at other (or -1, none), is its fill's; that box
   painted in ground, if given, then filled from the left to the level */
static void car_battery_fill(const unsigned char *a, int w, int h, int frame, int other,
                             int x, int y, int level, int ground, unsigned ink)
{
    int x0 = w, y0 = h, x1 = -1, y1 = -1;
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++)
            if (mask_ink(a, w, i, frame + j) >= 8
                && (other < 0 || mask_ink(a, w, i, other + j) < 8))
            {
                x0 = MIN(x0, i); x1 = MAX(x1, i);
                y0 = MIN(y0, j); y1 = MAX(y1, j);
            }
    if (x1 < 0)
        return;
    lcd_set_drawmode(DRMODE_SOLID);
    if (ground >= 0)
    {
        lcd_set_foreground(ground);
        lcd_fillrect(x + x0, y + y0, x1 - x0 + 1, y1 - y0 + 1);
    }
    if (level > 0)
    {
        lcd_set_foreground(ink);
        lcd_fillrect(x + x0, y + y0, MAX(1, ((x1 - x0 + 1) * MIN(level, 100) + 50) / 100),
                     y1 - y0 + 1);
    }
}

/* Modern's: the car in the quiet grey, the words and the accent's capsule
   one block in the middle of the rows under the bar, as the USB screen's
   sign and words; the capsule's track as Now Playing's */
static void modern_car_bar(void)
{
    const bool dark = global_settings.dark_theme;
    const struct ui_theme_look *const look = ui_theme_look(dark);
    lcd_set_drawmode(DRMODE_SOLID);
    lcd_set_foreground(look->colour[UI_COLOUR_GROUND]);
    lcd_fillrect(CAR_CAPSULE_X, car_bar_y, CAR_CAPSULE_W, CAR_CAPSULE_H);
    car_capsule(CAR_CAPSULE_X, car_bar_y, CAR_CAPSULE_W, CAR_CAPSULE_H, CAR_CAPSULE_W,
                dark ? LCD_RGBPACK(0x3a, 0x39, 0x3a) : LCD_RGBPACK(0xde, 0xe3, 0xe6));
    car_capsule(CAR_CAPSULE_X, car_bar_y, CAR_CAPSULE_W, CAR_CAPSULE_H,
                (CAR_CAPSULE_W * car_percent + 50) / 100, look->colour[UI_COLOUR_ACCENT]);
}

/* the USB screen's chrome, its battery filled to the level, or on the
   charger the USB screen's, charging or charged, as the menus' bar has it:
   the car's screen's, Updating Library's and Not Enough Space's */
static void modern_car_chrome(struct screen *screen, bool dark,
                              const struct ui_theme_look *look)
{
    modern_usb_prepare();
    modern_usb_chrome(screen, dark, look);
    if (charger_inserted())
    {
        screen->set_drawmode(DRMODE_FG);
        screen->set_foreground(look->colour[UI_COLOUR_SWITCH_ON]);
        lcd_alpha_bitmap_part(modern_usb_battery_charge_alpha, 0,
                              ipod_battery_frame() * MODERN_USB_BATTERY_CHARGE_H,
                              MODERN_USB_BATTERY_CHARGE_W, MODERN_USB_BATTERY_X,
                              MODERN_USB_BATTERY_Y, MODERN_USB_BATTERY_CHARGE_W,
                              MODERN_USB_BATTERY_CHARGE_H);
        screen->set_drawmode(DRMODE_SOLID);
        return;
    }
    car_battery_fill(modern_usb_battery_charge_alpha, MODERN_USB_BATTERY_CHARGE_W,
                     MODERN_USB_BATTERY_CHARGE_H, 0, -1,
                     MODERN_USB_BATTERY_X, MODERN_USB_BATTERY_Y, classic_usb_level(), -1,
                     look->colour[UI_COLOUR_TEXT]);
}

static void modern_car_draw(struct screen *screen, const struct car_words *words)
{
    const bool dark = global_settings.dark_theme;
    const struct ui_theme_look *const look = ui_theme_look(dark);
    modern_car_chrome(screen, dark, look);
    /* the car's ink with a clear row over and under it, as its round-3b
       canvas placed it; the library's sign as it */
    const unsigned char *const sign = sign_library ? modern_lib_alpha : modern_car_alpha;
    const int sign_w = sign_library ? MODERN_LIB_W : MODERN_CAR_W;
    const int sign_h = sign_library ? MODERN_LIB_H : MODERN_CAR_H;
    const int top = MODERN_USB_STATUS + 1, car_h = sign_h + 2;
    const int block = car_h + MODERN_USB_TEXT_GAP + car_words_h(words) + CAR_BAR_GAP
                      + CAR_CAPSULE_H;
    int car_y = top + (LCD_HEIGHT - top - block) / 2;
    car_y -= library_count_lift(car_y + block, count_font);
    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(look->colour[UI_COLOUR_QUIET]);
    lcd_alpha_bitmap_part(sign, 0, 0, sign_w, (LCD_WIDTH - sign_w) / 2,
                          car_y + 1, sign_w, sign_h);
    const int words_y = car_y + car_h + MODERN_USB_TEXT_GAP;
    car_words_draw(screen, words, words_y, look->colour[UI_COLOUR_TEXT]);
    car_bar_y = words_y + car_words_h(words) + CAR_BAR_GAP;
    modern_car_bar();
    count_y = car_bar_y + CAR_CAPSULE_H + LIBRARY_COUNT_GAP;
    count_ink = look->colour[UI_COLOUR_VALUE];
    count_ground = look->colour[UI_COLOUR_GROUND];
}

/* Dieter's: the car in ink in the sign's place, the words in theirs, and
   under them a row of segments, as a Braun device's indicator: those done
   in ink, the one being worked on in the signal colour, the rest in the
   grey of Now Playing's scale's base */
#ifdef UI_220X176
#define DIETER_CAR_SEGMENTS 12
#define DIETER_CAR_SEGMENT_W 6
#define DIETER_CAR_SEGMENT_H 4
#else
#define DIETER_CAR_SEGMENTS 16
#define DIETER_CAR_SEGMENT_W 7
#define DIETER_CAR_SEGMENT_H 5
#endif
#define DIETER_CAR_SEGMENT_GAP 2
#define DIETER_CAR_BAR_W (DIETER_CAR_SEGMENTS * (DIETER_CAR_SEGMENT_W + DIETER_CAR_SEGMENT_GAP) \
                          - DIETER_CAR_SEGMENT_GAP)
#define DIETER_CAR_BAR_X (LCD_WIDTH / 2 - DIETER_CAR_BAR_W / 2)

static void dieter_car_bar(void)
{
    const bool dark = global_settings.dark_theme;
    const int done = car_percent * DIETER_CAR_SEGMENTS / 100;
    lcd_set_drawmode(DRMODE_SOLID);
    for (int i = 0; i < DIETER_CAR_SEGMENTS; i++)
    {
        /* the skins' PLAYED and the scale's T_BASE */
        lcd_set_foreground(i < done ? (dark ? LCD_RGBPACK(0xe0, 0xe0, 0xe0)
                                            : LCD_RGBPACK(0x21, 0x1c, 0x18))
                           : i == done && car_percent < 100 ? ui_colour(UI_COLOUR_SIGNAL)
                           : dark ? LCD_RGBPACK(0x3a, 0x3a, 0x3a) : LCD_RGBPACK(0xc6, 0xc2, 0xbc));
        lcd_fillrect(DIETER_CAR_BAR_X + i * (DIETER_CAR_SEGMENT_W + DIETER_CAR_SEGMENT_GAP),
                     car_bar_y, DIETER_CAR_SEGMENT_W, DIETER_CAR_SEGMENT_H);
    }
}

/* the USB screen's chrome, its battery filled to the level, or on the
   charger the USB screen's, charging or charged, as the menus' bar has it:
   the car's screen's, Updating Library's and Not Enough Space's */
static void dieter_car_chrome(struct screen *screen, bool dark)
{
    dieter_usb_prepare();
    dieter_usb_chrome(screen, dark);
    const int battery_y = DIETER_STATUS / 2 - DIETER_GLYPH_MID;
    const bool charger = charger_inserted();
    lcd_alpha_bitmap_part(dieter_usb_battery_alpha, 0,
                          charger ? ipod_battery_frame() * DIETER_GLYPH_H : 0,
                          DIETER_USB_BATTERY_W, DIETER_USB_BATTERY_X, battery_y,
                          DIETER_USB_BATTERY_W, DIETER_GLYPH_H);
    if (!charger)
        car_battery_fill(dieter_usb_battery_alpha, DIETER_USB_BATTERY_W, DIETER_GLYPH_H, 0,
                         DIETER_GLYPH_H, DIETER_USB_BATTERY_X, battery_y, classic_usb_level(),
                         dieter_usb_strip(dark), ui_colour(UI_COLOUR_TEXT));
}

static void dieter_car_draw(struct screen *screen, const struct car_words *words)
{
    const bool dark = global_settings.dark_theme;
    dieter_car_chrome(screen, dark);
    int words_y = LCD_HEIGHT * 72 / 100;
    if (words->lines > 1)
        words_y -= font_get(words->font)->height / 2;
    const int lift = library_count_lift(words_y + car_words_h(words) + CAR_BAR_GAP
                                        + DIETER_CAR_SEGMENT_H, count_font);
    words_y -= lift;
    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(ui_colour(UI_COLOUR_TEXT));
    const int canvas_y = LCD_HEIGHT * 44 / 100 - lift;
    if (sign_library) /* the arrows alone: its USB sign, in its place */
        lcd_alpha_bitmap_part(dieter_usb_alpha, 0, 0, DIETER_USB_W,
                              (LCD_WIDTH - DIETER_USB_W) / 2, canvas_y - DIETER_USB_H / 2,
                              DIETER_USB_W, DIETER_USB_H);
    else
        lcd_alpha_bitmap_part(dieter_car_alpha, 0, 0, DIETER_CAR_W,
                              (LCD_WIDTH - DIETER_CAR_CANVAS) / 2 + DIETER_CAR_X,
                              canvas_y - DIETER_CAR_CANVAS / 2 + DIETER_CAR_Y,
                              DIETER_CAR_W, DIETER_CAR_H);
    car_words_draw(screen, words, words_y, ui_colour(UI_COLOUR_TEXT));
    car_bar_y = words_y + car_words_h(words) + CAR_BAR_GAP;
    dieter_car_bar();
    count_y = car_bar_y + DIETER_CAR_SEGMENT_H + LIBRARY_COUNT_GAP;
    count_ink = ui_colour(UI_COLOUR_VALUE);
    count_ground = ui_colour(UI_COLOUR_GROUND);
}

/* Neo's, and Updating Library's: its USB screen's places for the sign and
   the words, the accent's capsule under them; on the photo the three one
   block in the middle of the rows under the hairline, as its sign and
   words are. The car and the library's sync are large signs (glass.h), in
   the middle of the sign's place, as on its USB screen */
static void neo_car_bar(void)
{
    const bool dark = global_settings.dark_theme;
    lcd_set_drawmode(DRMODE_SOLID);
    lcd_set_foreground(ui_colour(UI_COLOUR_GROUND));
    lcd_fillrect(CAR_CAPSULE_X, car_bar_y, CAR_CAPSULE_W, NEO_CAR_BAR_H);
    /* the track as its Now Playing's */
    car_capsule(CAR_CAPSULE_X, car_bar_y, CAR_CAPSULE_W, NEO_CAR_BAR_H, CAR_CAPSULE_W,
                dark ? LCD_RGBPACK(0x4a, 0x49, 0x4a) : LCD_RGBPACK(0xce, 0xce, 0xd6));
    car_capsule(CAR_CAPSULE_X, car_bar_y, CAR_CAPSULE_W, NEO_CAR_BAR_H,
                (CAR_CAPSULE_W * car_percent + 50) / 100, ui_colour(UI_COLOUR_ACCENT));
}

/* the USB screen's ground and status line with the name, its battery
   filled to the level, or on the charger the USB screen's, charging or
   charged, as the menus' bar has it: the car's screen's, Updating
   Library's and Not Enough Space's */
static void neo_car_chrome(struct screen *screen)
{
    neo_usb_prepare();
    screen->set_drawmode(DRMODE_SOLID);
    screen->set_foreground(ui_colour(UI_COLOUR_GROUND));
    screen->fillrect(0, 0, LCD_WIDTH, LCD_HEIGHT);
    screen->set_foreground(ui_colour(UI_COLOUR_SEARCH_RULE));
    screen->hline(0, LCD_WIDTH - 1, NEO_USB_STATUS);
    const int battery_y = NEO_USB_FOOT - NEO_USB_BATTERY_H;
    const bool charger = charger_inserted();
    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(neo_usb_grey());
    lcd_alpha_bitmap_part(neo_usb_battery_alpha, 0,
                          charger ? ipod_battery_frame() * NEO_USB_BATTERY_H : 0,
                          NEO_USB_BATTERY_W, NEO_USB_BATTERY_X, battery_y, NEO_USB_BATTERY_W,
                          NEO_USB_BATTERY_H);
    if (!charger)
        car_battery_fill(neo_usb_battery_alpha, NEO_USB_BATTERY_W, NEO_USB_BATTERY_H, 0,
                         NEO_USB_BATTERY_H, NEO_USB_BATTERY_X, battery_y, classic_usb_level(),
                         ui_colour(UI_COLOUR_GROUND), neo_usb_grey());
    neo_usb_pct(screen);
    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(ui_colour(UI_COLOUR_TEXT));
    screen->setfont(neo_usb_font);
    screen->putsxy(NEO_USB_MARGIN, NEO_USB_NAME_Y, neo_usb_name);
}

static void neo_car_draw(struct screen *screen, const struct car_words *words)
{
    neo_car_chrome(screen);
    int car_y = NEO_USB_SIGN_Y;
    int words_y = NEO_USB_TEXT_Y - font_get(words->font)->height / 2;
#ifdef UI_220X176
    const int extra = car_words_h(words) - font_get(words->font)->height + CAR_BAR_GAP
                      + NEO_CAR_BAR_H;
    car_y -= (extra + 1) / 2;
    words_y -= (extra + 1) / 2;
#endif
    const int lift = library_count_lift(words_y + car_words_h(words) + CAR_BAR_GAP
                                        + NEO_CAR_BAR_H, count_font);
    car_y -= lift;
    words_y -= lift;
    neo_sign_draw(sign_library ? GLASS_SYNC : GLASS_CAR, car_y);
    car_words_draw(screen, words, words_y, ui_colour(UI_COLOUR_TEXT));
    car_bar_y = words_y + car_words_h(words) + CAR_BAR_GAP;
    neo_car_bar();
    count_y = car_bar_y + NEO_CAR_BAR_H + LIBRARY_COUNT_GAP;
    count_ink = ui_colour(UI_COLOUR_VALUE);
    count_ground = ui_colour(UI_COLOUR_GROUND);
}

/* the car's screen or Updating Library's, by sign_library: the theme's
   whole screen with text's words and the update's step k of n (n 0 none),
   the bar at percent and the count */
static void sign_screen_show(const char *text, int percent, const char *count,
                             int k, int n)
{
    const int theme = global_settings.ui_theme;
    struct screen *screen = &screens[SCREEN_MAIN];
    /* before the draw, which reads them again: one changed meanwhile draws it
       again the next time round */
    sign_shown = (struct sign_shown){ text, NULL, k, n, sign_battery_now() };
    /* the whole screen's, not aligned right in Arabic or Hebrew: its places
       are the same in every language */
    lcd_set_viewport(NULL);
#if LCD_DEPTH > 1
    lcd_set_backdrop(NULL);
#endif
#ifdef HAVE_TAGCACHE
    ipod_usb_name = itunesdb_device_name();
#endif
    car_percent = MIN(MAX(percent, 0), 100);
    count_font = -1;
    if (sign_library)
    {
        count_font = font_find(ui_font_file(UI_FONT_SUBLINE));
        if (count_font < 0)
            count_font = FONT_UI;
    }
    count_w = 0;
    struct car_words words;
    car_words_fit(&words, text, k, n);
    const char *const line1 = words.lines > 1 ? words.line[1] : NULL;
    /* Classic's library sign: the sync arrows, at their step now */
    const int arrows = sign_library ? sync_arrows_turn() : -1;
    if (theme == UI_THEME_MODERN || theme == UI_THEME_DIETER || theme == UI_THEME_NEO)
    {
        if (theme == UI_THEME_MODERN)
            modern_car_draw(screen, &words);
        else if (theme == UI_THEME_DIETER)
            dieter_car_draw(screen, &words);
        else
            neo_car_draw(screen, &words);
        count_draw(screen, count);
    }
#ifdef UI_CLASSIC_5G_POWER
    else if (classic5g_power())
    {
        /* its USB screen's title bar with the name, and its ground */
        classic5g_usb_prepare();
        classic5g_car_frame(classic5g_usb_name, FONT_UI);
        classic5g_car_draw(classic_usb_level(), arrows, words.line[0], line1,
                           words.font, car_percent, count, count_font);
        classic5g_usb_pct();
        sync_shown = arrows;
    }
#endif
    else
    {
        classic_usb_prepare();
        classic_usb_pct_now();
        classic_car_draw(classic_usb_name, classic_bar_font(), classic_usb_name_x,
                         classic_usb_level(),
                         sign_ejected ? CLASSIC_SIGN_EJECTED
                         : sign_library ? CLASSIC_SIGN_LIBRARY : CLASSIC_SIGN_CAR,
                         arrows, words.line[0], line1, words.font, car_percent, count,
                         count_font);
        sync_shown = arrows;
    }
    screen->set_drawmode(DRMODE_SOLID);
    screen->setfont(FONT_UI);
    screen->update();
}

void car_screen_show(int percent)
{
    sign_library = false;
    sign_ejected = false;
    sign_screen_show(str(LANG_CAR_PREPARING), percent, NULL, 0, 0);
}

#ifdef HAVE_USB_ASK
/* Classic (7G)'s screen after an eject, the cable still in: up from
   usb_charge_after_session_open() to usb_charge_after_session(), the work
   after USB under it. Updating Library's screen, due meanwhile, shows as
   it while the cable stays in. Its bar goes on across the work's steps: a
   step after another, its words changed or its percent back down, starts
   where the bar is and takes a third of what is left as it goes to its
   end, the bar full as the work ends */
static bool eject_up;
static const char *eject_words;
static int eject_base, eject_step, eject_shown;

static int eject_percent(const char *words, int percent)
{
    percent = MIN(MAX(percent, 0), 100);
    if (words != eject_words || percent < eject_step)
        eject_base = eject_shown;
    eject_words = words;
    eject_step = percent;
    eject_shown = MAX(eject_shown, eject_base + (100 - eject_base) * percent / 300);
    return eject_shown;
}

/* its look with the bar at percent */
static void eject_sign_draw(int percent)
{
    sign_library = false;
    sign_ejected = true;
    sign_screen_show(str(LANG_USB_OK_TO_DISCONNECT_TITLE), percent, NULL, 0, 0);
}

static void eject_screen_draw(void)
{
    eject_sign_draw(eject_shown);
}
#endif

/* Updating Library's words, step and count as last given, for its screen
   drawn in the eject's place once the cable is out */
static const char *library_words;
static int library_k, library_n;
static char library_count[64]; /* root_menu.c's shown_count's */

/* the car's or Updating Library's screen whole again, its bar where it is,
   if its battery shows otherwise now: true if so */
static bool sign_screen_again(void)
{
    if (!sign_shown.text || sign_shown.body || sign_battery_now() == sign_shown.battery)
        return false;
    sign_screen_show(sign_shown.text, car_percent, sign_library ? library_count : NULL,
                     sign_shown.k, sign_shown.n);
    return true;
}

void library_screen_show(const char *words, const char *count, int percent,
                         int k, int n)
{
    library_words = words;
    library_k = k;
    library_n = n;
    strmemccpy(library_count, count ? count : "", sizeof(library_count));
#ifdef HAVE_USB_ASK
    if (eject_up && usb_inserted())
    {
        eject_percent(words, percent);
        eject_screen_draw();
        return;
    }
#endif
    sign_library = true;
    sign_ejected = false;
    sign_screen_show(words, percent, count, k, n);
}

void library_screen_bar(int percent)
{
#ifdef HAVE_USB_ASK
    if (sign_ejected)
    {
        if (usb_inserted())
            car_screen_bar(eject_percent(library_words, percent));
        else /* the cable out: Updating Library's own screen in its place */
            library_screen_show(library_words, library_count, percent, library_k,
                                library_n);
        return;
    }
#endif
    car_screen_bar(percent);
}

void library_screen_turn(void)
{
    const int theme = global_settings.ui_theme;
    if (!sign_library)
        return;
    /* the caller's viewport kept: a poll comes from the middle of its work */
    struct viewport *const last_vp = lcd_set_viewport(NULL);
    if (!sign_screen_again() && theme != UI_THEME_MODERN && theme != UI_THEME_DIETER
        && theme != UI_THEME_NEO)
    {
        const int arrows = sync_arrows_turn();
        if (arrows != sync_shown)
        {
            sync_shown = arrows;
            classic_usb_disc_redraw(arrows);
        }
    }
    lcd_set_viewport(last_vp);
}

void library_screen_count(const char *count)
{
    strmemccpy(library_count, count ? count : "", sizeof(library_count));
    if (!sign_library)
        return;
    lcd_set_viewport(NULL);
    const int theme = global_settings.ui_theme;
    if (theme == UI_THEME_MODERN || theme == UI_THEME_DIETER || theme == UI_THEME_NEO)
    {
        struct screen *screen = &screens[SCREEN_MAIN];
        const int x = count_x, w = count_w;
        count_draw(screen, count);
        /* the rows of both, the last and the new */
        const int x0 = w > 0 ? MIN(x, count_x) : count_x;
        const int x1 = w > 0 ? MAX(x + w, count_x + count_w) : count_x + count_w;
        if (x1 > x0)
            lcd_update_rect(x0, count_y, x1 - x0, font_get(count_font)->height);
        screen->setfont(FONT_UI);
    }
    else
        classic_car_count(count, count_font);
    lcd_set_drawmode(DRMODE_SOLID);
}

void car_screen_bar(int percent)
{
    percent = MIN(MAX(percent, 0), 100);
    const int was = car_percent;
    car_percent = percent;
    /* the whole screen with it, if its battery shows otherwise */
    if (sign_screen_again() || percent == was)
        return;
    lcd_set_viewport(NULL);
    const int theme = global_settings.ui_theme;
    if (theme == UI_THEME_MODERN || theme == UI_THEME_NEO)
    {
        const int h = theme == UI_THEME_NEO ? NEO_CAR_BAR_H : CAR_CAPSULE_H;
        if (theme == UI_THEME_NEO)
            neo_car_bar();
        else
            modern_car_bar();
        lcd_update_rect(CAR_CAPSULE_X, car_bar_y, CAR_CAPSULE_W, h);
    }
    else if (theme == UI_THEME_DIETER)
    {
        dieter_car_bar();
        lcd_update_rect(DIETER_CAR_BAR_X, car_bar_y, DIETER_CAR_BAR_W, DIETER_CAR_SEGMENT_H);
    }
#ifdef UI_CLASSIC_5G_POWER
    else if (classic5g_power())
        classic5g_car_bar(percent);
#endif
    else
        classic_car_bar(percent);
    lcd_set_drawmode(DRMODE_SOLID);
}

/* ---- Not Enough Space ---------------------------------------------------- */

/* Not Enough Space (root_menu.c's library_no_space_show()), built as the
   car's screen: the theme's status line and ground, a drive with its
   light in the sign's place (themes/tools/make_library_signs.py), the title
   in the words' place and the text under it in the subline font, Classic's
   in its USB screen's line under the bold one. The text's lines, at most
   NO_SPACE_LINES, are as even as their number lets them be; the block is
   raised where they would reach the screen's foot. Drawn while a press is
   waited for, and again as its battery shows otherwise, as the car's
   screen (no_space_screen_battery()) */
#define NO_SPACE_LINES 4
#ifdef UI_220X176
#define NO_SPACE_ROOM (LCD_WIDTH - 2 * 10)
#else
#define NO_SPACE_ROOM (LCD_WIDTH - 2 * 20)
#endif

struct no_space_text
{
    char line[NO_SPACE_LINES][128];
    const char *lines[NO_SPACE_LINES];
    int count, font;
};

/* text broken into lines width wide in font, each one's bytes in len: the
   number of lines, NO_SPACE_LINES + 1 if more would be needed */
static int no_space_break(const unsigned char *text, int width, int font, int *len)
{
    int n = 0;
    while (*text && n < NO_SPACE_LINES)
    {
        len[n] = text_line_bytes(text, width, font);
        text += len[n++];
        while (*text == ' ')
            text++;
    }
    return *text ? NO_SPACE_LINES + 1 : n;
}

/* text's lines in the narrowest width that needs no more of them than
   NO_SPACE_ROOM does; past NO_SPACE_LINES the rest is left out */
static void no_space_text_fit(struct no_space_text *t, const char *text, int font)
{
    const unsigned char *p = (const unsigned char *)text;
    int len[NO_SPACE_LINES];
    const int lines = no_space_break(p, NO_SPACE_ROOM, font, len);
    int lo = 1, hi = NO_SPACE_ROOM;
    if (lines > NO_SPACE_LINES)
        lo = hi;
    while (lo < hi)
    {
        const int mid = (lo + hi) / 2;
        if (no_space_break(p, mid, font, len) <= lines)
            hi = mid;
        else
            lo = mid + 1;
    }
    t->font = font;
    t->count = MIN(no_space_break(p, lo, font, len), NO_SPACE_LINES);
    for (int i = 0; i < t->count; i++)
    {
        strmemccpy(t->line[i], (const char *)p, MIN(len[i] + 1, (int)sizeof(t->line[i])));
        t->lines[i] = t->line[i];
        p += len[i];
        while (*p == ' ')
            p++;
    }
}

static int no_space_text_h(const struct no_space_text *t)
{
    return t->count * font_get(t->font)->height;
}

/* the text's lines from top, each in the middle */
static void no_space_text_draw(struct screen *screen, const struct no_space_text *t,
                               int top, unsigned colour)
{
    const int h = font_get(t->font)->height;
    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(colour);
    screen->setfont(t->font);
    for (int i = 0; i < t->count; i++)
        screen->putsxy((LCD_WIDTH - car_width(t->lines[i], t->font)) / 2, top + i * h,
                       t->lines[i]);
}

/* Modern's sign, its box's top left at x, y: the drive in the quiet grey,
   its light in the accent */
static void modern_full_sign(int x, int y)
{
    const struct ui_theme_look *const look = ui_theme_look(global_settings.dark_theme);
    lcd_set_drawmode(DRMODE_FG);
    lcd_set_foreground(look->colour[UI_COLOUR_QUIET]);
    lcd_alpha_bitmap_part(modern_full_drive_alpha, 0, 0, MODERN_FULL_DRIVE_W,
                          x + MODERN_FULL_DRIVE_X, y + MODERN_FULL_DRIVE_Y,
                          MODERN_FULL_DRIVE_W, MODERN_FULL_DRIVE_H);
    lcd_set_foreground(look->colour[UI_COLOUR_ACCENT]);
    lcd_alpha_bitmap_part(modern_full_light_alpha, 0, 0, MODERN_FULL_LIGHT_W,
                          x + MODERN_FULL_LIGHT_X, y + MODERN_FULL_LIGHT_Y,
                          MODERN_FULL_LIGHT_W, MODERN_FULL_LIGHT_H);
}

/* Modern's: the sign, the title and the text one block in the middle of
   the rows under the bar, as the car's */
static void modern_full_draw(struct screen *screen, const struct car_words *words,
                             const struct no_space_text *t)
{
    const bool dark = global_settings.dark_theme;
    const struct ui_theme_look *const look = ui_theme_look(dark);
    modern_car_chrome(screen, dark, look);
    const int top = MODERN_USB_STATUS + 1, sign_h = MODERN_FULL_H + 2;
    const int block = sign_h + MODERN_USB_TEXT_GAP + car_words_h(words) + LIBRARY_COUNT_GAP
                      + no_space_text_h(t);
    const int sign_y = top + MAX(0, (LCD_HEIGHT - top - block) / 2);
    modern_full_sign((LCD_WIDTH - MODERN_FULL_W) / 2, sign_y + 1);
    const int words_y = sign_y + sign_h + MODERN_USB_TEXT_GAP;
    car_words_draw(screen, words, words_y, look->colour[UI_COLOUR_TEXT]);
    no_space_text_draw(screen, t, words_y + car_words_h(words) + LIBRARY_COUNT_GAP,
                       look->colour[UI_COLOUR_VALUE]);
}

/* Neo's: the large drive in the middle of its USB sign's place, the
   title's first line in the words', the text under it; on the photo the
   three one block, as the car's */
static void neo_full_draw(struct screen *screen, const struct car_words *words,
                          const struct no_space_text *t)
{
    neo_car_chrome(screen);
    int sign_y = NEO_USB_SIGN_Y;
    int words_y = NEO_USB_TEXT_Y - font_get(words->font)->height / 2;
#ifdef UI_220X176
    const int extra = car_words_h(words) - font_get(words->font)->height + LIBRARY_COUNT_GAP
                      + no_space_text_h(t);
    sign_y -= (extra + 1) / 2;
    words_y -= (extra + 1) / 2;
#endif
    const int text_y = words_y + car_words_h(words) + LIBRARY_COUNT_GAP;
    const int lift = MAX(0, text_y + no_space_text_h(t) - (LCD_HEIGHT - LIBRARY_COUNT_FOOT));
    neo_sign_draw(GLASS_DRIVE, sign_y - lift);
    car_words_draw(screen, words, words_y - lift, ui_colour(UI_COLOUR_TEXT));
    no_space_text_draw(screen, t, text_y - lift, ui_colour(UI_COLOUR_VALUE));
}

/* Dieter's: the drive in ink, its light in the signal colour, in the middle
   of the USB sign's place; the title in the words' place, the text under
   it */
static void dieter_full_draw(struct screen *screen, const struct car_words *words,
                             const struct no_space_text *t)
{
    dieter_car_chrome(screen, global_settings.dark_theme);
    int words_y = LCD_HEIGHT * 72 / 100;
    if (words->lines > 1)
        words_y -= font_get(words->font)->height / 2;
    const int text_y = words_y + car_words_h(words) + LIBRARY_COUNT_GAP;
    const int lift = MAX(0, text_y + no_space_text_h(t) - (LCD_HEIGHT - LIBRARY_COUNT_FOOT));
    const int x = (LCD_WIDTH - DIETER_FULL_W) / 2;
    const int y = LCD_HEIGHT * 44 / 100 - lift - DIETER_FULL_H / 2;
    lcd_set_drawmode(DRMODE_FG);
    lcd_set_foreground(ui_colour(UI_COLOUR_TEXT));
    lcd_alpha_bitmap_part(dieter_full_drive_alpha, 0, 0, DIETER_FULL_DRIVE_W,
                          x + DIETER_FULL_DRIVE_X, y + DIETER_FULL_DRIVE_Y,
                          DIETER_FULL_DRIVE_W, DIETER_FULL_DRIVE_H);
    lcd_set_foreground(ui_colour(UI_COLOUR_SIGNAL));
    lcd_alpha_bitmap_part(dieter_full_light_alpha, 0, 0, DIETER_FULL_LIGHT_W,
                          x + DIETER_FULL_LIGHT_X, y + DIETER_FULL_LIGHT_Y,
                          DIETER_FULL_LIGHT_W, DIETER_FULL_LIGHT_H);
    car_words_draw(screen, words, words_y - lift, ui_colour(UI_COLOUR_TEXT));
    no_space_text_draw(screen, t, text_y - lift, ui_colour(UI_COLOUR_VALUE));
}

void no_space_screen_show(const char *title, const char *text)
{
    const int theme = global_settings.ui_theme;
    struct screen *screen = &screens[SCREEN_MAIN];
    sign_library = false;
    sign_shown = (struct sign_shown){ title, text, 0, 0, sign_battery_now() };
    /* the whole screen's, as the car's */
    lcd_set_viewport(NULL);
#if LCD_DEPTH > 1
    lcd_set_backdrop(NULL);
#endif
#ifdef HAVE_TAGCACHE
    ipod_usb_name = itunesdb_device_name();
#endif
    const bool line_theme = theme == UI_THEME_MODERN || theme == UI_THEME_DIETER
                            || theme == UI_THEME_NEO;
    int font = line_theme || classic5g_power() ? font_find(ui_font_file(UI_FONT_SUBLINE))
                                               : classic_sub_font();
    if (font < 0)
        font = FONT_UI;
    struct car_words words;
    car_words_fit(&words, title, 0, 0);
    const char *const line1 = words.lines > 1 ? words.line[1] : NULL;
    struct no_space_text t;
    no_space_text_fit(&t, text, font);
    if (theme == UI_THEME_MODERN)
        modern_full_draw(screen, &words, &t);
    else if (theme == UI_THEME_DIETER)
        dieter_full_draw(screen, &words, &t);
    else if (theme == UI_THEME_NEO)
        neo_full_draw(screen, &words, &t);
#ifdef UI_CLASSIC_5G_POWER
    else if (classic5g_power())
    {
        classic5g_usb_prepare();
        classic5g_car_frame(classic5g_usb_name, FONT_UI);
        classic5g_full_draw(classic_usb_level(), words.line[0], line1, words.font,
                            t.lines, t.count, t.font);
        classic5g_usb_pct();
    }
#endif
    else
    {
        classic_usb_prepare();
        classic_usb_pct_now();
        classic_full_draw(classic_usb_name, classic_bar_font(), classic_usb_name_x,
                          classic_usb_level(), words.line[0], line1, words.font,
                          t.lines, t.count, t.font);
    }
    screen->set_drawmode(DRMODE_SOLID);
    screen->setfont(FONT_UI);
    screen->update();
}

void no_space_screen_battery(void)
{
    if (sign_shown.body && sign_battery_now() != sign_shown.battery)
        no_space_screen_show(sign_shown.text, sign_shown.body);
}

static void ipod_usb_draw(struct screen *screen, struct viewport *parent)
{
    struct viewport *last_vp = screen->set_viewport(parent);
    sign_library = false; /* no arrows of Updating Library's turned over it */
    sign_shown.text = sign_shown.body = NULL;

    ipod_usb_parent = parent;
    ipod_usb_ejected = ipod_usb_ejected_now();
    screen->backlight_on();
    screen->set_drawmode(DRMODE_SOLID);
    if (theme_usb_look())
        theme_usb_draw(screen);
    else
    {
        if (classic5g_power())
            classic5g_usb_draw_screen();
        else
            classic_usb_draw_screen();
        screen->setfont(FONT_UI);
    }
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

    struct viewport *last_vp = screen->set_viewport(ipod_usb_parent);
    if (!theme_usb_look() && !classic5g_power())
    {
        /* the bar's battery alone, as its level shows another column or
           the charger another frame, or Battery Percentage another level */
        if (classic_usb_icon_look(classic_usb_level()) != classic_usb_fill
            || usb_pct_level() != usb_pct_drawn)
        {
            classic_usb_fill = classic_usb_icon_look(classic_usb_level());
            classic_usb_pct_now();
            classic_usb_icon_redraw(classic_usb_level());
        }
        /* and the disc's middle, as the arrows turn, come or go */
        const int arrows = sync_arrows_now();
        if (arrows != sync_shown)
        {
            sync_shown = arrows;
            classic_usb_disc_redraw(arrows);
        }
    }
    else if (ipod_battery_frame() != ipod_usb_battery || usb_pct_level() != usb_pct_drawn)
    {
        /* all of it, a few fills, without the backlight coming on, as the
           battery charges to another of its frames or stops or Battery
           Percentage shows another level */
        if (classic5g_power())
        {
            classic5g_usb_draw_screen();
            screen->setfont(FONT_UI);
        }
        else
            theme_usb_draw(screen);
        screen->update();
    }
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

#ifdef SIMULATOR /* the sim allows toggling USB fast enough to overflow viewportmanagers stack */
static bool in_usb_screen = false;
#endif
#ifdef HAVE_USB_ASK
static bool usb_screen_kept; /* left up by gui_usb_screen_run() */
static void usb_screen_draw_next(void);
#endif

static void usb_screen_give_back(bool early_usb);

void gui_usb_screen_run(bool early_usb, intptr_t seqnum)
{
#ifdef SIMULATOR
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
    ipod_usb_unplug_wait = false;
#endif
    /* not at the boot's, which no restart follows */
    if (!early_usb)
        restart_mark_begin();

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
    restart_mark_ui(RESTART_UI_SCREEN_LEFT);
#ifdef HAVE_USB_ASK
    ipod_usb_session = false;
    ipod_usb_unplug_wait = false;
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

#ifdef HAVE_USB_ASK
    /* Another firmware on the disk, which misc.c starts next: this screen
       stays as it is until that firmware draws its boot logo. Given back
       here, the theme came back and ROLO's clear showed its backdrop, an
       empty menu, while the file loaded, and the fonts, settings and
       playlist were loaded again for a firmware about to go.
       gui_usb_screen_close() gives all of it back if the file can't be
       started */
    if (!early_usb && ipod_usb_new_firmware())
    {
        usb_screen_kept = true;
        return;
    }
#endif
    usb_screen_give_back(early_usb);
}

/* The screen below given back as the session ends: the fonts, settings and
   playlist (not after the boot's early USB), the theme and the activity */
static void usb_screen_give_back(bool early_usb)
{
    if(!early_usb)
    {
        font_enable_all();
#ifdef HAVE_USB_ASK
        /* ejected, the cable still in: the screen that follows drawn now,
           before settings_apply() lights the display, the letters it lacks
           read from the fonts' files open again. A Video's panel asleep
           woke onto USB's screen as it was before the eject ("Do not
           disconnect.", Classic's "Connected"), its ejected look coming
           only 3 s after the hand-back (ipod_usb_ejected_now()). The same
           condition as usb_charge_after_session_open()'s, which opens that
           screen after the steps after USB in misc.c */
        if (ipod_usb_handed_back && usb_inserted())
            usb_screen_draw_next();
#endif
        /* Not pretty, reload all settings so fonts are loaded again correctly */
        settings_apply(true);
        /* Reload playlist, with no "Loading..." over what shows until the
           next screen is drawn: USB's screen, or after an eject the one
           drawn ahead */
        playlist_resume_unshown();
    }

#ifdef HAVE_USB_ASK
    /* After a session the theme and the status line are given back
       undrawn: drawn just before the screen next (misc.c, with
       gui_usb_screen_theme_draw()), or by the end of the eject's or
       charging screen if that comes first. Drawn here, they lay in the
       framebuffer without the screen's list through the steps after USB
       before the screen next, the dircache's rebuild among them
       (misc.c's system_restore()). The light comes on meanwhile, by
       settings_apply()'s backlight_set_timeout() above or by an unplug,
       and a Video's panel asleep woke onto them, the whole framebuffer
       sent: the right pane, or an empty menu, before Classic (7G)'s "OK to
       Disconnect" or the charging screen */
    const bool later = !early_usb;
#else
    const bool later = false;
#endif
    FOR_NB_SCREENS(i)
    {
        /* Lit here at boot only. After a session settings_apply() above
           lights it, or the unplug does, onto what the framebuffer has
           then: USB's screen, or after an eject the cable still in, the
           screen that follows (usb_screen_draw_next()). That screen, or
           the one the session returned to, comes over it as drawn */
        if (early_usb)
            screens[i].backlight_on();
        if (later)
            viewportmanager_theme_undo_unshown(i);
        else
            viewportmanager_theme_undo(i, false);
    }

    /* The status line drawn again as the activity below comes back only
       with the theme given back on and drawn. Given back off (a session
       answered under a screen that hides it: Updating Library's import,
       Now Playing without a status bar), it went into the frame over this
       screen, where a press that woke a Video's panel asleep could show it
       until the next screen was drawn. The theme enabled again draws it
       whole (viewport.c toggle_theme()). Given back undrawn, after a
       session, it is drawn with the theme: by gui_usb_screen_theme_draw()
       (misc.c), or by charge_screen_close() */
    bool theme_on = false;
    FOR_NB_SCREENS(i)
        theme_on = theme_on || viewportmanager_theme_enabled(i);
    if (theme_on && !later)
        pop_current_activity();
    else
        pop_current_activity_without_refresh();
#ifdef SIMULATOR
    in_usb_screen = false;
#endif
}

#ifdef HAVE_USB_ASK
bool gui_usb_screen_up(void)
{
    return usb_screen_kept;
}

void gui_usb_screen_close(void)
{
    if (!usb_screen_kept)
        return;
    usb_screen_kept = false;
    usb_screen_give_back(false);
}

void gui_usb_screen_theme_draw(void)
{
    if (!viewportmanager_theme_unshown())
        return;
    viewportmanager_theme_draw_unshown();
    /* and the status line, as pop_current_activity() draws it: on a panel
       asleep the toggle's draw (sb_skin_update()) draws nothing */
    FOR_NB_SCREENS(i)
        skin_update(CUSTOM_STATUSBAR, i, SKIN_REFRESH_ALL);
    sb_skin_force_next_update();
}
#endif

#ifdef HAVE_USB_ASK
/* The charging screen: the state in the middle of the bar and no icons, a
   big battery in the middle, a bolt while charging or a plug once charged,
   and no words but Charge Only's line. Shown after an eject the cable still
   in, in Charge Only, and after Ask Every Time's question answered Charge
   Only, or not at all. Classic's in the iPod classic's form
   (classic_power.c); Classic (5G)'s a stock 5G's own, glossy
   (classic5g_power.c); the other themes' as a stock 5G's (mockup sheet 3
   v2, "3S"), flat in their own colours, in their USB screen's frame.
   Charging, the charge fills the battery to the level, in the steps below;
   charged, whole. Any button, or the cable out, goes to the main menu. */
#define CHARGE_TERMINAL_Y ((CHARGE_BODY_H - CHARGE_TERMINAL_H + 3) / 2)
/* The steps: from the level, 10 % more each CHARGE_STEP up to full, full
   held a step, then from the level read again: the battery's rectangle
   alone, drawn while the panel is awake and the backlight not timed out */
#define CHARGE_STEP (HZ / 2)
/* a change of charging_state() shown once held this long: the charger's
   pin may toggle as a charge ends */
#define CHARGE_STATE_HOLD (10 * HZ)

static unsigned int charge_shown;  /* usb_charge_host()'s number shown last */
static bool charge_up;             /* the question or its screen up */
static int charge_words;           /* the line under the battery, -1 none */
static bool charge_charging;       /* as drawn: a bolt, or a plug */
static bool charge_low;            /* Classic's, Classic (5G)'s: below the
                                      disk's safe level */
static int charge_base, charge_step; /* the level the steps start from, and
                                        the step shown */
static long charge_next;           /* the next step's tick */
static bool charge_changing;       /* charging_state() not as drawn... */
static long charge_changed_tick;   /* ...since */
/* the battery as drawn, which its steps draw again: the flat one's body's
   top left and colours, Neo's signs' box's top left, paint and ground */
static int charge_x, charge_y;
static unsigned charge_ground, charge_paint, charge_empty, charge_terminal;

static void charge_draw(struct viewport *parent);
static void charge_screen_release(void);

/* A row of the body's columns from..to: its ends from their mask, the
   middle at the row's one alpha */
static void charge_capped_row(const unsigned char *caps, const unsigned char *mid,
                              int row, int x0, int y0, int from, int to)
{
    static unsigned char middle[(CHARGE_BODY_W - 2 * CHARGE_CAP_W + 1) / 2];
    const int right = CHARGE_BODY_W - CHARGE_CAP_W;
    int a = MAX(from, 0), b = MIN(to, CHARGE_CAP_W);
    if (a < b)
        lcd_alpha_bitmap_part(caps, a, row, 2 * CHARGE_CAP_W, x0 + a, y0 + row, b - a, 1);
    a = MAX(from, right);
    b = MIN(to, CHARGE_BODY_W);
    if (a < b)
        lcd_alpha_bitmap_part(caps, CHARGE_CAP_W + a - right, row, 2 * CHARGE_CAP_W,
                              x0 + a, y0 + row, b - a, 1);
    a = MAX(from, CHARGE_CAP_W);
    b = MIN(to, right);
    if (mid[row] == 15 || a >= b)
        return;
    memset(middle, mid[row] | mid[row] << 4, sizeof(middle));
    lcd_alpha_bitmap_part(middle, 0, 0, right - CHARGE_CAP_W, x0 + a, y0 + row, b - a, 1);
}

/* the flat battery's columns from..to of the bolt, its top left at x, y */
static void charge_bolt_part(int x, int y, int from, int to)
{
    from = MAX(from, 0);
    to = MIN(to, CHARGE_BOLT_W);
    if (from < to)
        lcd_alpha_bitmap_part(charge_bolt_alpha, from, 0, CHARGE_BOLT_W, x + from, y,
                              to - from, CHARGE_BOLT_H);
}

/* The flat battery at charge_x, charge_y, on its rectangle's ground:
   charging, the charge to the level, the bolt black over it and in its
   colour past it; charged, whole with the plug */
static void charge_flat_battery(int level)
{
    const int x0 = charge_x, y0 = charge_y;
    const int end = charge_charging ? (MIN(level, 100) * CHARGE_BODY_W + 50) / 100
                                    : CHARGE_BODY_W;
    lcd_set_drawmode(DRMODE_SOLID);
    lcd_set_foreground(charge_ground);
    lcd_fillrect(x0, y0, CHARGE_BODY_W - 2 + CHARGE_TERMINAL_W, CHARGE_BODY_H);
    lcd_set_drawmode(DRMODE_FG);
    lcd_set_foreground(charge_terminal);
    lcd_alpha_bitmap_part(charge_terminal_alpha, 0, 0, CHARGE_TERMINAL_W,
                          x0 + CHARGE_BODY_W - 2, y0 + CHARGE_TERMINAL_Y,
                          CHARGE_TERMINAL_W, CHARGE_TERMINAL_H);
    for (int row = 0; row < CHARGE_BODY_H; row++)
    {
        lcd_set_foreground(charge_paint);
        charge_capped_row(charge_body_caps_alpha, charge_body_mid, row, x0, y0, 0, end);
        lcd_set_foreground(charge_empty);
        charge_capped_row(charge_body_caps_alpha, charge_body_mid, row, x0, y0, end,
                          CHARGE_BODY_W);
    }
    if (charge_charging)
    {
        const int bx = (CHARGE_BODY_W - CHARGE_BOLT_W) / 2;
        const int by = y0 + (CHARGE_BODY_H - CHARGE_BOLT_H) / 2;
        lcd_set_foreground(LCD_BLACK);
        charge_bolt_part(x0 + bx, by, 0, end - bx);
        lcd_set_foreground(charge_paint);
        charge_bolt_part(x0 + bx, by, end - bx, CHARGE_BOLT_W);
    }
    else
    {
        lcd_set_foreground(LCD_BLACK);
        lcd_alpha_bitmap_part(charge_plug_alpha, 0, 0, CHARGE_PLUG_W,
                              x0 + (CHARGE_BODY_W - CHARGE_PLUG_W) / 2,
                              y0 + (CHARGE_BODY_H - CHARGE_PLUG_H) / 2,
                              CHARGE_PLUG_W, CHARGE_PLUG_H);
    }
    lcd_set_drawmode(DRMODE_SOLID);
}

/* the flat battery with its middle at cx, cy, as the theme's sign has it */
static void charge_battery_at(int cx, int cy, int level, unsigned ground, unsigned charge,
                              unsigned empty, unsigned terminal)
{
    charge_x = cx - CHARGE_BODY_W / 2;
    charge_y = cy - CHARGE_BODY_H / 2;
    charge_ground = ground;
    charge_paint = charge;
    charge_empty = empty;
    charge_terminal = terminal;
    charge_flat_battery(level);
}

/* Neo's battery charging at charge_x, charge_y, its box's ground first:
   Charging's sign, empty with its bolt; the charge to the level, its left
   half from the whole charge's left end and the rest from its right end;
   the bolt's hole in it in the track's paint */
static void charge_neo_battery(int level)
{
    struct glass_box box, charge;
    glass_box_of(GLASS_CHARGING, &box);
    glass_box_of(GLASS_CHARGING_CHARGE, &charge);
    const int fill = (MIN(level, 100) * charge.ink_w + 50) / 100;
    const int left = charge.ink_x + fill / 2;
    lcd_set_drawmode(DRMODE_SOLID);
    lcd_set_foreground(charge_ground);
    lcd_fillrect(charge_x, charge_y, box.w, box.h);
    glass_draw_columns(GLASS_CHARGING, 0, box.w, charge_x, charge_y, charge_paint);
    if (fill <= 0)
        return;
    glass_draw_columns(GLASS_CHARGING_CHARGE, 0, left, charge_x, charge_y, charge_paint);
    glass_draw_columns(GLASS_CHARGING_CHARGE, charge.ink_x + charge.ink_w - (fill - fill / 2),
                       box.w, charge_x + left, charge_y, charge_paint);
    glass_draw_columns(GLASS_CHARGING_HOLE, 0, charge.ink_x + fill, charge_x, charge_y,
                       glass_track(charge_ground, charge_paint));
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

/* the battery's level, 0..100 */
static int charge_level(void)
{
    return MAX(0, battery_level());
}

/* the level the battery is drawn at: the step's */
static int charge_level_shown(void)
{
    return MIN(100, charge_base + 10 * charge_step);
}

/* Classic's: on a battery below the disk's safe level the red sliver and
   the warning triangle, under "Charging" */
static void charge_draw_classic(struct screen *screen)
{
    (void)screen;
    charge_low = !battery_level_safe();
    classic_charge_draw(str(charge_charging || charge_low ? LANG_CHARGE_SCREEN_CHARGING
                                                          : LANG_CHARGE_SCREEN_CHARGED),
                        classic_bar_font(), charge_charging, charge_level_shown(), charge_low,
                        charge_words < 0 ? NULL : str(charge_words), IPOD_USB_WORDS_FONT);
}

#ifdef UI_CLASSIC_5G_POWER
/* Classic (5G)'s: on a battery below the disk's safe level "Charging" and
   its bolt too, as it is all a stock 5G shows there */
static void charge_draw_5g(struct screen *screen)
{
    (void)screen;
    charge_low = !battery_level_safe();
    const bool charging = charge_charging || charge_low;
    classic5g_charge_draw(str(charging ? LANG_CHARGE_SCREEN_CHARGING
                                       : LANG_CHARGE_SCREEN_CHARGED),
                          FONT_UI, charging, charge_level_shown(),
                          charge_words < 0 ? NULL : str(charge_words),
                          IPOD_USB_WORDS_FONT);
}
#else
static inline void charge_draw_5g(struct screen *screen) { (void)screen; }
#endif

/* Neo's: the state where the status line has the name, and under the
   hairline the large battery, Charging's or Charged's: in the middle of the
   rows there, or with the words under it one block in their middle, the
   words as far under it as the USB screen's are under its sign's place */
static void charge_draw_neo(struct screen *screen)
{
    const enum glass_sign sign = charge_charging ? GLASS_CHARGING : GLASS_CHARGED;
    const int top = NEO_USB_STATUS + 1;
    struct glass_box box;
    glass_box_of(sign, &box);
    screen->set_drawmode(DRMODE_SOLID);
    screen->set_foreground(ui_colour(UI_COLOUR_GROUND));
    screen->fillrect(0, 0, LCD_WIDTH, LCD_HEIGHT);
    screen->set_foreground(ui_colour(UI_COLOUR_SEARCH_RULE));
    screen->hline(0, LCD_WIDTH - 1, NEO_USB_STATUS);
    screen->set_drawmode(DRMODE_FG);
    screen->set_foreground(ui_colour(UI_COLOUR_TEXT));
    screen->setfont(neo_usb_font);
    screen->putsxy(NEO_USB_MARGIN, NEO_USB_NAME_Y, charge_title());
    const int words_h = charge_words < 0 ? 0 : font_get(IPOD_USB_WORDS_FONT)->height;
    const int gap = charge_words < 0 ? 0
        : NEO_USB_TEXT_Y - words_h / 2 - (NEO_USB_SIGN_Y + NEO_USB_USB_H);
    const int x = (LCD_WIDTH - box.ink_w) / 2;
    const int y = top + (LCD_HEIGHT - top - (box.ink_h + gap + words_h)) / 2;
    if (charge_charging)
    {
        charge_x = x - box.ink_x;
        charge_y = y - box.ink_y;
        charge_paint = ui_theme_sign_paint();
        charge_ground = ui_colour(UI_COLOUR_GROUND);
        charge_neo_battery(charge_level_shown());
    }
    else
        glass_draw(sign, x, y);
    if (charge_words >= 0)
        charge_draw_words(screen, y + box.ink_h + gap + words_h / 2, ui_colour(UI_COLOUR_TEXT));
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
    charge_battery_at(LCD_WIDTH / 2, sign_y + MODERN_USB_USB_Y + MODERN_USB_USB_H / 2,
                      charge_level_shown(), look->colour[UI_COLOUR_GROUND],
                      look->colour[UI_COLOUR_SWITCH_ON], look->colour[UI_COLOUR_RING_TRACK],
                      look->colour[UI_COLOUR_QUIET]);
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
    charge_battery_at(LCD_WIDTH / 2, LCD_HEIGHT * 44 / 100, charge_level_shown(),
                      ui_colour(UI_COLOUR_GROUND), ui_colour(UI_COLOUR_SIGNAL),
                      ui_colour(UI_COLOUR_RING_TRACK), ui_colour(UI_COLOUR_VALUE));
    screen->setfont(IPOD_USB_WORDS_FONT);
    int words_h;
    screen->getstringsize("H", NULL, &words_h);
    charge_draw_words(screen, LCD_HEIGHT * 72 / 100 + words_h / 2, ui_colour(UI_COLOUR_TEXT));
}

/* whether the battery steps: Classic's low and any theme's charged stand */
static bool charge_steps(void)
{
    if (theme_usb_look())
        return charge_charging;
    if (classic5g_power())
        return charge_charging || charge_low;
    return charge_charging && !charge_low;
}

/* ticks to the loop's next look: the step's, or half a second */
static int charge_wait(void)
{
    return charge_steps() ? MAX(1, MIN(CHARGE_STEP, (int)(charge_next - current_tick)))
                          : HZ / 2;
}

/* charging_state() other than drawn for CHARGE_STATE_HOLD */
static bool charge_state_held(void)
{
    if (charging_state() == charge_charging)
    {
        charge_changing = false;
        return false;
    }
    if (!charge_changing)
    {
        charge_changing = true;
        charge_changed_tick = current_tick;
    }
    return TIME_AFTER(current_tick, charge_changed_tick + CHARGE_STATE_HOLD);
}

static bool charge_display_lit(void)
{
#if defined(HAVE_LCD_ENABLE) || defined(HAVE_LCD_SLEEP)
    if (!lcd_active())
        return false;
#endif
    return is_backlight_on(false);
}

/* The screen again where its look has changed: any theme's whole on a
   change of charging held, Classic's whole too on a change of the disk's
   safe level; else the battery's next step, its new level read at each
   start */
static void charge_update(struct viewport *parent)
{
    if (charge_state_held()
        || (!theme_usb_look() && !battery_level_safe() != charge_low))
    {
        charge_draw(parent);
        return;
    }
    if (!charge_steps() || TIME_BEFORE(current_tick, charge_next))
        return;
    charge_next = current_tick + CHARGE_STEP;
    if (!charge_display_lit())
        return;
    const int was = charge_level_shown();
    if (charge_base + 10 * (charge_step - 1) >= 100)
    {
        charge_step = 0;
        charge_base = charge_level();
    }
    else
        charge_step++;
    const int level = charge_level_shown();
    if (level == was)
        return;
    struct screen *screen = &screens[SCREEN_MAIN];
    struct viewport *last_vp = screen->set_viewport(parent);
    if (global_settings.ui_theme == UI_THEME_NEO)
    {
        struct glass_box box;
        glass_box_of(GLASS_CHARGING, &box);
        charge_neo_battery(level);
        screen->update_rect(charge_x, charge_y, box.w, box.h);
    }
    else if (theme_usb_look())
    {
        charge_flat_battery(level);
        screen->update_rect(charge_x, charge_y, CHARGE_BODY_W - 2 + CHARGE_TERMINAL_W,
                            CHARGE_BODY_H);
    }
#ifdef UI_CLASSIC_5G_POWER
    else if (classic5g_power())
        classic5g_charge_battery(level);
#endif
    else
        classic_charge_redraw(level);
    screen->set_viewport(last_vp);
}

static void charge_draw(struct viewport *parent)
{
    struct screen *screen = &screens[SCREEN_MAIN];
    struct viewport *last_vp = screen->set_viewport(parent);
    sign_library = false; /* as over the USB screens */
    sign_shown.text = sign_shown.body = NULL;
    charge_charging = charging_state();
    charge_changing = false;
    charge_base = charge_level();
    charge_step = 0;
    charge_next = current_tick + CHARGE_STEP;
    if (global_settings.ui_theme == UI_THEME_NEO)
        charge_draw_neo(screen);
    else if (global_settings.ui_theme == UI_THEME_MODERN)
        charge_draw_modern(screen);
    else if (global_settings.ui_theme == UI_THEME_DIETER)
        charge_draw_dieter(screen);
    else if (classic5g_power())
        charge_draw_5g(screen);
    else
        charge_draw_classic(screen);
    screen->setfont(FONT_UI);
    screen->update();
    screen->set_viewport(last_vp);
}

/* The charging screen's viewports, from its opening to its closing */
static struct viewport charge_parent[NB_SCREENS];

/* The charging screen's, and Classic (7G)'s after an eject: the theme off
   until charge_screen_close() */
static void charge_screen_begin(void)
{
    struct viewport *parent = charge_parent;
    /* a slide's held display would hide the screen's first frame; dropped,
       not cancelled, so the slide's own end isn't shown for an instant */
    transition_drop();
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    cover_palette_leave();
#endif
    /* the status line not drawn for it, the theme going off: after a
       session it went into the framebuffer over the screen still shown,
       USB's or this one drawn ahead (usb_screen_draw_next()), and a panel
       woken before this screen was drawn showed it */
    push_activity_without_refresh(ACTIVITY_USBSCREEN);
    FOR_NB_SCREENS(i)
    {
        screens[i].set_viewport(NULL);
        screens[i].scroll_stop();
        viewportmanager_theme_enable(i, false, &parent[i]);
    }
    /* the theme's fonts and the words' as "Do not disconnect." has them */
    ipod_usb_prepare();
}

/* Classic (7G)'s after an eject, its bar empty, drawn and then lit */
static void eject_screen_open(void)
{
    charge_screen_begin();
    eject_up = true;
    eject_words = NULL;
    eject_base = eject_step = eject_shown = 0;
    eject_screen_draw();
    FOR_NB_SCREENS(i)
        screens[i].backlight_on();
}

/* Classic's bar's states, which change while it shows; Classic (5G)'s in
   the UI's font, its skin's */
static void charge_cache_letters(void)
{
    if (theme_usb_look())
        return;
    const int font = classic5g_power() ? FONT_UI : classic_bar_font();
    ipod_usb_cache_letters(str(LANG_CHARGE_SCREEN_CHARGING), font);
    ipod_usb_cache_letters(str(LANG_CHARGE_SCREEN_CHARGED), font);
}

/* The charging screen, with the words given or none (-1), drawn and then
   lit: a Video's panel asleep wakes onto what is drawn. The theme stays off
   until charge_screen_close() */
static void charge_screen_open(int words)
{
    struct viewport *parent = charge_parent;
    charge_screen_begin();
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
    charge_cache_letters();
    charge_draw(&parent[SCREEN_MAIN]);
    FOR_NB_SCREENS(i)
        screens[i].backlight_on();
}

/* The screen that follows an eject the cable still in, as it opens
   (usb_charge_after_session_open()): Classic (7G)'s "OK to Disconnect" with
   its bar empty, in another theme the charging screen without words. Drawn
   where USB's screen was, the theme still off for it, and the display
   updated. Which screens are up, which sign screen is (sign_library,
   sign_ejected), the eject bar's progress and the charging screen's words
   are left as they are. What a draw keeps of what it drew, a sign's bar
   and count places, the arrows' step, the battery's state shown, is this
   frame's: the screen opening next draws it again the same, and any
   other sets its own as it is shown */
static void usb_screen_draw_next(void)
{
    ipod_usb_prepare();
    if (classic7g_power())
    {
        const bool library = sign_library, ejected = sign_ejected;
        const struct sign_shown shown = sign_shown;
        eject_sign_draw(0);
        sign_library = library;
        sign_ejected = ejected;
        sign_shown = shown;
    }
    else
    {
        /* the charging screen's whole screen, as charge_screen_begin()
           sets it up, the theme off */
        struct viewport parent;
        viewport_set_defaults(&parent, SCREEN_MAIN);
        const int words = charge_words;
        charge_words = -1;
        charge_cache_letters();
        charge_draw(&parent);
        charge_words = words;
    }
}

/* until a button or the cable out */
static void charge_screen_loop(void)
{
    struct viewport *parent = charge_parent;
    /* the buttons themselves, as the USB screen reads them: get_action()
       would have the theme draw its status bar over this one */
    long button;
    while (usb_inserted())
    {
        button = button_get_w_tmo(charge_wait());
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
        charge_update(&parent[SCREEN_MAIN]);
    }
    charge_screen_release();
}

/* a button's release and repeats aren't the menu's. A connection with the
   button still held, which is Sync's, is answered at once: the USB thread
   waits for this thread's acknowledgement */
static void charge_screen_release(void)
{
    long button;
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
}

static void charge_screen_close(void)
{
    FOR_NB_SCREENS(i)
    {
        screens[i].backlight_on();
        viewportmanager_theme_undo(i, false);
    }
    pop_current_activity();
}

static void charge_screen_run(int words)
{
    charge_screen_open(words);
    charge_screen_loop();
    charge_screen_close();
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
    const bool tinted = cover_palette_status_filled();
    cover_palette_leave();
#endif
    FOR_NB_SCREENS(i)
    {
        screens[i].set_viewport(NULL);
        screens[i].scroll_stop();
        viewportmanager_theme_enable(i, true, NULL);
        screens[i].backlight_on();
    }
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    /* over a page that had the status line in its colours (History's
       Highlights): the theme was on already, so enabling it cleared nothing
       outside the lists' viewport, and the page's colours would stay there
       round the status line's viewports (Dieter's gaps between them, Neo's
       row under the lists); all of that cleared and the status line drawn
       again whole, as the page's own way out does */
    if (tinted)
        viewportmanager_theme_changed(THEME_STATUSBAR);
#endif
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

/* Classic (7G)'s eject screen as the work after USB ends: its bar full,
   drawn whole, as another screen may have come over it, for a moment; then
   the main menu, as a stock iPod classic's */
static void eject_screen_end(void)
{
    eject_shown = 100;
    eject_screen_draw();
    const long end = current_tick + HZ / 2;
    while (usb_inserted() && TIME_BEFORE(current_tick, end))
    {
        const long button = button_get_w_tmo(MAX(1, end - current_tick));
        if (button == SYS_USB_CONNECTED)
        {
            default_event_handler(button);
            break;
        }
        if (IS_SYSEVENT(button))
            default_event_handler(button);
    }
    charge_screen_release();
}

/* was: the screens up before this session's, USB_SCREEN_WAS_* */
#define USB_SCREEN_WAS_CHARGE 1
#define USB_SCREEN_WAS_EJECT  2

bool usb_charge_after_session_open(int *was)
{
    *was = (charge_up ? USB_SCREEN_WAS_CHARGE : 0) | (eject_up ? USB_SCREEN_WAS_EJECT : 0);
    if (!ipod_usb_handed_back)
        return false;
    ipod_usb_handed_back = false;
    /* the cable still in: the disk was given back, the host never had it
       again. A new connection's screen, the cable out and in meanwhile,
       waits for this one to end */
    if (!usb_inserted())
        return false;
    charge_up = true;
    if (classic7g_power())
        eject_screen_open();
    else
        charge_screen_open(-1);
    return true;
}

void usb_charge_after_session(bool wait, int was)
{
    /* the cable pulled meanwhile, as during a long Updating Library: on at
       once to the screen next, never the charging screen again for the
       instant before the loop would see the cable gone */
    if (wait && usb_inserted())
    {
        if (eject_up)
            eject_screen_end();
        else
        {
            /* drawn again: Updating Library may have come over it */
            ipod_usb_prepare();
            charge_draw(&charge_parent[SCREEN_MAIN]);
            charge_screen_loop();
        }
    }
    charge_screen_close();
    sign_ejected = false;
    /* as before this session's screen: one within it, as a session come
       during its loop, restores its own, never the outer one's */
    charge_up = was & USB_SCREEN_WAS_CHARGE;
    eject_up = was & USB_SCREEN_WAS_EJECT;
}
#endif /* HAVE_USB_ASK */
