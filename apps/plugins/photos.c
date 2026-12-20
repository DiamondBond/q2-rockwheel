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

/* Photos, as on a stock iPod Video, iPod photo or iPod classic: the albums
   Finder syncs, a grid of thumbnails, full screen photos and a slideshow.
   Reads Photos/Photo Database and the thumbnails Finder scales for the iPod
   into Photos/Thumbs/F*.ithmb, which are RGB565 frames scaled for the
   screen. The record layouts are the ones libgpod documents. */

#include "plugin.h"
#include "lib/helper.h"
#include "lib/configfile.h"
#include "photos_panel.h"
#include "mh_walk.h"

#define PHOTOS_DIR  "/Photos"
#define PHOTO_DB    PHOTOS_DIR "/Photo Database"
#define CONFIG_FILE "photos.cfg"
#define CONFIG_VERSION 1

#if (LCD_WIDTH == 320) && (LCD_HEIGHT == 240) && defined(IPOD_6G)
/* the two of the iPod classic's formats shown here, as the description
   RockWheel's USB mode gives Finder has them (ipod_sysinfo_6g.h): 1066, the
   grid's, 64x64 and cut to fill, and 1024, the full screen */
#define GRID_FORMAT   1066
#define GRID_W        64
#define GRID_H        64
#define SCREEN_FORMAT 1024

/* The grid as stock 2.0.5's: 5x3 cells of 62x63, each its thumbnail 1:1 from
   the thumbnail's column 1 and row 0, as stock cuts it; an info row over
   them, with the album's count and the selected photo's date */
#define CELL_W      62
#define CELL_H      63
#define CUT_X       1
#define GRID_COLS   5
#define GRID_ROWS   3
#define GRID_INFO
#elif (LCD_WIDTH == 320) && (LCD_HEIGHT == 240)
/* the two of the iPod Video formats shown here */
#define GRID_FORMAT   1036 /* 50x41 thumbnails */
#define GRID_W        50
#define GRID_H        41
#define SCREEN_FORMAT 1024 /* full screen */

/* the grid as the classic's in the Video's thumbnails, 1:1: 6x5 of them,
   with no info row */
#define GRID_COLS   6
#define GRID_ROWS   5
#else
/* The iPod photo's, as the description RockWheel's USB mode gives Finder
   has them (ImageSpecifications, ipod_sysinfo_photo.h): those of Apple's
   firmware 1.0, where 1.2.1 and its disk mode have 1020 'B565' for the full
   screen instead. 1009 41x30, cut to fill, its rows 42 pixels for the 4
   bytes they are aligned to; 1015 130x88, fitted, read only to tell how 1013
   is kept; 1013 the full screen, fitted, by the description kept as the
   panel takes it: rows of 176 pixels, each one of the screen's columns. How
   a synced frame really lies is told by the photos (SCREEN_TURNED). */
#define GRID_FORMAT   1009
#define GRID_W        41
#define GRID_H        30
#define SCREEN_FORMAT 1013
#define SCREEN_TURNED
#define SCREEN_REF_FORMAT 1015
#define SCREEN_REF_W  130
#define SCREEN_REF_H  88

/* the grid as the classic's in the iPod photo's thumbnails, 1:1: 5x5 of
   them, with no info row */
#define GRID_COLS   5
#define GRID_ROWS   5
#endif
/* A cell shows CELL_W x CELL_H of its thumbnail from column CUT_X, row 0:
   the whole thumbnail but on the classic. The cells 2 px apart, the
   selected one framed in yellow inside it, 2 px wide, and no scrollbar */
#ifndef CELL_W
#define CELL_W      GRID_W
#define CELL_H      GRID_H
#define CUT_X       0
#endif
#define CELL_GAP    2
#define GRID_PAGE   (GRID_COLS * GRID_ROWS)
#define CELLS_W     (GRID_COLS * CELL_W + (GRID_COLS - 1) * CELL_GAP)
#define CELLS_H     (GRID_ROWS * CELL_H + (GRID_ROWS - 1) * CELL_GAP)
/* the cells' top under a theme's title bar, as the stock Video's first one
   sits under its own; on the classic the last row's foot a row over the
   screen's, as stock's, the info row between */
#define CELLS_UNDER_BAR 3
#ifdef GRID_INFO
/* the info row's height with no bar over it, the row and the cells then in
   the middle of the screen; the count and the date 4 px in from the cells'
   sides */
#define INFO_H      22
#define INFO_INSET  4
#endif
#define DARK_THEME  (rb->global_settings->dark_theme)
#define GRID_EMPTY  (DARK_THEME ? LCD_RGBPACK(0x24, 0x24, 0x28) : LCD_RGBPACK(0xe8, 0xe8, 0xe8))
#define GRID_SELECT LCD_RGBPACK(0xf0, 0xb8, 0x20)

#if defined(UI_CLASSIC_7G) && defined(UI_CLASSIC_5G_POWER) \
    && defined(USB_IPOD_IDENTITY)
/* Classic (7G)'s grid as stock 2.0.5's, in either look: its dark title bar
   (classic7g_photos_bar()) with the shadow under it, its ground, the text's
   grey and the frame of two yellow pixels and one darker inside them */
#define STOCK_GRID
#include "gui/classic5g_power.h"
#define STOCK_BAR_ROWS   CLASSIC7G_SETTINGS_TOP
#define STOCK_SHADOW     LCD_RGBPACK(0x18, 0x18, 0x18)
#define STOCK_SHADOW_2   LCD_RGBPACK(0x18, 0x1c, 0x18)
#define STOCK_GROUND     LCD_RGBPACK(0x21, 0x20, 0x21)
#define STOCK_TEXT       LCD_RGBPACK(0x94, 0x92, 0x94)
#define STOCK_FRAME      LCD_RGBPACK(0xff, 0xc3, 0x18)
#define STOCK_FRAME_IN   LCD_RGBPACK(0xd6, 0xa2, 0x21)
#define STOCK_EMPTY      LCD_RGBPACK(0x3a, 0x39, 0x3a)
#endif

#define TEXT(id)   ((const char *)rb->str(id))

/* a photo and where its frames are */
struct photo {
    uint32_t id;
    uint32_t grid_offset;
    uint32_t screen_offset;
    uint8_t grid_file;    /* N of F<GRID_FORMAT>_N.ithmb, 0 when missing */
    uint8_t screen_file;  /* N of F<SCREEN_FORMAT>_N.ithmb, 0 when missing */
    uint8_t grid_x, grid_y, grid_w, grid_h; /* the picture in its thumbnail */
#ifdef GRID_INFO
    /* the day it was taken, 1 January 1904 day 1, 0 unknown: in the two
       bytes the struct had spare, which keeps it 20 */
    uint16_t taken;
#endif
#ifdef SCREEN_TURNED
    uint32_t ref_offset;
    uint8_t ref_file;     /* N of F1015_N.ithmb, 0 when missing */
    uint8_t ref_x, ref_y, ref_w, ref_h; /* the picture in it */
#endif
};

struct album {
    char name[96];
    bool library;
    int count;
    uint32_t *items; /* image ids while parsing, then indexes in photos[] */
};

static struct photo *photos;
static int photo_count;
static struct album *albums;
static int album_count;
static int grid_stride = GRID_W;

static unsigned char *mem;
static size_t mem_left;

static fb_data *screen_buf;
static fb_data grid_buf[GRID_W * GRID_H * 2];
/* the first cell's top left */
static int grid_x0, grid_y0;
/* what the grid has of the screen: under the theme's bar, or all of it */
static struct viewport grid_area;
#ifdef GRID_INFO
/* the info row's top and height, and its font: the theme's for an album's
   counts, as its header over the songs has them */
static int info_y, info_h;
static int info_font = FONT_UI;
#endif
/* the grid's colours, the theme's; or stock's in Classic (7G), whose bar
   the grid draws itself; and whether the theme's bar may be over it */
static struct {
    unsigned ground, text, frame, empty;
    bool stock, theme_bar;
} look;
#ifdef STOCK_GRID
static int bar_state; /* what the stock bar shows, to draw it again */
#endif

/* slideshow settings, as on the stock iPod */
static const int slide_times[] = { 0, 2, 3, 5, 10, 20 }; /* 0 is manual */
static int slide_time = 2;
static bool slide_repeat = false;
static bool slide_shuffle = false;

static struct configdata config[] = {
    { TYPE_INT, 0, ARRAYLEN(slide_times) - 1, { .int_p = &slide_time },
      "time per slide", NULL },
    { TYPE_BOOL, 0, 1, { .bool_p = &slide_repeat }, "repeat", NULL },
    { TYPE_BOOL, 0, 1, { .bool_p = &slide_shuffle }, "shuffle", NULL },
};

#define ACTION_PHOTOS_PLAY ACTION_WPS_PLAY
/* Previous and Next: a screen of the grid, as stock's; a photo where the
   wheel goes one too, in the photos full screen */
#define ACTION_PHOTOS_PAGE_PREV ACTION_WPS_SKIPPREV
#define ACTION_PHOTOS_PAGE_NEXT ACTION_WPS_SKIPNEXT

static const struct button_mapping photos_keys[] = {
    { ACTION_STD_PREV,       BUTTON_SCROLL_BACK,               BUTTON_NONE },
    { ACTION_STD_PREVREPEAT, BUTTON_SCROLL_BACK|BUTTON_REPEAT, BUTTON_NONE },
    { ACTION_STD_NEXT,       BUTTON_SCROLL_FWD,                BUTTON_NONE },
    { ACTION_STD_NEXTREPEAT, BUTTON_SCROLL_FWD|BUTTON_REPEAT,  BUTTON_NONE },
    { ACTION_PHOTOS_PAGE_PREV, BUTTON_LEFT|BUTTON_REL,         BUTTON_LEFT },
    { ACTION_PHOTOS_PAGE_NEXT, BUTTON_RIGHT|BUTTON_REL,        BUTTON_RIGHT },
    { ACTION_STD_OK,         BUTTON_SELECT|BUTTON_REL,         BUTTON_SELECT },
    { ACTION_STD_CANCEL,     BUTTON_MENU|BUTTON_REL,           BUTTON_MENU },
    { ACTION_STD_MENU,       BUTTON_MENU|BUTTON_REPEAT,        BUTTON_MENU },
    { ACTION_PHOTOS_PLAY,    BUTTON_PLAY|BUTTON_REL,           BUTTON_PLAY },
    LAST_ITEM_IN_LIST
};

/* Menu held: out to the main menu, from whichever screen */
static bool to_main_menu = false;
/* Play in a list with nothing playing, or held: out to Now Playing */
static bool to_now_playing = false;

static const struct button_mapping *get_keys(int context)
{
    (void)context;
    return photos_keys;
}

static int get_photos_action(int timeout)
{
    return rb->get_custom_action(CONTEXT_PLUGIN, timeout, get_keys);
}

static void *alloc(size_t size)
{
    size = (size + 3) & ~3;
    if (size > mem_left)
        return NULL;
    void *p = mem;
    mem += size;
    mem_left -= size;
    return p;
}

/* Photo Database parsing, through a small read cache */

static int db_fd = -1;
static unsigned char db_cache[4096];
static off_t db_cache_pos;
static int db_cache_len;

static const unsigned char *db_get(off_t pos, size_t len)
{
    /* the end not past 2^31, which the 32-bit sum below would wrap */
    if (len > sizeof(db_cache) || pos < 0 || pos > 0x7fffffff - (off_t)len)
        return NULL;
    if (pos < db_cache_pos || pos + (off_t)len > db_cache_pos + db_cache_len)
    {
        if (rb->lseek(db_fd, pos, SEEK_SET) != pos)
            return NULL;
        db_cache_pos = pos;
        db_cache_len = rb->read(db_fd, db_cache, sizeof(db_cache));
        if (db_cache_len < (int)len)
        {
            db_cache_len = 0;
            return NULL;
        }
    }
    return db_cache + (pos - db_cache_pos);
}

static uint32_t le32(const unsigned char *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t le16(const unsigned char *p)
{
    return p[0] | p[1] << 8;
}

/* a record with this tag at pos, at least len bytes of it */
static const unsigned char *db_record(off_t pos, const char *tag, size_t len)
{
    const unsigned char *p = db_get(pos, len);
    if (p && !rb->memcmp(p, tag, 4))
        return p;
    return NULL;
}

/* the text of a string mhod as UTF-8, its parent ending at end: the record
   within it, and the text within the record */
static void mhod_text(off_t pos, off_t end, char *buf, size_t size)
{
    buf[0] = '\0';
    const unsigned char *p = db_record(pos, "mhod", 36);
    if (!p || record_end(pos, p, end) < 0)
        return;
    const uint32_t total = le32(p + 8);
    size_t len = total > 36 ? MIN(le32(p + 24), total - 36) : 0;
    int encoding = p[28];
    if (encoding == 2)
    {
        /* UTF-16 takes at most 3 UTF-8 bytes a unit */
        len = MIN(len / 2, (size - 1) / 3);
        p = db_get(pos + 36, len * 2);
        if (p)
            *rb->utf16LEdecode(p, (unsigned char *)buf, len) = '\0';
    }
    else
    {
        bool cut = len > size - 1;
        len = MIN(len, size - 1);
        p = db_get(pos + 36, len);
        if (!p)
            return;
        rb->memcpy(buf, p, len);
        /* don't end on half a character */
        if (cut)
        {
            /* the last character's lead byte, and how long it should be */
            size_t lead = len;
            while (lead > 0 && ((unsigned char)buf[lead - 1] & 0xc0) == 0x80)
                lead--;
            if (lead > 0)
            {
                unsigned char c = buf[lead - 1];
                size_t need = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
                if (len - (lead - 1) < need)
                    len = lead - 1;
            }
        }
        buf[len] = '\0';
    }
}

/* N of ":Thumbs:F1024_N.ithmb" and the like */
static int ithmb_number(const char *name)
{
    const char *p = rb->strrchr(name, '_');
    int n = p ? rb->atoi(p + 1) : 0;
    return (n > 0 && n < 256) ? n : 0;
}

/* the frame at pos, in its mhod, which ends at end */
static void parse_mhni(off_t pos, off_t end, struct photo *photo)
{
    const unsigned char *p = db_record(pos, "mhni", 36);
    const off_t mhni_end = p ? record_end(pos, p, end) : -1;
    if (mhni_end < 0)
        return;
    uint32_t header_len = le32(p + 4);
    int format = le32(p + 16);
    uint32_t offset = le32(p + 20);
    uint32_t size = le32(p + 24);
    int vpad = (int16_t)le16(p + 28);
    int hpad = (int16_t)le16(p + 30);
    int height = (int16_t)le16(p + 32);
    int width = (int16_t)le16(p + 34);

    char name[96];
    mhod_text(next_record(pos, header_len, mhni_end), mhni_end, name,
              sizeof(name));
    int number = ithmb_number(name);

    if (format == GRID_FORMAT && size % (GRID_H * 2) == 0
        && size / (GRID_H * 2) >= GRID_W && size / (GRID_H * 2) <= 2 * GRID_W)
    {
        grid_stride = size / (GRID_H * 2);
        photo->grid_file = number;
        photo->grid_offset = offset;
        /* the picture, without the bars around it */
        if (hpad < 0 || vpad < 0 || width <= 0 || height <= 0
            || hpad + width > GRID_W || vpad + height > GRID_H)
        {
            hpad = vpad = 0;
            width = GRID_W;
            height = GRID_H;
        }
        photo->grid_x = hpad;
        photo->grid_y = vpad;
        photo->grid_w = width;
        photo->grid_h = height;
    }
    else if (format == SCREEN_FORMAT && size == LCD_WIDTH * LCD_HEIGHT * 2)
    {
        photo->screen_file = number;
        photo->screen_offset = offset;
    }
#ifdef SCREEN_TURNED
    else if (format == SCREEN_REF_FORMAT
             && size == SCREEN_REF_W * SCREEN_REF_H * 2
             && hpad >= 0 && vpad >= 0 && width > 0 && height > 0
             && hpad + width <= SCREEN_REF_W
             && vpad + height <= SCREEN_REF_H)
    {
        photo->ref_file = number;
        photo->ref_offset = offset;
        photo->ref_x = hpad;
        photo->ref_y = vpad;
        photo->ref_w = width;
        photo->ref_h = height;
    }
#endif
}

/* the photo at pos, which ends at end */
static void parse_mhii(off_t pos, off_t end, struct photo *photo)
{
    const unsigned char *p = db_record(pos, "mhii", 20);
    rb->memset(photo, 0, sizeof(*photo));
    if (!p)
        return;
    uint32_t header_len = le32(p + 4);
    int children = le32(p + 12);
    photo->id = le32(p + 16);
#ifdef GRID_INFO
    /* the date stock 2.0.5's info row shows: libgpod's orig_date, seconds
       from 1904 (its day at most 49711, in 2040); with it 0 stock shows
       none, and not the digitized date after it */
    if (header_len >= 44 && (p = db_get(pos, 44)))
    {
        const uint32_t t = le32(p + 40);
        photo->taken = t ? t / 86400 + 1 : 0;
    }
#endif

    off_t child = next_record(pos, header_len, end);
    for (int i = 0; i < children; i++)
    {
        p = db_record(child, "mhod", 14);
        const off_t next = p ? record_end(child, p, end) : -1;
        if (next < 0)
            break;
        if (le16(p + 12) == 2) /* a thumbnail */
            parse_mhni(next_record(child, le32(p + 4), next), next, photo);
        child = next;
    }
}

/* the album at pos, which ends at end */
static void parse_mhba(off_t pos, off_t end, struct album *album)
{
    const unsigned char *p = db_record(pos, "mhba", 31);
    rb->memset(album, 0, sizeof(*album));
    if (!p)
        return;
    uint32_t header_len = le32(p + 4);
    int mhods = le32(p + 12);
    int mhias = le32(p + 16);
    album->library = (p[30] == 1);

    off_t child = next_record(pos, header_len, end);
    for (int i = 0; i < mhods; i++)
    {
        p = db_record(child, "mhod", 14);
        const off_t next = p ? record_end(child, p, end) : -1;
        if (next < 0)
            return;
        if (le16(p + 12) == 1) /* the album name */
            mhod_text(child, end, album->name, sizeof(album->name));
        child = next;
    }

    /* checked before the product, which a broken count can wrap */
    if (mhias < 0 || (size_t)mhias > mem_left / sizeof(uint32_t))
        return;
    album->items = alloc(mhias * sizeof(uint32_t));
    if (!album->items)
        return;
    for (int i = 0; i < mhias; i++)
    {
        p = db_record(child, "mhia", 20);
        const off_t next = p ? record_end(child, p, end) : -1;
        if (next < 0)
            break;
        album->items[album->count++] = le32(p + 16);
        child = next;
    }
}

/* the items of the image (mhli) or album (mhla) list at pos, in the section
   that ends at end */
static bool parse_list(off_t pos, off_t end, bool images)
{
    const unsigned char *p = db_record(pos, images ? "mhli" : "mhla", 12);
    if (!p)
        return false;
    uint32_t header_len = le32(p + 4);
    int count = le32(p + 8);
    if (count < 0)
        return false;

    if (images)
    {
        /* as many as fit with half the memory, the rest is for albums */
        int fit = mem_left / 2 / sizeof(struct photo);
        if (count > fit)
            count = fit;
        photos = alloc(count * sizeof(struct photo));
        if (!photos)
            return false;
    }
    else
    {
        if ((size_t)count > mem_left / sizeof(struct album))
            return false;
        albums = alloc(count * sizeof(struct album));
        if (!albums)
            return false;
    }

    off_t item = next_record(pos, header_len, end);
    for (int i = 0; i < count; i++)
    {
        p = db_get(item, 12);
        const off_t next = p ? record_end(item, p, end) : -1;
        if (next < 0)
            break;
        if (images)
            parse_mhii(item, next, &photos[photo_count++]);
        else
            parse_mhba(item, next, &albums[album_count++]);
        item = next;
    }
    return true;
}

static int photo_cmp(const void *a, const void *b)
{
    uint32_t x = ((const struct photo *)a)->id;
    uint32_t y = ((const struct photo *)b)->id;
    return (x > y) - (x < y);
}

static int find_photo(uint32_t id)
{
    int lo = 0, hi = photo_count - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        if (photos[mid].id == id)
            return mid;
        if (photos[mid].id < id)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

static bool load_database(void)
{
    db_fd = rb->open(PHOTO_DB, O_RDONLY);
    if (db_fd < 0)
        return false;
    db_cache_pos = db_cache_len = 0;

    const unsigned char *p = db_record(0, "mhfd", 24);
    if (p)
    {
        const off_t end = record_end(0, p, MH_FILE_END);
        int sections = le32(p + 20);
        off_t pos = next_record(0, le32(p + 4), end);
        for (int i = 0; i < sections; i++)
        {
            p = db_record(pos, "mhsd", 14);
            const off_t next = p ? record_end(pos, p, end) : -1;
            if (next < 0)
                break;
            const off_t list = next_record(pos, le32(p + 4), next);
            int index = le16(p + 12);
            if (index == 1 && !photos)
                parse_list(list, next, true);
            else if (index == 2 && !albums)
                parse_list(list, next, false);
            pos = next;
        }
    }
    rb->close(db_fd);
    db_fd = -1;

    /* album items as indexes in photos[] */
    rb->qsort(photos, photo_count, sizeof(struct photo), photo_cmp);
    for (int i = 0; i < album_count; i++)
    {
        struct album *album = &albums[i];
        int n = 0;
        for (int j = 0; j < album->count; j++)
        {
            int index = find_photo(album->items[j]);
            if (index >= 0)
                album->items[n++] = index;
        }
        album->count = n;
    }
    /* the Photo Library first, the albums in their order */
    int library = -1;
    for (int i = 0; i < album_count && library < 0; i++)
        if (albums[i].library)
            library = i;
    if (library > 0)
    {
        struct album album = albums[library];
        rb->memmove(&albums[1], &albums[0], library * sizeof(struct album));
        albums[0] = album;
    }
    else if (library < 0 && photo_count > 0)
    {
        /* no library in the database: one with all the photos */
        struct album *all = alloc((album_count + 1) * sizeof(struct album));
        uint32_t *items = alloc(photo_count * sizeof(uint32_t));
        if (all && items)
        {
            rb->memset(&all[0], 0, sizeof(struct album));
            all[0].library = true;
            all[0].count = photo_count;
            all[0].items = items;
            for (int i = 0; i < photo_count; i++)
                items[i] = i;
            if (album_count > 0)
                rb->memcpy(&all[1], albums, album_count * sizeof(struct album));
            albums = all;
            album_count++;
        }
    }
    return photo_count > 0;
}

/* thumbnails and photos from the ithmb files */

struct ithmb {
    int format;
    int number;
    int fd;
};
static struct ithmb grid_ithmb = { GRID_FORMAT, 0, -1 };
static struct ithmb screen_ithmb = { SCREEN_FORMAT, 0, -1 };

static bool read_frame(struct ithmb *file, int number, uint32_t offset,
                       void *buf, size_t size)
{
    if (number == 0)
        return false;
    if (file->fd < 0 || file->number != number)
    {
        char path[MAX_PATH];
        if (file->fd >= 0)
            rb->close(file->fd);
        rb->snprintf(path, sizeof(path), PHOTOS_DIR "/Thumbs/F%d_%d.ithmb",
                     file->format, number);
        file->fd = rb->open(path, O_RDONLY);
        file->number = number;
        if (file->fd < 0)
            return false;
    }
    return rb->lseek(file->fd, offset, SEEK_SET) == (off_t)offset
        && rb->read(file->fd, buf, size) == (ssize_t)size;
}

#ifdef SCREEN_TURNED
static struct ithmb ref_ithmb = { SCREEN_REF_FORMAT, 0, -1 };
#endif

static void close_frames(void)
{
    if (grid_ithmb.fd >= 0)
        rb->close(grid_ithmb.fd);
    if (screen_ithmb.fd >= 0)
        rb->close(screen_ithmb.fd);
    grid_ithmb.fd = screen_ithmb.fd = -1;
#ifdef SCREEN_TURNED
    if (ref_ithmb.fd >= 0)
        rb->close(ref_ithmb.fd);
    ref_ithmb.fd = -1;
#endif
}

/* the grid */

static const char *album_name(const struct album *album)
{
    return album->library ? TEXT(LANG_PHOTO_LIBRARY) : album->name;
}

/* the top left of a cell */
static void cell_pos(int cell, int *x, int *y)
{
    *x = grid_x0 + (cell % GRID_COLS) * (CELL_W + CELL_GAP);
    *y = grid_y0 + (cell / GRID_COLS) * (CELL_H + CELL_GAP);
}

static void update_cell(int cell)
{
    int x, y;
    cell_pos(cell, &x, &y);
    rb->lcd_update_rect(x, y, CELL_W, CELL_H);
}

static void draw_cell(const struct album *album, int top, int index,
                      bool selected)
{
    if (index >= album->count)
        return;
    int x, y;
    cell_pos(index - top, &x, &y);

    const struct photo *photo = &photos[album->items[index]];
    if (read_frame(&grid_ithmb, photo->grid_file, photo->grid_offset,
                   grid_buf, grid_stride * GRID_H * sizeof(fb_data)))
    {
        /* the picture in the middle of its thumbnail, which the cell shows
           from column CUT_X; where it doesn't fill the cell, the ground */
        const int px = (GRID_W - photo->grid_w) / 2;
        const int py = (GRID_H - photo->grid_h) / 2;
        const int x0 = MAX(px, CUT_X), y0 = py;
        const int x1 = MIN(px + photo->grid_w, CUT_X + CELL_W);
        const int y1 = MIN(py + photo->grid_h, CELL_H);
        if (x0 > CUT_X || y0 > 0 || x1 < CUT_X + CELL_W || y1 < CELL_H)
        {
            rb->lcd_set_foreground(look.ground);
            rb->lcd_fillrect(x, y, CELL_W, CELL_H);
        }
        if (x1 > x0 && y1 > y0)
            rb->lcd_bitmap_part(grid_buf, photo->grid_x + x0 - px,
                                photo->grid_y + y0 - py, grid_stride,
                                x + x0 - CUT_X, y + y0, x1 - x0, y1 - y0);
    }
    else
    {
        /* a grey square with a dot, as the stock iPod shows */
        rb->lcd_set_foreground(look.empty);
        rb->lcd_fillrect(x, y, CELL_W, CELL_H);
        rb->lcd_set_foreground(LCD_RGBPACK(0x90, 0x90, 0x90));
        rb->lcd_fillrect(x + CELL_W / 2 - 3, y + CELL_H / 2 - 3, 6, 6);
    }
    if (selected)
    {
        rb->lcd_set_foreground(look.frame);
        rb->lcd_drawrect(x, y, CELL_W, CELL_H);
        rb->lcd_drawrect(x + 1, y + 1, CELL_W - 2, CELL_H - 2);
#ifdef STOCK_GRID
        if (look.stock)
        {
            rb->lcd_set_foreground(STOCK_FRAME_IN);
            rb->lcd_drawrect(x + 2, y + 2, CELL_W - 4, CELL_H - 4);
        }
#endif
    }
}

#ifdef GRID_INFO
/* The date of a photo's day taken (struct photo), 1 January 1904 day 1: the
   proleptic Gregorian calendar's, from the days since 1 March of year 0 */
static void mac_date(unsigned taken, int *year, int *month, int *day)
{
    /* 1 January 1904 is day 695361 from 1 March 0 */
    const long z = (long)taken - 1 + 695361;
    const long era = z / 146097;
    const long doe = z - era * 146097;
    const long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long mp = (5 * doy + 2) / 153;
    *day = doy - (153 * mp + 2) / 5 + 1;
    *month = mp < 10 ? mp + 3 : mp - 9;
    *year = yoe + era * 400 + (*month <= 2);
}

/* The info row: the album's count of photos at the left, the selected
   one's date at the right, as the firmware's other dates are written; the
   other way round in Arabic and Hebrew. The date left out if the two
   wouldn't fit */
static void draw_info(const struct album *album, int selected)
{
    /* its own viewport, its x not mirrored in Arabic and Hebrew */
    static struct viewport vp;
    rb->viewport_set_fullscreen(&vp, SCREEN_MAIN);
    vp.flags &= ~VP_FLAG_ALIGNMENT_MASK;
    vp.x = grid_x0 + INFO_INSET;
    vp.width = CELLS_W - 2 * INFO_INSET;
    vp.y = info_y;
    vp.height = info_h;
    vp.font = info_font;

    char count[48], date[48];
    rb->snprintf(count, sizeof(count),
                 rb->plural_str(album->count, LANG_PHOTO_COUNT_ONE,
                                LANG_PHOTO_COUNT_FEW, LANG_PHOTO_COUNT_MANY),
                 album->count);
    date[0] = '\0';
    const unsigned taken = photos[album->items[selected]].taken;
    if (taken)
    {
        int year, month, day;
        mac_date(taken, &year, &month, &day);
        rb->format_date_text(date, sizeof(date), DATE_DAY_MONTH_YEAR, year,
                             month, day);
    }
    int count_w, date_w, h;
    rb->font_getstringsize((const unsigned char *)count, &count_w, &h,
                           info_font);
    rb->font_getstringsize((const unsigned char *)date, &date_w, NULL,
                           info_font);
    if (count_w + h + date_w > vp.width)
        date_w = 0;
    const bool rtl = rb->lang_is_rtl();
    /* the texts' cells in the middle of the row, their band alone drawn
       again: over Classic (7G)'s the bar's shadow is the row's top */
    const int y = (vp.height - h) / 2;
    struct viewport *last = rb->lcd_set_viewport(&vp);
    rb->lcd_set_drawmode(DRMODE_SOLID);
    rb->lcd_set_foreground(look.ground);
    rb->lcd_fillrect(0, y, vp.width, h);
    rb->lcd_set_foreground(look.text);
    rb->lcd_set_drawmode(DRMODE_FG);
    rb->lcd_putsxy(rtl ? vp.width - count_w : 0, y,
                   (const unsigned char *)count);
    if (date_w)
        rb->lcd_putsxy(rtl ? 0 : vp.width - date_w, y,
                       (const unsigned char *)date);
    rb->lcd_set_drawmode(DRMODE_SOLID);
    rb->lcd_set_viewport(last);
    rb->lcd_update_rect(vp.x, vp.y + y, vp.width, h);
}
#endif

#ifdef STOCK_GRID
/* Classic (7G)'s bar with the album's name and its shadow, as stock's */
static void draw_stock_bar(const struct album *album)
{
    rb->lcd_set_viewport(NULL);
    rb->classic7g_photos_bar(album_name(album), FONT_UI);
    rb->lcd_set_drawmode(DRMODE_SOLID);
    rb->lcd_set_foreground(STOCK_SHADOW);
    rb->lcd_hline(0, LCD_WIDTH - 1, STOCK_BAR_ROWS);
    rb->lcd_set_foreground(STOCK_SHADOW_2);
    rb->lcd_hline(0, LCD_WIDTH - 1, STOCK_BAR_ROWS + 1);
    bar_state = rb->classic5g_title_bar_state();
}
#endif

static void draw_grid(const struct album *album, int top, int selected)
{
    rb->lcd_set_viewport(NULL);
    rb->lcd_set_drawmode(DRMODE_SOLID);
    rb->lcd_set_foreground(look.ground);
    rb->lcd_fillrect(grid_area.x, grid_area.y, grid_area.width,
                     grid_area.height);
#ifdef STOCK_GRID
    if (look.stock)
        draw_stock_bar(album);
#endif
    for (int i = 0; i < GRID_PAGE; i++)
        draw_cell(album, top, top + i, top + i == selected);
#ifdef GRID_INFO
    draw_info(album, selected);
#endif
    rb->lcd_update();
}

/* full screen and the slideshow */

#ifdef SCREEN_TURNED
/* How the full screen frames are kept. The iPod photo's description says
   little-endian, 176x220 with a Rotation of 270; libgpod's tables, made from
   what iTunes wrote, big-endian turned by 90; neither says which way round.
   So a photo tells: its frame read each way is held against its 1015 (or
   else its thumbnail), which both write upright and little-endian, and the
   nearest is taken when it's clearly so. Until a photo has told, and for
   good after WAY_TRIES that didn't, the description's as the panel takes
   it: a quarter anticlockwise, the frame's row m the screen's column
   LCD_WIDTH - 1 - m, from the top. */
enum {
    TURN_ANTICLOCKWISE, /* row m: column LCD_WIDTH - 1 - m, top down */
    TURN_CLOCKWISE,     /* row m: column m, bottom up */
    TURN_NONE,          /* the screen's rows */
    TURNS
};
#define WAYS        (2 * TURNS) /* the turns little-endian, then big */
#define WAY_TRIES   8
static int screen_way = TURN_ANTICLOCKWISE;
static bool screen_way_known = false;
static int screen_way_tries = 0;
static fb_data *frame_buf; /* the frame as read */

/* the frame's pixel at the screen's x, y, read the way way says */
static fb_data frame_pixel(const fb_data *frame, int way, int x, int y)
{
    fb_data p;
    switch (way % TURNS)
    {
        case TURN_ANTICLOCKWISE:
            p = frame[(LCD_WIDTH - 1 - x) * LCD_HEIGHT + y];
            break;
        case TURN_CLOCKWISE:
            p = frame[x * LCD_HEIGHT + LCD_HEIGHT - 1 - y];
            break;
        default:
            p = frame[y * LCD_WIDTH + x];
            break;
    }
    return way >= TURNS ? (fb_data)(p << 8 | p >> 8) : p;
}

/* the frame in frame_buf as the screen's rows into screen_buf, the way
   screen_way says: a row of the frame a column of the screen at a time */
static void unturn_frame(void)
{
    const int turn = screen_way % TURNS;
    const bool swap = screen_way >= TURNS;
    const fb_data *from = frame_buf;
    if (turn == TURN_NONE)
    {
        for (int i = 0; i < LCD_WIDTH * LCD_HEIGHT; i++, from++)
            screen_buf[i] = swap ? (fb_data)(*from << 8 | *from >> 8) : *from;
        return;
    }
    for (int m = 0; m < LCD_WIDTH; m++)
    {
        /* anticlockwise: column LCD_WIDTH - 1 - m, top down; clockwise:
           column m, bottom up */
        fb_data *to = turn == TURN_ANTICLOCKWISE
                      ? screen_buf + LCD_WIDTH - 1 - m
                      : screen_buf + (LCD_HEIGHT - 1) * LCD_WIDTH + m;
        const int step = turn == TURN_ANTICLOCKWISE ? LCD_WIDTH : -LCD_WIDTH;
        for (int c = 0; c < LCD_HEIGHT; c++, from++, to += step)
            *to = swap ? (fb_data)(*from << 8 | *from >> 8) : *from;
    }
}

/* The mean colour of each of the 3x3 parts of the middle half of a picture
   at x, y, w by h: of the frame read the way way, or with way < 0 of
   pixels, upright and little-endian, stride a row. 8 bits a channel. */
static void middle_parts(const fb_data *pixels, int stride, int way, int x,
                         int y, int w, int h, int parts[9][3])
{
    for (int i = 0; i < 9; i++)
    {
        const int x0 = x + w / 4 + (i % 3) * w / 6;
        const int x1 = x + w / 4 + (i % 3 + 1) * w / 6;
        const int y0 = y + h / 4 + (i / 3) * h / 6;
        const int y1 = y + h / 4 + (i / 3 + 1) * h / 6;
        int sum[3] = { 0, 0, 0 }, n = 0;
        for (int v = y0; v < y1; v++)
            for (int u = x0; u < x1; u++)
            {
                const fb_data p = way < 0 ? pixels[v * stride + u]
                                          : frame_pixel(pixels, way, u, v);
                sum[0] += (p >> 11) << 3;
                sum[1] += ((p >> 5) & 63) << 2;
                sum[2] += (p & 31) << 3;
                n++;
            }
        for (int c = 0; c < 3; c++)
            parts[i][c] = n ? sum[c] / n : 0;
    }
}

/* The way the frame in frame_buf is kept, told by the photo's other
   picture, read into screen_buf, which isn't drawn from yet */
static void tell_screen_way(const struct photo *photo)
{
    if (screen_way_known || screen_way_tries >= WAY_TRIES)
        return;
    int ref[9][3], parts[9][3];
    /* its picture's place on the screen: the 1015's fitted the same way,
       or the thumbnail's cut to its shape out of the middle */
    int w = LCD_WIDTH, h = LCD_HEIGHT;
    if (read_frame(&ref_ithmb, photo->ref_file, photo->ref_offset, screen_buf,
                   SCREEN_REF_W * SCREEN_REF_H * sizeof(fb_data)))
    {
        middle_parts(screen_buf, SCREEN_REF_W, -1, photo->ref_x, photo->ref_y,
                     photo->ref_w, photo->ref_h, ref);
        if (photo->ref_w * LCD_HEIGHT >= photo->ref_h * LCD_WIDTH)
            h = MAX(LCD_WIDTH * photo->ref_h / photo->ref_w, 4);
        else
            w = MAX(LCD_HEIGHT * photo->ref_w / photo->ref_h, 4);
    }
    else if (read_frame(&grid_ithmb, photo->grid_file, photo->grid_offset,
                        screen_buf, grid_stride * GRID_H * sizeof(fb_data)))
    {
        middle_parts(screen_buf, grid_stride, -1, photo->grid_x,
                     photo->grid_y, photo->grid_w, photo->grid_h, ref);
        if (photo->grid_w * LCD_HEIGHT >= photo->grid_h * LCD_WIDTH)
            h = LCD_WIDTH * photo->grid_h / photo->grid_w;
        else
            w = LCD_HEIGHT * photo->grid_w / photo->grid_h;
    }
    else
        return;
    screen_way_tries++;
    int best = -1, best_diff = 0, second_diff = 0;
    for (int way = 0; way < WAYS; way++)
    {
        middle_parts(frame_buf, 0, way, (LCD_WIDTH - w) / 2,
                     (LCD_HEIGHT - h) / 2, w, h, parts);
        int diff = 0;
        for (int i = 0; i < 9; i++)
            for (int c = 0; c < 3; c++)
                diff += abs(parts[i][c] - ref[i][c]);
        if (best < 0 || diff < best_diff)
        {
            /* the first way has no runner-up yet: any other one sets it */
            second_diff = best < 0 ? 0x7fffffff : best_diff;
            best = way;
            best_diff = diff;
        }
        else if (diff < second_diff)
            second_diff = diff;
    }
    /* near, 40 a channel at most, and twice as near as any other way: a
       picture much alike turned round, or of one colour, doesn't tell */
    if (best_diff <= 9 * 3 * 40 && 2 * best_diff < second_diff)
    {
        screen_way = best;
        screen_way_known = true;
    }
}
#endif /* SCREEN_TURNED */

static void show_photo(const struct photo *photo)
{
#ifdef SCREEN_TURNED
    if (read_frame(&screen_ithmb, photo->screen_file, photo->screen_offset,
                   frame_buf, LCD_WIDTH * LCD_HEIGHT * sizeof(fb_data)))
    {
        tell_screen_way(photo);
        unturn_frame();
        rb->lcd_bitmap(screen_buf, 0, 0, LCD_WIDTH, LCD_HEIGHT);
    }
#else
    if (read_frame(&screen_ithmb, photo->screen_file, photo->screen_offset,
                   screen_buf, LCD_WIDTH * LCD_HEIGHT * sizeof(fb_data)))
        rb->lcd_bitmap(screen_buf, 0, 0, LCD_WIDTH, LCD_HEIGHT);
#endif
    else
    {
        rb->lcd_set_foreground(LCD_BLACK);
        rb->lcd_fillrect(0, 0, LCD_WIDTH, LCD_HEIGHT);
    }
    rb->lcd_update();
}

/* Shows the album from photo index; returns the photo it ended on, or -1 on
   USB. Play starts and pauses the slideshow, Menu goes back. */
static int view_photos(const struct album *album, int index, bool slideshow)
{
    int count = album->count;
    int *order = NULL;
    unsigned char *mem_mark = mem;
    size_t mem_left_mark = mem_left;

    if (slideshow && slide_shuffle && count > 1)
    {
        order = alloc(count * sizeof(int));
        if (order)
        {
            /* the chosen photo first, then the others in random order */
            for (int i = 0; i < count; i++)
                order[i] = i;
            order[0] = index;
            order[index] = 0;
            rb->srand(*rb->current_tick);
            for (int i = count - 1; i > 1; i--)
            {
                int j = 1 + rb->rand() % i;
                int t = order[i];
                order[i] = order[j];
                order[j] = t;
            }
            index = 0;
        }
    }
#define PHOTO_AT(i) (order ? order[i] : (i))

    if (slideshow)
        backlight_ignore_timeout();
    int result = -2;
    show_photo(&photos[album->items[PHOTO_AT(index)]]);
    while (result == -2)
    {
        int seconds = slide_times[slide_time];
        int timeout = (slideshow && seconds) ? seconds * HZ : TIMEOUT_BLOCK;
        int action = get_photos_action(timeout);
        int next = index;

        switch (action)
        {
            case ACTION_NONE:
                if (!slideshow || !seconds)
                    break;
                if (index + 1 < count)
                    next = index + 1;
                else if (slide_repeat)
                    next = 0;
                else
                    result = PHOTO_AT(index);
                rb->reset_poweroff_timer();
                break;
            case ACTION_STD_NEXT:
            case ACTION_STD_NEXTREPEAT:
            case ACTION_PHOTOS_PAGE_NEXT:
                if (index + 1 < count)
                    next = index + 1;
                else if (slideshow && slide_repeat)
                    next = 0;
                break;
            case ACTION_STD_PREV:
            case ACTION_STD_PREVREPEAT:
            case ACTION_PHOTOS_PAGE_PREV:
                if (index > 0)
                    next = index - 1;
                else if (slideshow && slide_repeat)
                    next = count - 1;
                break;
            case ACTION_PHOTOS_PLAY:
                slideshow = !slideshow;
                if (slideshow)
                    backlight_ignore_timeout();
                else
                    backlight_use_settings();
                break;
            case ACTION_STD_MENU:
                to_main_menu = true;
                /* fall through */
            case ACTION_STD_CANCEL:
                result = PHOTO_AT(index);
                break;
            default:
                if (rb->default_event_handler(action) == SYS_USB_CONNECTED)
                    result = -1;
                break;
        }
        if (next != index && result == -2)
        {
            index = next;
            show_photo(&photos[album->items[PHOTO_AT(index)]]);
        }
    }
#undef PHOTO_AT
    backlight_use_settings();
    mem = mem_mark;
    mem_left = mem_left_mark;
    return result;
}

/* the grid's colours by the theme, in its look; Classic (7G)'s stock 2.0.5's
   in either. Modern and Neo show it without their bar on every iPod alike:
   on the Video's screen theirs leave it too little room */
static void grid_look(void)
{
    const int theme = rb->global_settings->ui_theme;
    look.ground = rb->global_settings->bg_color;
    look.text = rb->ui_colour(UI_COLOUR_VALUE);
    look.frame = GRID_SELECT;
    look.empty = GRID_EMPTY;
    look.stock = false;
    look.theme_bar = theme != UI_THEME_MODERN && theme != UI_THEME_NEO;
#ifdef STOCK_GRID
    if (theme == UI_THEME_CLASSIC)
    {
        look.ground = STOCK_GROUND;
        look.text = STOCK_TEXT;
        look.frame = STOCK_FRAME;
        look.empty = STOCK_EMPTY;
        look.stock = true;
        look.theme_bar = false;
    }
#endif
}

/* The grid's place. It has the theme's own bar over it, the album's name its
   title, as the lists have: the screen's whole width for it, as a list of
   songs takes it. A theme whose lists have no room for the grid, and one
   without its bar there (grid_look()), gives it the screen, the cells (and
   the info row over them) in its middle; Classic (7G) gives it the screen
   for stock's bar, which the grid draws. Under a bar the cells are
   CELLS_UNDER_BAR rows down, or on the classic at the screen's foot with
   the info row between. */
static bool place_grid(const struct album *album, bool *was_wide)
{
#ifdef GRID_INFO
    const int need_h = CELLS_H + rb->font_get(info_font)->height + 1;
#else
    const int need_h = CELLS_H;
#endif
    bool themed = false;

    *was_wide = rb->menu_wide();
    rb->sb_set_persistent_title(album_name(album), Icon_NOICON, SCREEN_MAIN);
    if (look.theme_bar)
    {
        if (!*was_wide)
            rb->menu_set_wide(true);
        rb->viewport_set_defaults(&grid_area, SCREEN_MAIN);
        themed = grid_area.width >= CELLS_W && grid_area.height >= need_h;
        if (!themed && !*was_wide)
            rb->menu_set_wide(false);
    }
    /* The grid's own turn of the theme, as every screen of the core's that
       changes the width has. The theme's lists have another viewport at this
       width, and the status bar's next look at it (sb_skin_get_info_vp())
       turns the theme off and on to have it all drawn again, which clears
       what's round the lists' area, the bar's ground too, before the theme
       is drawn. Opened from the main menu the plugin runs at the bottom of
       the theme's stack, where toggle_theme() takes that for the boot's
       first drawing and doesn't have the theme drawn whole after it: the
       bar's ground stayed the lists' white under its clock and title. */
    rb->viewportmanager_theme_enable(SCREEN_MAIN, themed, &grid_area);
    int top = grid_area.y;
#ifdef STOCK_GRID
    if (look.stock)
        top += STOCK_BAR_ROWS;
#endif
    const int bottom = grid_area.y + grid_area.height;
    grid_x0 = grid_area.x + (grid_area.width - CELLS_W) / 2;
#ifdef GRID_INFO
    if (top > 0)
    {
        grid_y0 = bottom - 1 - CELLS_H;
        info_y = top;
    }
    else
    {
        info_y = top + (bottom - top - INFO_H - CELLS_H) / 2;
        grid_y0 = info_y + INFO_H;
    }
    info_h = grid_y0 - info_y;
#else
    if (top > 0)
        grid_y0 = top + MIN(CELLS_UNDER_BAR, bottom - top - CELLS_H);
    else
        grid_y0 = top + (bottom - top - CELLS_H) / 2;
#endif
    return themed;
}

/* The grid of an album; false on USB. The wheel goes a photo, the screen
   following it a row at a time. Next and Previous turn a screen, the
   selection kept in its place on it, as stock 2.0.5 does in its emulator:
   Next takes the selection a screen on, at most to the last photo, and the
   screen no further than the last screen full of photos, then a row on for
   a selection in the row after; Previous takes the selection a screen
   back, at most to the first photo, and the screen no further back than
   the first */
static bool browse_album(const struct album *album)
{
    if (album->count == 0)
    {
        rb->splash(HZ * 2, TEXT(LANG_NO_PHOTOS));
        return true;
    }

    /* the menu's line of the album, too long and scrolling, stopped: else
       drawn on over the grid where the theme stays on at the menu's width
       (the iPod photo's) and nothing else stops it */
    rb->lcd_scroll_stop();
    grid_look();
#ifdef GRID_INFO
    /* the theme's, which its skin has loaded: none taken here */
    const int font = rb->font_load_ex(rb->ui_font_file(UI_FONT_HEADER_COUNTS),
                                      0, rb->global_settings->glyphs_to_cache);
    info_font = font >= 0 ? font : FONT_UI;
#endif
    bool was_wide;
    const bool themed = place_grid(album, &was_wide);
    const int count = album->count;
    const int last_full = MAX(count / GRID_COLS - GRID_ROWS, 0) * GRID_COLS;
    int selected = 0, top = 0;
    bool usb = false, done = false;

    draw_grid(album, top, selected);
    while (!done)
    {
        int action = get_photos_action(HZ);
        int next = selected, new_top = top;
        bool redraw = false;
        switch (action)
        {
            case ACTION_STD_NEXT:
            case ACTION_STD_NEXTREPEAT:
                if (selected + 1 < count)
                    next = selected + 1;
                break;
            case ACTION_STD_PREV:
            case ACTION_STD_PREVREPEAT:
                if (selected > 0)
                    next = selected - 1;
                break;
            case ACTION_PHOTOS_PAGE_NEXT:
                next = MIN(selected + GRID_PAGE, count - 1);
                new_top = MAX(top, MIN(top + GRID_PAGE, last_full));
                break;
            case ACTION_PHOTOS_PAGE_PREV:
                next = MAX(selected - GRID_PAGE, 0);
                new_top = MAX(top - GRID_PAGE, 0);
                break;
            case ACTION_STD_OK:
            case ACTION_PHOTOS_PLAY:
            {
                /* a photo has the screen to itself */
                if (themed)
                    rb->viewportmanager_theme_enable(SCREEN_MAIN, false, NULL);
                int shown = view_photos(album, selected,
                                        action == ACTION_PHOTOS_PLAY);
                if (themed)
                    rb->viewportmanager_theme_undo(SCREEN_MAIN, false);
                if (shown < 0)
                {
                    usb = done = true;
                    break;
                }
                if (to_main_menu)
                {
                    done = true;
                    break;
                }
                /* the screen as it was, the photo it ended on selected */
                next = shown;
                redraw = true;
                break;
            }
            case ACTION_STD_MENU:
                to_main_menu = true;
                /* fall through */
            case ACTION_STD_CANCEL:
                done = true;
                break;
            default:
                if (rb->default_event_handler(action) == SYS_USB_CONNECTED)
                    usb = done = true;
                break;
        }
        if (done)
            break;

        /* the selection on the screen */
        if (next < new_top)
            new_top = next / GRID_COLS * GRID_COLS;
        else if (next >= new_top + GRID_PAGE)
            new_top = (next / GRID_COLS - (GRID_ROWS - 1)) * GRID_COLS;

        if (new_top != top || redraw)
        {
            top = new_top;
            selected = next;
            draw_grid(album, top, selected);
        }
        else if (next != selected)
        {
            draw_cell(album, top, selected, false);
            update_cell(selected - top);
            selected = next;
            draw_cell(album, top, selected, true);
            update_cell(selected - top);
#ifdef GRID_INFO
            draw_info(album, selected);
#endif
        }
#ifdef STOCK_GRID
        /* the bar's battery and play sign, as the skin's would change; once
           the grid is drawn, so that a change while a photo had the screen
           isn't drawn over it first (draw_grid() draws the bar too) */
        if (look.stock && rb->classic5g_title_bar_state() != bar_state)
        {
            draw_stock_bar(album);
            rb->lcd_update_rect(0, 0, LCD_WIDTH, STOCK_BAR_ROWS);
        }
#endif
    }
    close_frames();
#ifdef GRID_INFO
    if (info_font != FONT_UI)
        rb->font_unload(info_font);
    info_font = FONT_UI;
#endif
    /* the list that comes next is drawn over it, and goes on the screen with
       the theme's half */
    rb->viewportmanager_theme_undo(SCREEN_MAIN, !themed && !usb);
    if (themed && !was_wide)
        rb->menu_set_wide(false);
    return !usb;
}

#if defined(UI_MENU_PANE) && SCREEN_FORMAT == PHOTOS_SLIDE_FORMAT \
    && !defined(SCREEN_TURNED)
/* Beside Photos' menu, the Video's and the classic's, the row's photos one
   after another, as beside the main menu's Photos row, by the core's
   slideshow (photos_panel_slides()): Slideshow Settings' and Photo
   Library's the library's, from the core's list, in its random order; an
   album's from this one, its full-screen frames in its order, made as the
   row is selected and read by the core until the next row's. Of the
   album's photos, those with a frame whole in its file, as the core's list
   has them (photos_panel.h): a sync that wrote the database but not all
   the frames leaves the rest out; the caption the album's count. With no
   room for the list, an album's row has the theme's icon and its count. */
#define MENU_SLIDES
static struct photos_slide *menu_slides; /* photo_count of them */

/* the size of each F<SCREEN_FORMAT>_<N>.ithmb, by N (1 to 255,
   ithmb_number()), read as an album's row first needs it, one open of the
   file: -1 till then, 0 for one not there. NULL with no room: every frame
   taken to be there, its read to find it */
static int32_t *screen_sizes;
#define SCREEN_FILES 256

/* whether the photo's full-screen frame is whole in its file */
static bool screen_frame_there(const struct photo *photo)
{
    if (!screen_sizes)
        return true;
    int32_t *size = &screen_sizes[photo->screen_file];
    if (*size < 0)
    {
        char path[MAX_PATH];
        rb->snprintf(path, sizeof(path), PHOTOS_DIR "/Thumbs/F%d_%d.ithmb",
                     SCREEN_FORMAT, photo->screen_file);
        const int fd = rb->open(path, O_RDONLY);
        const off_t got = fd >= 0 ? rb->ffilesize(fd) : 0;
        if (fd >= 0)
            rb->close(fd);
        *size = got > 0 && (uint64_t)got < 0x80000000u ? (int32_t)got : 0;
    }
    const uint32_t bytes = LCD_WIDTH * LCD_HEIGHT * 2;
    return (uint32_t)*size >= bytes
           && photo->screen_offset <= (uint32_t)*size - bytes;
}

/* the row's: Slideshow Settings' (0), an album's (its row, from 1) */
static void menu_slides_row(int row)
{
    if (row <= 0 || albums[row - 1].library)
    {
        rb->photos_panel_slides(0, NULL, 0, 0);
        return;
    }
    const struct album *a = &albums[row - 1];
    int n = 0;
    for (int i = 0; menu_slides && i < a->count && n < photo_count; i++)
    {
        const struct photo *photo = &photos[a->items[i]];
        if (!photo->screen_file || !screen_frame_there(photo))
            continue;
        menu_slides[n].offset = photo->screen_offset;
        menu_slides[n].file = photo->screen_file;
        n++;
    }
    rb->photos_panel_slides(row, menu_slides, n, a->count);
}
#endif

/* the lists, which look like the rest of the menus */

/* The list on the screen, NULL in the grid, a photo and a setting's screen.
   The theme drawn whole again, as at a change of track, draws over a part of
   it: beside the pane, the cover's strip over the rows' right end. The core's
   lists are drawn again by list_do_action()'s event; these read the keys
   themselves, so they take the event too. */
static struct gui_synclist *shown_list;

static void theme_redrawn(unsigned short id, void *data, void *user_data)
{
    (void)id;
    (void)data;
    (void)user_data;
    if (shown_list)
        rb->gui_synclist_draw(shown_list);
}

static void show_list(struct gui_synclist *list)
{
    shown_list = list;
    rb->gui_synclist_draw(list);
}

/* A key in a list, by the menus' own keys: Play pauses the music and goes on
   with it, which the list does itself, and Left and Right go to the songs
   before and after, as in every menu. Left to the caller with nothing
   playing, and when Play is held: to Now Playing then, as the menus go, if
   it has a song (the core's now_playing_available()); stopped, it shows it
   paused and starts nothing. */
static int get_list_action(struct gui_synclist *list, bool *to_now_playing,
                           int timeout)
{
    int action = rb->get_action(CONTEXT_MAINMENU, timeout);
    *to_now_playing = false;
    if (rb->gui_synclist_do_button(list, &action))
        return ACTION_REDRAW;
    if (action == ACTION_TREE_WPS
        || (action == ACTION_TREE_STOP
            && (rb->audio_status() || rb->global_status->resume_index != -1
                || rb->file_exists(PLAYLIST_CONTROL_FILE))))
        *to_now_playing = true;
    return action;
}

static bool has_children(int item, void *data)
{
    (void)item;
    (void)data;
    return true;
}

static const char *settings_name(int item, void *data, char *buf, size_t len)
{
    (void)data;
    (void)buf;
    (void)len;
    static const int names[] = {
        LANG_TIME_PER_SLIDE, LANG_REPEAT, LANG_SHUFFLE_PHOTOS
    };
    return TEXT(names[item]);
}

/* true on USB, as the two below */
static bool set_slide_time(void)
{
    static char texts[ARRAYLEN(slide_times)][24];
    struct opt_items items[ARRAYLEN(slide_times)];
    for (unsigned i = 0; i < ARRAYLEN(slide_times); i++)
    {
        if (slide_times[i] == 0)
            rb->strlcpy(texts[i], TEXT(LANG_SLIDESHOW_MANUAL),
                        sizeof(texts[i]));
        else
            rb->snprintf(texts[i], sizeof(texts[i]),
                         TEXT(LANG_SLIDE_SECONDS), slide_times[i]);
        items[i].string = texts[i];
        items[i].voice_id = -1;
    }
    return rb->set_option(TEXT(LANG_TIME_PER_SLIDE), &slide_time, RB_INT,
                          items, ARRAYLEN(slide_times), NULL);
}

static bool slideshow_settings(void)
{
    struct gui_synclist list;
    rb->gui_synclist_init(&list, settings_name, NULL, false, 1, NULL);
    list.callback_has_children = has_children;
    rb->gui_synclist_set_nb_items(&list, 3);
    rb->gui_synclist_set_title(&list, TEXT(LANG_SLIDESHOW_SETTINGS),
                               Icon_NOICON);
    show_list(&list);
    while (true)
    {
        const int action = get_list_action(&list, &to_now_playing, HZ / 2);
        if (to_now_playing)
        {
            shown_list = NULL;
            return true;
        }
        switch (action)
        {
            case ACTION_REDRAW:
                break;
            case ACTION_STD_OK:
            {
                bool usb = false;
                shown_list = NULL;
                switch (rb->gui_synclist_get_sel_pos(&list))
                {
                    case 0:
                        usb = set_slide_time();
                        break;
                    case 1:
                        usb = rb->set_bool_options(TEXT(LANG_REPEAT),
                                                   &slide_repeat,
                                                   TEXT(LANG_ON), LANG_ON,
                                                   TEXT(LANG_OFF), LANG_OFF,
                                                   NULL);
                        break;
                    case 2:
                        usb = rb->set_bool_options(TEXT(LANG_SHUFFLE_PHOTOS),
                                                   &slide_shuffle,
                                                   TEXT(LANG_ON), LANG_ON,
                                                   TEXT(LANG_OFF), LANG_OFF,
                                                   NULL);
                        break;
                }
                /* connected while a value's screen was open: out, as from
                   the lists, the albums may be others after it */
                if (usb)
                    return false;
                rb->gui_synclist_set_title(&list,
                                           TEXT(LANG_SLIDESHOW_SETTINGS),
                                           Icon_NOICON);
                show_list(&list);
                break;
            }
            case ACTION_STD_MENU:
                to_main_menu = true;
                /* fall through */
            case ACTION_STD_CANCEL:
                shown_list = NULL;
                return true;
            default:
                if (rb->default_event_handler(action) == SYS_USB_CONNECTED)
                {
                    shown_list = NULL;
                    return false;
                }
                break;
        }
    }
}

static const char *photos_name(int item, void *data, char *buf, size_t len)
{
    (void)data;
    (void)buf;
    (void)len;
    if (item == 0)
        return TEXT(LANG_SLIDESHOW_SETTINGS);
    return album_name(&albums[item - 1]);
}

static enum plugin_status photos_menu(void)
{
    struct gui_synclist list;
    rb->gui_synclist_init(&list, photos_name, NULL, false, 1, NULL);
    list.callback_has_children = has_children;
    rb->gui_synclist_set_nb_items(&list, album_count + 1);
    rb->gui_synclist_set_title(&list, TEXT(LANG_PHOTOS), Icon_NOICON);
    rb->gui_synclist_select_item(&list, album_count > 0 ? 1 : 0);
#ifdef MENU_SLIDES
    menu_slides_row(rb->gui_synclist_get_sel_pos(&list));
    int shown_row = rb->gui_synclist_get_sel_pos(&list);
#endif
    show_list(&list);
    while (true)
    {
        const int action = get_list_action(&list, &to_now_playing, HZ / 2);
        if (to_now_playing)
            return PLUGIN_GOTO_WPS;
#ifdef MENU_SLIDES
        /* at once, as the main menu's rows change its pane */
        const int selected = rb->gui_synclist_get_sel_pos(&list);
        if (selected != shown_row)
        {
            shown_row = selected;
            menu_slides_row(selected);
        }
#endif
        switch (action)
        {
            case ACTION_REDRAW:
                break;
            case ACTION_STD_OK:
            {
                int item = rb->gui_synclist_get_sel_pos(&list);
                shown_list = NULL;
                bool ok = (item == 0) ? slideshow_settings()
                                      : browse_album(&albums[item - 1]);
                if (!ok)
                    return PLUGIN_USB_CONNECTED;
                if (to_now_playing)
                    return PLUGIN_GOTO_WPS;
                if (to_main_menu)
                    return PLUGIN_GOTO_ROOT;
                rb->gui_synclist_set_title(&list, TEXT(LANG_PHOTOS),
                                           Icon_NOICON);
                show_list(&list);
                break;
            }
            /* held, the main menu at once, as from every screen; pressed,
               back to the screen it came from, with a slide from the main
               menu's Photos (plugin_load_slide_in()) */
            case ACTION_STD_MENU:
                return PLUGIN_GOTO_ROOT;
            case ACTION_STD_CANCEL:
                return PLUGIN_OK;
            default:
                if (rb->default_event_handler(action) == SYS_USB_CONNECTED)
                    return PLUGIN_USB_CONNECTED;
                break;
        }
    }
}

enum plugin_status plugin_start(const void *parameter)
{
    mem = rb->plugin_get_buffer(&mem_left);
    (void)parameter;

    screen_buf = alloc(LCD_WIDTH * LCD_HEIGHT * sizeof(fb_data));
#ifdef SCREEN_TURNED
    frame_buf = alloc(LCD_WIDTH * LCD_HEIGHT * sizeof(fb_data));
    if (!frame_buf)
        screen_buf = NULL;
#endif
    if (!screen_buf || !load_database())
    {
        /* over the main menu as it is drawn */
        rb->splash(HZ * 2, TEXT(LANG_NO_PHOTOS));
        return PLUGIN_OK;
    }
#ifdef UI_MAIN_MENU_PANE
    /* the iPod photo's menu: the screen's whole width, as Music's, with no
       pane beside it (photos_panel.h); set already when opened again from
       Now Playing. The main menu's photos() sets it back (root_menu.c). */
    if (!rb->menu_wide())
        rb->menu_set_wide(true);
#endif
    configfile_load(CONFIG_FILE, config, ARRAYLEN(config), CONFIG_VERSION);
    int old_time = slide_time;
    bool old_repeat = slide_repeat, old_shuffle = slide_shuffle;

#ifdef MENU_SLIDES
    menu_slides = alloc(photo_count * sizeof(struct photos_slide));
    screen_sizes = alloc(SCREEN_FILES * sizeof(*screen_sizes));
    if (screen_sizes)
        rb->memset(screen_sizes, 0xff, SCREEN_FILES * sizeof(*screen_sizes));
#endif
    rb->add_event_ex(GUI_EVENT_NEED_UI_UPDATE, false, theme_redrawn, NULL);
    enum plugin_status status = photos_menu();
    shown_list = NULL;
#ifdef MENU_SLIDES
    /* nothing of menu_slides read past this */
    rb->photos_panel_slides(-1, NULL, 0, 0);
#endif
    rb->remove_event_ex(GUI_EVENT_NEED_UI_UPDATE, theme_redrawn, NULL);

    if (slide_time != old_time || slide_repeat != old_repeat
        || slide_shuffle != old_shuffle)
        configfile_save(CONFIG_FILE, config, ARRAYLEN(config), CONFIG_VERSION);
    close_frames();
    return status;
}
