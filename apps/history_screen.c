/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2026 Sergei Sarkisian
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

/* Music > Listening History (plan: ipod-data research/year-stats/report.md,
   section 4, and its mockups): All Time and the years, each a page with its
   minutes in Quick Scroll's large font over its rows (Highlights, the tops,
   Genres, the charts, Mixes), drawn in the theme's list and colours.

   What it reads, from the caches the build made (history_cache.h): a page
   at a time, into the plugins' buffer, which no plugin has while the screen
   is open, as Search keeps its names there while music plays. The entry's
   rows and their collages stay there while the screen is open; any other
   page is read again as it is gone back to. Nothing is allocated; a
   borrower of that buffer meanwhile (plugin_buffer_gen()) has the page read
   again. The build, asked for as the screen opens anew (history_request()),
   takes its own memory on the database's thread, after this screen has
   taken the buffer. */

#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "string-extra.h"
#include "system.h"
#include "kernel.h"
#include "action.h"
#include "audio.h"
#include "playback.h"
#include "font.h"
#include "lcd.h"
#include "lang.h"
#include "language.h"
#include "list.h"
#include "line.h"
#include "menu.h"
#include "misc.h"
#include "playlist.h"
#include "plugin.h"
#include "radio.h"
#include "root_menu.h"
#include "screen_access.h"
#include "settings.h"
#include "statusbar-skinned.h"
#include "tagcache.h"
#include "tagtree.h"
#include "transition.h"
#include "ui_theme.h"
#include "viewport.h"
#include "volume_limit.h"
#include "wps.h"
#include "itunesdb.h"
#include "list_covers.h"
#include "skin_engine/cover_palette.h"
#include "listening_history.h"
#include "history_build.h"
#include "history_cache.h"
#include "history_screen.h"

#ifdef HAVE_LISTENING_HISTORY

/* the mockups' places on the Video; the iPod photo's in its proportions */
#ifdef UI_220X176
#define COLLAGE_MAX 60  /* a page's head: its covers, beside its number */
#define HEAD_EDGE   4
#define HEAD_TOP    4
#define HEAD_GAP    6   /* from the collage to the number */
#define HEAD_FOOT   4
#define EDGE        6   /* the texts and bars from the screen's sides */
#define BAND_H      24  /* Highlights' band */
#define STORY_TOP   8   /* its cover under the band */
#define STORY_GAP   8   /* from the cover to the texts */
#define DOT         5
#define DOT_PITCH   10
#define DOTS_UP     8   /* the dots' top from the screen's foot */
#define AXIS_H      16  /* a chart's labels under its bars */
#define BAR_ROUND   2
#else
#define COLLAGE_MAX 84
#define HEAD_EDGE   6
#define HEAD_TOP    6
#define HEAD_GAP    8
#define HEAD_FOOT   6
#define EDGE        10
#define BAND_H      39
#define STORY_TOP   13
#define STORY_GAP   10
#define DOT         6
#define DOT_PITCH   12
#define DOTS_UP     14
#define AXIS_H      22
#define BAR_ROUND   3
#endif
#define SLIDE       ITUNESDB_SLIDE_SIZE
#define SMALL       HISTORY_ART_SMALL

/* a page's title, an artist's or a genre's name too */
#define NAME_SIZE   64
/* pages over one another at most: Select on a row deeper does nothing */
#define STACK_MAX   10
/* rows of a page of rows that open the others */
#define MENU_ROWS   12
#define VALUE_SIZE  48
/* Mixes' rows at most */
#define MIXES_MAX   64

enum page_kind {
    PG_ENTRY,       /* All Time and the years */
    PG_SCOPE,       /* one of them: its head, and its rows */
    PG_HIGHLIGHTS,  /* its stories, a page each */
    PG_CHART,       /* bars, one chosen */
    PG_SONGS,       /* songs of a section: a top list, a mix */
    PG_ARTISTS,
    PG_ALBUMS,
    PG_GENRES,      /* Genres' rows, or a family row's genres (small) */
    PG_GENRE,       /* a genre: its head and rows */
    PG_BY_YEAR,     /* each year's top genres */
    PG_ARTIST,
    PG_MIXES,
    PG_MILESTONES,
};

enum chart_kind {
    CH_YEARS, CH_MONTHS, CH_HOURS, CH_DECADES, CH_GENRE_YEARS, CH_ARTIST_YEARS,
};

/* What a page of rows that open others has, in its order */
enum menu_row {
    MR_HIGHLIGHTS, MR_YEARS, MR_TOP_SONGS, MR_TOP_ARTISTS, MR_TOP_ALBUMS,
    MR_GENRES, MR_MONTHS, MR_CLOCK, MR_DISCOVERIES, MR_DECADES, MR_MILESTONES,
    MR_MIXES, MR_SHUFFLE, MR_OVER_THE_YEARS, MR_ALBUMS,
};

/* A page as it was opened: what it shows and where it was left */
struct page {
    uint8_t kind;
    uint8_t chart;      /* PG_CHART's */
    uint8_t type;       /* PG_SONGS', PG_ARTISTS' and PG_ALBUMS' section */
    bool small;         /* PG_GENRE: a small genre, by its number (key);
                           PG_GENRES: a family row's genres (key: the row) */
    bool by_artist;     /* PG_SONGS: those of the artist in name, of the
                           scope's top songs */
    uint16_t year;      /* 0: All Time */
    int16_t key;        /* the section's key; a genre's row */
    int16_t sel;        /* the row, bar or story chosen */
    uint32_t genre;     /* PG_GENRE: the genre's key, for Over the Years */
    char name[NAME_SIZE];
};

static struct page stack[STACK_MAX];
static int depth;           /* 0: opened anew */

/* what a page function returns: a GO_TO_ screen, or one of these */
#define P_BACK      (-100)  /* to the page under it */
#define P_OPENED    (-101)  /* a page opened over it */
#define P_AGAIN     (-102)  /* a cache found damaged, and removed: the
                               report asked for again */
#define P_RELOAD    (-103)  /* the plugins' buffer lent meanwhile: the entry
                               read again, the same page drawn again */

/** the plugins' buffer **/

static struct {
    unsigned char *buf;
    size_t size, used;
    size_t kept;            /* the entry's, under every page's */
    unsigned gen;
} mem;

static bool mem_take(void)
{
    if (plugin_is_running())
        return false;
    size_t size;
    unsigned char *buf = plugin_get_buffer(&size);
    if (!buf || size < 64 * 1024)
        return false;
    /* on a word */
    const size_t skip = (4 - ((uintptr_t)buf & 3)) & 3;
    mem.buf = buf + skip;
    mem.size = size - skip;
    mem.used = mem.kept = 0;
    mem.gen = plugin_buffer_gen();
    return true;
}

static void *take(size_t n)
{
    n = (n + 3) & ~(size_t)3;
    if (n > mem.size - mem.used)
        return NULL;
    void *p = mem.buf + mem.used;
    mem.used += n;
    return p;
}

/* a page's own memory again, from the entry's end */
static void page_memory(void)
{
    mem.used = mem.kept;
}

/** little-endian fields **/

static uint32_t le32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t le16(const uint8_t *p)
{
    return p[0] | p[1] << 8;
}

/** sections **/

/* a section read: its entries, so many of row bytes, then its strings */
struct sec {
    uint8_t *e;
    uint32_t n;
    size_t row;
    const char *pool;
    size_t pool_size;
};

static bool sec_read(int year, int type, int key, size_t row, struct sec *s)
{
    memset(s, 0, sizeof(*s));
    s->pool = "";
    if (mem.used + 8 > mem.size)
        return false;
    uint32_t n;
    uint8_t *at = mem.buf + mem.used;
    const ssize_t got = history_cache_section(year, type, key, at,
                                              mem.size - mem.used - 4, &n);
    /* n is the file's: n * row may wrap */
    if (got < 0 || (row && n > (size_t)got / row))
        return false;
    at[got] = '\0'; /* a string cut short ends */
    mem.used += ((size_t)got + 4) & ~(size_t)3;
    s->e = at;
    s->n = n;
    s->row = row;
    s->pool = (const char *)at + n * row;
    s->pool_size = got - n * row;
    return true;
}

static const char *sec_str(const struct sec *s, uint32_t off)
{
    return off < s->pool_size ? s->pool + off : "";
}

static uint8_t *sec_entry(const struct sec *s, uint32_t i)
{
    return s->e + i * s->row;
}

/** text **/

static int font_of(enum ui_font role, int fallback)
{
    const int font = font_find(ui_font_file(role));
    return font >= 0 ? font : fallback;
}

static int list_font(void)
{
    return screens[SCREEN_MAIN].getuifont();
}

/* Quick Scroll's letters, which have the digits and the marks between their
   groups; the list's font while it's away */
static int big_font(void)
{
    return font_of(UI_FONT_INITIAL, list_font());
}

/* the word under a large number (minutes), small and bold, as an album's
   counts under its name */
static int unit_font(void)
{
    return font_of(UI_FONT_HEADER_COUNTS, list_font());
}

static int text_w(int font, const char *s)
{
    int w, h;
    font_getstringsize((const unsigned char *)s, &w, &h, font);
    return w;
}

/* the top of a font's digits under its cell's top, about: a quarter of its
   ascent, as Quick Scroll's letters have them (10 of 42) */
static int digits_dy(int font)
{
    return font_get(font)->ascent / 4;
}

/* their height, to the baseline; a comma's tail goes a quarter of it under */
static int digits_h(int font)
{
    const struct font *pf = font_get(font);
    return pf->ascent - pf->ascent / 4;
}

/* n in the language's groups, in a phrase of one, few and many ("%s
   minutes") */
static void counted(char *buf, size_t size, unsigned long n, int one,
                    int few, int many)
{
    char digits[24];
    format_count_grouped(digits, sizeof(digits), n);
    snprintf(buf, size, plural_str(n, one, few, many), digits);
}

static void unit_of(char *buf, size_t size, unsigned long n, int one,
                    int few, int many)
{
    strlcpy(buf, plural_str(n, one, few, many), size);
}

#define MINUTES(n)   (n), LANG_HISTORY_MINUTES_ONE, LANG_HISTORY_MINUTES_FEW, \
                     LANG_HISTORY_MINUTES_MANY
#define MIN_UNIT(n)  (n), LANG_HISTORY_MINUTES_UNIT_ONE, \
                     LANG_HISTORY_MINUTES_UNIT_FEW, LANG_HISTORY_MINUTES_UNIT_MANY
#define PLAYS(n)     (n), LANG_HISTORY_PLAYS_ONE, LANG_HISTORY_PLAYS_FEW, \
                     LANG_HISTORY_PLAYS_MANY
#define PLAY_UNIT(n) (n), LANG_HISTORY_PLAYS_UNIT_ONE, \
                     LANG_HISTORY_PLAYS_UNIT_FEW, LANG_HISTORY_PLAYS_UNIT_MANY

/* the minutes of so many seconds; an estimated year's to a hundred */
static unsigned long minutes_of(uint32_t seconds, bool about)
{
    unsigned long m = (seconds + 30) / 60;
    return about ? (m + 50) / 100 * 100 : m;
}

/* "12,840 minutes", "About 9,600 minutes" */
static void minutes_text(char *buf, size_t size, uint32_t seconds, bool about)
{
    const unsigned long m = minutes_of(seconds, about);
    if (!about)
    {
        counted(buf, size, MINUTES(m));
        return;
    }
    char t[64];
    counted(t, sizeof(t), MINUTES(m));
    snprintf(buf, size, str(LANG_HISTORY_ABOUT), t);
}

/* "+13% on 2026": the change on the year before; false for none to tell */
static bool change_text(char *buf, size_t size, uint32_t now, uint32_t before,
                        int year_before)
{
    if (!before || year_before <= 0)
        return false;
    const long pct = (long)(((int64_t)now * 100 + before / 2) / before) - 100;
    snprintf(buf, size, str(pct >= 0 ? LANG_HISTORY_UP : LANG_HISTORY_DOWN),
             (int)labs(pct), year_before);
    return true;
}

/* An hour as the clock is set: "9 PM" or "21:00"; the large font has the
   capitals but not the colon, so 24 hours there is the hour alone */
static void hour_text(char *buf, size_t size, int h, bool large)
{
    if (global_settings.timeformat)
        snprintf(buf, size, "%d %s", (h + 11) % 12 + 1, h < 12 ? "AM" : "PM");
    else if (large)
        snprintf(buf, size, "%d", h);
    else
        snprintf(buf, size, "%d:00", h);
}

/* a month's name standing alone, abbreviated as a date's: 0 January */
static const char *month_name(int m)
{
    return str(LANG_DATE_STANDALONE_JANUARY + m);
}

/* the date of a time of the history's, local seconds since 2000 */
static void date_of(uint32_t t, int *y, int *m, int *d)
{
    /* days since 0000-03-01, as Howard Hinnant's civil_from_days */
    const long z = t / 86400 + 730425;
    const long era = z / 146097;
    const long doe = z - era * 146097;
    const long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = yoe + era * 400 + (*m <= 2);
}

/* a text fitted to width in font, cut with "…" */
static const char *fitted(const char *s, int font, int width, char *buf,
                          size_t size)
{
    const char *f = width > 0 ? line_fit(s, font, width, buf, size) : NULL;
    return f ? f : "";
}

/** colours **/

static unsigned mix(unsigned a, unsigned b, int pct)
{
    const int r = RGB_UNPACK_RED(a), g = RGB_UNPACK_GREEN(a),
              bl = RGB_UNPACK_BLUE(a);
    return LCD_RGBPACK(r + ((int)RGB_UNPACK_RED(b) - r) * pct / 100,
                       g + ((int)RGB_UNPACK_GREEN(b) - g) * pct / 100,
                       bl + ((int)RGB_UNPACK_BLUE(b) - bl) * pct / 100);
}

/* a value of the theme's that stands out, as a setting's: Classic's blue,
   Neo's tone, Modern's red, Dieter's signal colour */
static unsigned accent(void)
{
    return ui_theme_settings_value();
}

static unsigned quiet(void)
{
    return ui_colour(UI_COLOUR_VALUE);
}

/** pictures **/

/* src, sw by sh pixels (column after column if columns), into dst, dw by
   dh, each pixel the mean of those it covers */
static void scale(const fb_data *src, int sw, int sh, bool columns,
                  fb_data *dst, int dw, int dh)
{
    for (int y = 0; y < dh; y++)
    {
        const int y0 = y * sh / dh, y1 = MAX((y + 1) * sh / dh, y0 + 1);
        for (int x = 0; x < dw; x++)
        {
            const int x0 = x * sw / dw, x1 = MAX((x + 1) * sw / dw, x0 + 1);
            unsigned r = 0, g = 0, b = 0, n = 0;
            for (int yy = y0; yy < y1; yy++)
            {
                for (int xx = x0; xx < x1; xx++)
                {
                    const unsigned c = FB_UNPACK_SCALAR_LCD(
                        columns ? src[xx * sh + yy] : src[yy * sw + xx]);
                    r += RGB_UNPACK_RED(c);
                    g += RGB_UNPACK_GREEN(c);
                    b += RGB_UNPACK_BLUE(c);
                    n++;
                }
            }
            dst[y * dw + x] = FB_SCALARPACK(LCD_RGBPACK(r / n, g / n, b / n));
        }
    }
}

/* The album cover of a song of songs.dat, its Cover Flow slide, side pixels
   a side into dst (scaled, row after row), through tmp (SLIDE squared and
   ITUNESDB_SLIDE_ROOM): false if it has none */
static bool song_slide(uint32_t song, fb_data *dst, int side, void *tmp)
{
#ifdef ITUNESDB_HAVE_ART
    char path[MAX_PATH];
    struct itunesdb_art art;
    int w, h;
    if (song == 0xffffffff
        || !history_song_get(song, NULL, NULL, NULL, NULL, path, sizeof(path))
        || !path[0] || !itunesdb_find_art(path, &art) || art.slide <= 0
        || itunesdb_load_slide(&art, tmp, &w, &h) <= 0 || w <= 0 || h <= 0)
        return false;
    scale(tmp, w, h, true, dst, side, side);
    return true;
#else
    (void)song; (void)dst; (void)side; (void)tmp;
    return false;
#endif
}

/* A year's art as read: false for one of no cover, black, as a library
   without covers makes it */
static bool art_drawn(const uint16_t *pixels, int n)
{
    for (int i = 0; i < n; i++)
        if (pixels[i])
            return true;
    return false;
}

/** songs in the database **/

/* A song of songs.dat as the database has it now: its number there, and
   its album's in the table of years (-1 for none); false if it's not on the
   iPod */
static bool song_in_library(uint32_t song, int32_t *idx, int *album)
{
    char path[MAX_PATH];
    struct tagcache_search tcs;
    *idx = -1;
    *album = -1;
    if (song == 0xffffffff
        || !history_song_get(song, NULL, NULL, NULL, NULL, path, sizeof(path))
        || !path[0] || !tagcache_find_index(&tcs, path))
        return false;
    *idx = tcs.idx_id;
    tagcache_search_finish(&tcs);
    *album = tagtree_song_album(*idx);
    return true;
}

/** playing **/

/* songs of songs.dat from start's on (or the next on the iPod), as a list
   of Music plays them; all of them shuffled with shuffle. False if none
   played */
static bool play_songs(const uint32_t *songs, int n, int start, bool shuffle)
{
    char path[MAX_PATH];
    if (n <= 0 || global_settings.party_mode || !warn_on_pl_erase())
        return false;
    /* Now Playing comes later than the slide's usual wait, as from Music */
    transition_wait(HZ);
    audio_stop_for_other_music();
    if (playlist_create(NULL, NULL) < 0)
        return false;
    cpu_boost(true);
    int count = 0, first = -1;
    for (int i = 0; i < n; i++)
    {
        if (!history_song_get(songs[i], NULL, NULL, NULL, NULL, path, sizeof(path))
            || !path[0]
            || playlist_insert_track(NULL, path, PLAYLIST_INSERT_LAST,
                                     false, false) < 0)
            continue;
        if (i >= start && first < 0)
            first = count;
        count++;
    }
    cpu_boost(false);
    if (count == 0)
        return false;
    if (first < 0)
        first = 0;
    playlist_sync(NULL);
    if (shuffle)
    {
        playlist_shuffle(current_tick, -1);
        first = 0;
    }
    else if (global_settings.playlist_shuffle)
    {
        first = playlist_shuffle(0, first);
        if (!global_settings.play_selected)
            first = 0;
    }
    playlist_start(first, 0, 0);
    return true;
}

/* a section of songs (S rows) played, those not on the iPod left out */
static bool play_section(const struct sec *s, int start, bool shuffle)
{
    uint32_t *songs = take(s->n * sizeof(uint32_t));
    if (!songs)
        return false;
    int n = 0, from = 0;
    for (uint32_t i = 0; i < s->n; i++)
    {
        const uint8_t *e = sec_entry(s, i);
        if (le16(e + 10) & 0x01)
            continue;
        if ((int)i < start)
            from = n + 1;
        songs[n++] = le32(e);
    }
    return play_songs(songs, n, MIN(from, n - 1), shuffle);
}

static bool play_key(int year, int key, bool shuffle)
{
    struct sec s;
    const size_t mark = mem.used;
    const bool played = sec_read(year, HISTORY_SEC_SONG_LIST, key, 20, &s)
                        && play_section(&s, 0, shuffle);
    mem.used = mark;
    return played;
}

static bool play_name(int tag, const char *name)
{
    return name[0] && root_menu_play_found(tag, name, -1);
}

/** the entry: All Time, then the years **/

struct scope_row {
    uint16_t year;          /* 0: All Time */
    uint16_t flags;         /* HISTORY_YF_* */
    uint32_t seconds;       /* both kinds */
    uint32_t prev;          /* the year before's */
    uint32_t plays;
    char top[NAME_SIZE];    /* the top artist */
    bool art;
    fb_data cover[LINE_COVER_SIZE * LINE_COVER_SIZE];
};
static struct scope_row *scopes;
static int n_scopes;
static int oldest;          /* the first year of the report */

/* a scope's row, -1 if the report hasn't it */
static int scope_of(int year)
{
    for (int i = 0; i < n_scopes; i++)
        if (scopes[i].year == year)
            return i;
    return -1;
}

static bool estimated(int year)
{
    const int i = scope_of(year);
    return i >= 0 && (scopes[i].flags & HISTORY_YF_ALL_ESTIMATED);
}

static bool load_scope(struct scope_row *r, int year, uint16_t *small)
{
    uint8_t head[HISTORY_YEAR_HEAD];
    if (!history_cache_head(year, head))
        return false;
    r->year = year;
    r->flags = le16(head + HISTORY_YH_FLAGS);
    r->seconds = le32(head + HISTORY_YH_SECONDS) + le32(head + HISTORY_YH_EST_SECONDS);
    r->prev = le32(head + HISTORY_YH_PREV_SECONDS);
    r->plays = le32(head + HISTORY_YH_PLAYS) + le32(head + HISTORY_YH_EST_PLAYS);
    if (!history_cache_head_string(year, le32(head + HISTORY_YH_TOP_ARTIST),
                                   r->top, sizeof(r->top)))
        r->top[0] = '\0';
    /* its collage of four, the middle of it on the iPod photo's smaller
       rows */
    r->art = history_art_get(year, NULL, small, NULL)
             && art_drawn(small, SMALL * SMALL);
    if (r->art)
    {
        const int cut = (SMALL - LINE_COVER_SIZE) / 2;
        for (int y = 0; y < LINE_COVER_SIZE; y++)
            for (int x = 0; x < LINE_COVER_SIZE; x++)
                r->cover[y * LINE_COVER_SIZE + x] =
                    small[(y + cut) * SMALL + x + cut];
    }
    return true;
}

/* All Time and the years, newest first, kept while the screen is open */
static bool load_entry(void)
{
    uint16_t years[64];
    const int n = history_report_years(years, ARRAYLEN(years));
    mem.used = 0;
    scopes = take((n + 1) * sizeof(struct scope_row));
    uint16_t *small = take(SMALL * SMALL * sizeof(uint16_t));
    if (!scopes || !small)
        return false;
    n_scopes = 0;
    oldest = n > 0 ? years[0] : 0;
    if (n > 0 && load_scope(&scopes[0], 0, small))
        n_scopes++;
    for (int i = n - 1; i >= 0; i--)
        if (load_scope(&scopes[n_scopes], years[i], small))
            n_scopes++;
    mem.used -= SMALL * SMALL * sizeof(uint16_t);
    mem.kept = mem.used;
    return true;
}

/* the year's cache whole, once a time it's opened: false, and the file
   gone for the next request to make, if it's damaged */
static uint32_t checked[3];
static bool scope_whole(int year)
{
    const int bit = year ? year - 2000 + 1 : 0;
    if (bit < 0 || bit >= 96)
        return history_cache_check(year);
    if (checked[bit / 32] & (1u << (bit % 32)))
        return true;
    if (!history_cache_check(year))
        return false;
    checked[bit / 32] |= 1u << (bit % 32);
    return true;
}

/** a page of rows: what it shows **/

/* the page open and what it read */
static struct page *pg;
static struct sec sec;          /* its section */
static int n_rows;              /* its rows under the head */
static uint16_t *row_entry;     /* PG_SONGS by artist: the entries shown */
static int32_t *row_idx;        /* the rows' songs in the database, -2 not
                                   looked for yet; PG_ARTISTS: -1 once their
                                   cover is looked for */
static int16_t *row_album;      /* and their albums; PG_ARTISTS: their
                                   covers' */
static bool covers;             /* the list shows covers */

/* The buffer's generation the list's page was read in (list_page()). Lent
   since, as to Night Mode loading a theme, whose skin's update draws the
   list within get_action() (list.c) before the page can be read again: the
   rows and the head are then drawn empty, the covers as the note, and
   nothing of the buffer is read or written */
static unsigned page_gen;

static bool lent(void)
{
    return plugin_buffer_gen() != page_gen;
}

/* its menu rows, and their values */
static uint8_t menu_rows[MENU_ROWS];
static char menu_values[MENU_ROWS][VALUE_SIZE];

/* PG_GENRES: the genres' rows' widest minutes, for their value's column;
   the first row's, which the bars go by; All Time's By Year after them */
static uint32_t genre_top;
static bool by_year_row;

/* PG_MIXES' rows */
struct mix {
    uint16_t year;
    int16_t key;
    char name[40];
    uint32_t songs;
    int8_t n_albums;        /* -1: not looked for yet */
    int16_t albums[4];
};
static struct mix *mixes;

/* PG_BY_YEAR's rows: the years' rows of scopes, and their lines */
static char (*by_year_line)[96];

/* the head over a page's rows */
static struct {
    int rows, slack;
    fb_data *collage;       /* collage squared, or NULL */
    bool beside;            /* the collage fits beside the number */
    char number[24];
    char unit[64];
    char line1[96];         /* in the accent */
    char line2[96];         /* in grey, after it */
    int num_top, unit_top, line_top;
} head;

static int entry_of(int row)
{
    return row_entry ? row_entry[row] : row;
}

/* the song of a row of a list of songs and of a milestone; an album's and
   an artist's song for their cover */
static uint32_t row_song(int row)
{
    switch (pg->kind)
    {
        case PG_MILESTONES:
            return le32(sec_entry(&sec, row) + 8);
        case PG_ALBUMS:
            return le32(sec_entry(&sec, row) + 16);
        case PG_ARTISTS:
            return le32(sec_entry(&sec, row) + 12);
        default:
            return le32(sec_entry(&sec, entry_of(row)));
    }
}

static bool songs_page(void)
{
    return pg->kind == PG_SONGS || pg->kind == PG_MILESTONES;
}

static void resolve_row(int row)
{
    if (row < 0 || row >= n_rows || !row_idx || row_idx[row] != -2)
        return;
    int32_t idx;
    int album;
    song_in_library(row_song(row), &idx, &album);
    row_idx[row] = idx;
    row_album[row] = album;
}

/** the head **/

static void head_clear(void)
{
    memset(&head, 0, sizeof(head));
}

/* The side of a head's collage: as high as its texts' rows, at most
   COLLAGE_MAX, in its column at the left */
static int collage_side;

/* the bottom of a head's texts: the number, its unit, a line */
static int head_text_bottom(void)
{
    const int big = big_font();
    return HEAD_TOP + 3 + digits_h(big) + digits_h(big) / 4 + 2
           + font_get(unit_font())->height + 3
           + font_get(list_subline_font(list_font()))->height;
}

/* the collage's side in rows line_h high, before a page with a head is read */
static void head_geometry(int line_h)
{
    const int rows = (head_text_bottom() + HEAD_FOOT + line_h - 1) / line_h;
    collage_side = MIN(COLLAGE_MAX, rows * line_h - HEAD_TOP - HEAD_FOOT);
}

/* The head's rows in a list of rows line_h high, width wide: its texts from
   its top, the rows' slack under them */
static void head_layout(int width, int line_h)
{
    const int big = big_font(), unit = unit_font();
    const int x = HEAD_EDGE + COLLAGE_MAX + HEAD_GAP;
    head.beside = head.collage && x + text_w(big, head.number) + EDGE <= width;
    head.num_top = HEAD_TOP + 3 - digits_dy(big);
    /* the unit under the number, below a comma's tail */
    head.unit_top = HEAD_TOP + 3 + digits_h(big) + digits_h(big) / 4 + 2;
    head.line_top = head.unit_top + font_get(unit)->height + 3;
    int bottom = head.line_top;
    if (head.line1[0] || head.line2[0])
        bottom = head_text_bottom();
    if (head.beside)
        bottom = MAX(bottom, HEAD_TOP + collage_side);
    bottom += HEAD_FOOT;
    head.rows = (bottom + line_h - 1) / line_h;
}

static void draw_head(struct screen *display, int y, void *data)
{
    (void)data;
    if (lent())
        return;
    struct viewport *vp = *display->current_viewport;
    const int lf = vp->font, big = big_font(), sub = list_subline_font(lf);
    const unsigned fg = display->get_foreground();
    int x = EDGE;
    if (head.beside)
    {
        x = HEAD_EDGE + (COLLAGE_MAX - collage_side) / 2;
        display->bitmap_part(head.collage, 0, 0,
                             STRIDE(SCREEN_MAIN, collage_side, collage_side),
                             x, y + HEAD_TOP, collage_side, collage_side);
        line_round_corners(display, x, y + HEAD_TOP, collage_side, collage_side,
                           ui_metric(UI_METRIC_HEADER_COVER_RADIUS));
        x = HEAD_EDGE + COLLAGE_MAX + HEAD_GAP;
    }
    const int room = vp->width - x - EDGE;
    char buf[MAX_PATH];
    display->set_drawmode(DRMODE_FG);
    display->set_foreground(ui_colour(UI_COLOUR_TEXT));
    vp->font = big;
    display->putsxy(x, y + head.num_top, (const unsigned char *)head.number);
    vp->font = unit_font();
    display->putsxy(x, y + head.unit_top,
                    (const unsigned char *)fitted(head.unit, vp->font, room, buf,
                                                  sizeof(buf)));
    vp->font = sub;
    int lx = x;
    if (head.line1[0])
    {
        const char *s = fitted(head.line1, sub, room, buf, sizeof(buf));
        display->set_foreground(accent());
        display->putsxy(lx, y + head.line_top, (const unsigned char *)s);
        lx += text_w(sub, s);
    }
    if (head.line2[0] && lx < x + room)
    {
        display->set_foreground(quiet());
        display->putsxy(lx, y + head.line_top,
                        (const unsigned char *)fitted(head.line2, sub,
                                                      x + room - lx, buf,
                                                      sizeof(buf)));
    }
    vp->font = lf;
    display->set_drawmode(DRMODE_SOLID);
    display->set_foreground(fg);
}

/* A head's collage of the covers of up to four songs of songs.dat: one
   whole, more a quarter each, a tile for one without; NULL if none has one */
static fb_data *songs_collage(const uint32_t *songs, int n)
{
    const int whole = collage_side;
    fb_data *pixels = take(whole * whole * sizeof(fb_data));
    const size_t tmp_size = SLIDE * SLIDE * sizeof(fb_data) + ITUNESDB_SLIDE_ROOM;
    void *tmp = take(tmp_size);
    const int side = n > 1 ? whole / 2 : whole;
    fb_data *cell = take(side * side * sizeof(fb_data));
    bool any = false;
    if (pixels && tmp && cell)
    {
        const fb_data tile = FB_SCALARPACK(ui_colour(UI_COLOUR_COVER_TILE));
        for (int i = 0; i < whole * whole; i++)
            pixels[i] = tile;
        for (int k = 0; k < MIN(n, 4); k++)
        {
            if (!song_slide(songs[k], cell, side, tmp))
                continue;
            any = true;
            const int cx = (k % 2) * side, cy = (k / 2) * side;
            for (int yy = 0; yy < side; yy++)
                memcpy(pixels + (cy + yy) * whole + cx, cell + yy * side,
                       side * sizeof(fb_data));
        }
    }
    /* the slide's room and the cell back */
    if (pixels)
        mem.used = (size_t)((unsigned char *)pixels - mem.buf)
                   + ((whole * whole * sizeof(fb_data) + 3) & ~(size_t)3);
    return any ? pixels : NULL;
}

/* a scope's head: its minutes, and the change on the year before and its
   plays, or All Time's years, plays and artists; its four top albums */
static void scope_head(int year)
{
    head_clear();
    const int i = scope_of(year);
    if (i < 0)
        return;
    const struct scope_row *r = &scopes[i];
    const bool about = r->flags & HISTORY_YF_ALL_ESTIMATED;
    const unsigned long minutes = minutes_of(r->seconds, about);
    format_count_grouped(head.number, sizeof(head.number), minutes);
    char unit[48], t[96];
    unit_of(unit, sizeof(unit), MIN_UNIT(minutes));
    if (year == 0)
    {
        uint8_t h[HISTORY_YEAR_HEAD];
        snprintf(head.unit, sizeof(head.unit), str(LANG_HISTORY_SINCE), unit,
                 oldest);
        counted(head.line2, sizeof(head.line2), PLAYS(r->plays));
        if (history_cache_head(0, h))
        {
            counted(t, sizeof(t), le32(h + HISTORY_YH_ARTISTS),
                    LANG_HISTORY_ARTISTS_ONE, LANG_HISTORY_ARTISTS_FEW,
                    LANG_HISTORY_ARTISTS_MANY);
            strlcat(head.line2, " \xc2\xb7 ", sizeof(head.line2));
            strlcat(head.line2, t, sizeof(head.line2));
        }
    }
    else
    {
        strlcpy(head.unit, unit, sizeof(head.unit));
        if (about)
            strlcpy(head.line2, str(LANG_HISTORY_ESTIMATED), sizeof(head.line2));
        else
        {
            const bool had = scope_of(year - 1) >= 0;
            if (had && change_text(head.line1, sizeof(head.line1), r->seconds,
                                   r->prev, year - 1))
                strlcpy(head.line2, " \xc2\xb7 ", sizeof(head.line2));
            counted(t, sizeof(t), PLAYS(r->plays));
            strlcat(head.line2, t, sizeof(head.line2));
        }
    }
    /* the art's big collage, scaled to the head's */
#ifdef ITUNESDB_HAVE_ART
    uint16_t *big = take(SLIDE * SLIDE * sizeof(uint16_t));
    fb_data *pixels = take(collage_side * collage_side * sizeof(fb_data));
    if (big && pixels && history_art_get(year, big, NULL, NULL)
        && art_drawn(big, SLIDE * SLIDE))
    {
        scale(big, SLIDE, SLIDE, false, pixels, collage_side, collage_side);
        head.collage = pixels;
    }
#endif
}

/** the rows **/

static const char *menu_row_name(int what)
{
    static const int16_t langs[] = {
        [MR_HIGHLIGHTS] = LANG_HISTORY_HIGHLIGHTS, [MR_YEARS] = LANG_HISTORY_YEARS,
        [MR_TOP_SONGS] = LANG_HISTORY_TOP_SONGS,
        [MR_TOP_ARTISTS] = LANG_HISTORY_TOP_ARTISTS,
        [MR_TOP_ALBUMS] = LANG_HISTORY_TOP_ALBUMS, [MR_GENRES] = LANG_GENRES,
        [MR_MONTHS] = LANG_HISTORY_MONTHS, [MR_CLOCK] = LANG_HISTORY_CLOCK,
        [MR_DISCOVERIES] = LANG_HISTORY_DISCOVERIES,
        [MR_DECADES] = LANG_HISTORY_DECADES,
        [MR_MILESTONES] = LANG_HISTORY_MILESTONES, [MR_MIXES] = LANG_HISTORY_MIXES,
        [MR_SHUFFLE] = LANG_SHUFFLE,
        [MR_OVER_THE_YEARS] = LANG_HISTORY_OVER_THE_YEARS,
        [MR_ALBUMS] = LANG_ALBUMS,
    };
    return str(langs[what]);
}

/* a genre row's name: Other Rock for a family's small genres, where the
   family's own word is a row too; Other */
static const char *genre_row_name(const uint8_t *e, const struct sec *s,
                                  char *buf, size_t size)
{
    const char *name = sec_str(s, le32(e));
    if (e[17] == 2 || !name[0])
        return str(LANG_HISTORY_OTHER);
    if (e[17] == 1 && (le16(e + 18) & 0x01))
    {
        snprintf(buf, size, str(LANG_HISTORY_OTHER_FAMILY), name);
        return buf;
    }
    return name;
}

static bool is_head_row(int item)
{
    return item < head.rows;
}

static bool row_is_group(int item, void *data)
{
    (void)data;
    return is_head_row(item);
}

static const char *row_name(int item, void *data, char *buf, size_t size)
{
    (void)data;
    if (is_head_row(item) || lent())
        return "";
    const int row = item - head.rows;
    switch (pg->kind)
    {
        case PG_ENTRY:
            if (scopes[row].year == 0)
                return str(LANG_HISTORY_ALL_TIME);
            snprintf(buf, size, "%d", scopes[row].year);
            return buf;
        case PG_SCOPE:
        case PG_GENRE:
        case PG_ARTIST:
            if (menu_values[row][0])
            {
                snprintf(buf, size, "%s\t%s", menu_row_name(menu_rows[row]),
                         menu_values[row]);
                return buf;
            }
            return menu_row_name(menu_rows[row]);
        case PG_SONGS:
            return sec_str(&sec, le32(sec_entry(&sec, entry_of(row)) + 12));
        case PG_ARTISTS:
        case PG_ALBUMS:
            return sec_str(&sec, le32(sec_entry(&sec, row)));
        case PG_GENRES:
            if (row >= (int)sec.n)
                return str(LANG_HISTORY_BY_YEAR);
            return genre_row_name(sec_entry(&sec, row), &sec, buf, size);
        case PG_BY_YEAR:
            snprintf(buf, size, "%d", scopes[row + 1].year);
            return buf;
        case PG_MIXES:
            return mixes[row].name;
        case PG_MILESTONES:
        {
            const uint8_t *e = sec_entry(&sec, row);
            const int kind = e[0];
            if (kind == HISTORY_MS_FIRST)
                return str(LANG_HISTORY_FIRST_PLAY);
            if (kind < HISTORY_MS_MINUTES)
                counted(buf, size, PLAYS(le32(e + 12)));
            else
                counted(buf, size, MINUTES(le32(e + 12)));
            return buf;
        }
    }
    return "";
}

static const char *row_subline(int item, void *data, char *buf, size_t size)
{
    (void)data;
    if (is_head_row(item))
        return NULL;
    if (lent())
        return "";
    const int row = item - head.rows;
    switch (pg->kind)
    {
        case PG_ENTRY:
        {
            const struct scope_row *r = &scopes[row];
            const bool about = r->flags & HISTORY_YF_ALL_ESTIMATED;
            char m[64];
            minutes_text(m, sizeof(m), r->seconds, about);
            if (r->year == 0)
                snprintf(buf, size, str(LANG_HISTORY_SINCE), m, oldest);
            else if (r->top[0])
                snprintf(buf, size, "%s \xc2\xb7 %s", m, r->top);
            else
                strlcpy(buf, m, size);
            return buf;
        }
        case PG_SONGS:
            return sec_str(&sec, le32(sec_entry(&sec, entry_of(row)) + 16));
        case PG_ALBUMS:
            return sec_str(&sec, le32(sec_entry(&sec, row) + 4));
        case PG_ARTISTS:
        {
            const uint8_t *e = sec_entry(&sec, row);
            minutes_text(buf, size, le32(e + 4), estimated(pg->year));
            return buf;
        }
        case PG_GENRES:
            /* its bar's line, drawn by draw_genre_row() */
            return row < (int)sec.n ? "" : NULL;
        case PG_BY_YEAR:
            return by_year_line[row];
        case PG_MIXES:
            snprintf(buf, size, plural_str(mixes[row].songs, LANG_ALBUM_SONGS_ONE,
                                           LANG_ALBUM_SONGS_FEW,
                                           LANG_ALBUM_SONGS_MANY),
                     (int)mixes[row].songs);
            return buf;
        case PG_MILESTONES:
        {
            const uint8_t *e = sec_entry(&sec, row);
            char title[NAME_SIZE];
            int y, m, d;
            size_t len = 0;
            buf[0] = '\0';
            if (le32(e + 4))
            {
                date_of(le32(e + 4), &y, &m, &d);
                len = format_date_text(buf, size, DATE_DAY_MONTH_YEAR, y, m, d);
            }
            if (le32(e + 8) != 0xffffffff
                && history_song_get(le32(e + 8), NULL, title, NULL, NULL, NULL,
                                    sizeof(title)) && title[0])
                snprintf(buf + len, size - len, "%s%s",
                         len ? " \xc2\xb7 " : "", title);
            return buf;
        }
        default:
            return NULL;
    }
}

static const char *row_value(int item, void *data, char *buf, size_t size)
{
    (void)data;
    if (pg->kind != PG_GENRES || is_head_row(item) || lent())
        return NULL;
    const int row = item - head.rows;
    if (row >= (int)sec.n)
        return NULL;
    minutes_text(buf, size, le32(sec_entry(&sec, row) + 8), estimated(pg->year));
    return buf;
}

static bool row_has_children(int item, void *data)
{
    (void)data;
    if (is_head_row(item))
        return false;
    const int row = item - head.rows;
    switch (pg->kind)
    {
        case PG_SCOPE:
        case PG_GENRE:
        case PG_ARTIST:
            return menu_rows[row] != MR_SHUFFLE;
        case PG_SONGS:
        case PG_MIXES:
        case PG_MILESTONES:
            return false;
        default:
            return true;
    }
}

static bool row_playing(int item, void *data)
{
    (void)data;
    if (!songs_page() || is_head_row(item) || lent())
        return false;
    const int row = item - head.rows;
    const long playing = gui_synclist_playing();
    if (!playing)
        return false;
    resolve_row(row);
    return row_idx && row_idx[row] >= 0 && row_idx[row] + 1 == playing;
}

static int row_cover(int item, void *data, const fb_data **pixels)
{
    (void)data;
    if (is_head_row(item))
        return LIST_COVER_NONE;
    if (lent())
        return LIST_COVER_NOTE;
    const int row = item - head.rows;
    switch (pg->kind)
    {
        case PG_ENTRY:
        case PG_BY_YEAR:
        {
            const struct scope_row *r = &scopes[pg->kind == PG_ENTRY ? row : row + 1];
            if (!r->art)
                return LIST_COVER_NOTE;
            *pixels = r->cover;
            return LIST_COVER_PIXELS;
        }
        case PG_MIXES:
        {
            struct mix *m = &mixes[row];
            if (m->n_albums < 0)
            {
                /* its first four songs' albums */
                const size_t mark = mem.used;
                struct sec s;
                m->n_albums = 0;
                if (sec_read(m->year, HISTORY_SEC_SONG_LIST, m->key, 20, &s))
                {
                    for (uint32_t i = 0; i < s.n && m->n_albums < 4 && i < 12; i++)
                    {
                        int32_t idx;
                        int album;
                        if (!song_in_library(le32(sec_entry(&s, i)), &idx, &album)
                            || album < 0)
                            continue;
                        bool seen = false;
                        for (int k = 0; k < m->n_albums; k++)
                            seen |= m->albums[k] == album;
                        if (!seen)
                            m->albums[m->n_albums++] = album;
                    }
                }
                mem.used = mark;
            }
            if (!m->n_albums)
                return LIST_COVER_NOTE;
            int albums[4];
            const int n = MIN(m->n_albums, 4);
            for (int k = 0; k < n; k++)
                albums[k] = m->albums[k];
            return list_covers_collage(albums, n, pixels);
        }
        case PG_ARTISTS:
            /* their row's in Artists, found by their name in memory the
               first time the row is drawn, then kept */
            if (!row_idx || row < 0 || row >= n_rows)
                return LIST_COVER_NOTE;
            if (row_idx[row] == -2)
            {
                row_idx[row] = -1;
                row_album[row] = tagtree_artist_cover(
                    sec_str(&sec, le32(sec_entry(&sec, row))));
            }
            return list_covers_get(row_album[row], pixels);
        default:
            resolve_row(row);
            if (!row_album || row_album[row] < 0)
                return LIST_COVER_NOTE;
            return list_covers_get(row_album[row], pixels);
    }
}

/* A row of a page that opens others, "name\tvalue": the value at its end in
   the colour a setting's has, the name cut short before it, as Settings'
   rows (menu_draw_value_line()) */
struct row_end {
    int x, dy, font;
    unsigned colour;
    char text[VALUE_SIZE];
};
static struct row_end selected_end;

static void draw_end(struct screen *display, int y, const struct line_desc *line)
{
    const struct row_end *end = line->end_data;
    struct viewport *vp = *display->current_viewport;
    const int font = vp->font;
    const unsigned fg = display->get_foreground();
    vp->font = end->font;
    display->set_drawmode(DRMODE_FG);
    display->set_foreground(end->colour);
    display->putsxy(end->x, y + end->dy, (const unsigned char *)end->text);
    display->set_drawmode(DRMODE_SOLID);
    display->set_foreground(fg);
    vp->font = font;
}

static void draw_value_row(struct list_putlineinfo_t *info)
{
    struct screen *display = info->display;
    const char *text = info->dsp_text;
    const char *tab = strchr(text, '\t');
    if (!tab)
    {
        display->put_line(info->x, info->y, info->linedes, "$*s$*t",
                          info->item_indent, info->item_offset, text);
        return;
    }
    char name[MAX_PATH];
    strlcpy(name, text, MIN((size_t)(tab - text) + 1, sizeof(name)));
    struct row_end end;
    end.font = font_of(UI_FONT_MENU_VALUE, info->vp->font);
    int width, height, name_w;
    font_getstringsize((const unsigned char *)(tab + 1), &width, NULL, end.font);
    display->getstringsize((const unsigned char *)name, &name_w, &height);
    const bool chevron = info->list->callback_has_children
        && ((!ui_metric(UI_METRIC_ROW_RIGHT) && !ui_metric(UI_METRIC_CHEVRON_ALL))
            || info->list->callback_has_children(info->line, info->list->data));
    const int right = info->vp->width
        - ui_metric(chevron ? UI_METRIC_VALUE_MARGIN_CHEVRON : UI_METRIC_VALUE_MARGIN);
    const int name_x = info->x + info->item_indent;
    const int gap = ui_metric(UI_METRIC_VALUE_GAP);
    /* a name as an artist's cut short, not the row's own */
    const int room = right - (name_x + name_w + gap);
    strlcpy(end.text, tab + 1, sizeof(end.text));
    if (width > room && room >= 4 * text_w(end.font, "\xe2\x80\xa6"))
    {
        char fit[VALUE_SIZE];
        strlcpy(end.text, fitted(tab + 1, end.font, room, fit, sizeof(fit)),
                sizeof(end.text));
        width = text_w(end.font, end.text);
    }
    end.x = right - width;
    end.dy = (info->linedes->height - height) / 2
             + font_get(info->vp->font)->ascent - font_get(end.font)->ascent;
    const bool inked = info->is_selected
                       && !(info->linedes->style & STYLE_NAME_ONLY);
    const bool bar = info->linedes->style & (STYLE_COLORBAR | STYLE_GRADIENT);
    end.colour = !inked ? accent()
               : bar ? (unsigned)info->linedes->text_color
               : ui_colour(UI_COLOUR_VALUE_SELECTED);
    struct line_desc linedes = *info->linedes;
    if (name_x + name_w + gap > end.x)
        linedes.end_width = MIN(info->vp->width - end.x + gap,
                                info->vp->width - name_x - 1);
    linedes.draw_end = draw_end;
    if (info->is_selected && linedes.scroll)
    {
        /* the scroller draws it again later */
        selected_end = end;
        linedes.end_data = &selected_end;
    }
    else
    {
        linedes.scroll = false;
        linedes.end_data = &end;
    }
    display->put_line(info->x, info->y, &linedes, "$*s$*t", info->item_indent,
                      info->item_offset, name);
}

/* a share's bar in the theme's accent, its values' colour (accent()); in
   Classic (5G) the user's colour (Settings > Theme > Colour) as its
   selection has it, its darker end on the light ground and its lighter on
   the dark one, while its values are black, as a stock 5G's. Classic's
   values are in the user's colour themselves (accent_own) */
static unsigned share_colour(void)
{
    if (ui_theme_classic_colour() && !ui_theme_current()->accent_own)
        return ui_colour(global_settings.dark_theme ? UI_COLOUR_SELECTOR_START
                                                    : UI_COLOUR_SELECTOR_END);
    return accent();
}

/* A row of Genres: its name and minutes, and a bar under them as long as
   its share of the first row's, in the second line's place: in the accent,
   and on the selected row in its text's colour */
static void draw_genre_row(struct list_putlineinfo_t *info)
{
    struct screen *display = info->display;
    display->put_line(info->x, info->y, info->linedes, "$*s$*t",
                      info->item_indent, info->item_offset, info->dsp_text);
    const int row = info->line - head.rows;
    if (row < 0 || row >= (int)sec.n || !genre_top || lent())
        return;
    const struct line_desc *l = info->linedes;
    const int part = l->row_height - l->height;
    if (part <= 0)
        return;
#ifdef UI_220X176
    const int bar_h = 3;
#else
    const int bar_h = 4;
#endif
    const int x = info->x + info->item_indent;
    const int right = info->vp->width - ui_metric(UI_METRIC_VALUE_MARGIN_CHEVRON);
    const uint32_t sec_g = le32(sec_entry(&sec, row) + 8);
    const int w = MAX((int)((uint64_t)(right - x) * sec_g / genre_top), bar_h);
    const bool inked = info->is_selected
                       && (l->style & (STYLE_COLORBAR | STYLE_GRADIENT))
                       && !(l->style & STYLE_NAME_ONLY);
    const unsigned colour = inked ? (unsigned)l->text_color : share_colour();
    const int y = info->y + l->height + (part - bar_h) / 2 - 1;
    const unsigned bg = display->get_background();
    if (info->is_selected)
        display->set_background(l->line_color);
    line_fill_rounded(display, x, y, w, bar_h, bar_h / 2, colour);
    display->set_background(bg);
}

/** reading a page **/

static void menu_clear(void)
{
    memset(menu_rows, 0, sizeof(menu_rows));
    memset(menu_values, 0, sizeof(menu_values));
    n_rows = 0;
}

static void menu_add(int what, const char *value)
{
    if (n_rows >= MENU_ROWS)
        return;
    menu_rows[n_rows] = what;
    strlcpy(menu_values[n_rows], value ? value : "", VALUE_SIZE);
    n_rows++;
}

/* the bar of a section of bars with the most minutes, -1 for none */
static int peak_bar(int year, int key)
{
    struct sec s;
    const size_t mark = mem.used;
    int best = -1;
    uint32_t most = 0;
    if (sec_read(year, HISTORY_SEC_BARS, key, 8, &s))
    {
        for (uint32_t i = 0; i < s.n; i++)
        {
            const uint32_t v = le32(sec_entry(&s, i));
            if (v > most)
            {
                most = v;
                best = i;
            }
        }
    }
    mem.used = mark;
    return best;
}

static bool has_section(int year, int type, int key)
{
    struct sec s;
    const size_t mark = mem.used;
    const bool has = sec_read(year, type, key, 0, &s) && s.n > 0;
    mem.used = mark;
    return has;
}

static void load_scope_page(void)
{
    const int year = pg->year;
    uint8_t h[HISTORY_YEAR_HEAD];
    char top_genre[VALUE_SIZE] = "", top_artist[VALUE_SIZE] = "";
    menu_clear();
    scope_head(year);
    if (!history_cache_head(year, h))
        return;
    history_cache_head_string(year, le32(h + HISTORY_YH_TOP_GENRE), top_genre,
                              sizeof(top_genre));
    history_cache_head_string(year, le32(h + HISTORY_YH_TOP_ARTIST), top_artist,
                              sizeof(top_artist));
    const int flags = le16(h + HISTORY_YH_FLAGS);
    if (flags & HISTORY_YF_ALL_ESTIMATED)
    {
        /* plays not dated: the tops and Genres alone */
        menu_add(MR_TOP_ARTISTS, top_artist);
        menu_add(MR_TOP_SONGS, NULL);
        menu_add(MR_GENRES, top_genre);
        return;
    }
    if (has_section(year, HISTORY_SEC_HIGHLIGHTS, 0))
        menu_add(MR_HIGHLIGHTS, NULL);
    if (year == 0)
        menu_add(MR_YEARS, NULL);
    menu_add(MR_TOP_SONGS, NULL);
    menu_add(MR_TOP_ARTISTS, top_artist);
    menu_add(MR_TOP_ALBUMS, NULL);
    menu_add(MR_GENRES, top_genre);
    char v[VALUE_SIZE];
    if (year != 0 && (flags & HISTORY_YF_DATED))
    {
        int peak = peak_bar(year, 1);
        if (peak >= 0)
            menu_add(MR_MONTHS, month_name(peak));
        peak = peak_bar(year, 2);
        if (peak >= 0)
        {
            hour_text(v, sizeof(v), peak, false);
            menu_add(MR_CLOCK, v);
        }
    }
    if (year != 0 && le32(h + HISTORY_YH_NEW_ARTISTS))
    {
        format_count_grouped(v, sizeof(v), le32(h + HISTORY_YH_NEW_ARTISTS));
        menu_add(MR_DISCOVERIES, v);
    }
    if (year == 0)
    {
        if (has_section(0, HISTORY_SEC_BARS, 5))
            menu_add(MR_DECADES, NULL);
        if (has_section(0, HISTORY_SEC_MILESTONES, 0))
            menu_add(MR_MILESTONES, NULL);
    }
    menu_add(MR_MIXES, NULL);
}

/* the genre row or small genre's head and rows */
static void load_genre_page(void)
{
    const int year = pg->year;
    menu_clear();
    head_clear();
    struct sec s;
    const uint8_t *e = NULL;
    if (pg->small)
    {
        /* the small genres go on from one family row to the next */
        struct sec rows;
        int first = 0;
        if (sec_read(year, HISTORY_SEC_GENRES, 0, 20, &rows))
        {
            for (uint32_t r = 0; r < rows.n && !e; r++)
            {
                if (sec_entry(&rows, r)[17] == 0)
                    continue;
                if (sec_read(year, HISTORY_SEC_GENRE_ROWS, r, 20, &s))
                {
                    if (pg->key < first + (int)s.n)
                        e = sec_entry(&s, pg->key - first);
                    first += s.n;
                }
            }
        }
    }
    else if (sec_read(year, HISTORY_SEC_GENRES, 0, 20, &s) && pg->key < (int)s.n)
        e = sec_entry(&s, pg->key);
    const int i = scope_of(year);
    if (e && i >= 0)
    {
        const uint32_t g = le32(e + 8), before = le32(e + 12);
        const unsigned long minutes = minutes_of(g, estimated(year));
        format_count_grouped(head.number, sizeof(head.number), minutes);
        unit_of(head.unit, sizeof(head.unit), MIN_UNIT(minutes));
        char scope[24];
        if (year)
            snprintf(scope, sizeof(scope), "%d", year);
        else
            strlcpy(scope, str(LANG_HISTORY_ALL_TIME), sizeof(scope));
        const uint32_t total = scopes[i].seconds, prev_total = scopes[i].prev;
        const int share = total ? (int)(((uint64_t)g * 100 + total / 2) / total) : 0;
        const int was = prev_total ? (int)(((uint64_t)before * 100 + prev_total / 2)
                                           / prev_total) : 0;
        if (year && before && prev_total && was != share)
            snprintf(head.line2, sizeof(head.line2),
                     str(share > was ? LANG_HISTORY_SHARE_UP
                                     : LANG_HISTORY_SHARE_DOWN), share, scope, was);
        else
            snprintf(head.line2, sizeof(head.line2), str(LANG_HISTORY_SHARE),
                     share, scope);
    }
    const int songs = pg->small ? 1000 + pg->key : 300 + pg->key;
    /* its top albums' covers */
    struct sec albums;
    if (!pg->small
        && sec_read(year, HISTORY_SEC_ALBUMS, 300 + pg->key, 20, &albums))
    {
        uint32_t covers[4];
        int n = 0;
        for (uint32_t k = 0; k < albums.n && n < 4; k++)
            covers[n++] = le32(sec_entry(&albums, k) + 16);
        head.collage = n ? songs_collage(covers, n) : NULL;
    }
    menu_add(MR_SHUFFLE, NULL);
    struct sec artists;
    if (sec_read(year, HISTORY_SEC_ARTIST_LIST, songs, 16, &artists) && artists.n)
        menu_add(MR_TOP_ARTISTS, sec_str(&artists, le32(sec_entry(&artists, 0))));
    menu_add(MR_TOP_SONGS, NULL);
    if (!pg->small)
    {
        menu_add(MR_TOP_ALBUMS, NULL);
        if (pg->genre && n_scopes > 2)
            menu_add(MR_OVER_THE_YEARS, NULL);
    }
}

/* the artist's head and rows: of the scope's top artists, by name */
static void load_artist_page(void)
{
    const int year = pg->year;
    menu_clear();
    head_clear();
    struct sec s;
    if (sec_read(year, HISTORY_SEC_ARTISTS, 0, 16, &s))
    {
        for (uint32_t i = 0; i < s.n; i++)
        {
            const uint8_t *e = sec_entry(&s, i);
            if (strcasecmp(sec_str(&s, le32(e)), pg->name))
                continue;
            const unsigned long minutes = minutes_of(le32(e + 4), estimated(year));
            format_count_grouped(head.number, sizeof(head.number), minutes);
            unit_of(head.unit, sizeof(head.unit), MIN_UNIT(minutes));
            /* All Time's: the years it was among the top ten */
            const int top_years = le16(e + 10);
            if (year == 0 && top_years > 1)
                snprintf(head.line1, sizeof(head.line1),
                         plural_str(top_years, LANG_HISTORY_TOP_TEN_ONE,
                                    LANG_HISTORY_TOP_TEN_FEW,
                                    LANG_HISTORY_TOP_TEN_MANY), top_years);
            else
                counted(head.line2, sizeof(head.line2), PLAYS(le16(e + 8)));
            const uint32_t cover = le32(e + 12);
            head.collage = songs_collage(&cover, 1);
            break;
        }
    }
    menu_add(MR_SHUFFLE, NULL);
    menu_add(MR_TOP_SONGS, NULL);
    if (n_scopes > 2)
        menu_add(MR_OVER_THE_YEARS, NULL);
    menu_add(MR_ALBUMS, NULL);
}

/* the scope's top songs of the artist named: Top Songs into s, the
   numbers of the artist's in *entries; how many */
static int artist_songs(const char *artist, struct sec *s, uint16_t **entries)
{
    *entries = NULL;
    if (!sec_read(pg->year, HISTORY_SEC_SONGS, 0, 20, s))
        return 0;
    uint16_t *e = take(MAX(s->n, 1) * sizeof(uint16_t));
    if (!e)
        return 0;
    int n = 0;
    for (uint32_t i = 0; i < s->n; i++)
        if (!strcasecmp(sec_str(s, le32(sec_entry(s, i) + 16)), artist))
            e[n++] = i;
    *entries = e;
    return n;
}

static void mix_add(int year, int key, const char *name)
{
    if (n_rows >= MIXES_MAX)
        return;
    struct sec s;
    const size_t mark = mem.used;
    const bool has = sec_read(year, HISTORY_SEC_SONG_LIST, key, 0, &s) && s.n;
    mem.used = mark;
    if (!has)
        return;
    struct mix *m = &mixes[n_rows++];
    m->year = year;
    m->key = key;
    strlcpy(m->name, name, sizeof(m->name));
    m->songs = s.n;
    m->n_albums = -1;
}

static void load_mixes(void)
{
    mixes = take(MIXES_MAX * sizeof(struct mix));
    if (!mixes)
        return;
    char name[40];
    if (pg->year == 0)
    {
        mix_add(0, 510, str(LANG_HISTORY_ON_REPEAT));
        mix_add(0, 511, str(LANG_HISTORY_FORGOTTEN));
        /* the newest year's discoveries, then each year's favourites */
        for (int i = 1; i < n_scopes; i++)
        {
            snprintf(name, sizeof(name), str(LANG_HISTORY_DISCOVERIES_YEAR),
                     scopes[i].year);
            const int before = n_rows;
            mix_add(scopes[i].year, 501, name);
            if (n_rows > before)
                break;
        }
        for (int i = 1; i < n_scopes; i++)
        {
            snprintf(name, sizeof(name), str(LANG_HISTORY_FAVOURITES),
                     scopes[i].year);
            mix_add(scopes[i].year, 500, name);
        }
        uint8_t h[HISTORY_YEAR_HEAD];
        struct sec s;
        const size_t mark = mem.used;
        const int first = history_cache_head(0, h)
                          ? (int)le32(h + HISTORY_YH_FIRST_DECADE) : 0;
        const uint32_t decades = sec_read(0, HISTORY_SEC_BARS, 5, 8, &s) ? s.n : 0;
        mem.used = mark;
        for (int d = decades - 1; d >= 0 && first; d--)
        {
            snprintf(name, sizeof(name), str(LANG_HISTORY_DECADE), first + 10 * d);
            mix_add(0, 600 + d, name);
        }
        return;
    }
    snprintf(name, sizeof(name), str(LANG_HISTORY_FAVOURITES), pg->year);
    mix_add(pg->year, 500, name);
    snprintf(name, sizeof(name), str(LANG_HISTORY_DISCOVERIES_YEAR), pg->year);
    mix_add(pg->year, 501, name);
    for (int m = 11; m >= 0; m--)
    {
        format_date_text(name, sizeof(name), DATE_MONTH_YEAR, pg->year, m + 1, 1);
        mix_add(pg->year, 100 + m, name);
    }
}

/* each year's top genres with their shares, as many as fit whole */
static void load_by_year(int width)
{
    n_rows = n_scopes - 1;
    by_year_line = take(MAX(n_rows, 1) * sizeof(*by_year_line));
    if (!by_year_line)
    {
        n_rows = 0;
        return;
    }
    const int sub = list_subline_font(list_font());
    for (int i = 0; i < n_rows; i++)
    {
        const struct scope_row *r = &scopes[i + 1];
        char *line = by_year_line[i];
        line[0] = '\0';
        struct sec s;
        const size_t mark = mem.used;
        if (sec_read(r->year, HISTORY_SEC_GENRES, 0, 20, &s))
        {
            for (uint32_t k = 0; k < s.n && k < 4; k++)
            {
                const uint8_t *e = sec_entry(&s, k);
                if (e[17] != 0 || !r->seconds)
                    break;
                char part[96], name[NAME_SIZE];
                snprintf(part, sizeof(part), "%s%s %d%%", line[0] ? " \xc2\xb7 " : "",
                         genre_row_name(e, &s, name, sizeof(name)),
                         (int)(((uint64_t)le32(e + 8) * 100 + r->seconds / 2)
                               / r->seconds));
                if (line[0] && text_w(sub, line) + text_w(sub, part) > width)
                    break;
                strlcat(line, part, sizeof(*by_year_line));
            }
        }
        mem.used = mark;
    }
}

/* the page's rows, read; false if its section isn't there */
static bool load_page(int width)
{
    page_memory();
    memset(&sec, 0, sizeof(sec));
    sec.pool = "";
    head_clear();
    n_rows = 0;
    row_entry = NULL;
    row_idx = NULL;
    row_album = NULL;
    genre_top = 0;
    by_year_row = false;
    const int year = pg->year;
    switch (pg->kind)
    {
        case PG_ENTRY:
            n_rows = n_scopes;
            break;
        case PG_SCOPE:
            load_scope_page();
            break;
        case PG_GENRE:
            load_genre_page();
            break;
        case PG_ARTIST:
            load_artist_page();
            break;
        case PG_SONGS:
            if (pg->by_artist)
                n_rows = artist_songs(pg->name, &sec, &row_entry);
            else if (sec_read(year, pg->type, pg->key, 20, &sec))
                n_rows = sec.n;
            break;
        case PG_ARTISTS:
            if (sec_read(year, pg->type, pg->key, 16, &sec))
                n_rows = sec.n;
            break;
        case PG_ALBUMS:
            if (sec_read(year, HISTORY_SEC_ALBUMS, pg->key, 20, &sec))
                n_rows = sec.n;
            break;
        case PG_GENRES:
            if (pg->small ? sec_read(year, HISTORY_SEC_GENRE_ROWS, pg->key, 20, &sec)
                          : sec_read(year, HISTORY_SEC_GENRES, 0, 20, &sec))
            {
                n_rows = sec.n;
                for (uint32_t i = 0; i < sec.n; i++)
                    genre_top = MAX(genre_top, le32(sec_entry(&sec, i) + 8));
            }
            by_year_row = !pg->small && year == 0 && n_scopes > 2;
            n_rows += by_year_row;
            break;
        case PG_BY_YEAR:
            load_by_year(width);
            break;
        case PG_MIXES:
            load_mixes();
            break;
        case PG_MILESTONES:
            if (sec_read(0, HISTORY_SEC_MILESTONES, 0, 16, &sec))
                n_rows = sec.n;
            break;
    }
    if (songs_page() || pg->kind == PG_ARTISTS || pg->kind == PG_ALBUMS)
    {
        row_idx = take(MAX(n_rows, 1) * sizeof(int32_t));
        row_album = take(MAX(n_rows, 1) * sizeof(int16_t));
        if (!row_idx || !row_album)
            row_idx = NULL, row_album = NULL;
        for (int i = 0; row_idx && i < n_rows; i++)
            row_idx[i] = -2;
    }
    return true;
}

/** pages opened **/

static int open_page(const struct page *p)
{
    if (depth >= STACK_MAX)
        return 0;
    stack[depth] = *p;
    stack[depth].sel = -1;
    depth++;
    transition_begin(TRANSITION_FORWARD);
    return P_OPENED;
}

static void page_init(struct page *p, int kind, int year, const char *name)
{
    memset(p, 0, sizeof(*p));
    p->kind = kind;
    p->year = year;
    strlcpy(p->name, name ? name : "", sizeof(p->name));
}

static int open_list(int kind, int type, int key, const char *name)
{
    struct page p;
    page_init(&p, kind, pg->year, name);
    p.type = type;
    p.key = key;
    return open_page(&p);
}

static int open_chart(int chart, const char *name)
{
    struct page p;
    page_init(&p, PG_CHART, pg->year, name);
    p.chart = chart;
    p.genre = pg->genre;
    if (chart == CH_ARTIST_YEARS)
        strlcpy(p.name, pg->name, sizeof(p.name));
    return open_page(&p);
}

/* What Select opens, or Play plays (play), on a row: a page opened, a
   screen to go to, or 0 for nothing */
static int open_menu_row(int row, bool play)
{
    const int year = pg->year;
    const int what = menu_rows[row];
    const int genre_key = pg->small ? 1000 + pg->key : 300 + pg->key;
    struct page p;
    if (play)
    {
        bool played = false;
        transition_begin(TRANSITION_FORWARD);
        switch (what)
        {
            case MR_SHUFFLE:
            case MR_TOP_SONGS:
                if (pg->kind == PG_GENRE)
                    played = play_key(year, genre_key, what == MR_SHUFFLE);
                else if (pg->kind == PG_ARTIST)
                {
                    const size_t mark = mem.used;
                    struct sec s;
                    uint16_t *entries;
                    const int count = artist_songs(pg->name, &s, &entries);
                    uint32_t *songs = take(MAX(count, 1) * sizeof(uint32_t));
                    int n = 0;
                    for (int i = 0; songs && i < count; i++)
                        if (!(le16(sec_entry(&s, entries[i]) + 10) & 0x01))
                            songs[n++] = le32(sec_entry(&s, entries[i]));
                    played = songs && play_songs(songs, n, 0, what == MR_SHUFFLE);
                    mem.used = mark;
                }
                break;
            case MR_TOP_ARTISTS:
                if (menu_values[row][0])
                    played = play_name(tag_virt_canonicalartist, menu_values[row]);
                break;
            case MR_ALBUMS:
                played = play_name(tag_virt_canonicalartist, pg->name);
                break;
            case MR_MIXES:
                played = play_key(year, year ? 500 : 510, false);
                break;
            default:
                break;
        }
        if (played)
            return GO_TO_WPS;
        transition_cancel();
        return 0;
    }
    switch (what)
    {
        case MR_HIGHLIGHTS:
            page_init(&p, PG_HIGHLIGHTS, year, str(LANG_HISTORY_HIGHLIGHTS));
            return open_page(&p);
        case MR_YEARS:
            return open_chart(CH_YEARS, str(LANG_HISTORY_YEARS));
        case MR_MONTHS:
            return open_chart(CH_MONTHS, str(LANG_HISTORY_MONTHS));
        case MR_CLOCK:
            return open_chart(CH_HOURS, str(LANG_HISTORY_CLOCK));
        case MR_DECADES:
            return open_chart(CH_DECADES, str(LANG_HISTORY_DECADES));
        case MR_OVER_THE_YEARS:
            return open_chart(pg->kind == PG_ARTIST ? CH_ARTIST_YEARS
                                                    : CH_GENRE_YEARS,
                              str(LANG_HISTORY_OVER_THE_YEARS));
        case MR_TOP_SONGS:
            if (pg->kind == PG_ARTIST)
            {
                page_init(&p, PG_SONGS, year, pg->name);
                p.by_artist = true;
                return open_page(&p);
            }
            return open_list(PG_SONGS,
                             pg->kind == PG_GENRE ? HISTORY_SEC_SONG_LIST
                                                  : HISTORY_SEC_SONGS,
                             pg->kind == PG_GENRE ? genre_key : 0,
                             str(LANG_HISTORY_TOP_SONGS));
        case MR_TOP_ARTISTS:
            return open_list(PG_ARTISTS,
                             pg->kind == PG_GENRE ? HISTORY_SEC_ARTIST_LIST
                                                  : HISTORY_SEC_ARTISTS,
                             pg->kind == PG_GENRE ? genre_key : 0,
                             str(LANG_HISTORY_TOP_ARTISTS));
        case MR_TOP_ALBUMS:
            return open_list(PG_ALBUMS, HISTORY_SEC_ALBUMS,
                             pg->kind == PG_GENRE ? genre_key : 0,
                             str(LANG_HISTORY_TOP_ALBUMS));
        case MR_GENRES:
            page_init(&p, PG_GENRES, year, str(LANG_GENRES));
            return open_page(&p);
        case MR_DISCOVERIES:
            return open_list(PG_ARTISTS, HISTORY_SEC_ARTIST_LIST, 700,
                             str(LANG_HISTORY_DISCOVERIES));
        case MR_MILESTONES:
            page_init(&p, PG_MILESTONES, 0, str(LANG_HISTORY_MILESTONES));
            return open_page(&p);
        case MR_MIXES:
            page_init(&p, PG_MIXES, year, str(LANG_HISTORY_MIXES));
            return open_page(&p);
        case MR_SHUFFLE:
            return open_menu_row(row, true);
        case MR_ALBUMS:
            /* the artist in Music's lists, which leave for it */
            transition_begin(TRANSITION_FORWARD);
            root_menu_ask_go_to_name(tag_virt_canonicalartist, pg->name);
            return GO_TO_WPS;
    }
    return 0;
}

static int open_row(int row, bool play)
{
    if (row < 0 || row >= n_rows)
        return 0;
    struct page p;
    char buf[NAME_SIZE];
    switch (pg->kind)
    {
        case PG_ENTRY:
            if (play)
                return 0;
            page_init(&p, PG_SCOPE, scopes[row].year,
                      scopes[row].year ? NULL : str(LANG_HISTORY_ALL_TIME));
            if (scopes[row].year)
                snprintf(p.name, sizeof(p.name), "%d", scopes[row].year);
            if (!scope_whole(p.year))
                return P_AGAIN;
            return open_page(&p);
        case PG_SCOPE:
        case PG_GENRE:
        case PG_ARTIST:
            return open_menu_row(row, play);
        case PG_SONGS:
        case PG_MILESTONES:
        {
            transition_begin(TRANSITION_FORWARD);
            bool played;
            if (pg->kind == PG_MILESTONES)
            {
                char path[MAX_PATH];
                played = history_song_get(row_song(row), NULL, NULL, NULL, NULL,
                                          path, sizeof(path))
                         && path[0] && tagtree_play_song_in_library(path);
            }
            else if (row_entry)
            {
                /* given back after: the page stays */
                const size_t used = mem.used;
                uint32_t *songs = take(n_rows * sizeof(uint32_t));
                int n = 0, from = 0;
                for (int i = 0; songs && i < n_rows; i++)
                {
                    if (le16(sec_entry(&sec, row_entry[i]) + 10) & 0x01)
                        continue;
                    if (i < row)
                        from = n + 1;
                    songs[n++] = le32(sec_entry(&sec, row_entry[i]));
                }
                played = songs && play_songs(songs, n, MIN(from, n - 1), false);
                mem.used = used;
            }
            else
                played = play_section(&sec, row, false);
            if (played)
                return GO_TO_WPS;
            transition_cancel();
            return 0;
        }
        case PG_ARTISTS:
        {
            const char *name = sec_str(&sec, le32(sec_entry(&sec, row)));
            if (play)
            {
                transition_begin(TRANSITION_FORWARD);
                if (play_name(tag_virt_canonicalartist, name))
                    return GO_TO_WPS;
                transition_cancel();
                return 0;
            }
            page_init(&p, PG_ARTIST, pg->year, name);
            return open_page(&p);
        }
        case PG_ALBUMS:
        {
            const char *name = sec_str(&sec, le32(sec_entry(&sec, row)));
            transition_begin(TRANSITION_FORWARD);
            if (play)
            {
                if (play_name(tag_album, name))
                    return GO_TO_WPS;
                transition_cancel();
                return 0;
            }
            root_menu_ask_go_to_album(name, -1);
            return GO_TO_WPS;
        }
        case PG_GENRES:
        {
            if (row >= (int)sec.n)
            {
                if (play)
                    return 0;
                page_init(&p, PG_BY_YEAR, 0, str(LANG_HISTORY_BY_YEAR));
                return open_page(&p);
            }
            const uint8_t *e = sec_entry(&sec, row);
            const char *name = genre_row_name(e, &sec, buf, sizeof(buf));
            int key = row;
            bool small = false;
            if (pg->small)
            {
                /* the small genre's number: those of the family rows before */
                struct sec rows, s;
                const size_t mark = mem.used;
                key = row;
                if (sec_read(pg->year, HISTORY_SEC_GENRES, 0, 20, &rows))
                    for (int r = 0; r < pg->key && r < (int)rows.n; r++)
                        if (sec_entry(&rows, r)[17] != 0
                            && sec_read(pg->year, HISTORY_SEC_GENRE_ROWS, r, 20, &s))
                            key += s.n;
                mem.used = mark;
                small = true;
            }
            else if (e[17] != 0)
            {
                /* a family row: its small genres */
                if (play)
                    return 0;
                page_init(&p, PG_GENRES, pg->year, name);
                p.small = true;
                p.key = row;
                return open_page(&p);
            }
            if (play)
            {
                transition_begin(TRANSITION_FORWARD);
                if (play_key(pg->year, small ? 1000 + key : 300 + key, false))
                    return GO_TO_WPS;
                transition_cancel();
                return 0;
            }
            page_init(&p, PG_GENRE, pg->year, name);
            p.small = small;
            p.key = key;
            p.genre = le32(e + 4);
            return open_page(&p);
        }
        case PG_BY_YEAR:
            if (play)
                return 0;
            page_init(&p, PG_GENRES, scopes[row + 1].year, str(LANG_GENRES));
            if (!scope_whole(p.year))
                return P_AGAIN;
            return open_page(&p);
        case PG_MIXES:
            transition_begin(TRANSITION_FORWARD);
            if (play_key(mixes[row].year, mixes[row].key, false))
                return GO_TO_WPS;
            transition_cancel();
            return 0;
    }
    return 0;
}

/* Whether Play on the row plays: songs, artists, albums, mixes, a genre;
   on the song playing it pauses, as in any list */
static bool row_plays(int row)
{
    if (row < 0 || row >= n_rows)
        return false;
    switch (pg->kind)
    {
        case PG_SONGS:
        case PG_MILESTONES:
            return !row_playing(row + head.rows, NULL);
        case PG_ARTISTS:
        case PG_ALBUMS:
        case PG_MIXES:
            return true;
        case PG_GENRES:
            return row < (int)sec.n && (pg->small || sec_entry(&sec, row)[17] == 0);
        case PG_SCOPE:
        case PG_GENRE:
        case PG_ARTIST:
            switch (menu_rows[row])
            {
                case MR_SHUFFLE:
                case MR_TOP_SONGS:
                    return pg->kind != PG_SCOPE;
                case MR_TOP_ARTISTS:
                    return menu_values[row][0];
                case MR_ALBUMS:
                    return true;
                case MR_MIXES:
                    return true;
                default:
                    return false;
            }
        default:
            return false;
    }
}

/* Before each frame: covers counted anew and read for the rows drawn, those
   next to them asked for, as Songs' (tree.c) */
static void before_draw(struct gui_synclist *list)
{
    if (!covers || lent())
        return;
    list_covers_frame();
    list_covers_draw_soon(list);
}

static int list_page(void)
{
    struct gui_synclist list;
    gui_synclist_init(&list, row_name, NULL, false, 1, NULL);
    gui_synclist_set_title(&list, pg->kind == PG_ENTRY
                                  ? (const char *)str(LANG_LISTENING_HISTORY)
                                  : pg->name, Icon_NOICON);
    gui_synclist_set_icon_callback(&list, NULL);
    const int width = list.parent[SCREEN_MAIN]->width;
    /* the rows' second line's room, beside a cover and before a chevron */
    const int line_room = width - LINE_COVER_SIZE - 3 * ui_metric(UI_METRIC_TEXT_INSET)
                          - ui_metric(UI_METRIC_VALUE_MARGIN_CHEVRON);
    head_geometry(list.line_height[SCREEN_MAIN]);
    load_page(line_room);
    list_covers_apply();
    covers = false;
    switch (pg->kind)
    {
        case PG_ENTRY:
        case PG_BY_YEAR:
            gui_synclist_set_subline_callback(&list, row_subline);
            gui_synclist_set_cover_callback(&list, row_cover);
            break;
        case PG_SONGS:
        case PG_ALBUMS:
        case PG_MIXES:
        case PG_MILESTONES:
            gui_synclist_set_subline_callback(&list, row_subline);
            covers = list_covers_on();
            if (covers)
            {
                gui_synclist_set_cover_callback(&list, row_cover);
                list_covers_opened();
            }
            break;
        case PG_ARTISTS:
            gui_synclist_set_subline_callback(&list, row_subline);
            /* with their covers as Artists has them now */
            covers = tagtree_artist_covers();
            if (covers)
            {
                gui_synclist_set_cover_callback(&list, row_cover);
                list_covers_opened();
            }
            break;
        case PG_GENRES:
        {
            gui_synclist_set_subline_callback(&list, row_subline);
            char widest[sizeof(list.value_widest)];
            minutes_text(widest, sizeof(widest), genre_top, estimated(pg->year));
            gui_synclist_set_value_callback(&list, row_value, widest);
            list.callback_draw_item = draw_genre_row;
            break;
        }
        default:
            list.callback_draw_item = draw_value_row;
            break;
    }
    gui_synclist_set_has_children_callback(&list, row_has_children);
    if (songs_page())
        gui_synclist_set_playing_callback(&list, row_playing);
    gui_synclist_set_before_draw(&list, before_draw);
    if (head.number[0])
    {
        head_layout(width, list.line_height[SCREEN_MAIN]);
        gui_synclist_set_block(&list, head.rows, draw_head);
        list.callback_is_group = row_is_group;
    }
    gui_synclist_set_nb_items(&list, head.rows + n_rows);
    if (n_rows > 0)
        gui_synclist_select_item(&list, head.rows + MAX(0, MIN(pg->sel, n_rows - 1)));
    page_gen = plugin_buffer_gen();

    int ret = 0;
    bool redraw = true;
    while (ret == 0)
    {
        if (lent())
        {
            ret = P_RELOAD;
            break;
        }
        if (redraw)
            gui_synclist_draw(&list);
        redraw = false;
        int timeout = list_do_action_timeout(&list, HZ / 2);
        if (covers)
            timeout = list_covers_timeout(timeout);
        keyclick_set_callback(gui_synclist_keyclick_callback, &list);
        int action = get_action(CONTEXT_TREE | ALLOW_SOFTLOCK, timeout);
        /* the list's row, a scroll's too, kept for the page. The buffer lent
           within get_action(): the page read again before the list draws
           it, as for an ACTION_REDRAW; the list's buttons handled for none
           first, which unhooks the list from the skin's redraws (list.c) */
        pg->sel = gui_synclist_get_sel_pos(&list) - head.rows;
        if (lent())
        {
            int none = ACTION_NONE;
            gui_synclist_do_button(&list, &none);
            ret = P_RELOAD;
            break;
        }
        if (covers && action != ACTION_NONE)
            list_covers_input();
        if (covers && list_covers_poll())
            redraw = true;
        const bool remote = get_action_statuscode(NULL) & ACTION_REMOTE;
        int row = gui_synclist_get_sel_pos(&list) - head.rows;
        /* Play on a row that plays: as Select there, a stock iPod's */
        const bool play = action == ACTION_LIST_PLAYPAUSE && !remote
                          && row_plays(row);
        if (play)
            action = ACTION_STD_OK;
        if (gui_synclist_do_button(&list, &action))
            continue;
        row = gui_synclist_get_sel_pos(&list) - head.rows;
        pg->sel = row;
        switch (action)
        {
            case ACTION_STD_OK:
                ret = open_row(row, play);
                if (ret == 0)
                    redraw = true;
                break;
            case ACTION_STD_CANCEL:
                transition_begin(TRANSITION_BACK);
                ret = P_BACK;
                break;
            case ACTION_TREE_WPS:
                /* Play with nothing playing: the music stopped resumes, as
                   from Music's lists */
                ret = GO_TO_PREVIOUS_MUSIC;
                break;
            case ACTION_TREE_STOP:
                if (now_playing_available())
                    ret = GO_TO_WPS;
                break;
            case ACTION_STD_MENU:
                ret = GO_TO_ROOT;
                break;
            case ACTION_REDRAW:
                redraw = true;
                break;
            default:
                if (default_event_handler(action) == SYS_USB_CONNECTED)
                    ret = GO_TO_ROOT;
                break;
        }
    }
    gui_synclist_scroll_stop(&list);
    return ret;
}

/** screens drawn whole: the viewport under the status bar **/

static struct viewport vp;

static void screen_begin(const char *title)
{
    sb_set_persistent_title(title, Icon_NOICON, SCREEN_MAIN);
    viewportmanager_theme_enable(SCREEN_MAIN, true, &vp);
    vp.flags &= ~VP_FLAG_ALIGNMENT_MASK;
}

static void screen_end(void)
{
    viewportmanager_theme_undo(SCREEN_MAIN, false);
}

static void put(int font, int x, int y, const char *s, unsigned colour)
{
    struct screen *display = &screens[SCREEN_MAIN];
    vp.font = font;
    display->set_drawmode(DRMODE_FG);
    display->set_foreground(colour);
    display->putsxy(x, y, (const unsigned char *)s);
    display->set_drawmode(DRMODE_SOLID);
}

/* lines of a text in font in the middle of the screen, broken between
   words */
static void put_middle(const char *text, int font, int y, unsigned colour)
{
    const int width = vp.width - 2 * EDGE;
    const int h = font_get(font)->height;
    char line[MAX_PATH];
    for (const char *p = text; *p && y < vp.height;)
    {
        const char *end = list_line_end(p, font, width);
        if (end <= p)
            break;
        strlcpy(line, p, MIN((size_t)(end - p) + 1, sizeof(line)));
        put(font, (vp.width - text_w(font, line)) / 2, y, line, colour);
        y += h;
        p = end;
        while (*p == ' ')
            p++;
    }
}

/* A message alone on the screen, until any button but the wheel's */
static int message(int lang)
{
    struct screen *display = &screens[SCREEN_MAIN];
    screen_begin(str(LANG_LISTENING_HISTORY));
    int ret = 0;
    bool redraw = true;
    while (!ret)
    {
        if (redraw)
        {
            display->set_viewport(&vp);
            display->clear_viewport();
            const int font = list_font();
            put_middle(str(lang), font, vp.height / 2 - font_get(font)->height,
                       ui_colour(UI_COLOUR_TEXT));
            display->update_viewport();
            display->set_viewport(NULL);
        }
        redraw = false;
        const int action = get_action(CONTEXT_TREE | ALLOW_SOFTLOCK, HZ / 2);
        switch (action)
        {
            case ACTION_STD_CANCEL:
            case ACTION_STD_OK:
                transition_begin(TRANSITION_BACK);
                ret = GO_TO_PREVIOUS;
                break;
            case ACTION_STD_MENU:
                ret = GO_TO_ROOT;
                break;
            case ACTION_TREE_WPS:
                ret = GO_TO_PREVIOUS_MUSIC;
                break;
            case ACTION_REDRAW:
                redraw = true;
                break;
            default:
                if (default_event_handler(action) == SYS_USB_CONNECTED)
                    ret = GO_TO_ROOT;
                break;
        }
    }
    screen_end();
    return ret;
}

/* "Preparing your report" and a bar of its progress, the theme's
   (theme_bar_draw()), while the build runs: 0 once it's done; Menu cancels
   it, which leaves every file whole */
static int preparing(void)
{
    struct screen *display = &screens[SCREEN_MAIN];
    screen_begin(str(LANG_LISTENING_HISTORY));
    int ret = 0, shown = -1;
    bool redraw = true, cancelled = false;
    for (;;)
    {
        int done, total;
        const int state = history_build_state(&done, &total);
        if (state != HISTORY_BUILD_RUNNING)
        {
            if (cancelled || state == HISTORY_BUILD_CANCELLED)
                ret = ret ? ret : GO_TO_PREVIOUS;
            else if (state == HISTORY_BUILD_FAILED)
                ret = message(LANG_HISTORY_FAILED);
            break;
        }
        const int part = total > 0 ? done * 1000 / total : 0;
        if (redraw || part != shown)
        {
            display->set_viewport(&vp);
            display->clear_viewport();
            const int font = list_font();
            const int y = vp.height / 2 - font_get(font)->height;
            put_middle(str(LANG_HISTORY_PREPARING), font, y,
                       ui_colour(UI_COLOUR_TEXT));
            const int w = THEME_BAR_WIDTH;
            theme_bar_draw(vp.x + (vp.width - w) / 2,
                           vp.y + y + font_get(font)->height + 10, w,
                           theme_bar_rows(w), w * part / 1000);
            display->update_viewport();
            display->set_viewport(NULL);
            shown = part;
        }
        redraw = false;
        const int action = get_action(CONTEXT_TREE | ALLOW_SOFTLOCK, HZ / 10);
        switch (action)
        {
            case ACTION_STD_CANCEL:
                history_build_cancel();
                cancelled = true;
                transition_begin(TRANSITION_BACK);
                break;
            case ACTION_STD_MENU:
                history_build_cancel();
                cancelled = true;
                ret = GO_TO_ROOT;
                break;
            case ACTION_REDRAW:
                redraw = true;
                break;
            default:
                /* USB: the database's thread lets the build go */
                if (default_event_handler(action) == SYS_USB_CONNECTED)
                {
                    history_build_cancel();
                    cancelled = true;
                    ret = GO_TO_ROOT;
                }
                break;
        }
    }
    screen_end();
    return ret;
}

/** charts **/

struct bar {
    uint32_t sec, plays;
    uint16_t flags;         /* 0x01 estimated */
    int16_t label;          /* a year, month, hour or decade */
    uint32_t top;           /* Years: the top artist, in the section's strings */
};

static struct bar *bars;
static int n_bars;

static void bar_label(const struct bar *b, char *buf, size_t size, bool head)
{
    switch (pg->chart)
    {
        case CH_MONTHS:
            if (head)
                format_date_text(buf, size, DATE_MONTH_YEAR, pg->year,
                                 b->label + 1, 1);
            else
                strlcpy(buf, month_name(b->label), size);
            break;
        case CH_HOURS:
            hour_text(buf, size, b->label, false);
            break;
        case CH_DECADES:
            if (head)
                snprintf(buf, size, str(LANG_HISTORY_DECADE), b->label);
            else
                snprintf(buf, size, "%d", b->label);
            break;
        default:
            snprintf(buf, size, "%d", b->label);
            break;
    }
}

static bool load_chart(void)
{
    page_memory();
    n_bars = 0;
    struct sec s;
    bars = NULL;
    switch (pg->chart)
    {
        case CH_YEARS:
            if (!sec_read(0, HISTORY_SEC_YEARS, 0, 16, &sec))
                return false;
            bars = take(sec.n * sizeof(struct bar));
            for (uint32_t i = 0; bars && i < sec.n; i++)
            {
                const uint8_t *e = sec_entry(&sec, i);
                bars[n_bars++] = (struct bar){ le32(e + 4), le32(e + 8),
                    (le16(e + 2) & HISTORY_YF_ALL_ESTIMATED) ? 1 : 0,
                    le16(e), le32(e + 12) };
            }
            break;
        case CH_MONTHS:
        case CH_HOURS:
        case CH_DECADES:
        {
            const int key = pg->chart == CH_MONTHS ? 1 : pg->chart == CH_HOURS ? 2 : 5;
            int first = 0;
            if (pg->chart == CH_DECADES)
            {
                uint8_t h[HISTORY_YEAR_HEAD];
                if (!history_cache_head(0, h))
                    return false;
                first = le32(h + HISTORY_YH_FIRST_DECADE);
            }
            if (!sec_read(pg->year, HISTORY_SEC_BARS, key, 8, &s))
                return false;
            bars = take(s.n * sizeof(struct bar));
            for (uint32_t i = 0; bars && i < s.n; i++)
            {
                const uint8_t *e = sec_entry(&s, i);
                bars[n_bars++] = (struct bar){ le32(e), le16(e + 4), le16(e + 6),
                    pg->chart == CH_DECADES ? first + 10 * (int)i : (int)i, 0 };
            }
            break;
        }
        case CH_GENRE_YEARS:
        case CH_ARTIST_YEARS:
        {
            const bool genre = pg->chart == CH_GENRE_YEARS;
            if (!sec_read(0, genre ? HISTORY_SEC_GENRE_YEARS : HISTORY_SEC_ARTIST_YEARS,
                          0, 0, &s) || !s.n)
                return false;
            /* rows of the same size: a name, its first year and how many */
            const int lead = genre ? 8 : 4;
            if (s.pool_size < (size_t)lead + 4)
                return false;
            const int years = le16(s.e + lead + 2);
            const size_t row = lead + 4 + 4 * years;
            if (s.n > s.pool_size / row)
                return false;
            s.row = row;
            s.pool = (const char *)s.e + s.n * row;
            s.pool_size -= s.n * row;
            for (uint32_t i = 0; i < s.n; i++)
            {
                const uint8_t *e = sec_entry(&s, i);
                if (genre ? le32(e + 4) != pg->genre
                          : strcasecmp(sec_str(&s, le32(e)), pg->name))
                    continue;
                const int first = le16(e + lead);
                bars = take(years * sizeof(struct bar));
                for (int y = 0; bars && y < years; y++)
                {
                    const int j = scope_of(first + y);
                    bars[n_bars++] = (struct bar){ le32(e + lead + 4 + 4 * y), 0,
                        j >= 0 && (scopes[j].flags & HISTORY_YF_ALL_ESTIMATED),
                        first + y, 0 };
                }
                break;
            }
            break;
        }
    }
    return n_bars > 0;
}

static void draw_chart(int sel)
{
    struct screen *display = &screens[SCREEN_MAIN];
    display->set_viewport(&vp);
    display->clear_viewport();
    const int lf = list_font(), sub = list_subline_font(lf);
    const unsigned text = ui_colour(UI_COLOUR_TEXT);
    const struct bar *b = &bars[sel];
    char buf[96], t[64];
    /* the head: what the bar is, its minutes, its plays and change, the
       year's top artist */
    int y = HEAD_TOP + 2;
    char fit[MAX_PATH];
    const int room = vp.width - 2 * EDGE;
    bar_label(b, buf, sizeof(buf), true);
    const char *what = fitted(buf, lf, room, fit, sizeof(fit));
    put(lf, EDGE, y, what, text);
    const bool about = b->flags & 0x01;
    minutes_text(t, sizeof(t), b->sec, about && pg->chart != CH_MONTHS);
    int mx = vp.width - EDGE - text_w(lf, t);
    if (EDGE + text_w(lf, what) + 8 > mx)
    {   /* not beside it (the photo's width, a long language): under it */
        y += font_get(lf)->height + 2;
        mx = EDGE;
    }
    put(lf, mx, y, t, accent());
    y += font_get(lf)->height + 2;
    buf[0] = '\0';
    if (b->plays)
        counted(buf, sizeof(buf), PLAYS(b->plays));
    if ((pg->chart == CH_YEARS || pg->chart == CH_GENRE_YEARS
         || pg->chart == CH_ARTIST_YEARS) && sel > 0 && !about
        && change_text(t, sizeof(t), b->sec, bars[sel - 1].sec, bars[sel - 1].label))
    {
        if (buf[0])
            strlcat(buf, " \xc2\xb7 ", sizeof(buf));
        strlcat(buf, t, sizeof(buf));
    }
    if (buf[0])
        put(sub, EDGE, y, fitted(buf, sub, room, fit, sizeof(fit)), quiet());
    y += font_get(sub)->height + 2;
    if (pg->chart == CH_YEARS && b->top)
    {
        snprintf(buf, sizeof(buf), str(LANG_HISTORY_TOP_ARTIST_IS),
                 sec_str(&sec, b->top));
        put(sub, EDGE, y, fitted(buf, sub, room, fit, sizeof(fit)), quiet());
    }
    y += font_get(sub)->height;
    /* the bars, the highest the area's height, one click apart */
    const int axis = vp.height - AXIS_H;
    const int top = y + 10;
    const int area = axis - top;
    uint32_t most = 1;
    for (int i = 0; i < n_bars; i++)
        most = MAX(most, bars[i].sec);
    const int pitch = MAX(room / MAX(n_bars, 1), 2);
    const int bw = MAX(pitch * 2 / 3, 1);
    const int x0 = EDGE + (room - pitch * n_bars) / 2 + (pitch - bw) / 2;
    const unsigned ground = ui_colour(UI_COLOUR_GROUND);
    const unsigned full = mix(ground, quiet(), 35), pale = mix(ground, quiet(), 15);
    for (int i = 0; i < n_bars; i++)
    {
        const int h = MAX((int)((uint64_t)area * bars[i].sec / most),
                          bars[i].sec ? 2 : 0);
        if (!h)
            continue;
        const unsigned c = i == sel ? accent() : (bars[i].flags & 0x01) ? pale : full;
        line_fill_rounded(display, x0 + i * pitch, axis - h, bw, h + BAR_ROUND,
                          MIN(BAR_ROUND, bw / 2), c);
    }
    /* the axis over the rounding's foot, and the labels: the first, the
       last and the chosen bar's, where they don't meet */
    display->set_drawmode(DRMODE_SOLID);
    display->set_foreground(ground);
    display->fillrect(0, axis + 1, vp.width, vp.height - axis - 1);
    display->set_foreground(mix(ground, quiet(), 30));
    display->hline(EDGE, vp.width - EDGE - 1, axis);
    const int ly = axis + (AXIS_H - font_get(sub)->height) / 2 + 1;
    char first[16], last[16], chosen[16];
    bar_label(&bars[0], first, sizeof(first), false);
    bar_label(&bars[n_bars - 1], last, sizeof(last), false);
    bar_label(b, chosen, sizeof(chosen), false);
    const int fw = text_w(sub, first), lw = text_w(sub, last), cw = text_w(sub, chosen);
    int cx = x0 + sel * pitch + bw / 2 - cw / 2;
    cx = MAX(EDGE, MIN(cx, vp.width - EDGE - cw));
    if (sel != 0 && cx > EDGE + fw + 6)
        put(sub, EDGE, ly, first, quiet());
    if (sel != n_bars - 1 && cx + cw + 6 < vp.width - EDGE - lw)
        put(sub, vp.width - EDGE - lw, ly, last, quiet());
    put(sub, cx, ly, chosen, text);
    display->update_viewport();
    display->set_viewport(NULL);
}

/* Select on a bar: its songs, or its year */
static int chart_open(int sel, bool play)
{
    const struct bar *b = &bars[sel];
    struct page p;
    char name[NAME_SIZE];
    int key = -1;
    switch (pg->chart)
    {
        case CH_MONTHS: key = 100 + b->label; break;
        case CH_HOURS: key = 200 + b->label; break;
        case CH_DECADES: key = 600 + sel; break;
        default: break;
    }
    if (play)
    {
        if (pg->chart == CH_YEARS)
        {
            transition_begin(TRANSITION_FORWARD);
            if (play_key(b->label, 500, false))
                return GO_TO_WPS;
        }
        else if (key >= 0)
        {
            transition_begin(TRANSITION_FORWARD);
            if (play_key(pg->year, key, false))
                return GO_TO_WPS;
        }
        transition_cancel();
        return 0;
    }
    if (key >= 0)
    {
        bar_label(b, name, sizeof(name), true);
        page_init(&p, PG_SONGS, pg->year, name);
        p.type = HISTORY_SEC_SONG_LIST;
        p.key = key;
        return has_section(pg->year, HISTORY_SEC_SONG_LIST, key) ? open_page(&p) : 0;
    }
    if (scope_of(b->label) < 0 || !scope_whole(b->label))
        return 0;
    snprintf(name, sizeof(name), "%d", b->label);
    page_init(&p, pg->chart == CH_GENRE_YEARS ? PG_GENRES : PG_SCOPE, b->label,
              pg->chart == CH_GENRE_YEARS ? (const char *)str(LANG_GENRES) : name);
    return open_page(&p);
}

static bool chart_click(int action, void *data)
{
    const int *sel = data;
    switch (action)
    {
        case ACTION_STD_NEXT:
        case ACTION_STD_NEXTREPEAT:
            return *sel < n_bars - 1;
        case ACTION_STD_PREV:
        case ACTION_STD_PREVREPEAT:
            return *sel > 0;
        default:
            return true;
    }
}

static int chart_page(void)
{
    if (!load_chart())
        return P_BACK;
    int sel = pg->sel;
    if (sel < 0 || sel >= n_bars)
    {
        /* the newest year, or the bar with most */
        sel = n_bars - 1;
        if (pg->chart == CH_MONTHS || pg->chart == CH_HOURS)
            for (int i = 0; i < n_bars; i++)
                if (bars[i].sec > bars[sel].sec)
                    sel = i;
    }
    screen_begin(pg->name);
    const unsigned gen = plugin_buffer_gen();
    int ret = 0;
    bool redraw = true;
    while (!ret)
    {
        if (plugin_buffer_gen() != gen)
        {
            ret = P_RELOAD;
            break;
        }
        if (redraw)
            draw_chart(sel);
        redraw = false;
        keyclick_set_callback(chart_click, &sel);
        const int action = get_action(CONTEXT_TREE | ALLOW_SOFTLOCK, HZ / 2);
        const bool remote = get_action_statuscode(NULL) & ACTION_REMOTE;
        if (remote && gui_list_skip_track(action))
            continue;
        switch (action)
        {
            case ACTION_STD_NEXT:
            case ACTION_STD_NEXTREPEAT:
                if (sel < n_bars - 1)
                {
                    sel++;
                    redraw = true;
                }
                break;
            case ACTION_STD_PREV:
            case ACTION_STD_PREVREPEAT:
                if (sel > 0)
                {
                    sel--;
                    redraw = true;
                }
                break;
            case ACTION_STD_OK:
                pg->sel = sel;
                ret = chart_open(sel, false);
                break;
            case ACTION_LIST_PLAYPAUSE:
                pg->sel = sel;
                if (!remote)
                    ret = chart_open(sel, true);
                if (!ret)
                {
                    if (audio_status() & AUDIO_STATUS_PLAY)
                        wps_do_playpause(false);
                    else
                        ret = GO_TO_PREVIOUS_MUSIC;
                }
                break;
            case ACTION_LIST_SKIPNEXT:
            case ACTION_LIST_SKIPPREV:
                gui_list_skip_track(action);
                break;
            case ACTION_STD_CANCEL:
                transition_begin(TRANSITION_BACK);
                ret = P_BACK;
                break;
            case ACTION_STD_MENU:
                ret = GO_TO_ROOT;
                break;
            case ACTION_TREE_STOP:
                if (now_playing_available())
                    ret = GO_TO_WPS;
                break;
            case ACTION_REDRAW:
                redraw = true;
                break;
            default:
                if (default_event_handler(action) == SYS_USB_CONNECTED)
                    ret = GO_TO_ROOT;
                break;
        }
    }
    pg->sel = sel;
    screen_end();
    return ret;
}

/** Highlights **/

struct story {
    const uint8_t *e;       /* its H row */
    uint32_t colour;        /* its cover's, cover_palette.h */
};
static struct story stories[HISTORY_HIGHLIGHTS];
static int n_stories;
static fb_data *story_cover;    /* SLIDE squared */
static int story_cover_of = -1; /* the story it's of */
static void *slide_tmp;
static uint16_t *year_art;      /* the scope's collage, SLIDE squared */
static bool year_art_ok;
static uint32_t genre_seconds;  /* the top genre's */

static bool load_stories(void)
{
    page_memory();
    n_stories = 0;
    story_cover_of = -1;
    uint32_t colours[HISTORY_HIGHLIGHTS];
    for (int i = 0; i < HISTORY_HIGHLIGHTS; i++)
        colours[i] = COVER_COLOUR_UNKNOWN;
    year_art = take(SLIDE * SLIDE * sizeof(uint16_t));
    story_cover = take(SLIDE * SLIDE * sizeof(fb_data));
    slide_tmp = take(SLIDE * SLIDE * sizeof(fb_data) + ITUNESDB_SLIDE_ROOM);
    if (!year_art || !story_cover || !slide_tmp)
        return false;
    year_art_ok = history_art_get(pg->year, year_art, NULL, colours)
                  && art_drawn(year_art, SLIDE * SLIDE);
    struct sec g;
    genre_seconds = sec_read(pg->year, HISTORY_SEC_GENRES, 0, 20, &g) && g.n
                    ? le32(sec_entry(&g, 0) + 8) : 0;
    if (!sec_read(pg->year, HISTORY_SEC_HIGHLIGHTS, 0, 24, &sec))
        return false;
    for (uint32_t i = 0; i < sec.n && n_stories < HISTORY_HIGHLIGHTS; i++)
    {
        stories[n_stories].e = sec_entry(&sec, i);
        stories[n_stories].colour = colours[i];
        n_stories++;
    }
    return n_stories > 0;
}

/* hue in degrees, saturation and lightness out of 1000, of a cover's
   0xRRGGBB */
static void hsl_of(uint32_t c, int *h, int *s, int *l)
{
    const int r = (c >> 16) & 0xff, g = (c >> 8) & 0xff, b = c & 0xff;
    const int hi = MAX(r, MAX(g, b)), lo = MIN(r, MIN(g, b)), d = hi - lo;
    *l = (hi + lo) * 1000 / 510;
    if (!d)
    {
        *h = *s = 0;
        return;
    }
    *s = d * 1000 / (*l <= 500 ? hi + lo : 510 - hi - lo);
    int hue = hi == r ? 60 * (g - b) / d
            : hi == g ? 120 + 60 * (b - r) / d
                      : 240 + 60 * (r - g) / d;
    *h = (hue + 360) % 360;
}

/* A story's colours from its cover's: Neo's and the others' a deep tone of
   it under white text, as Cover Colours' Fill; Classic's its light screen
   tone under the theme's text */
struct story_look {
    unsigned ground, band, ink, soft, mark;
};

static void story_look(uint32_t colour, struct story_look *k)
{
    int h = 0, s = 0, l = 500;
    const bool grey = colour == COVER_COLOUR_UNKNOWN || (colour & COVER_COLOUR_GREY);
    if (!grey)
        hsl_of(colour, &h, &s, &l);
    if (ui_theme_classic_family())
    {
        const bool dark = ui_theme_dark();
        k->ink = ui_colour(UI_COLOUR_TEXT);
        k->ground = grey ? ui_colour(UI_COLOUR_GROUND)
                         : cover_palette_surface(h, MIN(s, 350), dark ? 140 : 950,
                                                 dark, k->ink, NULL);
        k->band = mix(k->ground, dark ? LCD_BLACK : LCD_WHITE, 45);
        k->soft = mix(k->ink, k->ground, 30);
        k->mark = accent();
    }
    else
    {
        k->ground = cover_palette_under_white(h, grey ? 0 : MIN(s, 650), 450);
        k->band = mix(k->ground, LCD_WHITE, 12);
        k->ink = LCD_WHITE;
        k->soft = mix(LCD_WHITE, k->ground, 22);
        k->mark = LCD_WHITE;
    }
}

static const char *story_title(int kind, char *buf, size_t size)
{
    const bool all = pg->year == 0;
    switch (kind)
    {
        case HISTORY_HL_YEAR:
            if (all)
                return str(LANG_HISTORY_ALL_TIME);
            snprintf(buf, size, str(LANG_HISTORY_YOUR_YEAR), pg->year);
            return buf;
        case HISTORY_HL_SONG:
            return str(all ? LANG_HISTORY_TOP_SONG : LANG_HISTORY_SONG_OF_YEAR);
        case HISTORY_HL_ARTIST:
            return str(all ? LANG_HISTORY_TOP_ARTIST : LANG_HISTORY_ARTIST_OF_YEAR);
        case HISTORY_HL_ALBUM:
            return str(all ? LANG_HISTORY_TOP_ALBUM : LANG_HISTORY_ALBUM_OF_YEAR);
        case HISTORY_HL_GENRE:
            return str(all ? LANG_HISTORY_TOP_GENRE : LANG_HISTORY_GENRE_OF_YEAR);
        case HISTORY_HL_DISCOVERY:
            return str(LANG_HISTORY_DISCOVERY);
        case HISTORY_HL_WHEN:
            return str(LANG_HISTORY_WHEN);
        case HISTORY_HL_COMEBACK:
            return str(LANG_HISTORY_COMEBACK);
        default:
            return str(LANG_HISTORY_MILESTONE);
    }
}

/* what a story says beside its cover: a name and a second line, a number
   and its unit, and up to three lines under them */
struct story_text {
    const char *name, *by;
    char number[24], unit[64];
    char line[3][96];
};

static void story_text(const uint8_t *e, struct story_text *t)
{
    memset(t, 0, sizeof(*t));
    const int kind = e[0];
    const uint32_t v1 = le32(e + 8), v2 = le32(e + 12);
    t->name = sec_str(&sec, le32(e + 16));
    t->by = sec_str(&sec, le32(e + 20));
    unsigned long n = 0;
    bool plays = false;
    const int i = scope_of(pg->year);
    switch (kind)
    {
        case HISTORY_HL_YEAR:
            t->name = t->by = "";
            /* as the scope's head has them */
            n = i >= 0 ? minutes_of(scopes[i].seconds,
                                    scopes[i].flags & HISTORY_YF_ALL_ESTIMATED)
                       : v1;
            if (i >= 0 && pg->year)
            {
                if (scope_of(pg->year - 1) >= 0)
                    change_text(t->line[0], sizeof(t->line[0]), scopes[i].seconds,
                                scopes[i].prev, pg->year - 1);
            }
            counted(t->line[t->line[0][0] ? 1 : 0], sizeof(t->line[0]), PLAYS(v2));
            {
                uint8_t h[HISTORY_YEAR_HEAD];
                if (history_cache_head(pg->year, h))
                {
                    char *l = t->line[t->line[1][0] ? 2 : 1];
                    if (pg->year)
                    {
                        if (le32(h + HISTORY_YH_NEW_ARTISTS))
                            counted(l, 96, le32(h + HISTORY_YH_NEW_ARTISTS),
                                    LANG_HISTORY_NEW_ARTISTS_ONE,
                                    LANG_HISTORY_NEW_ARTISTS_FEW,
                                    LANG_HISTORY_NEW_ARTISTS_MANY);
                    }
                    else
                        counted(l, 96, le32(h + HISTORY_YH_ARTISTS),
                                LANG_HISTORY_ARTISTS_ONE, LANG_HISTORY_ARTISTS_FEW,
                                LANG_HISTORY_ARTISTS_MANY);
                }
            }
            break;
        case HISTORY_HL_SONG:
        case HISTORY_HL_DISCOVERY:
            n = v1;
            plays = true;
            minutes_text(t->line[0], sizeof(t->line[0]), v2, false);
            break;
        case HISTORY_HL_ARTIST:
        case HISTORY_HL_ALBUM:
        case HISTORY_HL_COMEBACK:
            n = minutes_of(v1, false);
            if (kind == HISTORY_HL_COMEBACK)
                snprintf(t->line[0], sizeof(t->line[0]), str(LANG_HISTORY_LAST_HEARD),
                         (int)v2);
            else
                counted(t->line[0], sizeof(t->line[0]), PLAYS(v2));
            break;
        case HISTORY_HL_GENRE:
            n = minutes_of(genre_seconds, false);
            if (t->by[0])
                snprintf(t->line[0], sizeof(t->line[0]),
                         str(LANG_HISTORY_FAMILY_SHARE), t->by,
                         (int)((v2 + 5) / 10));
            t->by = "";
            break;
        case HISTORY_HL_WHEN:
            t->name = t->by = "";
            hour_text(t->number, sizeof(t->number), v1, true);
            strlcpy(t->unit, str(LANG_HISTORY_BUSIEST_HOUR), sizeof(t->unit));
            if (v2 < 7)
                snprintf(t->line[0], sizeof(t->line[0]),
                         str(LANG_HISTORY_BUSIEST_DAY),
                         str(LANG_HISTORY_SUNDAY + v2));
            return;
        default: /* a milestone */
            if (v1 == HISTORY_MS_FIRST)
                return;
            n = v2;
            plays = v1 < HISTORY_MS_MINUTES;
            break;
    }
    format_count_grouped(t->number, sizeof(t->number), n);
    if (plays)
        unit_of(t->unit, sizeof(t->unit), PLAY_UNIT(n));
    else
        unit_of(t->unit, sizeof(t->unit), MIN_UNIT(n));
}

/* text from x, y in font: on rows as wide as width, broken between words
   (list_line_end()), those that end by foot; the last of them cut with "…"
   where more is left. The y under them */
static int put_rows(const char *text, int font, int x, int y, int width,
                    int foot, unsigned colour)
{
    const int h = font_get(font)->height;
    char row[MAX_PATH], buf[MAX_PATH];
    /* the rows in the form of the whole, as a text cut short is */
    font_set_text_form(font_text_form((const unsigned char *)text, -1));
    for (const char *p = text; *p && y + h <= foot; y += h)
    {
        const char *end = p + strlen(p);
        if (y + 2 * h <= foot && text_w(font, p) > width)
            end = list_line_end(p, font, width);
        strlcpy(row, p, MIN((size_t)(end - p) + 1, sizeof(row)));
        put(font, x, y, fitted(row, font, width, buf, sizeof(buf)), colour);
        for (p = end; *p == ' '; p++)
            ;
    }
    font_set_text_form(-1);
    return y;
}

static void draw_dots(int story, const struct story_look *k)
{
    struct screen *display = &screens[SCREEN_MAIN];
    const int y = vp.height - DOTS_UP;
    const int x0 = (vp.width - (n_stories - 1) * DOT_PITCH - DOT) / 2;
    for (int i = 0; i < n_stories; i++)
        line_fill_rounded(display, x0 + i * DOT_PITCH, y, DOT, DOT, DOT / 2,
                          i == story ? k->ink : mix(k->ground, k->ink, 35));
}

static void draw_story(int story)
{
    struct screen *display = &screens[SCREEN_MAIN];
    const uint8_t *e = stories[story].e;
    struct story_look k;
    story_look(stories[story].colour, &k);
    display->set_viewport(&vp);
    display->set_background(k.ground);
    /* filled, not cleared: a clear shows a theme's backdrop (Dieter's
       paper) in place of the story's own ground */
    display->set_drawmode(DRMODE_SOLID);
    display->set_foreground(k.ground);
    display->fillrect(0, 0, vp.width, vp.height);
    /* the band and its title */
    display->set_foreground(k.band);
    display->fillrect(0, 0, vp.width, BAND_H);
    if (ui_theme_classic_family())
    {
        display->set_foreground(mix(k.ground, k.ink, 20));
        display->hline(0, vp.width - 1, BAND_H - 1);
    }
    const int lf = list_font(), sub = list_subline_font(lf), big = big_font();
    char buf[MAX_PATH], title[NAME_SIZE];
    const char *s = fitted(story_title(e[0], title, sizeof(title)), lf,
                           vp.width - 2 * EDGE, buf, sizeof(buf));
    put(lf, (vp.width - text_w(lf, s)) / 2, (BAND_H - font_get(lf)->height) / 2,
        s, k.ink);
    struct story_text t;
    story_text(e, &t);
    /* the cover, smaller where its number in the large font would not fit
       beside it whole (six figures), down to three quarters */
    const int beside = vp.width - EDGE - STORY_GAP - EDGE / 2;
    const int need = t.number[0] ? text_w(big, t.number) : 0;
    const int side = need > beside - SLIDE ? MAX(SLIDE * 3 / 4, beside - need) : SLIDE;
    /* the scope's four top albums for its year's story, else the album of
       the story's own */
    const int cy = BAND_H + STORY_TOP;
    bool shown = false;
    if (e[0] == HISTORY_HL_YEAR)
    {
        if (year_art_ok && side == SLIDE)
        {
            display->bitmap_part((const fb_data *)year_art, 0, 0,
                                 STRIDE(SCREEN_MAIN, SLIDE, SLIDE), EDGE, cy,
                                 SLIDE, SLIDE);
            shown = true;
        }
        else if (year_art_ok)
        {
            /* scaled through the stories' cover */
            scale((const fb_data *)year_art, SLIDE, SLIDE, false, story_cover,
                  side, side);
            story_cover_of = -1;
            display->bitmap_part(story_cover, 0, 0, STRIDE(SCREEN_MAIN, side, side),
                                 EDGE, cy, side, side);
            shown = true;
        }
    }
    else
    {
        if (story_cover_of != story)
        {
            story_cover_of = song_slide(le32(e + 4), story_cover, side, slide_tmp)
                             ? story : -2;
        }
        if (story_cover_of == story)
        {
            display->bitmap_part(story_cover, 0, 0, STRIDE(SCREEN_MAIN, side, side),
                                 EDGE, cy, side, side);
            shown = true;
        }
    }
    if (!shown)
    {
        display->set_drawmode(DRMODE_SOLID);
        display->set_foreground(mix(k.ground, k.ink, 15));
        display->fillrect(EDGE, cy, side, side);
    }
    display->set_background(k.ground);
    line_round_corners(display, EDGE, cy, side, side,
                       ui_metric(UI_METRIC_HEADER_COVER_RADIUS));
    /* the texts beside it */
    const int x = EDGE + side + STORY_GAP, room = vp.width - x - EDGE / 2;
    int y = cy;
    if (t.name[0])
    {
        put(lf, x, y, fitted(t.name, lf, room, buf, sizeof(buf)), k.ink);
        y += font_get(lf)->height;
    }
    if (t.by[0])
    {
        put(sub, x, y, fitted(t.by, sub, room, buf, sizeof(buf)), k.soft);
        y += font_get(sub)->height;
    }
    if (t.number[0])
    {
        /* in the large font where it fits beside the cover */
        const int nf = text_w(big, t.number) <= room ? big : lf;
        y += y > cy ? STORY_TOP * 2 / 3 : STORY_TOP * 2 / 3 - 1;
        put(nf, x, y - digits_dy(nf), t.number, k.ink);
        y += digits_h(nf) + (nf == big ? digits_h(nf) / 4 + 2 : 4);
        const int uf = unit_font();
        put(uf, x, y, fitted(t.unit, uf, room, buf, sizeof(buf)), k.ink);
        y += font_get(uf)->height + STORY_TOP * 2 / 3 - 1;
    }
    /* the lines a dot's size above the dots, a row kept for each line
       after */
    const int foot = vp.height - DOTS_UP - DOT, h = font_get(sub)->height;
    int after = 0;
    for (int i = 0; i < 3; i++)
        after += t.line[i][0] != 0;
    for (int i = 0; i < 3; i++)
    {
        if (!t.line[i][0])
            continue;
        after--;
        const unsigned c = i == 0 && e[0] == HISTORY_HL_YEAR && pg->year
                           ? k.mark : k.soft;
        y = put_rows(t.line[i], sub, x, y, room, foot - after * h, c);
    }
    draw_dots(story, &k);
    display->set_background(ui_colour(UI_COLOUR_GROUND));
    display->set_viewport(NULL);
    /* the status line on the story's ground, its hairline in the band's
       colour, but in the Classic family: drawn after the page, before the
       page's update */
    if (cover_palette_status_fill(k.ground, k.band, k.ink, k.soft))
        viewportmanager_theme_changed(THEME_STATUSBAR);
    display->set_viewport(&vp);
    display->update_viewport();
    display->set_viewport(NULL);
}

/* Play on a story: what it tells of */
static int story_play(int story)
{
    const uint8_t *e = stories[story].e;
    const char *name = sec_str(&sec, le32(e + 16));
    char path[MAX_PATH];
    bool played = false;
    transition_begin(TRANSITION_FORWARD);
    switch (e[0])
    {
        case HISTORY_HL_YEAR:
            played = play_key(pg->year, pg->year ? 500 : 510, false);
            break;
        case HISTORY_HL_SONG:
        case HISTORY_HL_DISCOVERY:
        case HISTORY_HL_MILESTONE:
            played = history_song_get(le32(e + 4), NULL, NULL, NULL, NULL, path,
                                      sizeof(path))
                     && path[0] && tagtree_play_song_in_library(path);
            break;
        case HISTORY_HL_ARTIST:
        case HISTORY_HL_COMEBACK:
            played = play_name(tag_virt_canonicalartist, name);
            break;
        case HISTORY_HL_ALBUM:
            played = play_name(tag_album, name);
            break;
        case HISTORY_HL_GENRE:
            played = play_key(pg->year, 300, true);
            break;
        case HISTORY_HL_WHEN:
            played = play_key(pg->year, 200 + le32(e + 8), false);
            break;
    }
    if (played)
        return GO_TO_WPS;
    transition_cancel();
    return 0;
}

static int highlights_page(void)
{
    if (!load_stories())
        return P_BACK;
    int story = MAX(0, MIN(pg->sel, n_stories - 1));
    screen_begin(pg->name);
    const unsigned gen = plugin_buffer_gen();
    int ret = 0;
    bool redraw = true;
    while (!ret)
    {
        if (plugin_buffer_gen() != gen)
        {
            ret = P_RELOAD;
            break;
        }
        if (redraw)
            draw_story(story);
        redraw = false;
        keyclick_set_callback(chart_click, &story);
        n_bars = n_stories; /* the click's ends */
        const int action = get_action(CONTEXT_TREE | ALLOW_SOFTLOCK, HZ / 2);
        const bool remote = get_action_statuscode(NULL) & ACTION_REMOTE;
        if (remote && gui_list_skip_track(action))
            continue;
        switch (action)
        {
            case ACTION_STD_NEXT:
            case ACTION_STD_NEXTREPEAT:
                if (story < n_stories - 1)
                {
                    story++;
                    redraw = true;
                }
                break;
            case ACTION_STD_PREV:
            case ACTION_STD_PREVREPEAT:
                if (story > 0)
                {
                    story--;
                    redraw = true;
                }
                break;
            /* Select and the iPod's own Next show the next story, round
               from the last, its Previous the one before, round from the
               first, as About's cards do: unlike in a list, here they skip
               no track (a remote's still do, above) */
            case ACTION_STD_OK:
            case ACTION_LIST_SKIPNEXT:
                story = (story + 1) % n_stories;
                redraw = true;
                break;
            case ACTION_LIST_SKIPPREV:
                story = (story + n_stories - 1) % n_stories;
                redraw = true;
                break;
            case ACTION_LIST_PLAYPAUSE:
                pg->sel = story;
                if (!remote)
                    ret = story_play(story);
                if (!ret)
                {
                    if (audio_status() & AUDIO_STATUS_PLAY)
                        wps_do_playpause(false);
                    else
                        ret = GO_TO_PREVIOUS_MUSIC;
                }
                break;
            case ACTION_STD_CANCEL:
                transition_begin(TRANSITION_BACK);
                ret = P_BACK;
                break;
            case ACTION_STD_MENU:
                ret = GO_TO_ROOT;
                break;
            case ACTION_TREE_STOP:
                if (now_playing_available())
                    ret = GO_TO_WPS;
                break;
            case ACTION_REDRAW:
                redraw = true;
                break;
            default:
                if (default_event_handler(action) == SYS_USB_CONNECTED)
                    ret = GO_TO_ROOT;
                break;
        }
    }
    pg->sel = story;
#ifdef ITUNESDB_HAVE_ART
    itunesdb_slides_done();
#endif
    /* the status line in the theme's colours again, what's round the next
       screen cleared in them and the line drawn whole */
    const bool tinted = cover_palette_status_filled();
    if (tinted)
        cover_palette_leave();
    viewportmanager_theme_undo(SCREEN_MAIN, tinted);
    return ret;
}

/** the screen **/

/* the report asked for as the screen opens anew: made first if it must
   be, with music stopped; 0 to show it */
static int prepare(void)
{
    bool stopped;
    const int request = history_request(&stopped);
    /* The check that the report is up to date reads every plays file, on
       an iPod after the disk has spun up if it slept, and making it stops
       the music first: longer than the slide into the screen waits for it
       (transition.c), past which the screen would show without one. It
       waits as long again from here, for the screen drawn next */
    transition_wait(HZ / 2);
    switch (request)
    {
        case HISTORY_REQUEST_FRESH:
            return 0;
        case HISTORY_REQUEST_BUILDING:
            return preparing();
        case HISTORY_REQUEST_OFF:
            /* the report made before the setting was turned off, if any */
            if (history_report_built())
                return 0;
            return message(LANG_HISTORY_OFF);
        default:
            /* BUSY; and FAILED, a source of a later format (a newer
               firmware's, gone back from): not LANG_HISTORY_FAILED's
               memory or disk space */
            return message(LANG_HISTORY_NOT_NOW);
    }
}

/* the pages from the one at depth on: a GO_TO_ screen, or P_AGAIN for the
   report asked for again from the entry */
static int pages(void)
{
    for (;;)
    {
        pg = &stack[depth - 1];
        /* the plugins' buffer taken meanwhile: the entry read again */
        if (plugin_buffer_gen() != mem.gen)
        {
            if (!mem_take() || !load_entry())
                return GO_TO_PREVIOUS;
        }
        int r;
        switch (pg->kind)
        {
            case PG_HIGHLIGHTS:
                r = highlights_page();
                break;
            case PG_CHART:
                r = chart_page();
                break;
            default:
                r = list_page();
                break;
        }
        if (r == P_BACK)
        {
            if (depth == 1)
            {
                depth = 0;
                return GO_TO_PREVIOUS;
            }
            depth--;
            continue;
        }
        if (r == P_OPENED)
            continue;
        if (r == P_RELOAD)
        {
            /* as a theme loaded by Night Mode: the same page and row, the
               music as it was; anew only if the entry can't be read */
            if (mem_take() && load_entry())
                continue;
            return P_AGAIN;
        }
        if (r == P_AGAIN)
        {
            if (pg->kind == PG_ENTRY || depth == 1 || scope_of(pg->year) < 0
                || history_report_stale())
                return P_AGAIN;
            mem_take();
            load_entry();
            continue;
        }
        return r;
    }
}

static int run(void)
{
    for (;;)
    {
        if (!mem_take())
            return GO_TO_PREVIOUS;
        if (depth == 0)
        {
            memset(checked, 0, sizeof(checked));
            const int r = prepare();
            if (r)
                return r;
            page_init(&stack[0], PG_ENTRY, 0, NULL);
            depth = 1;
        }
        if (!load_entry())
            return GO_TO_PREVIOUS;
        /* and for the entry's rows, read from each year's files, as coming
           back from Now Playing too */
        transition_wait(HZ / 2);
        if (n_scopes == 0)
        {
            depth = 0;
            return message(LANG_HISTORY_EMPTY);
        }
        const int r = pages();
        if (r != P_AGAIN)
            return r;
        depth = 0;
    }
}

void history_screen_new(void)
{
    depth = 0;
}

int history_screen(void)
{
    if (!tagcache_is_usable() || !tagtree_ready())
        return GO_TO_PREVIOUS;
    const bool was_wide = menu_wide();
    if (!was_wide)
        menu_set_wide(true);
    push_current_activity(ACTIVITY_DATABASEBROWSER);
    const int ret = run();
    if (!was_wide)
        menu_set_wide(false);
    if (ret == GO_TO_WPS || ret == GO_TO_PREVIOUS_MUSIC)
        pop_current_activity_without_refresh();
    else
        pop_current_activity();
    return ret;
}

#endif /* HAVE_LISTENING_HISTORY */
