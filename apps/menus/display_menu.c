/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2007 Jonathan Gordon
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

#include <stdbool.h>
#include <stddef.h>
#include <limits.h>
#include "config.h"
#include "appevents.h"
#include "lang.h"
#include "language.h"
#include "action.h"
#include "settings.h"
#include "gui/ui_theme.h"
#include "menu.h"
#include "exported_menus.h"
#include "tree.h"
#include "list.h"
#include "peakmeter.h"
#include "talk.h"
#include "lcd.h"
#ifdef HAVE_REMOTE_LCD
#include "lcd-remote.h"
#endif
#ifdef HAVE_BACKLIGHT
#include "mask_select.h"
#include "splash.h"
#endif
#ifdef HAVE_TOUCHSCREEN
#include "screens.h"
#endif
#include "viewport.h"
#include "statusbar.h" /* statusbar_vals enum*/
#include "rbunicode.h"
#include "night_mode.h"
#include "option_select.h"
#include "settings_list.h"
#include "transition.h"
#include "string-extra.h"
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
#include "skin_engine/cover_palette.h"
#include "skin_engine/menu_cover.h"
#endif

#ifdef HAVE_BACKLIGHT
static int selectivebacklight_callback(int action,
                                       const struct menu_item_ex *this_item,
                                       struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    switch (action)
    {
        case ACTION_EXIT_MENUITEM:
        case ACTION_STD_MENU:
        case ACTION_STD_CANCEL:
            set_selective_backlight_actions(
                                       global_settings.bl_selective_actions,
                                       global_settings.bl_selective_actions_mask,
                                       global_settings.bl_filter_first_keypress);
            break;
    }

    return action;
}

static int filterfirstkeypress_callback(int action,
                                        const struct menu_item_ex *this_item,
                                        struct gui_synclist *this_list)
{
    /*(void)this_item;REMOVED*/
    switch (action)
    {
        case ACTION_EXIT_MENUITEM:
            set_backlight_filter_keypress(global_settings.bl_filter_first_keypress);
#ifdef HAVE_REMOTE_LCD
            set_remote_backlight_filter_keypress(
                                global_settings.remote_bl_filter_first_keypress);
#endif /* HAVE_REMOTE_LCD */
            selectivebacklight_callback(action,this_item, this_list);/*uses Filter First KP*/
            break;
    }

    return action;
}

static int selectivebacklight_set_mask(void* param)
{
    (void)param;
     int mask = global_settings.bl_selective_actions_mask;
            struct s_mask_items maskitems[]={
                                       {ID2P(LANG_ACTION_VOLUME)   , SEL_ACTION_VOL},
                                       {ID2P(LANG_ACTION_PLAY), SEL_ACTION_PLAY},
                                       {ID2P(LANG_ACTION_SEEK), SEL_ACTION_SEEK},
                                       {ID2P(LANG_ACTION_SKIP), SEL_ACTION_SKIP},
                     {ID2P(LANG_ACTION_DISABLE_UNMAPPED), SEL_ACTION_NOUNMAPPED}
#if CONFIG_CHARGING
                        ,{ID2P(LANG_ACTION_DISABLE_EXT_POWER), SEL_ACTION_NOEXT}
#endif
                                            };

            mask = mask_select(mask, ID2P(LANG_BACKLIGHT_SELECTIVE)
                                   , maskitems, ARRAYLEN(maskitems));

            if (mask == SEL_ACTION_NONE ||  mask == SEL_ACTION_NOEXT)
                global_settings.bl_selective_actions = false;
            else if (global_settings.bl_selective_actions_mask != mask)
                global_settings.bl_selective_actions = true;

            global_settings.bl_selective_actions_mask = mask;

    return true;
}

#endif /* HAVE_BACKLIGHT */
#ifdef HAVE_LCD_FLIP
static int flipdisplay_callback(int action,
                                const struct menu_item_ex *this_item,
                                struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    switch (action)
    {
        case ACTION_EXIT_MENUITEM:
            button_set_flip(global_settings.flip_display);
            lcd_set_flip(global_settings.flip_display);
            lcd_update();
#ifdef HAVE_REMOTE_LCD
            lcd_remote_set_flip(global_settings.remote_flip_display);
            lcd_remote_update();
#endif
            break;
    }
    return action;
}
#endif

/***********************************/
/*    LCD MENU                     */
#ifdef HAVE_BACKLIGHT
MENUITEM_SETTING_SHARED(backlight_timeout, &global_settings.backlight_timeout, NULL);
MENUITEM_SETTING_SHARED(wake_screen_item, &global_settings.wake_screen, NULL);
MENUITEM_SETTING_SHARED(return_to_wps_item, &global_settings.return_to_wps, NULL);
#if CONFIG_CHARGING
MENUITEM_SETTING(backlight_timeout_plugged,
                &global_settings.backlight_timeout_plugged, NULL);
#endif

MENUITEM_SETTING(backlight_on_button_hold,
                &global_settings.backlight_on_button_hold, NULL);

MENUITEM_SETTING(caption_backlight, &global_settings.caption_backlight, NULL);
#if    defined(HAVE_BACKLIGHT_FADING_INT_SETTING) \
    || defined(HAVE_BACKLIGHT_FADING_BOOL_SETTING)
MENUITEM_SETTING(backlight_fade_in, &global_settings.backlight_fade_in, NULL);
MENUITEM_SETTING(backlight_fade_out, &global_settings.backlight_fade_out, NULL);
#endif
MENUITEM_SETTING(bl_filter_first_keypress,
                    &global_settings.bl_filter_first_keypress,
                    filterfirstkeypress_callback);

MENUITEM_SETTING(bl_selective_actions,
                 &global_settings.bl_selective_actions,
                                                    selectivebacklight_callback);

MENUITEM_FUNCTION(sel_backlight_mask, 0, ID2P(LANG_SETTINGS),
                  selectivebacklight_set_mask, selectivebacklight_callback,
                  Icon_Menu_setting);

MAKE_MENU(sel_backlight, ID2P(LANG_BACKLIGHT_SELECTIVE),
          NULL, Icon_Menu_setting, &bl_selective_actions, &sel_backlight_mask);

#ifdef HAVE_LCD_SLEEP_SETTING
/* Keep Picture */
MENUITEM_SETTING_SHARED(keep_picture_item,
                &global_settings.lcd_sleep_after_backlight_off, NULL);
#endif
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
MENUITEM_SETTING_SHARED(brightness_item, &global_settings.brightness, NULL);
#endif
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
/* a theme that takes nothing from the cover has neither row: the setting is
   as Off there */
static bool theme_has_cover_colours(void)
{
    return ui_theme_current()->cover_colours || ui_theme_current()->cover_tone;
}

static int cover_colours_callback(int action,
                                  const struct menu_item_ex *this_item,
                                  struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_REQUEST_MENUITEM && !theme_has_cover_colours())
        return ACTION_EXIT_MENUITEM;
    return action;
}
MENUITEM_SETTING_SHARED(cover_colours_item, &global_settings.cover_colours,
                        cover_colours_callback);
/* only the modes that colour the screen's images colour the icons; a theme
   that takes the cover's tone leaves its status glyphs as they are */
static int status_icons_callback(int action,
                                 const struct menu_item_ex *this_item,
                                 struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_REQUEST_MENUITEM
        && (global_settings.cover_colours < COVER_COLOURS_SCREEN
            || ui_theme_current()->cover_tone || !theme_has_cover_colours()))
        return ACTION_EXIT_MENUITEM;
    return action;
}
MENUITEM_SETTING_SHARED(status_icons_item, &global_settings.status_icons,
                        status_icons_callback);
/* not in a theme whose skin never turns the cover, nor in one with an
   Angled Cover of its own, whose row is the next */
static int angled_cover_callback(int action,
                                 const struct menu_item_ex *this_item,
                                 struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_REQUEST_MENUITEM
        && (ui_theme_current()->flat_cover || ui_theme_current()->own_angled_cover))
        return ACTION_EXIT_MENUITEM;
    return action;
}
MENUITEM_SETTING_SHARED(angled_cover_item, &global_settings.angled_cover,
                        angled_cover_callback);
/* Classic's, under the same name in its place */
static int angled_cover_7g_callback(int action,
                                    const struct menu_item_ex *this_item,
                                    struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_REQUEST_MENUITEM
        && (ui_theme_current()->flat_cover || !ui_theme_current()->own_angled_cover))
        return ACTION_EXIT_MENUITEM;
    return action;
}
MENUITEM_SETTING_SHARED(angled_cover_7g_item, &global_settings.angled_cover_7g,
                        angled_cover_7g_callback);
#endif
MENUITEM_SETTING(np_rating_item, &global_settings.np_rating, NULL);
/* Half-Star Ratings, in Settings' Music section: how the wheel rates, not a
   look */
MENUITEM_SETTING_SHARED(half_stars_item, &global_settings.half_stars, NULL);
MENUITEM_SETTING(np_format_item, &global_settings.np_format, NULL);
/* the level under Now Playing's volume bar, "Volume: 62%" */
MENUITEM_SETTING(volume_number_item, &global_settings.volume_number, NULL);
/* synced lyrics in the large view, lit word by word; none without the
   themes' fonts, its own among them (UI_THEME_FONTS), as on the iPod 4G,
   where the setting On, as config.cfg may have it, is refused at the
   font's load and goes Off (lyrics.c large_load()) */
#ifdef UI_THEME_FONTS
MENUITEM_SETTING(large_lyrics_item, &global_settings.large_lyrics, NULL);
#endif
/* the song's Comments, or its folder's info.txt, a page after the lyrics */
MENUITEM_SETTING(album_notes_item, &global_settings.album_notes, NULL);

/* Theme and Dark Theme, and Theme's folder's rows below: none on a
   greyscale screen, the iPod 4G's, whose looks are its own whatever they
   say (ui_theme_to_settings(), UI_DARK_THEME), in Classic's sizes
   (settings_load_config()); their settings are kept, as config.cfg has
   them */
#ifdef HAVE_LCD_COLOR
MENUITEM_SETTING(ui_theme_item, &global_settings.ui_theme, NULL);
MENUITEM_SETTING_SHARED(dark_theme_item, &global_settings.dark_theme, NULL);
#endif
#ifdef HAVE_TAGCACHE
/* the look of Music's lists of albums */
MENUITEM_SETTING(album_artists_item, &global_settings.album_artists, NULL);
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
/* none with Album Art off, as there's no cover anywhere then */
static int list_covers_callback(int action,
                                const struct menu_item_ex *this_item,
                                struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_REQUEST_MENUITEM && global_settings.album_art == AA_OFF)
        return ACTION_EXIT_MENUITEM;
    return action;
}
MENUITEM_SETTING(list_covers_item, &global_settings.list_covers,
                 list_covers_callback);
/* Artist Covers and Playlist Covers, right under it and only while it's on:
   they show its covers, in its memory */
static int row_covers_callback(int action, const struct menu_item_ex *this_item,
                               struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_REQUEST_MENUITEM
        && (global_settings.album_art == AA_OFF || !global_settings.list_covers))
        return ACTION_EXIT_MENUITEM;
    return action;
}
MENUITEM_SETTING(artist_covers_item, &global_settings.artist_covers,
                 row_covers_callback);
MENUITEM_SETTING(playlist_covers_item, &global_settings.playlist_covers,
                 row_covers_callback);
/* why a cover isn't shown, in its place: Now Playing's, the menus' and the
   lists' */
MENUITEM_SETTING(cover_caution_item, &global_settings.cover_caution, NULL);
#endif
#endif
/* Scrollbar: On or Off, or in a theme whose thumb fades, Classic's,
   a row of three in its place: the kind of its bar, or Off. That row's
   value is made of the two settings as the list is built, and its change
   sets them (settings_list.c scrollbar_row_changed()) */
static int list_scrollbar_callback(int action,
                                   const struct menu_item_ex *this_item,
                                   struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_REQUEST_MENUITEM && ui_theme_scrollbar_kinds())
        return ACTION_EXIT_MENUITEM;
    return action;
}
MENUITEM_SETTING(list_scrollbar_item, &global_settings.list_scrollbar,
                 list_scrollbar_callback);
static int scrollbar_row_callback(int action,
                                  const struct menu_item_ex *this_item,
                                  struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_REQUEST_MENUITEM)
    {
        if (!ui_theme_scrollbar_kinds())
            return ACTION_EXIT_MENUITEM;
        global_settings.scrollbar_row = global_settings.list_scrollbar ?
                                        global_settings.scrollbar_look :
                                        SCROLLBAR_LOOK_OFF;
    }
    return action;
}
MENUITEM_SETTING(scrollbar_row_item, &global_settings.scrollbar_row,
                 scrollbar_row_callback);
MENUITEM_SETTING(jump_by_letter_item, &global_settings.jump_by_letter, NULL);
#ifdef HAVE_LCD_COLOR
/* Colour and Tinted Background: only in a theme that has a tone */
static int theme_colour_callback(int action,
                                 const struct menu_item_ex *this_item,
                                 struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_REQUEST_MENUITEM && !ui_theme_current()->cover_tone)
        return ACTION_EXIT_MENUITEM;
    return action;
}
MENUITEM_SETTING(theme_colour_item, &global_settings.theme_colour,
                 theme_colour_callback);
MENUITEM_SETTING(tinted_background_item, &global_settings.tinted_background,
                 theme_colour_callback);
#endif
#if (CONFIG_BATTERY_MEASURE != 0)
/* in Settings > Battery: the status line's, in every theme */
MENUITEM_SETTING_SHARED(battery_percentage_item,
                        &global_settings.battery_percentage, NULL);
#endif
MENUITEM_SETTING(time_in_title_item, &global_settings.time_in_title, NULL);
/* none right to left, whose names have no badge, nor on a greyscale screen,
   the iPod 4G's, which has no badge: line.c badge_for() gives none there,
   with the setting On too, as config.cfg may have it (its other condition,
   DISABLE_ALPHA_BITMAP, is a bootloader's alone) */
#ifdef HAVE_LCD_COLOR
static int explicit_badge_callback(int action,
                                   const struct menu_item_ex *this_item,
                                   struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_REQUEST_MENUITEM && lang_is_rtl())
        return ACTION_EXIT_MENUITEM;
    return action;
}
MENUITEM_SETTING(explicit_badge_item, &global_settings.explicit_badge,
                 explicit_badge_callback);
#endif
#ifdef HAVE_LCD_COLOR
/* Classic's Colour, in its place */
static int classic_colour_callback(int action,
                                   const struct menu_item_ex *this_item,
                                   struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_REQUEST_MENUITEM && !ui_theme_classic_colour())
        return ACTION_EXIT_MENUITEM;
    return action;
}
MENUITEM_SETTING(classic_colour_item, &global_settings.classic_colour,
                 classic_colour_callback);
/* and Dieter's, its signal colour */
static int dieter_colour_callback(int action,
                                  const struct menu_item_ex *this_item,
                                  struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_REQUEST_MENUITEM && global_settings.ui_theme != UI_THEME_DIETER)
        return ACTION_EXIT_MENUITEM;
    return action;
}
MENUITEM_SETTING(dieter_colour_item, &global_settings.dieter_colour,
                 dieter_colour_callback);
#endif
#ifdef HAVE_MOVING_COVER
/* none with Album Art off, nor in a theme without the pane, as there's no
   cover beside the menus then, nor in one whose pane has its skin's small
   cover alone (UI_METRIC_PANE_PLAIN_COVER) */
static int moving_cover_callback(int action,
                                 const struct menu_item_ex *this_item,
                                 struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_REQUEST_MENUITEM
        && (global_settings.album_art == AA_OFF || ui_metric(UI_METRIC_NO_PANE)
            || ui_metric(UI_METRIC_PANE_PLAIN_COVER)))
        return ACTION_EXIT_MENUITEM;
    return action;
}
MENUITEM_SETTING(moving_cover_item, &global_settings.moving_cover,
                 moving_cover_callback);
#endif
#ifdef UI_MAIN_MENU_PANE
/* the iPod photo's main menu with its pane, or the screen's width: with
   Album Art off too, as the pane then shows the note; none in a theme
   without the pane */
static int menu_pane_callback(int action,
                              const struct menu_item_ex *this_item,
                              struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_REQUEST_MENUITEM && ui_metric(UI_METRIC_NO_PANE))
        return ACTION_EXIT_MENUITEM;
    return action;
}
MENUITEM_SETTING(menu_pane_item, &global_settings.menu_pane,
                 menu_pane_callback);
#endif

/* A folder's row in Settings: its name, and the value of the setting its
   first row has, as Night Mode's row says its own ("Backlight\t10 s"); the
   name alone for the folder's title (row -1, MAKE_MENU_DYNTEXT) */
static char *folder_row_text(int row, char *buffer, size_t buffer_len,
                             int lang, const void *variable)
{
    if (row < 0)
        return (char *)str(lang);
    const struct settings_list *setting = find_setting(variable);
    char value[64];
    snprintf(buffer, buffer_len, "%s\t%s", str(lang),
             setting ? option_get_valuestring(setting, value, sizeof(value),
                                              option_value_as_int(setting))
                     : "");
    return buffer;
}

#ifdef HAVE_LCD_COLOR
/* its row in Appearance, with the theme's name */
static char *theme_row_name(int selected_item, void *data,
                            char *buffer, size_t buffer_len)
{
    (void)data;
    return folder_row_text(selected_item, buffer, buffer_len, LANG_THEME,
                           &global_settings.ui_theme);
}

/* Theme: the theme, then the rows of what only some themes have, each hidden
   by its callback in a theme without it; never the theme alone, as each
   theme has its Colour or an Angled Cover. A theme chosen here makes the
   list again (do_menu()), its rows the new theme's */
MAKE_MENU_DYNTEXT(theme_folder, theme_row_name, NULL, Icon_NOICON,
          &ui_theme_item, &classic_colour_item, &dieter_colour_item,
          &theme_colour_item, &tinted_background_item,
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
          &cover_colours_item, &status_icons_item,
#endif
#ifdef HAVE_MOVING_COVER
          &moving_cover_item,
#endif
#ifdef UI_MAIN_MENU_PANE
          &menu_pane_item,
#endif
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
          &angled_cover_item, &angled_cover_7g_item,
#endif
          );
#endif /* HAVE_LCD_COLOR */

/* Appearance, a folder of Settings: Theme's folder, its row with the
   theme's name, and what every theme has: Dark Theme, Time in Title and
   Explicit Badge first, without a heading, then a section each for the
   covers, the lists and Now Playing. A section whose rows are all hidden,
   by the theme or with Album Art off, goes with them (init_menu_lists()).
   A greyscale screen, the iPod 4G's, has neither Theme nor Dark Theme, nor
   Explicit Badge, and no Large Lyrics without the themes' fonts */
#if defined(HAVE_TAGCACHE) && defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
MENUITEM_GROUP(appearance_group_covers, ID2P(LANG_APPEARANCE_COVERS));
#endif
MENUITEM_GROUP(appearance_group_lists, ID2P(LANG_APPEARANCE_LISTS));
MENUITEM_GROUP(appearance_group_now_playing, ID2P(LANG_NOW_PLAYING));
MAKE_MENU(appearance_menu, ID2P(LANG_APPEARANCE), NULL, Icon_NOICON,
#ifdef HAVE_LCD_COLOR
          &theme_folder, &dark_theme_item,
#endif
          &time_in_title_item,
#ifdef HAVE_LCD_COLOR
          &explicit_badge_item,
#endif
#if defined(HAVE_TAGCACHE) && defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
          &appearance_group_covers,
          &list_covers_item, &artist_covers_item, &playlist_covers_item,
          &cover_caution_item,
#endif
          &appearance_group_lists,
#ifdef HAVE_TAGCACHE
          &album_artists_item,
#endif
          &list_scrollbar_item, &scrollbar_row_item, &jump_by_letter_item,
          &appearance_group_now_playing,
          &np_rating_item, &np_format_item, &volume_number_item,
#ifdef UI_THEME_FONTS
          &large_lyrics_item,
#endif
          &album_notes_item,
          );

/* after the screen of a value of the mode */
static int night_value_callback(int action, const struct menu_item_ex *this_item,
                                struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_EXIT_MENUITEM)
        night_settings_chosen();
    return action;
}

#if CONFIG_RTC
/* Night Hours' rows, shown only while it's Automatic */
static int night_time_callback(int action, const struct menu_item_ex *this_item,
                               struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_REQUEST_MENUITEM
        && night_mode_choice() != NIGHT_CHOICE_AUTOMATIC)
        return ACTION_EXIT_MENUITEM;
    if (action == ACTION_EXIT_MENUITEM)
        night_schedule_changed(global_settings.night_schedule);
    return action;
}
#endif

static const char *night_choice_name(int choice)
{
    switch (choice)
    {
        case NIGHT_CHOICE_ON:
            return str(LANG_ON);
        case NIGHT_CHOICE_AUTOMATIC:
            return str(LANG_NIGHT_AUTOMATIC);
        default:
            return str(LANG_OFF);
    }
}

/* Night Mode's first row: its values, Off, On and Automatic, in a list with
   Automatic's hint under it (option_select.c, by night_choice). Chosen with
   Select; Menu leaves it as it was */
static int night_choice_open(void)
{
    static const unsigned char *names[] = {
        ID2P(LANG_OFF), ID2P(LANG_ON),
#if CONFIG_RTC
        ID2P(LANG_NIGHT_AUTOMATIC),
#endif
    };
    static const struct choice_setting values = {
        .option_callback = NULL, .count = ARRAYLEN(names), .cfg_vals = NULL,
        .desc = names,
    };
    static const struct settings_list list = {
        .flags = F_CHOICE_SETTING | F_T_INT, .setting = &night_choice,
        .lang_id = LANG_NIGHT_MODE, .default_val = { .int_ = NIGHT_CHOICE_OFF },
        .cfg_name = NULL, .choice_setting = &values,
    };
    night_choice = night_mode_choice();
    transition_begin(TRANSITION_FORWARD);
    if (option_screen(&list, NULL, false, ID2P(LANG_NIGHT_MODE)))
        return 0; /* USB, whose screen has come and gone */
    transition_begin(TRANSITION_BACK);
    night_mode_choose(night_choice);
    return 0;
}

/* its row, here and in Settings; the name alone for its folder's title (-1,
   MAKE_MENU_DYNTEXT) */
static char *night_row_name(int selected_item, void *data,
                            char *buffer, size_t buffer_len)
{
    (void)data;
    if (selected_item < 0)
        return (char *)str(LANG_NIGHT_MODE);
    snprintf(buffer, buffer_len, "%s\t%s", str(LANG_NIGHT_MODE),
             night_choice_name(night_mode_choice()));
    return buffer;
}

/* its hint, the hours while it's Automatic: menu.c */
MENUITEM_FUNCTION_DYNTEXT(night_mode_row, 0, night_choice_open,
                          night_row_name, NULL, NULL, NULL, Icon_NOICON);
#if CONFIG_RTC
MENUITEM_GROUP(night_group_hours, ID2P(LANG_NIGHT_HOURS));
MENUITEM_SETTING(night_start_item, &global_settings.night_start, night_time_callback);
MENUITEM_SETTING(night_end_item, &global_settings.night_end, night_time_callback);
#endif
MENUITEM_GROUP(night_group_actions, ID2P(LANG_NIGHT_WHEN_ON));
#ifdef HAVE_LCD_COLOR
/* none on a greyscale screen, as Dark Theme (night_mode.c) */
MENUITEM_SETTING(night_dark_item, &global_settings.night_dark, NULL);
#endif
MENUITEM_SETTING(night_silent_item, &global_settings.night_silent, NULL);
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
MENUITEM_SETTING(night_dim_item, &global_settings.night_dim, NULL);
MENUITEM_SETTING(night_brightness_item, &global_settings.night_brightness,
                 night_value_callback);
#endif
#ifdef HAVE_LCD_TINT
MENUITEM_SETTING(night_night_shift_item, &global_settings.night_night_shift, NULL);
#endif
MENUITEM_SETTING(night_limit_item, &global_settings.night_limit, NULL);
MENUITEM_SETTING(night_volume_item, &global_settings.night_volume, night_value_callback);

/* Night Mode, a folder of Settings whose row says Off, On or Automatic, as
   the EQ's says its preset: it slides in and out as any folder. A USB
   connection in its own list ends at the main menu (root_menu.c); in a value
   list opened from a row, back in the folder, as in every folder */
MAKE_MENU_DYNTEXT(night_menu, night_row_name, NULL, Icon_NOICON,
          &night_mode_row,
#if CONFIG_RTC
          &night_group_hours,
          &night_start_item, &night_end_item,
#endif
          &night_group_actions,
#ifdef HAVE_LCD_COLOR
          &night_dark_item,
#endif
#ifdef HAVE_LCD_TINT
          &night_night_shift_item,
#endif
          &night_silent_item,
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
          &night_dim_item, &night_brightness_item,
#endif
          &night_limit_item, &night_volume_item);

/* Backlight: the timer, then when the light stays on or goes out apart from
   it. Always On When Charging: on external power, the screen lit all the
   time. Dark on Hold: On, Hold puts the light out at once; Off, as on a
   stock iPod, the light keeps its timer under Hold */
#if CONFIG_CHARGING
MENUITEM_SETTING(backlight_always_on_charging_item,
                 &global_settings.backlight_always_on_charging, NULL);
#endif

/* its row in Settings, with the timer's value */
static char *backlight_row_name(int selected_item, void *data,
                                char *buffer, size_t buffer_len)
{
    (void)data;
    return folder_row_text(selected_item, buffer, buffer_len, LANG_BACKLIGHT,
                           &global_settings.backlight_timeout);
}

MAKE_MENU_DYNTEXT(backlight_folder, backlight_row_name, NULL, Icon_NOICON,
          &backlight_timeout,
#if CONFIG_CHARGING
          &backlight_always_on_charging_item,
#endif
#ifdef HAS_BUTTON_HOLD
          &backlight_on_button_hold,
#endif
          );
#ifdef HAVE_COMPOSITE_VIDEO_OUT
MENUITEM_SETTING(composite_video_output,
                 &global_settings.composite_video_output, NULL);
#endif
#endif /* HAVE_BACKLIGHT */
#ifdef HAVE_LCD_CONTRAST
MENUITEM_SETTING(contrast, &global_settings.contrast, NULL);
#endif
#ifdef HAVE_LCD_INVERT
MENUITEM_SETTING(invert, &global_settings.invert, NULL);
#endif
#ifdef HAVE_LCD_FLIP
MENUITEM_SETTING(flip_display, &global_settings.flip_display, flipdisplay_callback);
#endif

/* now the actual menu */
MAKE_MENU(lcd_settings,ID2P(LANG_LCD_MENU),
            NULL, Icon_Display_menu
#ifdef HAVE_BACKLIGHT
            ,&backlight_timeout
# if CONFIG_CHARGING
            ,&backlight_timeout_plugged
# endif
            ,&backlight_on_button_hold
            ,&caption_backlight
#if    defined(HAVE_BACKLIGHT_FADING_INT_SETTING) \
    || defined(HAVE_BACKLIGHT_FADING_BOOL_SETTING)
            ,&backlight_fade_in, &backlight_fade_out
#endif
            ,&bl_filter_first_keypress
            ,&sel_backlight
# ifdef HAVE_LCD_SLEEP_SETTING
            ,&keep_picture_item
# endif
# ifdef HAVE_BACKLIGHT_BRIGHTNESS
            ,&brightness_item
# endif
#endif /* HAVE_BACKLIGHT */
#ifdef HAVE_COMPOSITE_VIDEO_OUT
            ,&composite_video_output
#endif
#ifdef HAVE_LCD_CONTRAST
            ,&contrast
#endif
# ifdef HAVE_LCD_INVERT
            ,&invert
# endif
# ifdef HAVE_LCD_FLIP
            ,&flip_display
# endif
         );
/*    LCD MENU                    */
/***********************************/


/********************************/
/* Remote LCD settings menu     */
#ifdef HAVE_REMOTE_LCD
MENUITEM_SETTING(remote_backlight_timeout,
                    &global_settings.remote_backlight_timeout, NULL);

#if CONFIG_CHARGING
MENUITEM_SETTING(remote_backlight_timeout_plugged,
                    &global_settings.remote_backlight_timeout_plugged, NULL);
#endif

#ifdef HAS_REMOTE_BUTTON_HOLD
MENUITEM_SETTING(remote_backlight_on_button_hold,
                    &global_settings.remote_backlight_on_button_hold, NULL);
#endif

MENUITEM_SETTING(remote_caption_backlight,
                    &global_settings.remote_caption_backlight, NULL);
MENUITEM_SETTING(remote_bl_filter_first_keypress,
                    &global_settings.remote_bl_filter_first_keypress,
                    filterfirstkeypress_callback);
MENUITEM_SETTING(remote_contrast,
                    &global_settings.remote_contrast, NULL);
MENUITEM_SETTING(remote_invert,
                    &global_settings.remote_invert, NULL);

#ifdef HAVE_LCD_FLIP
MENUITEM_SETTING(remote_flip_display,
                    &global_settings.remote_flip_display, flipdisplay_callback);
#endif

#ifdef HAVE_REMOTE_LCD_TICKING
static int ticking_callback(int action,
                            const struct menu_item_ex *this_item,
                            struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    switch (action)
    {
        case ACTION_EXIT_MENUITEM:
            lcd_remote_emireduce(global_settings.remote_reduce_ticking);
            break;
    }
    return action;
}
MENUITEM_SETTING(remote_reduce_ticking,
                    &global_settings.remote_reduce_ticking, ticking_callback);
#endif

MAKE_MENU(lcd_remote_settings, ID2P(LANG_LCD_REMOTE_MENU),
            NULL, Icon_Remote_Display_menu,
            &remote_backlight_timeout,
#if CONFIG_CHARGING
            &remote_backlight_timeout_plugged,
#endif
#ifdef HAS_REMOTE_BUTTON_HOLD
            &remote_backlight_on_button_hold,
#endif
            &remote_caption_backlight, &remote_bl_filter_first_keypress,
            &remote_contrast, &remote_invert

#ifdef HAVE_LCD_FLIP
            ,&remote_flip_display
#endif
#ifdef HAVE_REMOTE_LCD_TICKING
            ,&remote_reduce_ticking
#endif
         );

#endif /* HAVE_REMOTE_LCD */
/* Remote LCD settings menu     */
/********************************/

/***********************************/
/*    SCROLL MENU                  */
MENUITEM_SETTING_W_TEXT(scroll_speed, &global_settings.scroll_speed,
                         ID2P(LANG_SCROLL), NULL);
MENUITEM_SETTING(scroll_delay, &global_settings.scroll_delay, NULL);
MENUITEM_SETTING_W_TEXT(scroll_step, &global_settings.scroll_step,
                        ID2P(LANG_SCROLL_STEP_EXAMPLE), NULL);
MENUITEM_SETTING(bidir_limit, &global_settings.bidir_limit, NULL);
#ifdef HAVE_REMOTE_LCD
MENUITEM_SETTING_W_TEXT(remote_scroll_speed, &global_settings.remote_scroll_speed,
                         ID2P(LANG_SCROLL), NULL);
MENUITEM_SETTING(remote_scroll_delay, &global_settings.remote_scroll_delay, NULL);
MENUITEM_SETTING_W_TEXT(remote_scroll_step, &global_settings.remote_scroll_step,
                        ID2P(LANG_SCROLL_STEP_EXAMPLE), NULL);
MENUITEM_SETTING(remote_bidir_limit, &global_settings.remote_bidir_limit, NULL);

MAKE_MENU(remote_scroll_sets, ID2P(LANG_REMOTE_SCROLL_SETS), 0, Icon_NOICON,
          &remote_scroll_speed, &remote_scroll_delay,
          &remote_scroll_step, &remote_bidir_limit);
#endif /* HAVE_REMOTE_LCD */

/* list acceleration */
#ifndef HAVE_WHEEL_ACCELERATION
MENUITEM_SETTING(list_accel_start_delay,
                 &global_settings.list_accel_start_delay, NULL);
MENUITEM_SETTING(list_accel_wait, &global_settings.list_accel_wait, NULL);
#endif /* HAVE_WHEEL_ACCELERATION */
MENUITEM_SETTING(offset_out_of_view, &global_settings.offset_out_of_view, NULL);
MENUITEM_SETTING(disable_mainmenu_scrolling, &global_settings.disable_mainmenu_scrolling, NULL);
MENUITEM_SETTING(screen_scroll_step, &global_settings.screen_scroll_step, NULL);
MENUITEM_SETTING(scroll_paginated, &global_settings.scroll_paginated, NULL);
MENUITEM_SETTING(list_wraparound, &global_settings.list_wraparound, NULL);
MENUITEM_SETTING(list_order, &global_settings.list_order, NULL);

MAKE_MENU(scroll_settings_menu, ID2P(LANG_SCROLL_MENU), 0, Icon_NOICON,
          &scroll_speed, &scroll_delay,
          &scroll_step,
          &bidir_limit,
#ifdef HAVE_REMOTE_LCD
          &remote_scroll_sets,
#endif
          &offset_out_of_view,
          &disable_mainmenu_scrolling,
          &screen_scroll_step,
          &scroll_paginated,
          &list_wraparound,
          &list_order,
#ifndef HAVE_WHEEL_ACCELERATION
          &list_accel_start_delay, &list_accel_wait
#endif
          );
/*    SCROLL MENU                  */
/***********************************/

/***********************************/
/*    PEAK METER MENU              */

static int peakmeter_callback(int action,
                              const struct menu_item_ex *this_item,
                              struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    switch (action)
    {
        case ACTION_EXIT_MENUITEM:
            peak_meter_init_times(global_settings.peak_meter_release,
                                    global_settings.peak_meter_hold,
                                    global_settings.peak_meter_clip_hold);
            break;
    }
    return action;
}
MENUITEM_SETTING(peak_meter_hold,
                 &global_settings.peak_meter_hold, peakmeter_callback);
MENUITEM_SETTING(peak_meter_clip_hold,
                 &global_settings.peak_meter_clip_hold, peakmeter_callback);
#ifdef HAVE_RECORDING
MENUITEM_SETTING(peak_meter_clipcounter,
                 &global_settings.peak_meter_clipcounter, NULL);
#endif
MENUITEM_SETTING(peak_meter_release,
                 &global_settings.peak_meter_release, peakmeter_callback);
/**
 * Menu to select wether the scale of the meter
 * displays dBfs of linear values.
 */
static int peak_meter_scale(void) {
    bool retval = false;
    bool use_dbfs = global_settings.peak_meter_dbfs;
    retval = set_bool_options(str(LANG_PM_SCALE),
        &use_dbfs,
        STR(LANG_PM_DBFS), STR(LANG_PM_LINEAR),
        NULL);

    /* has the user really changed the scale? */
    if (use_dbfs != global_settings.peak_meter_dbfs) {

        /* store the change */
        global_settings.peak_meter_dbfs = use_dbfs;
        peak_meter_set_use_dbfs(use_dbfs);

        /* If the user changed the scale mode the meaning of
           peak_meter_min (peak_meter_max) has changed. Thus we have
           to convert the values stored in global_settings. */
        if (use_dbfs) {

            /* we only store -dBfs */
            global_settings.peak_meter_min = -peak_meter_get_min() / 100;
            global_settings.peak_meter_max = -peak_meter_get_max() / 100;

            /* limit the returned value to the allowed range */
            if(global_settings.peak_meter_min > 89)
                global_settings.peak_meter_min = 89;
        } else {
            int max;

            /* linear percent */
            global_settings.peak_meter_min = peak_meter_get_min();

            /* converting dBfs -> percent results in a precision loss.
               I assume that the user doesn't bother that conversion
               dBfs <-> percent isn't symmetrical for odd values but that
               he wants 0 dBfs == 100%. Thus I 'correct' the percent value
               resulting from dBfs -> percent manually here */
            max = peak_meter_get_max();
            global_settings.peak_meter_max = max < 99 ? max : 100;
        }
        settings_apply_pm_range();
    }
    return retval;
}

/**
 * Adjust the min value of the value range that
 * the peak meter shall visualize.
 */
static int peak_meter_min(void) {
    bool retval = false;
    if (global_settings.peak_meter_dbfs) {

        /* for dBfs scale */
        int range_max = -global_settings.peak_meter_max;
        int min = -global_settings.peak_meter_min;

        retval =  set_int(str(LANG_PM_MIN), str(LANG_PM_DBFS), UNIT_DB,
            &min, NULL, 1, -89, range_max, NULL);

        global_settings.peak_meter_min = - min;
    }

    /* for linear scale */
    else {
        int min = global_settings.peak_meter_min;

        retval =  set_int(str(LANG_PM_MIN), "%", UNIT_PERCENT,
            &min, NULL,
            1, 0, global_settings.peak_meter_max - 1, NULL);

        global_settings.peak_meter_min = (unsigned char)min;
    }

    settings_apply_pm_range();
    return retval;
}


/**
 * Adjust the max value of the value range that
 * the peak meter shall visualize.
 */
static int peak_meter_max(void) {
    bool retval = false;
    if (global_settings.peak_meter_dbfs) {

        /* for dBfs scale */
        int range_min = -global_settings.peak_meter_min;
        int max = -global_settings.peak_meter_max;

        retval =  set_int(str(LANG_PM_MAX), str(LANG_PM_DBFS), UNIT_DB,
            &max, NULL, 1, range_min, 0, NULL);

        global_settings.peak_meter_max = - max;

    }

    /* for linear scale */
    else {
        int max = global_settings.peak_meter_max;

        retval =  set_int(str(LANG_PM_MAX), "%", UNIT_PERCENT,
            &max, NULL,
            1, global_settings.peak_meter_min + 1, 100, NULL);

        global_settings.peak_meter_max = (unsigned char)max;
    }

    settings_apply_pm_range();
    return retval;
}

#if defined(HAVE_HISTOGRAM)
static bool history_interval(void)
{
    static const struct opt_items names[] = {
        { "0s", TALK_ID(0, UNIT_SEC) },
        { "1s", TALK_ID(1, UNIT_SEC) },
        { "2s", TALK_ID(2, UNIT_SEC) },
        { "4s", TALK_ID(4, UNIT_SEC) }
    };

    /* reconfigure histogram settings here */

    return set_option(str(LANG_HISTOGRAM_INTERVAL),
                          &global_settings.histogram_interval,
                          RB_INT, names, 4, NULL );
}

MENUITEM_FUNCTION(histogram, 0, ID2P(LANG_HISTOGRAM_INTERVAL),
                  history_interval, NULL, Icon_Menu_setting);

#endif

MENUITEM_FUNCTION(peak_meter_scale_item, 0, ID2P(LANG_PM_SCALE),
                  peak_meter_scale, NULL, Icon_NOICON);
MENUITEM_FUNCTION(peak_meter_min_item, 0, ID2P(LANG_PM_MIN),
                  peak_meter_min, NULL, Icon_NOICON);
MENUITEM_FUNCTION(peak_meter_max_item, 0, ID2P(LANG_PM_MAX),
                  peak_meter_max, NULL, Icon_NOICON);
MAKE_MENU(peak_meter_menu, ID2P(LANG_PM_MENU), NULL, Icon_NOICON,
          &peak_meter_release, &peak_meter_hold,
          &peak_meter_clip_hold,
#ifdef HAVE_RECORDING
          &peak_meter_clipcounter,
#endif
#ifdef HAVE_HISTOGRAM
          &histogram,
#endif
          &peak_meter_scale_item, &peak_meter_min_item, &peak_meter_max_item);
/*    PEAK METER MENU              */
/***********************************/


#ifdef HAVE_TOUCHSCREEN
static int touch_mode_callback(int action,
                               const struct menu_item_ex *this_item,
                               struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    switch (action)
    {
        case ACTION_EXIT_MENUITEM: /* on exit */
            touchscreen_set_mode(global_settings.touch_mode);
            break;
    }
    return action;
}

static int line_padding_callback(int action,
                                 const struct menu_item_ex *this_item,
                                 struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_EXIT_MENUITEM)
        viewportmanager_theme_changed(THEME_LISTS);
    return action;
}

MENUITEM_SETTING(touch_mode, &global_settings.touch_mode, touch_mode_callback);
MENUITEM_SETTING(touch_enable_flick_shortcuts,
                 &global_settings.touch_enable_flick_shortcuts, NULL);

MENUITEM_FUNCTION(touchscreen_menu_calibrate, 0,
	              ID2P(LANG_TOUCHSCREEN_CALIBRATE), calibrate, NULL, Icon_NOICON);
MENUITEM_FUNCTION(touchscreen_menu_reset_calibration, 0,
	              ID2P(LANG_TOUCHSCREEN_RESET_CALIBRATION),
	              reset_mapping, NULL, Icon_NOICON);
MENUITEM_SETTING(list_line_padding, &global_settings.list_line_padding, line_padding_callback);

MAKE_MENU(touchscreen_menu, ID2P(LANG_TOUCHSCREEN_SETTINGS), NULL, Icon_NOICON,
          &touch_mode,
          &touch_enable_flick_shortcuts,
          &list_line_padding,
          &touchscreen_menu_calibrate,
          &touchscreen_menu_reset_calibration);
#endif

static int codepage_callback(int action,
                             const struct menu_item_ex *this_item,
                             struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    static int old_codepage;
    int new_codepage = global_settings.default_codepage;
    switch (action)
    {
        case ACTION_ENTER_MENUITEM:
            old_codepage = new_codepage;
            break;
        case ACTION_EXIT_MENUITEM:
            if (new_codepage != old_codepage)
                set_codepage(new_codepage);
            break;
    }
    return action;
}

MENUITEM_SETTING(codepage_setting, &global_settings.default_codepage, codepage_callback);


MAKE_MENU(display_menu, ID2P(LANG_DISPLAY),
            NULL, Icon_Display_menu,
            &lcd_settings,
#ifdef HAVE_REMOTE_LCD
            &lcd_remote_settings,
#endif
            &scroll_settings_menu,
            &peak_meter_menu,
            &codepage_setting,
#ifdef HAVE_TOUCHSCREEN
            &touchscreen_menu,
#endif
            );
