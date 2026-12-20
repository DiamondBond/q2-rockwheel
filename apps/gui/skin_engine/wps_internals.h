/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2007 Nicolas Pennequin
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

 /* This stuff is for the wps engine only.. anyone caught using this outside
  * of apps/gui/wps_engine will be shot on site! */

#ifndef _WPS_ENGINE_INTERNALS_
#define _WPS_ENGINE_INTERNALS_

#include "tag_table.h"
#include "skin_engine.h"
#include "skin_parser.h"
#include "gesture.h"
#ifndef __PCTOOL__
#include "core_alloc.h"
#endif

struct wps_data;

struct skin_stats {
    size_t buflib_handles;
    size_t tree_size;
    size_t images_size;
};

int skin_get_num_skins(void);
struct skin_stats *skin_get_stats(int number, int screen);
#define skin_clear_stats(stats) memset(stats, 0, sizeof(struct skin_stats))
bool skin_backdrop_get_debug(int index, char **path, int *ref_count, size_t *size);

/* Set up skin data from a format buffer (isfile = false)
                       or from skin file (isfile = true) */
bool skin_data_load(enum skinnable_screens skin, enum screen_type screen,
                    struct wps_data *wps_data, const char *buf, bool isfile,
                    struct skin_stats *stats);

/* Timeout unit expressed in HZ. In WPS, all timeouts are given in seconds
   (possibly with a decimal fraction) but stored as integer values.
   E.g. 2.5 is stored as 25. This means 25 tenth of a second, i.e. 25 units.
*/
#define TIMEOUT_UNIT (HZ/10) /* I.e. 0.1 sec */
#define DEFAULT_SUBLINE_TIME_MULTIPLIER 20 /* In TIMEOUT_UNIT's */

/* TODO: sort this mess out */

#include "screen_access.h"
#include "statusbar.h"
#include "metadata.h"

#define TOKEN_VALUE_ONLY 0x0DEADC0D

/* wps_data*/
struct wps_token {
    union {
        char c;
        unsigned short i;
        long l;
        OFFSETTYPE(void*) data;
        void *xdata;
    } value;

    enum skin_token_type type; /* enough to store the token type */
    /* Whether the tag (e.g. track name or the album) refers the
       current or the next song (false=current, true=next) */
    bool next;
};

struct wps_subline_timeout {
    unsigned long next_tick;
    unsigned short hide;
    unsigned short show;
};

char* get_dir(char* buf, int buf_size, const char* path, int level);

struct skin_token_list {
    OFFSETTYPE(struct wps_token *) token;
    OFFSETTYPE(struct skin_token_list *) next;
};

struct gui_img {
    int16_t x;                  /* x-pos */
    int16_t y;                  /* y-pos */
    int16_t num_subimages;      /* number of sub-images */
    int16_t subimage_height;    /* height of each sub-image */
    struct bitmap bm;
    int buflib_handle;
    OFFSETTYPE(char*) label;
    int display;
    int16_t drawn;          /* the subimage last drawn, -1 none: an update of
                               the lamps alone puts what changed on the screen */
    bool loaded;            /* load state */
    bool using_preloaded_icons; /* using the icon system instead of a bmp */
    bool is_9_segment;
    bool dither;
    bool cover_tint;        /* takes the colour of the cover */
    bool cover_keep;        /* its colours are its own in the cover's, as the
                               battery's charge, unless the setting says */
    bool note;              /* a missing cover's note: its alpha alone is
                               drawn, in the theme's colours for a note */
    bool glass;             /* a large sign: its alpha alone is drawn, in the
                               signs' paint, in a note's place (%xG,
                               apps/gui/glass.h) */
    bool accent;            /* in the theme's accent, as Classic's colour has
                               it (%xA) */
};

struct image_display {
    OFFSETTYPE(char*) label;
    OFFSETTYPE(struct wps_token*) token; /* the token to get the subimage number from */
    int16_t subimage;
    int16_t offset; /* offset into the bitmap strip to start */
};

/* %nL: the right speaker's picture, none in a skin without one, and the
   lock's, which takes its place at a volume limit (draw_volume_lock()) */
struct volume_lock {
    OFFSETTYPE(struct gui_img*) speaker;
    OFFSETTYPE(struct gui_img*) lock;
};

/* %kK: the pictures at the speed view's knob's scale's ends */
struct speed_knob {
    OFFSETTYPE(struct gui_img*) slower;
    OFFSETTYPE(struct gui_img*) faster;
};

enum bar_fill_same { FILL_SAME_UNKNOWN, FILL_SAME_YES, FILL_SAME_NO };

struct progressbar {
    enum skin_token_type type;
    bool  follow_lang_direction;
    bool horizontal;
    char setting_offset;
    /* regular pb */
    int16_t x;
    /* >=0: explicitly set in the tag -> y-coord within the viewport
       <0 : not set in the tag -> negated 1-based line number within
            the viewport. y-coord will be computed based on the font height */
    int16_t y;
    int16_t width;
    int16_t height;

    OFFSETTYPE(struct gui_img *) image;
    bool invert_fill_direction;
    bool nofill;
    bool noborder;
    bool nobar;
    /* peak meter bars: fall back at the peak release rate and mark the
     * held peak, as the recording screen's peak meter does */
    bool hold;
    int hold_size;          /* thickness of the held peak, in pixels */
    int level, hold_pos;    /* in units of MAX_PEAK */
    long last_tick, hold_tick;
    OFFSETTYPE(struct gui_img *) slider;
    /* the slider's middle on the end of the fill, as a stock iPod has it,
     * with the bar its whole width: the slider takes half its own width
     * past either end, which the viewport has to leave room for */
    bool slider_centre;
    /* a slider not centred: the fill goes on under it to its middle, the
     * slider drawn over it with its alpha (Dieter's needle, whose line is
     * there), so that the fill meets the line rather than the slider's
     * left edge */
    bool fill_under;
    /* whether the fill's picture is the track's own, of a size and kind
       draw_progressbar() compares (enum bar_fill_same): the pictures don't
       change while the skin is loaded */
    signed char fill_same;

    OFFSETTYPE(struct gui_img *) backdrop;
    const struct settings_list *setting;
    /* shorter by this at each end for a track of 1 h / 10 h or more */
    int16_t inset, inset_long;
    /* the bar draws its times at this y, -1: none */
    int16_t times_y;
    /* the speed view's bar (%kb): an image at Normal's place, its own y
       under the bar's top (option "mark"); NULL: none */
    OFFSETTYPE(struct gui_img *) mark;
};

struct draw_rectangle {
    int16_t x;
    int16_t y;
    int16_t width;
    int16_t height;
    unsigned start_colour;
    unsigned end_colour;
};

struct align_pos {
    char* left;
    char* center;
    char* right;
};

#define WPS_MAX_TOKENS      1150

enum wps_parse_error {
    PARSE_OK,
    PARSE_FAIL_UNCLOSED_COND,
    PARSE_FAIL_INVALID_CHAR,
    PARSE_FAIL_COND_SYNTAX_ERROR,
    PARSE_FAIL_COND_INVALID_PARAM,
    PARSE_FAIL_LIMITS_EXCEEDED,
};
#ifdef HAVE_LCD_COLOR
struct gradient_config {
    unsigned start;
    unsigned end;
    unsigned text;
    int lines_count;
};
#endif

#define VP_DRAW_HIDEABLE    0x1
#define VP_DRAW_HIDDEN      0x2
#define VP_DRAW_WASHIDDEN   0x4
/* these are never drawn, nor cleared, i.e. just ignored */
#define VP_NEVER_VISIBLE    0x8
#ifndef __PCTOOL__
#define VP_DEFAULT_LABEL    -200
#else
#define VP_DEFAULT_LABEL    NULL
#endif
#define VP_DEFAULT_LABEL_STRING "|"
struct skin_viewport {
    struct viewport vp;   /* The LCD viewport struct */
    struct frame_buffer_t framebuf; /* holds reference to current framebuffer */
    OFFSETTYPE(char*) label;
    int16_t parsed_fontid;
    char hidden_flags;
    bool is_infovp;
    unsigned plain_bg;    /* its background as the skin has it: vp's is in the theme's tone */
#if (LCD_DEPTH > 1) || (defined(HAVE_REMOTE_LCD) && (LCD_REMOTE_DEPTH > 1))
    bool output_to_backdrop_buffer;
    bool fgbg_changed;
#ifdef HAVE_LCD_COLOR
    struct gradient_config start_gradient;
#endif
#endif
};
struct viewport_colour {
    unsigned colour;
};

#ifdef HAVE_TOUCHSCREEN
struct touchregion {
    OFFSETTYPE(char*) label;            /* label to identify this region */
    OFFSETTYPE(struct skin_viewport*) wvp;/* The viewport this region is in */
    int16_t x;             /* x-pos */
    int16_t y;             /* y-pos */
    int16_t width;         /* width */
    int16_t height;        /* height */
    int16_t wpad;          /* padding to width */
    int16_t hpad;          /* padding to height */
    bool reverse_bar;        /* if true 0% is the left or top */
    bool allow_while_locked;
    bool user_region;        /* if true this is a user-defined region */
    enum {
        PRESS,               /* quick press only */
        LONG_PRESS,          /* Long press without repeat */
        REPEAT,              /* long press allowing repeats */
    } press_length;
    int action;              /* action this button will return */

    union {                  /* Extra data, action dependant */
        struct touchsetting {
            const struct settings_list *setting; /* setting being controlled */
            union {         /* Value to set the setting to for ACTION_SETTING_SET */
                int number;
                OFFSETTYPE(char*) text;
            } value;
        } setting_data;
        int   value;
    };
    long last_press;        /* last tick this was pressed */
    OFFSETTYPE(struct progressbar*) bar;
};

struct touchregion_lastpress {
    OFFSETTYPE(struct touchregion *) region;
    long timeout;
};
#endif

struct playlistviewer {
    bool show_icons;
    int start_offset;
    OFFSETTYPE(struct skin_element *) line;
};


#ifdef HAVE_ALBUMART

/* albumart definitions */
#define WPS_ALBUMART_NONE           0      /* WPS does not contain AA tag */
#define WPS_ALBUMART_CHECK          1      /* WPS contains AA conditional tag */
#define WPS_ALBUMART_LOAD           2      /* WPS contains AA tag */

#define WPS_ALBUMART_ALIGN_RIGHT    1    /* x align:   right */
#define WPS_ALBUMART_ALIGN_CENTER   2    /* x/y align: center */
#define WPS_ALBUMART_ALIGN_LEFT     4    /* x align:   left */
#define WPS_ALBUMART_ALIGN_TOP      1    /* y align:   top */
#define WPS_ALBUMART_ALIGN_BOTTOM   4    /* y align:   bottom */

/* a %Cr cover's reflection as Classic has it: its rows, and its strength of
   256 at its top, down to none */
#define SKIN_REFLECTION_ROWS  22
#define SKIN_REFLECTION_ALPHA 128
/* the rows of one that fades as a stock iPod classic's, to the screen's
   foot under the cover (%Cr's third number) */
#define SKIN_REFLECTION_ROWS_MAX 80

/* Such a reflection runs on under the skin's other viewports, the times
   and the bar: below the cover it is drawn into the backdrop shown too,
   the skin's or the one in the cover's colours made of it, where that has
   its ground, so that whatever is cleared there shows it (skin_display.c).
   The rows and columns of the screen it is in,
   which pixels of them had the ground's colour as the backdrop was loaded,
   a bit each, and that colour on each row */
struct skin_reflection_strip {
    int16_t x, y, width, height;
    /* the viewport the cover was drawn in, which hides it as it hides */
    int16_t vp_x, vp_y, vp_width, vp_height;
    bool built;     /* the bits read from the backdrop as loaded */
    bool drawn;     /* the backdrop has a reflection in it */
    /* that backdrop the cover's colours' (cover_palette_backdrop()), not
       the skin's own */
    bool tinted;
#if LCD_DEPTH == 16
    fb_data ground[SKIN_REFLECTION_ROWS_MAX];
#endif
    unsigned char mask[SKIN_REFLECTION_ROWS_MAX][(LCD_WIDTH + 7) / 8];
};

struct skin_albumart {
    /* Album art support */
    int16_t x;
    int16_t y;
    int16_t width;
    int16_t height;

    unsigned char xalign; /* WPS_ALBUMART_ALIGN_LEFT, _CENTER, _RIGHT */
    unsigned char yalign; /* WPS_ALBUMART_ALIGN_TOP, _CENTER, _BOTTOM */
    unsigned char state; /* WPS_ALBUMART_NONE, _CHECK, _LOAD */
    bool reflect;        /* with its reflection under it: %Cr */
    /* %Cr(rows, strength): its rows, at most the default's, and its strength
       at the top of 256 (a dark skin's stronger); %Cr(rows, strength, fade):
       at most SKIN_REFLECTION_ROWS_MAX, fading over fade rows as a stock
       iPod classic's, else 0 for a fade to its foot */
    unsigned char reflect_rows, reflect_alpha, reflect_fade;
    OFFSETTYPE(struct skin_reflection_strip *) strip;

    int draw_handle;
};
#endif


struct line {
    unsigned update_mode;
};

struct line_alternator {
    int current_line;
    unsigned long next_change_tick;
};

struct conditional {
    int last_value;
    OFFSETTYPE(struct wps_token *) token;
};

struct logical_if {
    OFFSETTYPE(struct wps_token *) token;
    enum {
        IF_EQUALS, /* == */
        IF_NOTEQUALS, /* != */
        IF_LESSTHAN, /* < */
        IF_LESSTHAN_EQ, /* <= */
        IF_GREATERTHAN, /* > */
        IF_GREATERTHAN_EQ /* >= */
    } op;
    struct skin_tag_parameter operand;
    int num_options;
};

struct substring {
    int16_t start;
    int16_t length;
    bool expect_number;
    OFFSETTYPE(struct wps_token *) token;
};

struct listitem {
    bool wrap;
    int16_t offset;
};

struct listitem_viewport_cfg {
    struct wps_data *data;
    OFFSETTYPE(char *)   label;
    int16_t     width;
    int16_t     height;
    int16_t     xmargin;
    int16_t     ymargin;
    bool    tile;
    struct skin_viewport selected_item_vp;
};

#ifdef HAVE_SKIN_VARIABLES
struct skin_var {
    OFFSETTYPE(const char *) label;
    int value;
    long last_changed;
};
struct skin_var_lastchange {
    OFFSETTYPE(struct skin_var *) var;
    long timeout;
};
struct skin_var_changer {
    OFFSETTYPE(struct skin_var *) var;
    int newval;
    bool direct; /* true to make val=newval, false for val += newval */
    int max;
};
#endif

/* wps_data
   this struct holds all necessary data which describes the
   viewable content of a wps */
struct wps_data
{
    int buflib_handle;

    OFFSETTYPE(struct skin_element *) tree;
    OFFSETTYPE(struct skin_token_list *) images;
    OFFSETTYPE(int16_t *) font_ids;
    int16_t font_count;
#ifdef HAVE_BACKDROP_IMAGE
    int16_t backdrop_id;
    int16_t about_backdrop_id;
    int16_t wide_backdrop_id;
    bool use_extra_framebuffer;
#endif

#ifdef HAVE_TOUCHSCREEN
    bool touchscreen_locked;
    OFFSETTYPE(struct skin_token_list *) touchregions;
    struct gesture gesture;
#endif
#ifdef HAVE_ALBUMART
    OFFSETTYPE(struct skin_albumart *) albumart;
    int    playback_aa_slot;
    /* a second album art size from a second %Cl, e.g. for a full screen
     * view; a %Cd draws whichever %Cl came last before it */
    OFFSETTYPE(struct skin_albumart *) albumart2;
    int    playback_aa_slot2;
    /* its slots claimed as the main menu pane's (playback_claim_aa_slot()) */
    bool   aa_pane;
    /* copy of albumart to survive skin resets, used to check if albumart
     * dimensions changed on skin change */
    int16_t last_albumart_width, last_albumart_height;
#endif

#ifdef HAVE_SKIN_VARIABLES
    OFFSETTYPE(struct skin_token_list *) skinvars;
#endif

    /* the longest of its %mv's: Now Playing's volume view shows so long
       after a change of the volume, as the skin has it (wps.c) */
    unsigned short volume_view_ticks;
    bool peak_meter_enabled;
    bool rating_lamp;       /* has %rl, Dieter's flickering half lamp */
    bool wps_sb_tag;
    bool show_sb_on_wps;
    bool wps_loaded;
};

#ifndef __PCTOOL__
static inline char* get_skin_buffer(struct wps_data* data)
{
    if (data->buflib_handle > 0)
        return core_get_data(data->buflib_handle);
    return NULL;
}
#else
#define get_skin_buffer(d) skin_buffer
#endif

/* wps_data end */

/* gui_wps
   defines a wps with its data, state,
   and the screen on which the wps-content should be drawn */
struct gui_wps
{
    struct screen *display;
    struct wps_data *data;
};

/* gui_wps end */

void get_image_filename(const char *start, const char* bmpdir,
                                char *buf, int buf_size);
/***** wps_tokens.c ******/

const char *get_token_value(struct gui_wps *gwps,
                           struct wps_token *token, int offset,
                           char *buf, int buf_size,
                           int *intval);

/* Get the id3 fields from the cuesheet */
const char *get_cuesheetid3_token(struct wps_token *token, struct mp3entry *id3,
                                  int offset_tracks, char *buf, int buf_size);
const char *get_id3_token(struct wps_token *token, struct mp3entry *id3,
                          char *filename, char *buf, int buf_size, int limit, int *intval);
/* whole-playlist progress backing %pX (number and bar forms) */
bool wps_get_playlist_percent(struct mp3entry *id3, unsigned long elapsed_ms,
                              unsigned long *elapsed_s, unsigned long *total_s);
void wps_playlist_percent_enable(void);
void wps_playlist_percent_prepare(void);

#if CONFIG_TUNER
const char *get_radio_token(struct wps_token *token, int preset_offset,
                            char *buf, int buf_size, int limit, int *intval);
#endif

enum skin_find_what {
    SKIN_FIND_VP = 0,
    SKIN_FIND_UIVP,
    SKIN_FIND_IMAGE,
#ifdef HAVE_TOUCHSCREEN
    SKIN_FIND_TOUCHREGION,
#endif
#ifdef HAVE_SKIN_VARIABLES
    SKIN_VARIABLE,
#endif
};
void *skin_find_item(const char *label, enum skin_find_what what,
                     struct wps_data *data);

#if defined(SIMULATOR) || defined(CHECKWPS)
#define DEBUG_SKIN_ENGINE
extern bool debug_wps;
#endif

#endif
