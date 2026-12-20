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
#ifndef _UI_THEME_H_
#define _UI_THEME_H_

#include <stdbool.h>
#include "config.h"

/* The look that isn't in the skins: colours, list metrics and font files by
   role, one entry a theme, each with a light and a dark set. Values are read
   at the moment of use, the theme (global_settings.ui_theme) and Dark Theme
   with them. */

#if (LCD_WIDTH == 375) && (LCD_HEIGHT == 320)
/* The Shanling Q2's screen: the Video's fonts and metrics, Classic's alone
   laid out for it (themes/iClassic-Square/375x320). Its glass hides the
   screen's corners, a radius of about 80 px: Classic's lists have their text
   this much further in, clear of it in their first and last rows; and what
   stands at a row's right end (a value, the chevron, the speaker) moved in
   together (UI_END_MARGIN), the outermost, 6 from the row's end, as far
   from the screen's right edge: a row beside the pane or a scrollbar, 11
   wide, has them where the Video's are */
#define UI_375X320
#define UI_CLASSIC_GLASS_INSET   17
#define UI_END_MARGIN(vp, margin) ((margin) + \
    MAX(0, UI_CLASSIC_GLASS_INSET - 6 - (LCD_WIDTH - (vp)->x - (vp)->width)))
#else
#define UI_CLASSIC_GLASS_INSET   0
#define UI_END_MARGIN(vp, margin) (margin)
#endif

#if (LCD_WIDTH == 220) && (LCD_HEIGHT == 176)
/* The iPod photo's screen: each theme with fonts and metrics of its own here
   (ui_theme.c), and skins (themes/<theme>/220x176) */
#define UI_220X176
/* Its main menu alone has a pane, by the row selected as the Video's:
   Settings, Extras' clock, Photos, Music's slideshow, Shuffle Songs, or the
   song playing; every other list, Music's menu too, takes the screen's
   width, and opens from the main menu with the doors (transition.c
   doors_edge()). Settings > Appearance > Theme > Cover Beside Menu turns the
   pane off (global_settings.menu_pane, menu_theme_wide()), and the
   slideshow's memory with it. */
#define UI_MAIN_MENU_PANE
#elif defined(HAVE_LCD_COLOR)
/* Every theme's main menu and Music's have a pane beside the list, but
   Classic (5G)'s (UI_METRIC_NO_PANE): the song's cover (menu_cover.c), or
   the photos' slideshow (menu_slideshow.c), Photos' own menu's too. */
#define UI_MENU_PANE
/* Classic (5G)'s USB and charging screens and Cover Flow's title bar, drawn
   by the core at the Video's places (classic5g_power.c); the iPod photo has
   Classic's (UI_METRIC_POWER_5G 0) */
#define UI_CLASSIC_5G_POWER
/* and its Settings > Brightness, drawn at the Video's places
   (brightness_strip.c); the iPod photo's is laid out as Volume Limit
   (UI_METRIC_BRIGHTNESS_5G 0) */
#define UI_CLASSIC_5G_BRIGHTNESS
#endif
/* (a greyscale screen, the iPod 4G's, has none of the panes, the Video's
   screens or the stock iPod classic's look Classic has on a colour screen
   (UI_CLASSIC_7G): its lists the screen's width, its looks Rockbox's own) */
/* The themes' skins and fonts, which buildzip.pl packs for these screens
   alone, the iPod Video's and classic's and the iPod photo's: Large
   Lyrics' font is one of them (lyrics.c LARGE_FONT). The iPod 4G's screen
   has none, so no Large Lyrics row (display_menu.c) */
#if (LCD_DEPTH >= 16) && (((LCD_WIDTH == 320) && (LCD_HEIGHT == 240)) \
                          || ((LCD_WIDTH == 220) && (LCD_HEIGHT == 176)) \
                          || defined(UI_375X320))
#define UI_THEME_FONTS
#endif
/* Classic (5G), a stock 5G's look with firmware 1.3 in RockWheel Sans
   (themes/tools/make_classic5g_theme.py), on either screen: an entry in
   each theme's table (ui_theme.c, line.c, cover_caution.c) and a value of
   the Theme setting (settings_list.c) */
#define UI_THEME_HAS_CLASSIC_5G
#if defined(HAVE_LCD_COLOR) && !defined(UI_375X320)
/* Classic is a stock iPod classic's look with firmware 2.0.5 in Inter, on
   either screen (themes/tools/make_classic7g_theme.py): the look Settings
   called Classic (7G) until it took Classic's place, whose code, files and
   comments keep its name (classic7g_*, themes/Classic-7G, "Classic (7G)").
   The iClassic Square skins Classic had are no longer installed. A
   config.cfg's "classic 7g" reads Classic (settings.c cfg_was[]). The iPod
   4G's Classic, without skins for its screen, keeps the entry it had in
   ui_theme.c's table */
#define UI_CLASSIC_7G
#endif

/* in the order of the Theme row's values: global_settings.ui_theme, which
   plugins read, has their numbers, config.cfg their names */
enum {
    UI_THEME_CLASSIC,
#ifdef UI_THEME_HAS_CLASSIC_5G
    UI_THEME_CLASSIC_5G,
#endif
    UI_THEME_MODERN,
    UI_THEME_NEO,
    UI_THEME_DIETER,
    UI_THEME_COUNT
};

/* Classic's, where a constant is needed: the settings' defaults. Its skins
   and backdrops have the same names on either screen */
#ifdef UI_375X320
#define UI_CLASSIC_SKIN          "iClassic-Square"
#define UI_CLASSIC_BACKDROP      BACKDROP_DIR "/iClassic_bd.bmp"
#define UI_CLASSIC_BACKDROP_DARK BACKDROP_DIR "/iClassic_bd_dark.bmp"
#else
#define UI_CLASSIC_SKIN          "Classic-7G"
#define UI_CLASSIC_BACKDROP      BACKDROP_DIR "/Classic7G_bd.bmp"
#define UI_CLASSIC_BACKDROP_DARK BACKDROP_DIR "/Classic7G_bd_dark.bmp"
#endif
#define UI_CLASSIC_SKIN_DARK     UI_CLASSIC_SKIN "-Dark"
#ifdef UI_220X176
#define UI_CLASSIC_FONT          "17-Inter-Bold"
#else
#define UI_CLASSIC_FONT          "24-Inter-Bold"
#endif
/* a colour of the screen's; on a greyscale screen, the iPod 4G's, its level
   nearest the colour's lightness */
#ifdef HAVE_LCD_COLOR
#define UI_RGB(r, g, b) LCD_RGBPACK(r, g, b)
#elif LCD_DEPTH > 1
#define UI_RGB(r, g, b) LCD_BRIGHTNESS(((r) * 77 + (g) * 150 + (b) * 29) >> 8)
#else
#define UI_RGB(r, g, b) 0
#endif
#ifdef HAVE_LCD_COLOR
#define UI_CLASSIC_TEXT          LCD_RGBPACK(0x00, 0x00, 0x00)
#define UI_CLASSIC_GROUND        LCD_RGBPACK(0xff, 0xff, 0xff)
/* Classic's selected row in its light look, a stock iPod classic's, between
   its two lines (ui_theme.c CLASSIC7G_LOOK) */
#define UI_CLASSIC_7G_SELECTOR_START LCD_RGBPACK(0x08, 0xa6, 0xe7)
#define UI_CLASSIC_7G_SELECTOR_END   LCD_RGBPACK(0x00, 0x65, 0xd6)
/* the selected row's gradient, a stock 5G's, which Classic had before it
   took Classic (7G)'s look: Classic (5G)'s (the iPod 4G's Classic has a
   greyscale screen's own, below); its start also the light the dark
   caret's tone is measured against (ui_theme.c ui_theme_dark_caret()).
   From the row under its top line, which is the dark end (line.c
   selection_gradient()), to its foot */
#define UI_CLASSIC_SELECTOR_START LCD_RGBPACK(0x5a, 0x9a, 0xef)
#define UI_CLASSIC_SELECTOR_END  LCD_RGBPACK(0x29, 0x69, 0xd6)
#define UI_CLASSIC_SELECTOR_TEXT LCD_RGBPACK(0xff, 0xff, 0xff)
#else
/* a greyscale screen's own: black on white, the selected row inverted, as
   the lists draw it there (viewport.c FG_FALLBACK, list.c STYLE_INVERT) */
#define UI_CLASSIC_TEXT          LCD_DEFAULT_FG
#define UI_CLASSIC_GROUND        LCD_DEFAULT_BG
#define UI_CLASSIC_SELECTOR_START LCD_DEFAULT_FG
#define UI_CLASSIC_SELECTOR_END  LCD_DEFAULT_FG
#define UI_CLASSIC_SELECTOR_TEXT LCD_DEFAULT_BG
#endif
/* the list's text, ground and selected row as the theme put them in the
   settings (ui_theme_to_settings()); a greyscale screen has no such
   settings, but its own, as above */
#ifdef HAVE_LCD_COLOR
#define UI_SETTINGS_TEXT           global_settings.fg_color
#define UI_SETTINGS_GROUND         global_settings.bg_color
#define UI_SETTINGS_SELECTOR_START global_settings.lss_color
#define UI_SETTINGS_SELECTOR_END   global_settings.lse_color
#define UI_SETTINGS_SELECTOR_TEXT  global_settings.lst_color
#else
#define UI_SETTINGS_TEXT           UI_CLASSIC_TEXT
#define UI_SETTINGS_GROUND         UI_CLASSIC_GROUND
#define UI_SETTINGS_SELECTOR_START UI_CLASSIC_SELECTOR_START
#define UI_SETTINGS_SELECTOR_END   UI_CLASSIC_SELECTOR_END
#define UI_SETTINGS_SELECTOR_TEXT  UI_CLASSIC_SELECTOR_TEXT
#endif
/* Dark Theme, as the screen shows it: never on a greyscale screen, the iPod
   4G's, which keeps its own black on white (ui_theme_to_settings()) whatever
   the setting or Night Mode says */
#ifdef HAVE_LCD_COLOR
#define UI_DARK_THEME global_settings.dark_theme
#else
#define UI_DARK_THEME false
#endif
#define UI_CLASSIC_TEXT_INSET    (5 + UI_CLASSIC_GLASS_INSET)
/* the dark ground, as in themes/tools/make_dark_theme.py */
#define UI_CLASSIC_DARK_GROUND_R 18
#define UI_CLASSIC_DARK_GROUND_G 18
#define UI_CLASSIC_DARK_GROUND_B 20
/* the status line's rows, with the hairline under it, as Now Playing's
   backdrop has them: on the Video 24, a stock 5G's, as the lists' and the
   radio's (themes/tools/make_classic_header.py); on the iPod photo 16, its
   skins' (themes/tools/make_classic_220x176.py) */
#ifdef UI_220X176
#define UI_CLASSIC_STATUS_ROWS   16
#else
#define UI_CLASSIC_STATUS_ROWS   24
#endif
/* the hairline over and under a group's or a section's bar on the status
   line's ground (list_group_ground()), by look: lighter than the status
   line's own, which read too dark between rows, and over the bar too, whose
   light top didn't part it from a white row (the owner, 2026-11-29) */
#define UI_CLASSIC_BAR_LINE      LCD_RGBPACK(180, 188, 196)
#define UI_CLASSIC_BAR_LINE_DARK LCD_RGBPACK(64, 68, 74)

enum ui_colour {
    UI_COLOUR_TEXT,
    UI_COLOUR_GROUND,
    UI_COLOUR_GROUP_TEXT,     /* a group's name and the hints */
    UI_COLOUR_GROUP_BAR,      /* a group's bar, the hint band, a cover's place */
    UI_COLOUR_GROUP_RULE,     /* the hairlines of a group's band, with UI_METRIC_GROUP_BAR 2 */
    UI_COLOUR_VALUE,          /* a value, a year or a number before a name */
    UI_COLOUR_VALUE_SELECTED,
    UI_COLOUR_INITIAL_BOX,    /* Quick Scroll's */
    UI_COLOUR_SCROLLBAR_EDGE,
    UI_COLOUR_SEARCH_SECOND,  /* Search: its grey text */
    UI_COLOUR_SEARCH_FIELD,
    UI_COLOUR_SEARCH_RULE,
    UI_COLOUR_SEARCH_DIM,     /* a letter no name goes on with */
    UI_COLOUR_SELECTOR_START, /* the selected row's, its start and end one for a flat one */
    UI_COLOUR_SELECTOR_END,
    UI_COLOUR_SELECTOR_TEXT,
    UI_COLOUR_QUIET,          /* a chevron on a row not selected, a song's number */
    UI_COLOUR_LEAD,           /* a year or a number before a name */
    UI_COLOUR_BITRATE,        /* Now Playing: the bitrate after the format's name */
    UI_COLOUR_RATING_UNSET,   /* Now Playing: a star not set, in a theme with a tone */
    UI_COLOUR_SPLASH_FILL,    /* a message's plaque and its text, with UI_METRIC_SPLASH_RADIUS */
    UI_COLOUR_SPLASH_TEXT,
    UI_COLOUR_HINT_TEXT,
    UI_COLOUR_HINT_BAND,
    UI_COLOUR_SCROLLBAR_THUMB, /* of a capsule */
    UI_COLOUR_INITIAL_TEXT,   /* Quick Scroll's letter */
    UI_COLOUR_COVER_TILE,     /* a cover's place without a cover, under its note */
    UI_COLOUR_NOTE_TOP,       /* that note, from its top row to its foot */
    UI_COLOUR_NOTE_FOOT,
    UI_COLOUR_ACCENT,         /* a mark before a name, the speaker, Search's caret */
    UI_COLOUR_ROW_RULE,       /* the hairline under a row */
    UI_COLOUR_SWITCH_ON,
    UI_COLOUR_SWITCH_OFF,
    UI_COLOUR_SCROLLBAR_LINE, /* the track of a scrollbar that is a line */
    UI_COLOUR_LYRICS_DIM,     /* lyrics' lines not sung now, with UI_METRIC_LYRICS_DIM */
    UI_COLOUR_RING_TRACK,     /* the disk's ring's part not used, with UI_METRIC_RING_TRACK */
    UI_COLOUR_GROUP_NAME,     /* a group's name on its band, with UI_METRIC_GROUP_BAR 2 */
    UI_COLOUR_SETTINGS_SELECTOR, /* Settings' selected row, with UI_METRIC_SETTINGS_SELECTION */
    /* the one colour of a theme that has a signal (UI_METRIC_SELECTION_SIGNAL):
       the selected row's name, Search's caret and its chosen key, Cover
       Flow's chosen track, the On/Off key's lamp and the volume knob's body
       (Now Playing's lamps are frames of the skin's, by the setting); the
       user's choice of enum ui_signal_colour */
    UI_COLOUR_SIGNAL,
    /* Quick Scroll's letter cut into a key (a skin's picture labelled
       qskey): the shade of its top and left walls, the lit lip of its lower
       right; its floor is UI_COLOUR_INITIAL_TEXT */
    UI_COLOUR_INITIAL_SHADE,
    UI_COLOUR_INITIAL_LIP,
    /* Search's field a recessed slot, with UI_METRIC_SEARCH_KEYS: its
       floor UI_COLOUR_SEARCH_FIELD, its top wall UI_COLOUR_SEARCH_RULE and
       its lit lip under it */
    UI_COLOUR_SEARCH_LIP,
    /* the ticks round the disk's ring, with UI_METRIC_RING_TICKS */
    UI_COLOUR_RING_TICK,
    UI_COLOUR_RING_TICK_MINOR,
    /* the explicit badge after a song's name, with UI_METRIC_EXPLICIT_BADGE;
       the selection's text colour on the selected row */
    UI_COLOUR_BADGE,
    /* the rule over the hints across their band, with UI_METRIC_HINT_RULE 2 */
    UI_COLOUR_HINT_RULE,
    /* a gradient selection's top row and its last, with
       UI_METRIC_SELECTION_LINES (line.c selection_gradient()) */
    UI_COLOUR_SELECTOR_TOP_LINE,
    UI_COLOUR_SELECTOR_FOOT_LINE,
    UI_COLOUR_COUNT
};

enum ui_metric {
    UI_METRIC_ROW_HEIGHT,     /* 0: the list font's cell */
    UI_METRIC_TEXT_INSET,
    UI_METRIC_INITIAL_OPACITY, /* Quick Scroll's box, in sixteenths; by look */
    UI_METRIC_INITIAL_HEIGHT,
    UI_METRIC_INITIAL_MARGIN,
    /* a message (splash): 0 for the ground's colour in a frame, else a
       plaque in its own two colours with corners of this radius and no
       frame, its text this far from its sides, and from its top and foot */
    UI_METRIC_SPLASH_RADIUS,
    UI_METRIC_SPLASH_PAD_X,
    UI_METRIC_SPLASH_PAD_Y,
    /* Now Playing's status line with its hairline, in rows from the top:
       under Cover Colours' Fill a shade of the cover's colour in a theme
       with a tone; and the top of a %Cr cover's room, which stays under it
       (skin_display.c cover_area()) */
    UI_METRIC_STATUS_ROWS,
    /* Cover Flow's tracks: their album's name and artist on the panel's own
       ground with a hairline under them, not in the selected row's colours,
       which made the first track's selection one block with them */
    UI_METRIC_PANEL_HEAD_PLAIN,
    UI_METRIC_CHEVRON_MARGIN,
    UI_METRIC_LEAD_GAP,
    UI_METRIC_VALUE_MARGIN,
    UI_METRIC_VALUE_MARGIN_CHEVRON,
    UI_METRIC_VALUE_GAP,
    /* once a setting's value too long beside its name cut with an ellipsis:
       unread now, as a value always shows whole (menu.c). Kept so that the
       metrics after it keep their numbers, which plugins use */
    UI_METRIC_VALUE_CUT,
    UI_METRIC_HINT_X,
    UI_METRIC_HINT_TOP,
    UI_METRIC_HINT_PITCH,
    /* a row of two lines */
    UI_METRIC_NAME_PART_CUT,
    UI_METRIC_SUBLINE_GAP,
    UI_METRIC_NAME_TEXT_DY,
    UI_METRIC_SUBLINE_TOP_DY,
    UI_METRIC_ROW_COVER_GAP,
    /* an album's header */
    UI_METRIC_HEADER_COVER_TOP,
    UI_METRIC_HEADER_COVER_GAP,
    UI_METRIC_HEADER_TEXT_MARGIN,
    UI_METRIC_HEADER_NAME_TOP,
    UI_METRIC_HEADER_NAME_LEADING,
    UI_METRIC_HEADER_ARTIST_GAP,
    UI_METRIC_HEADER_COUNTS_GAP,
    UI_METRIC_HEADER_FOOT,
    UI_METRIC_HEADER_COVER_RADIUS,
    UI_METRIC_HEADER_COVER_SIZE, /* its cover's side, 0 for 60 */
    UI_METRIC_HEADER_CENTRED, /* an album's header in the middle of its rows' height, not at their top */
    /* the selected row: 0 for a bar of the row's width, else the radius of a
       rounded rectangle inset from the row's sides and, in a row of one
       line, from its top and bottom */
    UI_METRIC_SELECTION_RADIUS,
    UI_METRIC_SELECTION_INSET_X,
    UI_METRIC_SELECTION_INSET_Y,
    UI_METRIC_CHEVRON_ALL,    /* on every row that leads on, not the selected one alone */
    UI_METRIC_CHEVRON_ON_PLAY, /* on the main menu's row that plays, as a stock iPod's Now Playing */
    UI_METRIC_PANE_LEFT,      /* the main menu's pane's first column; 0: where the list beside it ends */
    /* the right end of a row: 0 as Classic lays it out, else where a value
       ends, the chevron's left a pixel before, and the gaps between them */
    UI_METRIC_ROW_RIGHT,
    UI_METRIC_ROW_RIGHT_GAP,
    UI_METRIC_SCROLLBAR_CAPSULE, /* 0 the theme's scrollbar, else a capsule's width in the gutter */
    /* a group's name: 0 small and low in its row; 1 on a bar, as a row's
       name is, of the status line's ground (8a, list_group_ground()) in the
       list's text colour; 2 a band as high as the row with a hairline over
       and under it, the name in the group's font in its middle; 3 no bar,
       the name in the group's font and the theme's accent, low in its row */
    UI_METRIC_GROUP_BAR,
    UI_METRIC_LEAD_COLUMN,    /* the least width of the column of numbers before names, 0 for none */
    UI_METRIC_SUBLINE_INK,    /* a second line starts where its name's ink does, not its cell */
    /* a line of a pixel over the hints: 1 as wide as their text, in
       UI_COLOUR_SEARCH_RULE; 2 across their band, in UI_COLOUR_HINT_RULE */
    UI_METRIC_HINT_RULE,
    UI_METRIC_ROW_TEXT_DY,    /* a name's shift from the middle of a row of one line */
    UI_METRIC_COVER_RADIUS,   /* Now Playing's covers' corners, 0 for square */
    UI_METRIC_ROW_COVER_RADIUS, /* a row's cover's or tile's corners, 0 for square */
    /* a hairline under each row not selected, from its name's start; 2
       under each row of two lines alone, as a stock iPod classic's */
    UI_METRIC_ROW_RULE,
    UI_METRIC_SCROLLBAR_LINE, /* the scrollbar a line of a pixel on a track, so far from the list's end */
    UI_METRIC_SWITCHES,       /* On and Off at the row's end: 1 Modern's switch, 2 Dieter's
                                 key with its lamp (line_draw_switch()) */
    UI_METRIC_ACCENT_MARKS,   /* the speaker and the marks before names in the accent */
    UI_METRIC_MENU_MARKS,     /* Music's rows each with its mark */
    UI_METRIC_SEARCH_RADIUS,  /* Search's field's corners where the selection has none: its shapes as a rounded theme's */
    UI_METRIC_LYRICS_DIM,     /* lyrics' other lines in the theme's grey, not half way to the ground */
    /* the selected row a bar of one colour with everything on it in the
       selection's text colour: the marks before a name and the speaker too,
       the scrollbar's thumb beside it, a ring round a switch; no hairline
       over it */
    UI_METRIC_SELECTION_INK,
    UI_METRIC_PLAYING_SUBLINE, /* the playing song's second line in the accent */
    /* a list with covers: where its covers stand from the list's edge, and
       its rows without one start there too; 0 for the text's inset */
    UI_METRIC_ROW_COVER_INSET,
    UI_METRIC_RING_TRACK,     /* the disk's ring's track in the theme's colour, not the ground's */
    /* with UI_METRIC_ROW_RIGHT: the chevron's right edge so far from the
       row's end, nearer than UI_METRIC_CHEVRON_MARGIN, and the value beside
       it as much nearer; 0 for that margin */
    UI_METRIC_CHEVRON_INSET,
    /* the selected row of Settings' lists (LIST_SELECTION_SETTINGS) in
       UI_COLOUR_SETTINGS_SELECTOR, its name in the accent and everything else
       on it as on a row not selected; the other lists keep the theme's */
    UI_METRIC_SETTINGS_SELECTION,
    /* with UI_METRIC_SCROLLBAR_CAPSULE: the least columns between the
       selection's end and the capsule while it shows, the rows narrower for
       them (list.c); 0 for those the selection's inset leaves */
    UI_METRIC_SCROLLBAR_GAP,
    /* once the selected row's dot in UI_COLOUR_SIGNAL in the left margin, so
       far from the list's edge: no theme has it now (Dieter's selected name
       is in that colour, UI_METRIC_SELECTION_SIGNAL). Kept, unread, so that
       the metrics after it keep their numbers, which plugins use */
    UI_METRIC_SELECTION_DOT,
    /* with UI_METRIC_GROUP_BAR 0, a hairline in UI_COLOUR_GROUP_RULE on a
       group's last row, under its name, which stands this many rows over
       it, from the text's inset to as far from the list's end */
    UI_METRIC_GROUP_HAIRLINE,
    /* with UI_METRIC_SCROLLBAR_LINE, its thumb this wide across the line,
       0 for a pixel */
    UI_METRIC_SCROLLBAR_THUMB_W,
    /* the main menu's pane a recess: its left wall's shadow over the cover
       in it, its first column so many percent to black, its second half
       that; 0 for none */
    UI_METRIC_PANE_SHADE,
    /* the disk's ring (%nR) in a printed scale of 60 ticks, majors at the
       quarters, in UI_COLOUR_RING_TICK and UI_COLOUR_RING_TICK_MINOR
       (dieter_glyphs.h): its viewport as large as they are */
    UI_METRIC_RING_TICKS,
    /* Search's field a recessed slot and its letters on round keys
       (dieter_glyphs.h, music_search.c) */
    UI_METRIC_SEARCH_KEYS,
    /* a message's plaque's top row between its corners so many percent to
       white, a lit edge; 0 for none */
    UI_METRIC_SPLASH_HIGHLIGHT,
    /* the covers of Now Playing and of the main menu's pane behind glass in
       their windows (cover_glass(), dieter_glyphs.h's tables) */
    UI_METRIC_COVER_GLASS,
    /* the selected row's name, and a setting's value beside it, in
       UI_COLOUR_SIGNAL on its band; its subline in its own tone */
    UI_METRIC_SELECTION_SIGNAL,
    /* Settings' rows each two lines tall, the list's one height, as an
       album's: the name over the whole width, a value under it in the
       second line's grey, On or Off too where the theme has no switch; a
       switch at the right margin in the middle of the row, a row without a
       value its name alone in its middle (menu.c). No theme has them now:
       the iPod photo's Settings went to rows of one line, as the Video's */
    UI_METRIC_SETTINGS_TWO_LINES,
    /* the list's shadow over the main menu's pane, as a stock iPod classic's
       (menu_cover.c): percent of stock's strength; 0 for none. In the
       backdrops under the pane (themes/tools/make_pane_shadow.py), and by
       the firmware over all that is drawn on them, last, as the screen goes
       to the display. Classic's alone */
    UI_METRIC_PANE_SHADOW,
    /* 1: an explicit song's name has the explicit badge after it in lists
       and Now Playing (line.c), in UI_COLOUR_BADGE, with Explicit Badge on,
       where its font's capitals are as tall as the screen's badge or taller
       (explicit_badge.h); 0 for none */
    UI_METRIC_EXPLICIT_BADGE,
    /* 1: no pane beside the menus, every list across the screen
       (menu_theme_wide()), and none of the pane's cover's memory taken
       (menu_cover.c): Classic (5G)'s */
    UI_METRIC_NO_PANE,
    /* 1: an album's name in its header (album_header.c) in a line, cut with
       "…" where it doesn't fit, as a stock 5G cuts its lines, the header
       then always three rows: Classic (5G)'s; 0 for a line or two */
    UI_METRIC_HEADER_ONE_LINE,
    /* 1: a row of one line's value and lead (its number) moved with its
       name by UI_METRIC_ROW_TEXT_DY (line.c), on the name's line: Classic
       (5G)'s, its songs' numbers and lengths and its settings' values on
       their names' baseline; 0 in the row's middle, the name alone moved */
    UI_METRIC_VALUES_WITH_NAME,
    /* 1: the band of hints under the rows across the whole width, the
       scrollbar ending with the rows while it shows, as Classic (5G)'s;
       0 beside the scrollbar, which goes on down beside it (list.c) */
    UI_METRIC_HINT_WIDE,
    /* 1: the scrollbar's thumb as a stock 5G's, its rows a little lighter
       and darker in turn over 11 rows, and 3 px long at least; 0 as long
       as the track is wide at least */
    UI_METRIC_SCROLLBAR_RIPPLE,
    /* Quick Scroll's box (line.c) at least this wide, its letter in its
       middle by the letter's ink, an odd width's extra column left of the
       middle, as 1.3's; 0 as wide as it is high at least, the letter by its
       advance */
    UI_METRIC_INITIAL_WIDTH,
    UI_METRIC_INITIAL_RADIUS, /* its corners' radius, 1 to 15; 0 for 11 */
    UI_METRIC_INITIAL_FLAT,   /* 1: its rows one tone, no lit top or dark foot */
    /* 1: a gradient selection's rows dithered to the screen's colours by a
       4x4 ordered dither, each pixel by its place on the screen (line.c),
       as a stock 5G's: Classic (5G)'s; 0 each row one colour */
    UI_METRIC_SELECTION_DITHER,
    /* 1: About a list as a stock 5G's (about_screen.c), the iPod's name in
       its first row, then a row a figure, the wheel scrolling it: Classic
       (5G)'s; 0 its cards */
    UI_METRIC_ABOUT_LIST,
    /* 1: the USB and charging screens as a stock 5G's, on the look's ground
       (white in the light one) under its title bar (classic5g_power.c):
       Classic (5G)'s; 0 the theme's own (usb_screen.c, classic_power.c) */
    UI_METRIC_POWER_5G,
    /* 1: Cover Flow opening from a list beside the pane with the doors
       (transition_open()), as such a list opens any screen of the whole
       width (transition.c's doors_edge()): every theme's, on either screen;
       0 without them. The iPod photo's main menu opens its screens with the
       doors without it. Cover Flow itself is a stock iPod's whatever this
       is: its covers in a stock iPod's poses and motion, under the title bar
       of the theme's skin, their names in the UI font at a stock 2.0.5's
       places (pictureflow.c) */
    UI_METRIC_COVERFLOW_STOCK,
    /* 1: Settings > Brightness as a stock 5G's, Now Playing's bar between
       the two suns across the middle, with no text (brightness_strip.c,
       classic5g_brightness_art.h): Classic (5G)'s on the Video; 0 laid out
       as Volume Limit */
    UI_METRIC_BRIGHTNESS_5G,
    /* the lyrics' lines' pitch: the larger of this and their font's height
       (lyrics.c): Classic (5G)'s 20 on the Video, a stock 5G's, in a font
       of 19; 0 the font's height */
    UI_METRIC_LYRICS_PITCH,
    /* 1: Select in Now Playing cycles through the views in a stock 5G's
       order with 1.3, the scrubber, the large cover, the lyrics, the rating
       (wps.c next_display_mode()): Classic (5G)'s; 0 the scrubber, the
       rating, the large cover, the lyrics */
    UI_METRIC_NP_ORDER_5G,
    /* 1: a gradient selection between two lines, as a stock iPod
       classic's: its top row in UI_COLOUR_SELECTOR_TOP_LINE, its last in
       UI_COLOUR_SELECTOR_FOOT_LINE, the gradient on the rows between
       (line.c selection_gradient()): Classic's; 0 as Classic (5G)'s, its
       top row the gradient's dark end, none at its foot */
    UI_METRIC_SELECTION_LINES,
    /* 1: the main menu's pane shows the skin's cover at the skin's size
       alone: none of the pane's crisp cover's memory nor Moving Cover's
       frames are taken (menu_cover.c), and Display has no Moving Cover row:
       every theme's with the pane, whose Now Playing pane has the skin's
       cover as Classic's, a small one on the 320x240 screen, one 110 px
       across the pane's top on the iPod photo */
    UI_METRIC_PANE_PLAIN_COVER,
    /* 1: the capsule a stock iPod classic's thumb over the rows, which keep
       their width: 1 px from the list's end, at least 38 px, its ends round;
       it shows as a list opens or its selection moves, stays 0.42 s, then
       fades away in 0.45 s, and none beside a pane (list.c): Classic's,
       whose Scrollbar row has kinds (scrollbar_look); with its 5G kind the
       theme reads 0 for this and the capsule, and has its table's bar. 0
       the capsule stays */
    UI_METRIC_SCROLLBAR_FADE,
    /* 1: the radio's screen as a stock iPod classic's (radio_skin.c):
       "MHz" closer to the digits, a mirrored reflection of both under them
       with a faint shadow at their foot, and the dial a tick each MHz on a
       dotted line, numbered under it, the needle the dial's whole height:
       Classic's; 0 RockWheel's */
    UI_METRIC_RADIO_7G,
    /* 1: Now Playing's lines that scroll (the skin's %s) scroll as a stock
       5G's title with 1.3: forward, the text again 27 px after its end, 4 px
       every 141 ms, still for 5 s at its start and after each pass
       (skin_render.c np_marquee); Classic (5G)'s. 0 at Scroll Speed's pace */
    UI_METRIC_NP_MARQUEE,
    /* 1: the band of hints as a stock iPod classic's Settings pane: its
       slate down the band's rows, the list's shadow over its top
       (classic7g_hint_art.h), the text in UI_COLOUR_HINT_TEXT and each line
       centred (list.c list_draw_hint()): Classic's, the same in both
       looks. 0 the band in UI_COLOUR_HINT_BAND, its lines from
       UI_METRIC_HINT_X */
    UI_METRIC_HINT_PANE,
    /* Now Playing's views slide as a stock iPod's (wps.c view_slide(),
       transition.c transition_begin_view()), the old one out to the left as
       the new one comes in from the right: 1 a 5G's with 1.3, in 300 ms,
       slow at both ends; 2 a classic's with 2.0.5, in 270 ms, slowing to
       its end. In both the volume's strip comes and goes at once, gone at
       its time (wps.c view_wait()). The bar's views (the bar, the
       scrubber, the stars, the speeds) slide the rows from
       UI_METRIC_NP_STRIP_TOP down, what the skin draws over its backdrop
       moving and the backdrop, a cover's reflection in it, staying; the
       large cover's and the lyrics' all from UI_METRIC_NP_PAGE_TOP down,
       under the title bar. 0 the views change at once */
    UI_METRIC_NP_SLIDE,
    UI_METRIC_NP_STRIP_TOP,
    UI_METRIC_NP_PAGE_TOP,
    /* 1: a list's rows down to its foot, as a classic's with 2.0.5: the
       pixels left under the rows that fit go one each to the first rows, at
       their top (gui/bitmap/list.c), 220 px as four rows of 25 and five of
       24. 0 for rows all of one height */
    UI_METRIC_ROW_SPREAD,
    UI_METRIC_COUNT
};

enum ui_font {
    UI_FONT_LIST,
    UI_FONT_HINT,
    UI_FONT_LEAD,
    UI_FONT_VALUE,
    UI_FONT_SUBLINE,
    UI_FONT_HEADER_ARTIST,
    UI_FONT_HEADER_COUNTS,
    UI_FONT_MENU_VALUE,   /* a setting's value at the right of its row */
    UI_FONT_GROUP,        /* a group's name */
    UI_FONT_INITIAL,
    /* a theme's own, NULL for the list's: found by their files, which the
       theme's skin loads */
    UI_FONT_HEADER_NAME,  /* an album's name over its songs */
    UI_FONT_COUNT
};

#define UI_SCROLLBAR_THUMB_STEPS 10

/* The colours of a theme with a tone, as its user chooses among them.
   Multicolor, first as in macOS, is a colour a section (enum ui_section) */
enum ui_tone_colour {
    UI_TONE_MULTICOLOR,
    UI_TONE_RED, UI_TONE_YELLOW, UI_TONE_GREEN, UI_TONE_TEAL, UI_TONE_BLUE,
    UI_TONE_PURPLE, UI_TONE_PINK, UI_TONE_ORANGE, UI_TONE_DESERT,
    UI_TONE_OLIVE, UI_TONE_GLACIER, UI_TONE_DEEP_BLUE, UI_TONE_BURGUNDY,
    UI_TONE_COUNT
};
#define UI_TONE_DEFAULT UI_TONE_MULTICOLOR

/* Classic's colours, as its user chooses among them, macOS's accent colours:
   Multicolor first, as in macOS, a colour a section as Neo's; its own blue
   as the default; the Appearance pane's Pink, not systemPink, which is
   nearly Red; after it Hot Pink, a vivid one of its own, for a pink case.
   The setting is read and written by name, so a colour's number may move */
enum ui_accent_colour {
    UI_ACCENT_MULTICOLOR,
    UI_ACCENT_BLUE, UI_ACCENT_PURPLE, UI_ACCENT_PINK, UI_ACCENT_HOT_PINK,
    UI_ACCENT_RED, UI_ACCENT_ORANGE, UI_ACCENT_YELLOW, UI_ACCENT_GREEN,
    UI_ACCENT_GRAPHITE,
    UI_ACCENT_COUNT
};
#define UI_ACCENT_DEFAULT UI_ACCENT_BLUE

/* Dieter's signal colours, as its user chooses among them, each with a light
   and a dark look's value (ui_theme.c) */
enum ui_signal_colour {
    UI_SIGNAL_ORANGE, UI_SIGNAL_RED, UI_SIGNAL_YELLOW, UI_SIGNAL_GREEN,
    UI_SIGNAL_COUNT
};
#define UI_SIGNAL_DEFAULT UI_SIGNAL_ORANGE

/* What the screen shown belongs to, as an app on a Mac: Multicolor gives each
   its own colour. The first three are the database's kinds of track
   (tagcache.h): Music's lists, Cover Flow, Search and Playlists, and Now
   Playing with a song; Podcasts' and Audiobooks' lists, and Now Playing with
   one of theirs. The main menu, Settings, Extras, Photos and the rest are
   the system's */
enum ui_section {
    UI_SECTION_MUSIC, UI_SECTION_PODCASTS, UI_SECTION_AUDIOBOOKS,
    UI_SECTION_SYSTEM,
    UI_SECTION_COUNT
};

/* a scrollbar's colours measured, a column each, inner to outer, in 8-bit
   parts: its track's and its thumb's (Classic (5G)'s, a stock 5G's) */
struct ui_scrollbar_steps {
    unsigned char track[UI_SCROLLBAR_THUMB_STEPS][3];
    unsigned char thumb[UI_SCROLLBAR_THUMB_STEPS][3];
};

struct ui_theme_look {
    const char *skin;      /* the base name of its .wps, .sbs and .fms */
    const char *backdrop;
    unsigned colour[UI_COLOUR_COUNT];
    /* with selector_bevel, the selected row's top row this many percent of
       the way to white, and its last two rows to black, the one before the
       last first, which a 0 leaves as it is; all 0 for Classic's, a stock
       iPod's: its top row a line of the gradient's dark end, no edge at the
       foot (line.c selection_gradient()) */
    signed char bevel[3];
    /* the scrollbar's track, inner then outer, in 8-bit parts: the columns
       between are worked out from these, not from the screen's colours */
    unsigned char scrollbar_track[2][3];
    short initial_opacity;
    /* or its columns' measured colours, which the scrollbar takes instead of
       scrollbar_track and the theme's scrollbar_thumb; NULL for none */
    const struct ui_scrollbar_steps *scrollbar_steps;
};

/* Now Playing's cover turned with Angled Cover (skin_display.c draw_cover()):
   of 256, the left edge's height to the space's, the right edge's to the
   left one's, and how wide it is turned to the left edge's height; in
   pixels, the left edge out of the space towards the screen's edge and its
   middle below the space's; in 16ths of a pixel, the right edge's middle
   below the left one's */
struct ui_cover_angle {
    short near, far, width;
    short left, drop;
    short slope;
};

struct ui_theme {
    struct ui_theme_look look[2]; /* light, dark */
    const char *list_font; /* the name the "font" setting has for font[UI_FONT_LIST] */
    bool selector_bevel;
    bool cover_colours;    /* Now Playing's, drawn as Classic's are */
    /* (a missing cover's note is one of the surfaces below, not of the glyphs:
       it takes the hue at its own lightness) */
    /* The theme is never plain. The colour its user chose lies as a
       cover on its flat surfaces, on every screen: the ground, the selected
       row, fields, tiles, hairlines, a bar's track; texts and glyphs stay.
       Without Tinted Background only on the selected row, the rest in
       neutral greys */
    bool cover_tone;
    bool flat_cover;       /* Now Playing's cover is never turned: no Angled Cover row */
    /* Now Playing's progress bar has no reflection under it: its whole
       picture is its body, and the cover's colours give it none */
    bool flat_bar;
    /* Angled Cover is a setting of its own, angled_cover_7g, on at first as
       a stock iPod classic turns the cover: its row in the other's place */
    bool own_angled_cover;
    /* how its cover is turned; NULL for skin_display.c's default */
    const struct ui_cover_angle *cover_angle;
    /* its Music pane shows the albums' pictures one after another
       (menu_slideshow.h), the memory of two taken with the theme */
    bool pane_slideshow;
    /* a slide between a list beside the pane and one of the whole width
       splits there as a stock iPod classic's (transition.c) */
    bool split_slide;
    /* Classic's Colour on the theme's own blues, by look, not on Classic
       (5G)'s selection (ui_theme.c accent_update()): Classic's */
    bool accent_own;
    const char *font[UI_FONT_COUNT]; /* files, with their folder */
    short metric[UI_METRIC_COUNT];
    unsigned scrollbar_thumb[UI_SCROLLBAR_THUMB_STEPS]; /* across it */
};

const struct ui_theme *ui_theme_current(void);
/* the theme is a stock iPod's look, Classic or Classic (5G), which share
   what isn't in the table: All Songs' sections and their names' ground,
   the equalizer's layout, and the screens of About, the volume's limit,
   the brightness and the power */
bool ui_theme_classic_family(void);
/* the theme takes Classic's Colour row and its colours: Classic (5G), and
   Classic on its own blues (accent_own) */
bool ui_theme_classic_colour(void);
/* the rows of the status line with its hairline, as the theme's backdrop
   has them, which a group's name's bar takes its ground from in the
   Classic family, and Now Playing's cover colours their
   status bar (cover_palette.c): UI_METRIC_STATUS_ROWS where the theme
   has it, else Classic's (UI_CLASSIC_STATUS_ROWS) */
int ui_theme_status_rows(void);
/* of the current theme, or of its look by Dark Theme as it is now */
const struct ui_theme_look *ui_theme_look(bool dark);
/* Whether the look shown is a dark one, its ground dark (as list.c tells
   it): with Dark Theme on, or in Night Mode's hours, as every theme has a
   dark look. What is drawn light on dark, or takes a dark set of colours,
   asks this;
   which of the theme's looks is shown goes by Dark Theme (ui_theme_look()) */
bool ui_theme_dark(void);
unsigned ui_colour(enum ui_colour role);
int ui_metric(enum ui_metric metric);
const char *ui_font_file(enum ui_font role);
/* Cover Colours as the theme takes the setting's value: Off in a theme that
   takes nothing from the cover */
int ui_theme_cover_colours(int mode);
/* A text's or a mark's colour in a skin, as it is now: in a theme with a
   tone the skins' dense grey (small text; UI_COLOUR_VALUE), second grey
   (the disk's ring, a bar's fill; UI_COLOUR_NOTE_TOP) and the look's
   UI_COLOUR_ACCENT (Now Playing's artist) are names for the tone's colours
   of them, else as given. A skin's text that is to stay grey has a grey of
   its own (the clock: make_neo_theme.py's CLOCK). Classic's blue is in
   Classic's colour, and Dieter's orange, its signal colour as the skins
   have it, in the one set (Pitch's mark, %kp) */
unsigned ui_theme_skin_text(unsigned colour);
/* Neo's large signs' paint (apps/gui/glass.c), the storage ring's arc's: the
   selected row's colour, in the tone of the screen it is on (a section's,
   Now Playing's cover's); in Now Playing's Fill the note's colour */
unsigned ui_theme_sign_paint(void);
/* A surface's colour (a ground, a fill, a hairline) as it is now: in the
   tone of a theme that has one, else as given */
unsigned ui_theme_surface(unsigned colour);
/* the same for a surface of Now Playing's status line, a shade of the
   ground under Cover Colours' Fill */
unsigned ui_theme_status_surface(unsigned colour);
/* the ground as the look's table has it, for a skin being read */
unsigned ui_theme_plain_ground(void);
/* The user's colour, one of enum ui_tone_colour, and whether it tints the
   surfaces and small text too or only the selection and the marks (Tinted
   Background): the settings' values as they are taken, at boot and on
   Select. In a theme with a tone the tables are made, one a section for
   Multicolor, and the skins' viewports set, and the screen is to be drawn
   again whole: nothing is loaded */
void ui_theme_set_colour(int colour, bool tinted);
/* that colour as a mark beside its name in the list of them, by look: a
   quarter of it, 0 the top left one and the rest clockwise, which are
   Multicolor's sections' colours and a colour's own */
unsigned ui_theme_colour_swatch(int colour, int quarter);
/* The section of the screen about to be drawn (enum ui_section), set before
   it is: by the main menu's screens, the lists as they open a level, Cover
   Flow, and Now Playing by its track. Under Multicolor its colours are the
   section's, made beforehand: true if they changed, and the skins' viewports
   are set, the status line is to be drawn whole and the lists' viewports
   anew; with status_line, a screen under the status line's skin, its ground
   round the lists cleared in the new tint. Now Playing's tone by a cover
   stays until it goes (a negative hue, ui_theme_cover_tone()): it goes to
   the section's. Classic's Multicolor changes its colour alone: its
   selection, which the lists take as they draw, and its pictures, the
   status line drawn whole */
bool ui_theme_set_section(int section, bool status_line);
/* the section changes the colours: Multicolor, in a theme with a tone or
   in Classic */
bool ui_theme_multicolor(void);
/* Classic's colour, one of enum ui_accent_colour: the setting's value as it
   is taken, at boot and on Select. In a theme that takes it the selection
   and the rest (ui_theme_accent()) are in it from now, and the screen is to
   be drawn again whole: nothing is loaded */
void ui_theme_set_accent(int colour);
/* that colour as a mark beside its name in the list of them, by quarters as
   ui_theme_colour_swatch(): the middle of its selection, in Classic its
   own selection's in the look shown */
unsigned ui_theme_accent_swatch(int colour, int quarter);
/* Whether the theme is in a colour of Classic's other than its own blue:
   the pictures of its skins that take it (%xA, Now Playing's bar and the
   status line's play glyph) are drawn in it, by ui_theme_accent() */
bool ui_theme_accent_shown(void);
/* A setting's value beside its name (menu_value_colour()), in the theme's
   colour: in Classic a stock classic's blue in its Colour (UI_COLOUR_ACCENT,
   accent_update()); in Classic (5G) black, as a stock 5G's; Dieter's
   signal colour; and in Modern and Neo, UI_COLOUR_ACCENT: Modern's pink
   and the tint of Neo's tone. The iPod 4G's Classic its look's value
   colour (UI_COLOUR_VALUE) */
unsigned ui_theme_settings_value(void);
/* Search's caret in a dark look of the Classic family or Neo, on its field
   (music_search.c draw_field()): the selection's darker end hardly shows
   there, so a lighter tone of the selection's own, as legible on the field
   as Classic's blue #5A9AEF on Classic Dark's (the owner, 2026-12-07) */
unsigned ui_theme_dark_caret(unsigned field);
/* Dieter's signal colour, the setting's value as it is now, for the look
   shown, light or dark (ui_theme_dark()): what UI_COLOUR_SIGNAL is */
unsigned ui_theme_signal(void);
/* that colour as a mark beside its name in the list of them (quarter as
   ui_theme_colour_swatch(), all four the same) */
unsigned ui_theme_signal_swatch(int colour, int quarter);
/* the setting changed: the screen is to be drawn again whole, the skins
   choosing their pictures by it */
void ui_theme_signal_changed(void);
#ifdef HAVE_CPU_OVERCLOCK
/* Settings > Overclock's red, its name's and its hint's, on its warning too:
   Dieter's signal red, in every theme, for the look's ground, dark or light
   (ui_theme_dark()) */
unsigned ui_theme_warning(bool dark);
/* and its hint's on Classic's slate pane of hints, the same in both looks:
   a light coral, as the dark ground's red reads there at about 2 to 1 */
unsigned ui_theme_warning_pane(void);
#endif
/* A colour of such a picture in Classic's colour (in Classic as its own
   blues take it), or as it is if it isn't of the blue family; with
   status, in the status line, a pale tint too, which is the status line's
   own and stays */
unsigned ui_theme_accent(unsigned colour, bool status);
/* the scrollbar's thumb across it and its track, inner then outer in 8-bit
   parts, as the theme and its colour have them now */
const unsigned *ui_theme_scrollbar_thumb(void);
const unsigned char (*ui_theme_scrollbar_track(void))[3];
/* or the look's measured columns (scrollbar_steps) in its colour now, which
   come first; NULL for a look without */
const struct ui_scrollbar_steps *ui_theme_scrollbar_steps(void);
/* whether the theme's thumb fades (UI_METRIC_SCROLLBAR_FADE in its table,
   whatever kind Scrollbar has): its Scrollbar row is of the kinds */
bool ui_theme_scrollbar_kinds(void);
/* whether Now Playing's cover is turned: by the theme's own Angled Cover
   where it has one (own_angled_cover), never where its cover is flat */
bool ui_theme_angled_cover(void);
/* whether the theme's Music pane is the slideshow (pane_slideshow) */
bool ui_theme_slideshow(void);
/* whether its slides split at the pane's edge (split_slide) */
bool ui_theme_split_slide(void);
/* Now Playing's tone in a theme that has one: the hue of the playing
   track's cover on the whole screen, its surfaces and small text tinted with
   or without Tinted Background; a negative hue for the user's colour again.
   True if the colours changed: the table is made and the skins' viewports
   set, and the caller draws the screen again whole */
bool ui_theme_cover_tone(int hue);
/* Now Playing under Cover Colours' Fill in a theme with a tone: no hue but
   the colours Classic makes of the cover, as the screen has them. The
   ground; the status line's; a bar's track, which hairlines and a missing
   cover's tile take too; that tile's note, top and foot; the outline of a
   small star not set */
struct ui_theme_fill {
    unsigned ground, status, track, note_top, note_foot, outline;
};
/* the same as ui_theme_cover_tone() for them */
bool ui_theme_cover_fill(const struct ui_theme_fill *fill);
/* Whether a setting's variable is the theme's to set, from the table: its
   value isn't written to config.cfg in a theme other than Classic, so that a
   firmware without that theme reads Classic's */
bool ui_theme_owns(const void *variable);
/* The theme's names, font and colours into the settings, for Dark Theme or not */
void ui_theme_to_settings(bool dark);
/* whether the skins and the list's font the settings name are the theme's,
   of either look */
bool ui_theme_in_settings(void);
/* whether the status line is the theme's own: the status skin and the
   backdrop of one of its looks, not one picked in the file browser */
bool ui_theme_status_own(void);

#endif /* _UI_THEME_H_ */
