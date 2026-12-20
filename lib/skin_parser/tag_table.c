/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2010 Robert Bieber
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
#include <string.h>
#include "tag_table.h"

#define BAR_PARAMS "?[iP][iP][iP][iP]|s*"
/* The tag definition table */
static const struct tag_info legal_tags[] =
{
    /*{type,namelen+1,name\0param,flags}*/
#define TAG(type,name,param,flag) {(type),sizeof(name),(name "\0" param),(flag)}

    TAG(SKIN_TOKEN_ALIGN_CENTER,          "ac", "", 0),
    TAG(SKIN_TOKEN_ALIGN_LEFT,            "al", "", 0),
    TAG(SKIN_TOKEN_ALIGN_LEFT_RTL,        "aL", "", 0),
    TAG(SKIN_TOKEN_ALIGN_RIGHT,           "ar", "", 0),
    TAG(SKIN_TOKEN_ALIGN_RIGHT_RTL,       "aR", "", 0),
    TAG(SKIN_TOKEN_ALIGN_LANGDIRECTION,   "ax", "", 0),

    TAG(SKIN_TOKEN_LOGICAL_IF,            "if", "TS[ITS]|D", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_LOGICAL_AND,           "and", "T*", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_LOGICAL_OR,            "or", "T*", SKIN_REFRESH_DYNAMIC),

    TAG(SKIN_TOKEN_FILE_BITRATE,          "fb", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_CODEC,            "fc", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_FREQUENCY,        "ff", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_FREQUENCY_KHZ,    "fk", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_NAME_WITH_EXTENSION,  "fm", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_NAME,             "fn", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_PATH,             "fp", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_SIZE,             "fs", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_VBR,              "fv", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_DIRECTORY,        "d"  , "I", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_TEXT,             "ft" , "F|[is]", SKIN_REFRESH_STATIC),

    TAG(SKIN_TOKEN_FILE_BITRATE,          "Fb", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_CODEC,            "Fc", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_FREQUENCY,        "Ff", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_FREQUENCY_KHZ,    "Fk", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_NAME_WITH_EXTENSION,  "Fm", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_NAME,             "Fn", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_PATH,             "Fp", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_SIZE,             "Fs", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_VBR,              "Fv", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_FILE_DIRECTORY,        "D"  , "I", SKIN_REFRESH_STATIC),

    TAG(SKIN_TOKEN_IMAGE_PRELOAD,         "xl", "SF|[IP][IP]I", 0|NOBREAK),
    /* this grey image, loaded before, takes the colour of the cover */
    TAG(SKIN_TOKEN_IMAGE_COVER_TINT,      "xC", "S", 0|NOBREAK),
    TAG(SKIN_TOKEN_IMAGE_COVER_KEEP,      "xK", "S", 0|NOBREAK),
    /* this image, loaded before, is a missing cover's note: only its alpha is
       drawn, in the theme's two colours for a note from its top row to its
       foot, as the lists draw theirs; its own colour is not shown */
    TAG(SKIN_TOKEN_IMAGE_NOTE,            "xN", "S", 0|NOBREAK),
    /* this image, loaded before, is a large sign, as Neo's built-in ones
       (apps/gui/glass.h): only its alpha is drawn, in the signs' paint
       (ui_theme_sign_paint()), in the same place as a note */
    TAG(SKIN_TOKEN_IMAGE_GLASS,           "xG", "S", 0|NOBREAK),
    /* this image, loaded before (a bar's by its file's name), is in the
       theme's accent: Classic's blue in its user's colour (ui_theme_accent()) */
    TAG(SKIN_TOKEN_IMAGE_ACCENT,          "xA", "S", 0|NOBREAK),
    TAG(SKIN_TOKEN_IMAGE_PRELOAD_DISPLAY, "xd", "S|[IT]I", 0),
    /* the backdrop while Settings is selected in the main menu; before %X,
       as tags are looked for in this order */
    TAG(SKIN_TOKEN_IMAGE_ABOUT_BACKDROP,  "XS" , "f", SKIN_REFRESH_STATIC|NOBREAK),
    /* and for a screen that takes the whole width */
    TAG(SKIN_TOKEN_IMAGE_WIDE_BACKDROP,   "XW" , "f", SKIN_REFRESH_STATIC|NOBREAK),
    TAG(SKIN_TOKEN_IMAGE_BACKDROP,        "X"  , "f", SKIN_REFRESH_STATIC|NOBREAK),
    TAG(SKIN_TOKEN_IMAGE_DISPLAY,         "x", "SF|II", SKIN_REFRESH_STATIC|NOBREAK),
    TAG(SKIN_TOKEN_IMAGE_DISPLAY_9SEGMENT,"x9", "S", 0),

    TAG(SKIN_TOKEN_VIEWPORT_ENABLE,        "Vd" , "S", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_UIVIEWPORT_ENABLE,      "VI" , "S", SKIN_REFRESH_STATIC),

    TAG(SKIN_TOKEN_VIEWPORT_CUSTOMLIST,    "Vp" , "IC", SKIN_REFRESH_DYNAMIC|NOBREAK),
    TAG(SKIN_TOKEN_VIEWPORT_FGCOLOUR,      "Vf" , "s", SKIN_REFRESH_STATIC|NOBREAK),
    TAG(SKIN_TOKEN_VIEWPORT_BGCOLOUR,      "Vb" , "s", SKIN_REFRESH_STATIC|NOBREAK),
    TAG(SKIN_TOKEN_VIEWPORT_TEXTSTYLE,     "Vs" , "S|s", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_VIEWPORT_GRADIENT_SETUP,"Vg" , "SS|s", SKIN_REFRESH_STATIC|NOBREAK),
    TAG(SKIN_TOKEN_VIEWPORT_DRAWONBG,      "VB" , "", SKIN_REFRESH_STATIC|NOBREAK),

    TAG(SKIN_TOKEN_VIEWPORT_CONDITIONAL,   "Vl" , "S[IP][IP][ip][ip]i", 0),
    TAG(SKIN_TOKEN_UIVIEWPORT_LOAD,        "Vi" , "s[IP][IP][ip][ip]i", 0),
    TAG(SKIN_TOKEN_VIEWPORT_LOAD,          "V"  , "[IP][IP][ip][ip]i", 0),

    TAG(SKIN_TOKEN_BATTERY_PERCENT,       "bl" , BAR_PARAMS, SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_BATTERY_VOLTS,         "bv", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_BATTERY_TIME,          "bt", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_BATTERY_SLEEPTIME,     "bs", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_BATTERY_CHARGING,      "bc", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_BATTERY_CHARGER_CONNECTED, "bp", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_USB_INSERTED,          "bu", "", SKIN_REFRESH_DYNAMIC),

    TAG(SKIN_TOKEN_RTC_PRESENT,           "cc", "", FEATURE_TAG),
    TAG(SKIN_TOKEN_RTC_DAY_OF_MONTH,      "cd", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_DAY_OF_MONTH_BLANK_PADDED, "ce", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_12HOUR_CFG,        "cf", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_HOUR_24_ZERO_PADDED, "cH", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_HOUR_24,           "ck", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_HOUR_12_ZERO_PADDED, "cI", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_HOUR_12,           "cl", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_MONTH,             "cm", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_MINUTE,            "cM", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_SECOND,            "cS", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_YEAR_2_DIGITS,     "cy", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_YEAR_4_DIGITS,     "cY", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_AM_PM_UPPER,       "cP", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_AM_PM_LOWER,       "cp", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_WEEKDAY_NAME,      "ca", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_MONTH_NAME,        "cb", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_DAY_OF_WEEK_START_MON, "cu", "", SKIN_RTC_REFRESH),
    TAG(SKIN_TOKEN_RTC_DAY_OF_WEEK_START_SUN, "cw", "", SKIN_RTC_REFRESH),

    TAG(SKIN_TOKEN_METADATA_ARTIST,       "ia", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_COMPOSER,     "ic", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_ALBUM,        "id", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_ALBUM_ARTIST, "iA", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_GROUPING,     "iG", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_GENRE,        "ig", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_DISC_NUMBER,  "ik", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_TRACK_NUMBER, "in", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_TRACK_TITLE,  "it", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_VERSION,      "iv", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_YEAR,         "iy", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_COMMENT,      "iC", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_EXPLICIT,     "iE", "", SKIN_REFRESH_STATIC),

    TAG(SKIN_TOKEN_METADATA_ARTIST,       "Ia", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_COMPOSER,     "Ic", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_ALBUM,        "Id", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_ALBUM_ARTIST, "IA", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_GROUPING,     "IG", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_GENRE,        "Ig", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_DISC_NUMBER,  "Ik", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_TRACK_NUMBER, "In", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_TRACK_TITLE,  "It", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_VERSION,      "Iv", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_YEAR,         "Iy", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_COMMENT,      "IC", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_METADATA_EXPLICIT,     "IE", "", SKIN_REFRESH_STATIC),

    TAG(SKIN_TOKEN_SOUND_PITCH,           "Sp", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_SOUND_SPEED,           "Ss", "", SKIN_REFRESH_DYNAMIC),

    TAG(SKIN_TOKEN_VLED_HDD,              "lh", "", SKIN_REFRESH_DYNAMIC),

    TAG(SKIN_TOKEN_MAIN_HOLD,             "mh", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_REMOTE_HOLD,           "mr", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_REPEAT_MODE,           "mm", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_PLAYBACK_STATUS,       "mp", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_BUTTON_VOLUME,         "mv", "|D", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_WPS_DISPLAY_MODE,      "mw", "", SKIN_REFRESH_DYNAMIC),
    /* "3 Songs", what a stock iPod shows for the library when nothing plays */
    TAG(SKIN_TOKEN_DB_SONG_COUNT,         "ns", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_PHOTOS_CAPTION,        "nP", "", SKIN_REFRESH_DYNAMIC),
    /* the format and bitrate of the track, at the top left of the viewport */
    TAG(SKIN_TOKEN_FORMAT_BITRATE,        "fB", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_DEVICE_NAME,           "nn", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_DEVICE_NAME_LENGTH,    "nl", "", SKIN_REFRESH_DYNAMIC),
    /* the name, ending in an ellipsis if its viewport is narrower than it */
    TAG(SKIN_TOKEN_DEVICE_NAME_FIT,       "ne", "", SKIN_REFRESH_DYNAMIC),
    /* %nw(1), %nw(2): the track's title, as %?it<%it|%fn>, on two lines of the
       viewport it is drawn in: broken at a space, what is past the second
       line cut at a letter with an ellipsis; never scrolled. An explicit
       song's leaves the room of its badge, which %iE puts there, after its
       last line. %nW(label): set when the title takes both lines in the
       viewport of that label */
    TAG(SKIN_TOKEN_TITLE_LINE,            "nw", "I", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_TITLE_WRAPS,           "nW", "S", SKIN_REFRESH_STATIC),
    /* on a line that doesn't scroll: its text, if wider than the viewport,
       ends at a whole letter with an ellipsis */
    TAG(SKIN_TOKEN_LINE_CUT,              "nx", "", 0),
    /* %ny(n): the line's text n px lower than the middle of its row, higher
       if n < 0, as a title whose viewport can't start above the screen;
       up on the viewport's first line alone, down on a line that ends at
       its foot, where the viewport cuts off what leaves the line's rows
       (skin_render.c), at most 64 px */
    TAG(SKIN_TOKEN_LINE_TEXT_DY,          "ny", "I", 0),
    /* beside Settings in the main menu, as on a stock iPod: "116 GB Free"
       and the bar of what's used */
    TAG(SKIN_TOKEN_DISK_FREE,             "nf", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_DISK_USED,             "nu", BAR_PARAMS, SKIN_REFRESH_DYNAMIC),
    /* the disk's size as text; its use as a ring in the middle of its
       viewport, drawn by the skin's code */
    TAG(SKIN_TOKEN_DISK_TOTAL,            "nT", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_DISK_RING,             "nR", "", SKIN_REFRESH_STATIC),
    /* the volume as a knob turned to it in the middle of its viewport,
       drawn by the theme's code (Dieter's, dieter_glyphs.h) */
    TAG(SKIN_TOKEN_VOLUME_KNOB,           "nK", "", SKIN_REFRESH_DYNAMIC|SKIN_REFRESH_VOLUME),
    /* %nL(speaker,lock): in its viewport the picture of the first label, the
       right speaker, or with the volume at a limit under the most the second's,
       a lock, as a stock iPod has it; the viewport cleared first, so that a
       picture with alpha isn't laid on itself at each step. "-" for no speaker */
    TAG(SKIN_TOKEN_VOLUME_LOCK,           "nL", "sS", SKIN_REFRESH_DYNAMIC|SKIN_REFRESH_VOLUME),
    /* its viewport's corners rounded as the theme rounds a cover of that
       place, in the screen's ground: a tile where a cover is missing */
    TAG(SKIN_TOKEN_ROUND_CORNERS,         "nc", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_MENU_SETTINGS_SELECTED, "LS", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_MENU_WIDE,             "LW", "", SKIN_REFRESH_DYNAMIC),
    /* the volume by the share of the volume bar, as "Volume: 62%", or with
       the limit, if one is set, as "Volume: 62/80%"; %nv(1) the level alone,
       "62%" or "62/80%"; %nv(2) beside the name, "Volume 62%"; Night Mode on */
    TAG(SKIN_TOKEN_VOLUME_PERCENT,        "nv", "|I", SKIN_REFRESH_DYNAMIC|SKIN_REFRESH_VOLUME),
    TAG(SKIN_TOKEN_NIGHT_MODE,            "nN", "", SKIN_REFRESH_DYNAMIC),
    /* The track's kind as iTunesDB has it, %?kk<music|podcast|audiobook>;
       its release date as Podcasts' lists have it, "20 May 2023"; what is
       left of it, "28 min left"; and the speed a podcast or an audiobook
       plays at, "1.25×", nothing at the normal one */
    TAG(SKIN_TOKEN_TRACK_KIND,            "kk", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_TRACK_DATE,            "kd", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_TRACK_TIME_LEFT,       "kl", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_TRACK_SPEED,           "ks", "", SKIN_REFRESH_DYNAMIC),
    /* music's Pitch where it isn't Normal, "85%", for a song; nothing in its
       own view, which shows it */
    TAG(SKIN_TOKEN_TRACK_PITCH,           "kp", "", SKIN_REFRESH_DYNAMIC),
    /* Now Playing's speed view, drawn as the volume's: the value the wheel
       has it at, "Normal", "85%" or "1.5×"; a bar of it, Normal's place
       marked by the image of its option "mark" under it, its rows outside
       the bar's cleared to the backdrop before it is drawn; Dieter's knob
       turned to it, a dot at Normal (the firmware's, as %nK), and the two
       images labelled, slower and faster, at its scale's ends */
    TAG(SKIN_TOKEN_SPEED_VIEW_VALUE,      "kv", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_SPEED_VIEW_BAR,        "kb", BAR_PARAMS, SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_SPEED_VIEW_KNOB,       "kK", "SS", SKIN_REFRESH_DYNAMIC),
    /* the chapter's name, "Chapter 2" and how many there are: texts; drawn
       again with the progress bar */
    TAG(SKIN_TOKEN_CHAPTER_NAME,          "kc", "", SKIN_REFRESH_PLAYER_PROGRESS),
    TAG(SKIN_TOKEN_CHAPTER_NUMBER,        "kn", "", SKIN_REFRESH_PLAYER_PROGRESS),
    TAG(SKIN_TOKEN_CHAPTER_COUNT,         "kt", "", SKIN_REFRESH_PLAYER_PROGRESS),

    TAG(SKIN_TOKEN_PEAKMETER,             "pm", "", SKIN_REFRESH_PEAK_METER),
    TAG(SKIN_TOKEN_PEAKMETER_LEFT,        "pL", BAR_PARAMS, SKIN_REFRESH_PEAK_METER),
    TAG(SKIN_TOKEN_PEAKMETER_RIGHT,       "pR", BAR_PARAMS, SKIN_REFRESH_PEAK_METER),

    TAG(SKIN_TOKEN_PLAYER_PROGRESSBAR,    "pf", "", SKIN_REFRESH_DYNAMIC|SKIN_REFRESH_PLAYER_PROGRESS),
    TAG(SKIN_TOKEN_PROGRESSBAR,           "pb" , BAR_PARAMS, SKIN_REFRESH_PLAYER_PROGRESS),
    TAG(SKIN_TOKEN_VOLUME,                "pv" , BAR_PARAMS, SKIN_REFRESH_DYNAMIC|SKIN_REFRESH_VOLUME),
    TAG(SKIN_TOKEN_TRACK_ELAPSED_PERCENT, "px", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_TRACK_TIME_ELAPSED,    "pc", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_TRACK_TIME_REMAINING,  "pr", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_TRACK_LENGTH,          "pt", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_TRACK_LENGTH,          "Pt", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_TRACK_STARTING,        "pS" , "|D", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_TRACK_ENDING,          "pE" , "|D", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_PLAYLIST_POSITION,     "pp", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_PLAYLIST_PERCENT,      "pP", BAR_PARAMS, SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_PLAYLIST_ENTRIES,      "pe", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_PLAYLIST_NAME,         "pn", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_PLAYLIST_SHUFFLE,      "ps", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_PLAYLIST_SHUFFLE_ALBUMS, "pa", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_PLAYLIST_ELAPSED_PERCENT, "pX", BAR_PARAMS, SKIN_REFRESH_DYNAMIC),

    TAG(SKIN_TOKEN_DATABASE_PLAYCOUNT,    "rp", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_DATABASE_RATING,       "rr", "", SKIN_REFRESH_DYNAMIC),
    /* %rl: a half rating's lamp as it flickers, 1 lit, 2 dim, 3 out
       (rating_lamp.h) */
    TAG(SKIN_TOKEN_DATABASE_RATING_LAMP,  "rl", "", SKIN_REFRESH_DYNAMIC|SKIN_REFRESH_LAMP),
    TAG(SKIN_TOKEN_DATABASE_AUTOSCORE,    "ra", "", SKIN_REFRESH_DYNAMIC),

    TAG(SKIN_TOKEN_REPLAYGAIN,            "rg", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_CROSSFADE,             "xf", "", SKIN_REFRESH_DYNAMIC),

    TAG(SKIN_TOKEN_HAVE_TUNER,            "tp", "", FEATURE_TAG),
    TAG(SKIN_TOKEN_TUNER_TUNED,           "tt", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_TUNER_SCANMODE,        "tm", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_TUNER_STEREO,          "ts", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_TUNER_MINFREQ,         "ta", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_TUNER_MAXFREQ,         "tb", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_TUNER_CURFREQ,         "tf", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_TUNER_RSSI,            "tr", BAR_PARAMS, SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_TUNER_RSSI_MIN,        "tl", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_TUNER_RSSI_MAX,        "th", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_PRESET_ID,             "Ti", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_PRESET_NAME,           "Tn", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_PRESET_FREQ,           "Tf", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_PRESET_COUNT,          "Tc", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_HAVE_RDS,              "tx", "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_RDS_NAME,              "ty", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_RDS_TEXT,              "tz", "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_TUNER_VIEW,            "tv", "", SKIN_REFRESH_DYNAMIC),
    /* %?tu(2.0)<...>: tuned in the last 2 s, by any step, a favourite or the
       search, or searching now: a stock iPod classic shows its dial so */
    TAG(SKIN_TOKEN_TUNER_TUNING,          "tu", "|D", SKIN_REFRESH_DYNAMIC),

    TAG(SKIN_TOKEN_SUBLINE_SCROLL,        "s", "", SKIN_REFRESH_SCROLL),
    TAG(SKIN_TOKEN_SUBLINE_TIMEOUT,       "t"  , "D|d", 0),

    TAG(SKIN_TOKEN_ENABLE_THEME,          "we", "", 0|NOBREAK),
    TAG(SKIN_TOKEN_DISABLE_THEME,         "wd", "", 0|NOBREAK),
    TAG(SKIN_TOKEN_DRAW_INBUILTBAR,       "wi", "", SKIN_REFRESH_STATIC|NOBREAK),

    TAG(SKIN_TOKEN_LOAD_FONT,             "Fl" , "IF|I", 0|NOBREAK),
    /* the cover of the %Cl before it with its reflection under it, and angled
       if the setting says, as Now Playing on a stock iPod has it. With the
       reflection's rows and its strength of 256 at its top, the theme's own:
       only with Angled Cover, its corners square, and plain without, as
       without the tag. A third number, the rows over which it fades as a
       stock iPod classic's does, has it run on under the skin's other
       viewports (skin_display.c draw_cover()) */
    TAG(SKIN_TOKEN_ALBUMART_REFLECT,      "Cr" , "|III", 0|NOBREAK),
    TAG(SKIN_TOKEN_ALBUMART_LOAD,         "Cl" , "[iP][iP][iP][iP]|ss", 0|NOBREAK),
    TAG(SKIN_TOKEN_ALBUMART_DISPLAY,      "Cd" , "", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_ALBUMART_FOUND,        "C" , "", SKIN_REFRESH_STATIC),


    TAG(SKIN_TOKEN_LIST_TITLE_TEXT,       "Lt" , "", SKIN_REFRESH_DYNAMIC),
    /* %Lf(label): set when the screen's title (%Lt) is no wider than the
       viewport of that label, in its font; or when there is no such
       viewport. A theme gives a longer title another place by it */
    TAG(SKIN_TOKEN_LIST_TITLE_FITS,       "Lf" , "S", SKIN_REFRESH_DYNAMIC),
    /* %?LK<the time|the title>: the time once the screen's name has shown
       2 s with Time in Title on, as a stock iPod classic (apps/gui/title_time.c) */
    TAG(SKIN_TOKEN_TITLE_TIME,            "LK" , "", SKIN_REFRESH_DYNAMIC),
    /* %?LP<%Vd(the slideshow)|the pane without>: the main menu's Music or
       Photos pane, as a stock iPod classic's, and the one beside Photos'
       own menu, has its slideshow's picture to show, or for Photos one to
       come, black till it's read (apps/gui/skin_engine/menu_slideshow.c);
       the second for Photos with no photo to come, its icon and count */
    TAG(SKIN_TOKEN_MENU_SLIDESHOW,        "LP" , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_LIST_ITEM_TEXT,        "LT", "|IS",  SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_LIST_ITEM_ROW,         "LR", "",  SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_LIST_ITEM_COLUMN,      "LC", "",  SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_LIST_ITEM_NUMBER,      "LN", "",  SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_LIST_TITLE_ICON,       "Li" , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_LIST_ITEM_ICON,        "LI", "|IS",  SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_LIST_ITEM_CFG,         "Lb" , "Sii|S", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_LIST_ITEM_IS_SELECTED, "Lc" , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_LIST_NEEDS_SCROLLBAR,  "LB", BAR_PARAMS, SKIN_REFRESH_DYNAMIC),

    TAG(SKIN_TOKEN_TOP_QUICKSETTING_NAME,    "QT" , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_TOP_QUICKSETTING_VALUE,   "Qt" , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_RIGHT_QUICKSETTING_NAME,  "QR" , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_RIGHT_QUICKSETTING_VALUE, "Qr" , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_BOTTOM_QUICKSETTING_NAME, "QB" , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_BOTTOM_QUICKSETTING_VALUE,"Qb" , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_LEFT_QUICKSETTING_NAME,   "QL" , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_LEFT_QUICKSETTING_VALUE,  "Ql" , "", SKIN_REFRESH_DYNAMIC),

    /* This uses the bar tag params also but the first item can be a string
     * and we don't allow no params. */
    TAG(SKIN_TOKEN_SETTING,               "St" , "[Sip]|[ip][ip][ip]s*", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_TRANSLATEDSTRING,      "Sx" , "S", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_LANG_IS_RTL,           "Sr" , "", SKIN_REFRESH_STATIC),

    /* HACK Alert (jdgordon): The next two tags have hacks so we could
     * add a S param at the front without breaking old skins.
     * [SD]D <- handled by the callback, allows SD or S or D params
     * [SI]III[SI]|SN <- SIIIIS|S or IIIIS|S
     *  keep in sync with parse_touchregion() and parse_lasttouch() */
    TAG(SKIN_TOKEN_LASTTOUCH,     "Tl" , "|[SD]D", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_TOUCHREGION,   "T"  , "[Sip][ip][ip][ip][Sip]|S*", 0|NOBREAK),
    TAG(SKIN_TOKEN_HAVE_TOUCH,    "Tp", "", SKIN_REFRESH_STATIC),

    TAG(SKIN_TOKEN_CURRENT_SCREEN,"cs", "", SKIN_REFRESH_DYNAMIC),

    TAG(SKIN_TOKEN_HAVE_RECORDING,"Rp"   , "", FEATURE_TAG),
    TAG(SKIN_TOKEN_IS_RECORDING,  "Rr"   , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_REC_FREQ,      "Rf"   , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_REC_ENCODER,   "Re"   , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_REC_BITRATE,   "Rb"   , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_REC_MONO,      "Rm"   , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_REC_SECONDS,   "Rs"   , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_REC_MINUTES,   "Rn"   , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_REC_HOURS,     "Rh"   , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_REC_SIZE,      "RS"   , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_REC_PRERECORD, "RP"   , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_REC_CLIPCOUNT, "Rc"   , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_REC_TRIGGER,   "Rt"   , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_REC_WARNING,   "Rw"   , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_REC_SOURCE,    "Ri"   , "", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_REC_GAIN,      "Rg"   , "", SKIN_REFRESH_DYNAMIC),

    /* Skin variables */
    TAG(SKIN_TOKEN_VAR_SET,       "vs",   "SSi|I", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_VAR_GETVAL,    "vg",   "S", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_VAR_TIMEOUT,   "vl",   "S|D", SKIN_REFRESH_DYNAMIC),

    TAG(SKIN_TOKEN_SUBSTRING,     "ss",   "IiT|s", SKIN_REFRESH_DYNAMIC),
    TAG(SKIN_TOKEN_DRAWRECTANGLE, "dr",   "[IP][IP][ip][ip]|ss", SKIN_REFRESH_STATIC),
    TAG(SKIN_TOKEN_UNKNOWN,       ""  ,   "", 0)
    /* Keep this here to mark the end of the table */
};

/* A table of legal escapable characters */
static const char legal_escape_characters[] = "%(,);#<|>";

/* Searches through the legal escape characters string */
int find_escape_character(char lookup)
{
    const char* current = legal_escape_characters;
    while(*current != lookup && *current != '\0')
        current++;

    if(*current == lookup && *current)
        return 1;
    else
        return 0;
}

/*
 * Finds a tag by name and returns its parameter list, or an empty
 * string if the tag is not found in the table
 */
/* The tags by their first character: finding one is asked for again and again as a
   skin's lines are scanned ahead, and going through the table took most of the parsing */
#define TAG_COUNT (sizeof(legal_tags) / sizeof(legal_tags[0]))
static unsigned short tags_by_first[128]; /* index in the table + 1 */
static unsigned short next_with_first[TAG_COUNT];
static bool tags_indexed = false;

static void index_tags(void)
{
    /* from the end, so that each chain goes in the order of the table */
    for (int i = (int)TAG_COUNT - 1; i >= 0; i--)
    {
        const unsigned char first = legal_tags[i].name[0];
        if (legal_tags[i].param_pos > 1 && first < 128)
        {
            next_with_first[i] = tags_by_first[first];
            tags_by_first[first] = i + 1;
        }
    }
    tags_indexed = true;
}

const struct tag_info* find_tag(const char *name)
{
    /* The longest name in the table that the text starts with */
    const unsigned char first = name[0];
    const struct tag_info *tag = NULL;

    if (!tags_indexed)
        index_tags();
    if (first >= 128)
        return NULL;
    for (int i = tags_by_first[first]; i; i = next_with_first[i - 1])
    {
        const struct tag_info *current = &legal_tags[i - 1];
        if (current->param_pos <= MAX_TAG_LENGTH
            && (!tag || current->param_pos > tag->param_pos)
            && strncmp(current->name, name, current->param_pos - 1) == 0)
            tag = current;
    }
    return tag;
}

