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
#include <stdint.h>
#include <string.h>
#include "config.h"
#include "core_alloc.h"
#include "dir.h"
#include "file.h"
#include "system.h"
#include "string-extra.h"
#include "photos_panel.h"
#include "mh_walk.h"
#include "misc.h"
#include "kernel.h"
#include "viewport.h"
#include "health_log.h"
#include "skin_engine/menu_slideshow.h"
#ifdef HAVE_PHOTOS_SLIDES
#include <stdio.h>
#include <stdlib.h>
#include "audio.h"
#include "hang.h"
#include "album_header.h"
#endif

#define PHOTOS_DIR "/Photos"
#define PHOTO_DB_NAME "Photo Database"

static int remembered_count = -1;
static uint32_t remembered_stamp[2]; /* database_stamp() of the count's */

static uint32_t le32(const unsigned char *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

/* The place of the section with the list of images, and its sizes, or -1.
   The sections walked as mh_walk.h has it: on the UI thread, which a loop of
   them would hold. */
static off_t images_section(int fd, uint32_t *header, uint32_t *total)
{
    unsigned char h[24];
    if (read(fd, h, sizeof(h)) != sizeof(h) || memcmp(h, "mhfd", 4))
        return -1;
    const off_t end = record_end(0, h, MH_FILE_END);
    off_t pos = next_record(0, le32(h + 4), end);
    const int sections = le32(h + 20);
    for (int i = 0; i < sections; i++)
    {
        /* lseek()'s -1 for a failure would pass for a pos of -1 */
        if (pos < 0 || lseek(fd, pos, SEEK_SET) != pos
            || read(fd, h, 14) != 14 || memcmp(h, "mhsd", 4))
            return -1;
        const off_t next = record_end(pos, h, end);
        if (next < 0)
            return -1;
        *header = le32(h + 4);
        *total = le32(h + 8);
        if (h[12] == 1)
            return pos;
        pos = next;
    }
    return -1;
}

/* Reads no more of the database than the count in the header of its list of images */
int photos_count(void)
{
    unsigned char h[12];
    int count = 0;
    uint32_t header, total;
    const int fd = open(PHOTOS_DIR "/" PHOTO_DB_NAME, O_RDONLY);
    if (fd < 0)
        return 0;
    const off_t pos = images_section(fd, &header, &total);
    if (pos >= 0 && lseek(fd, pos + header, SEEK_SET) == pos + (off_t)header
        && read(fd, h, 12) == 12 && !memcmp(h, "mhli", 4))
        count = le32(h + 8);
    close(fd);
    return count;
}

/* Size and time of the database, both 0 without one */
static void database_stamp(uint32_t stamp[2])
{
    stamp[0] = stamp[1] = 0;
    DIR *dir = opendir(PHOTOS_DIR);
    if (!dir)
        return;
    struct dirent *entry;
    while ((entry = readdir(dir)))
    {
        if (strcasecmp(entry->d_name, PHOTO_DB_NAME))
            continue;
        struct dirinfo info = dir_get_info(dir, entry);
        stamp[0] = info.size;
        stamp[1] = info.mtime;
        break;
    }
    closedir(dir);
}

int photos_panel_count(void)
{
    if (remembered_count < 0)
    {
        database_stamp(remembered_stamp);
        remembered_count = photos_count();
    }
    return remembered_count;
}

/* What the collages of earlier builds left, the Photos plugin's (for the
   main menu, its copy of one cut short, the albums' and their stamp), which
   the firmware no longer reads (a user's older skin may still load the
   .bmp: skin_parser.c). Only a build from before puts them there again. */
static const char * const old_files[] = {
    ROCKBOX_DIR "/photos_panel.bmp",
    ROCKBOX_DIR "/photos_panel.bmp.old",
    ROCKBOX_DIR "/photos_panels.dat",
    ROCKBOX_DIR "/photos_panel.dat",
};
static bool old_files_tried;

void photos_panel_old_files_remove(void)
{
    if (old_files_tried)
        return;
    old_files_tried = true;
    int found = 0, left = 0;
    for (unsigned i = 0; i < ARRAYLEN(old_files); i++)
    {
        if (!file_exists(old_files[i]))
            continue;
        found++;
        remove(old_files[i]);
        if (file_exists(old_files[i]))
            left++;
    }
    if (left)
        health_note("photos: an earlier build's collage files not all "
                    "deleted: %d of %d left, tried again at the next boot",
                    left, found);
    else if (found)
        health_note("photos: the collages of an earlier build deleted");
}

#ifdef HAVE_PHOTOS_SLIDES
/** The list of the photos' screens, for the main menu's Photos pane **/

/* Its header, then where each photo's frame of PHOTOS_SLIDE_FORMAT is, of
   the screen's size, in the order of the database's list of images: those
   without one left out, and those whose frame isn't whole in its file, or
   whose file isn't there. Made whole beside it, put in its place; again as
   the database's stamp changes, or the frames' files' (frames_files()).
   With no database, a list of none of its stamp. */
#define SLIDES_NEW     ROCKBOX_DIR "/photos_slides.new"
#define SLIDES_MAGIC   0x50535752 /* "RWSP" */
#define SLIDES_VERSION 3          /* 2: the frames' way in the header; 3: the
                                     frames' files' stamp, photos whose frame
                                     is past its file's end left out */
#define SLIDE_BYTES    (PHOTOS_SLIDE_W * PHOTOS_SLIDE_H * (int)sizeof(fb_data))

/* How the frames lie, as plugins/photos.c's screen_way: turned or not, each
   little-endian, then big-endian. The 1024's are the screen's rows. */
enum {
    WAY_ANTICLOCKWISE,  /* the frame's row m the screen's column W - 1 - m,
                           top down: the iPod photo's description's way */
    WAY_CLOCKWISE,      /* row m column m, bottom up */
    WAY_ROWS,           /* the screen's rows */
    WAY_TURNS
};
#define WAYS (2 * WAY_TURNS)

struct slides_header {
    uint32_t magic, version;
    uint32_t stamp[2];      /* database_stamp() of the database it lists */
    uint32_t format;        /* PHOTOS_SLIDE_FORMAT */
    uint32_t count;         /* of entries */
    uint32_t way;           /* how the frames lie, WAY_* above */
    uint32_t told;          /* the photo of the list, counted from 1, that
                               told it (tell_way()); 0 for none: the
                               description's, or the 1024's rows */
    uint32_t frames[2];     /* frames_files()'s stamp of the frames' files */
};

/* its entries are struct photos_slide (photos_panel.h) */

static unsigned slides_id, slides_made;

unsigned photos_slides_id(void)
{
    return slides_id;
}

unsigned photos_slides_made(void)
{
    return slides_made;
}

/* As read at a photo's frame, and not by the frames' stamp, which only
   Updating Library's check lists the folder for (slides_stale()) */
static bool slides_head_ok(const struct slides_header *h,
                           const uint32_t now[2])
{
    return h->magic == SLIDES_MAGIC && h->version == SLIDES_VERSION
           && h->format == PHOTOS_SLIDE_FORMAT
#ifdef PHOTOS_SLIDE_TURNED
           && h->way < WAYS
#else
           && h->way == WAY_ROWS
#endif
           && h->stamp[0] == now[0] && h->stamp[1] == now[1];
}

/* The frames' files of PHOTOS_SLIDE_FORMAT, Thumbs/F<format>_<N>.ithmb, as
   the folder's listing has them, none opened: the sizes of FRAMES_FILES of
   them at most, by their N (1 to 255, as frame_file() reads it), all
   listed or not; and a stamp of them all, how many and a sum of each one's
   N and size mixed, which a file written further, cut short, added or gone
   changes. Finder's are few, each the frames of many photos; a photo's in
   a file past the FRAMES_FILES listed is left to its read to find. */
#define FRAMES_FILES 16
struct frames_files {
    int count;
    bool all;                       /* none past FRAMES_FILES */
    uint8_t number[FRAMES_FILES];
    uint32_t size[FRAMES_FILES];
    uint32_t stamp[2];
};

static uint32_t frames_mix(uint32_t number, uint32_t size)
{
    uint32_t x = size ^ (number * 0x9e3779b9u);
    x ^= x >> 16;
    x *= 0x85ebca6bu;
    x ^= x >> 13;
    x *= 0xc2b2ae35u;
    return x ^ (x >> 16);
}

/* N of the name F<format>_<N>.ithmb, any case, else 0 */
static uint32_t frames_file_number(const char *name)
{
    char prefix[12];
    const int len = snprintf(prefix, sizeof(prefix), "F%d_",
                             PHOTOS_SLIDE_FORMAT);
    if (strncasecmp(name, prefix, len))
        return 0;
    uint32_t n = 0;
    const char *p = name + len;
    for (; *p >= '0' && *p <= '9' && n < 256; p++)
        n = n * 10 + (*p - '0');
    return n > 0 && n < 256 && !strcasecmp(p, ".ithmb") ? n : 0;
}

static void frames_files(struct frames_files *f)
{
    memset(f, 0, sizeof(*f));
    f->all = true;
    DIR *dir = opendir(PHOTOS_DIR "/Thumbs");
    if (!dir)
        return;
    struct dirent *entry;
    while ((entry = readdir(dir)))
    {
        const uint32_t n = frames_file_number(entry->d_name);
        if (!n)
            continue;
        const struct dirinfo info = dir_get_info(dir, entry);
        if (info.attribute & ATTR_DIRECTORY)
            continue;
        const uint32_t size = info.size > 0 ? (uint32_t)info.size : 0;
        f->stamp[0]++;
        f->stamp[1] += frames_mix(n, size);
        if (f->count < FRAMES_FILES)
        {
            f->number[f->count] = n;
            f->size[f->count] = size;
            f->count++;
        }
        else
            f->all = false;
    }
    closedir(dir);
}

/* whether the frame is whole in its file, as the listing has it: not if
   it's past the file's end or the file isn't there; one past those listed
   left to its read */
static bool frame_there(const struct frames_files *f,
                        const struct photos_slide *slide)
{
    for (int i = 0; i < f->count; i++)
        if (f->number[i] == slide->file)
            return f->size[i] >= (uint32_t)SLIDE_BYTES
                   && slide->offset <= f->size[i] - (uint32_t)SLIDE_BYTES;
    return !f->all;
}

/* and the frames' files as they are now, for the list made of them next */
static bool slides_stale(const uint32_t now[2], struct frames_files *files)
{
    struct slides_header h;
    memset(&h, 0, sizeof(h));
    const int fd = open(PHOTOS_SLIDES_FILE, O_RDONLY);
    bool made = fd >= 0 && read(fd, &h, sizeof(h)) == sizeof(h)
                && slides_head_ok(&h, now);
    if (fd >= 0)
        close(fd);
    /* of the frames' files as they are now too: Finder may write more of
       them with the database as it was */
    frames_files(files);
    made = made && h.frames[0] == files->stamp[0]
           && h.frames[1] == files->stamp[1];
    /* found current: a list found to have no photo is asked again */
    slides_id++;
    return !made;
}

/* The database through a window of it, as plugins/photos.c's db_get(): the
   records' headers where the walk needs them, most within what's read. Its
   buffer taken at Updating Library without music, else a sector's on the
   stack */
#define WINDOW_BIG   16384
#define WINDOW_SMALL 512
#define WINDOW_ALIGN 512
struct window {
    int fd;
    unsigned char *buf;
    int size;
    off_t pos;
    int len;
};

static const unsigned char *window_get(struct window *w, off_t pos, int len)
{
    /* the end not past 2^31, which the 32-bit sum below would wrap */
    if (len > w->size || pos < 0 || pos > 0x7fffffff - (off_t)len)
        return NULL;
    if (pos < w->pos || pos + len > w->pos + w->len)
    {
        /* from the sector it begins in, where it fits so */
        off_t start = pos & ~(off_t)(WINDOW_ALIGN - 1);
        if (pos + len > start + w->size)
            start = pos;
        if (lseek(w->fd, start, SEEK_SET) != start)
            return NULL;
        w->pos = start;
        w->len = read(w->fd, w->buf, w->size);
        if (w->len < (int)(pos - start) + len)
        {
            w->len = 0;
            return NULL;
        }
    }
    return w->buf + (pos - w->pos);
}

/* N of the name ":Thumbs:F1024_N.ithmb" in the mhod at pos, within end,
   UTF-16 or not, as plugins/photos.c's ithmb_number(): 0 for none */
static uint32_t frame_file(struct window *w, off_t pos, off_t end)
{
    enum { NAME_MOST = 96 };
    const unsigned char *p = pos >= 0 ? window_get(w, pos, 36) : NULL;
    if (!p || memcmp(p, "mhod", 4) || record_end(pos, p, end) < 0)
        return 0;
    const uint32_t total = le32(p + 8);
    const bool wide = p[28] == 2;
    const uint32_t len = total > 36 ? MIN(MIN(le32(p + 24), total - 36),
                                          (uint32_t)NAME_MOST) : 0;
    p = window_get(w, pos + 36, len);
    if (!p)
        return 0;
    /* the digits after the last '_' */
    uint32_t n = 0;
    bool digits = false;
    const uint32_t unit = wide ? 2 : 1;
    for (uint32_t i = 0; i + unit <= len; i += unit)
    {
        const unsigned c = wide ? (unsigned)(p[i] | p[i + 1] << 8) : p[i];
        if (c == '_')
        {
            n = 0;
            digits = true;
        }
        else if (digits && c >= '0' && c <= '9')
            n = n < 1000 ? n * 10 + (c - '0') : n;
        else
            digits = false;
    }
    return n > 0 && n < 256 ? n : 0;
}

/* The iPod photo's 1015, 130x88, fitted, which Finder writes upright and
   little-endian, as the description RockWheel's USB mode gives it has:
   what tell_way() holds a frame against */
#define REF_FORMAT 1015
#define REF_W      130
#define REF_H      88
#define WAY_TRIES  8 /* photos tried at most, as plugins/photos.c */

struct way_ref {
    struct photos_slide slide; /* the photo's frame */
    uint32_t offset;        /* its 1015, in Thumbs/F1015_<file>.ithmb */
    uint32_t file;
    int x, y, w, h;         /* the picture in the 1015, without its bars */
    uint32_t no;            /* the photo's of the list, from 1 */
};

/* the photo's frame of the format at the screen's size, from the mhii at
   pos, which ends at end: where it is; false for none. With ref, where its
   1015 is too, ref->file 0 for none. */
static bool slide_of(struct window *w, off_t pos, off_t end,
                     struct photos_slide *slide, struct way_ref *ref)
{
    const unsigned char *p = window_get(w, pos, 20);
    if (!p || memcmp(p, "mhii", 4))
        return false;
    if (ref)
        ref->file = 0;
    bool found = false;
    const int children = le32(p + 12);
    off_t child = next_record(pos, le32(p + 4), end);
    for (int i = 0; i < children && child >= 0; i++)
    {
        p = window_get(w, child, 14);
        const off_t next = p && !memcmp(p, "mhod", 4)
                           ? record_end(child, p, end) : -1;
        if (next < 0)
            break;
        /* a thumbnail's, its mhni within it (p let go as more is read) */
        if ((p[12] | p[13] << 8) == 2)
        {
            const off_t at = next_record(child, le32(p + 4), next);
            const unsigned char *q = at >= 0 ? window_get(w, at, 36) : NULL;
            const off_t q_end = q && !memcmp(q, "mhni", 4)
                                ? record_end(at, q, next) : -1;
            const uint32_t format = q_end >= 0 ? le32(q + 16) : 0;
            if (!found && format == PHOTOS_SLIDE_FORMAT
                && le32(q + 24) == SLIDE_BYTES)
            {
                slide->offset = le32(q + 20);
                const off_t name = next_record(at, le32(q + 4), q_end);
                slide->file = frame_file(w, name, q_end);
                if (slide->file == 0)
                    return false;
                found = true;
            }
#ifdef PHOTOS_SLIDE_TURNED
            /* as plugins/photos.c's parse_mhni() takes it, the picture's
               place in it inside the 130x88 */
            else if (ref && format == REF_FORMAT
                     && le32(q + 24) == REF_W * REF_H * sizeof(fb_data))
            {
                const int vpad = (int16_t)(q[28] | q[29] << 8);
                const int hpad = (int16_t)(q[30] | q[31] << 8);
                const int height = (int16_t)(q[32] | q[33] << 8);
                const int width = (int16_t)(q[34] | q[35] << 8);
                const uint32_t offset = le32(q + 20);
                if (hpad >= 0 && vpad >= 0 && width > 0 && height > 0
                    && hpad + width <= REF_W && vpad + height <= REF_H)
                {
                    const off_t name = next_record(at, le32(q + 4), q_end);
                    ref->file = frame_file(w, name, q_end);
                    ref->offset = offset;
                    ref->x = hpad;
                    ref->y = vpad;
                    ref->w = width;
                    ref->h = height;
                }
            }
#endif
        }
        if (found && (!ref || ref->file > 0))
            break;
        child = next;
    }
    return found;
}

/* a whole frame of bytes at offset in the file, the file's end not before
   it and the offset within 2^31, which lseek()'s -1 of a failure would pass
   for as a 32-bit off_t: the file at it, else -1 */
static int frame_open(const char *path, uint32_t offset, int32_t bytes)
{
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    const off_t size = ffilesize(fd);
    if (offset > (uint32_t)(INT32_MAX - bytes) || size < 0
        || (off_t)offset + bytes > size
        || lseek(fd, offset, SEEK_SET) != (off_t)offset)
    {
        close(fd);
        return -1;
    }
    return fd;
}

#ifdef PHOTOS_SLIDE_TURNED
/* Told by photos, as plugins/photos.c's tell_screen_way(), reproduced here
   in the core, which can't call the plugin's, and read through a buffer
   rather than of the whole frame in memory, so that it's told with music
   playing too: the 9 parts of the middle half of the photo's 1015 against
   the same of its frame read each way, the nearest taken when it's clearly
   so. Of WAY_TRIES photos at most, else, and with none of a 1015, the
   description's. */

/* each of the screen's x (or y) from from, size long: its part's column (or
   row), 0 to 2, of the middle half, or -1 outside it */
static void parts_of(int8_t *of, int len, int from, int size)
{
    memset(of, -1, len);
    for (int j = 0; j < 3; j++)
        for (int u = from + size / 4 + j * size / 6;
             u < from + size / 4 + (j + 1) * size / 6; u++)
            if (u >= 0 && u < len)
                of[u] = j;
}

/* their pixels in each part, as middle_parts() has them */
static void parts_count(const int8_t *cols, int width, const int8_t *rows,
                        int height, int n[9])
{
    memset(n, 0, 9 * sizeof(*n));
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++)
            if (rows[y] >= 0 && cols[x] >= 0)
                n[rows[y] * 3 + cols[x]]++;
}

static void add_pixel(int sum[3], unsigned p)
{
    sum[0] += (p >> 11) << 3;
    sum[1] += ((p >> 5) & 63) << 2;
    sum[2] += (p & 31) << 3;
}

/* The sums of the parts, of the 1015's (frame false: upright and
   little-endian, as it's stored) or of the frame's read each way, of the
   file at offset through buf, size at a time: false if it's not read
   whole */
static bool parts_sum(const char *path, uint32_t offset, bool frame,
                      const int8_t *cols, const int8_t *rows,
                      unsigned char *buf, int size, int sum[][9][3])
{
    const int width = frame ? PHOTOS_SLIDE_W : REF_W;
    const int height = frame ? PHOTOS_SLIDE_H : REF_H;
    const int32_t bytes = width * height * 2;
    const int fd = frame_open(path, offset, bytes);
    if (fd < 0)
        return false;
    memset(sum, 0, (frame ? WAYS : 1) * sizeof(*sum));
    /* the pixel's place as stored: turned, column c of row m, rows of
       PHOTOS_SLIDE_H pixels; as the screen's rows, x of row y */
    int m = 0, c = 0, x = 0, y = 0;
    bool ok = true;
    for (int32_t done = 0; ok && done < bytes; )
    {
        const int part = MIN(size & ~1, bytes - done);
        if (read(fd, buf, part) != part)
        {
            ok = false;
            break;
        }
        for (int k = 0; k < part; k += 2)
        {
            const unsigned p = buf[k] | buf[k + 1] << 8;
            if (!frame)
            {
                if (rows[y] >= 0 && cols[x] >= 0)
                    add_pixel(sum[0][rows[y] * 3 + cols[x]], p);
            }
            else
            {
                const unsigned q = (p << 8 | p >> 8) & 0xffff;
                /* anticlockwise: the screen's x W - 1 - m, y c; clockwise:
                   x m, y H - 1 - c; rows: x, y */
                const int at[WAY_TURNS][2] = {
                    { PHOTOS_SLIDE_W - 1 - m, c },
                    { m, PHOTOS_SLIDE_H - 1 - c },
                    { x, y },
                };
                for (int t = 0; t < WAY_TURNS; t++)
                {
                    const int u = at[t][0], v = at[t][1];
                    if (rows[v] >= 0 && cols[u] >= 0)
                    {
                        const int i = rows[v] * 3 + cols[u];
                        add_pixel(sum[t][i], p);
                        add_pixel(sum[t + WAY_TURNS][i], q);
                    }
                }
                if (++c == PHOTOS_SLIDE_H)
                {
                    c = 0;
                    m++;
                }
            }
            if (++x == width)
            {
                x = 0;
                y++;
            }
        }
        done += part;
    }
    close(fd);
    return ok;
}

/* The way the frame of ref's photo lies, told by its 1015, through buf of
   size; -1 if it doesn't tell, -2 if one of them isn't read */
static int tell_way(const struct way_ref *ref, unsigned char *buf, int size)
{
    char path[48];
    int8_t cols[PHOTOS_SLIDE_W], rows[PHOTOS_SLIDE_H];
    int n[9], sum[WAYS][9][3], ref_parts[9][3];

    parts_of(cols, REF_W, ref->x, ref->w);
    parts_of(rows, REF_H, ref->y, ref->h);
    parts_count(cols, REF_W, rows, REF_H, n);
    snprintf(path, sizeof(path), PHOTOS_DIR "/Thumbs/F%d_%lu.ithmb",
             REF_FORMAT, (unsigned long)ref->file);
    if (!parts_sum(path, ref->offset, false, cols, rows, buf, size, sum))
        return -2;
    for (int i = 0; i < 9; i++)
        for (int k = 0; k < 3; k++)
            ref_parts[i][k] = n[i] ? sum[0][i][k] / n[i] : 0;

    /* its picture's place on the screen: the 1015's fitted the same way */
    int w = PHOTOS_SLIDE_W, h = PHOTOS_SLIDE_H;
    if (ref->w * PHOTOS_SLIDE_H >= ref->h * PHOTOS_SLIDE_W)
        h = MAX(PHOTOS_SLIDE_W * ref->h / ref->w, 4);
    else
        w = MAX(PHOTOS_SLIDE_H * ref->w / ref->h, 4);
    parts_of(cols, PHOTOS_SLIDE_W, (PHOTOS_SLIDE_W - w) / 2, w);
    parts_of(rows, PHOTOS_SLIDE_H, (PHOTOS_SLIDE_H - h) / 2, h);
    parts_count(cols, PHOTOS_SLIDE_W, rows, PHOTOS_SLIDE_H, n);
    snprintf(path, sizeof(path), PHOTOS_DIR "/Thumbs/F%d_%lu.ithmb",
             PHOTOS_SLIDE_FORMAT, (unsigned long)ref->slide.file);
    if (!parts_sum(path, ref->slide.offset, true, cols, rows, buf, size, sum))
        return -2;

    int best = -1, best_diff = 0, second_diff = 0;
    for (int way = 0; way < WAYS; way++)
    {
        int diff = 0;
        for (int i = 0; i < 9; i++)
            for (int k = 0; k < 3; k++)
                diff += abs((n[i] ? sum[way][i][k] / n[i] : 0)
                            - ref_parts[i][k]);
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
    return best_diff <= 9 * 3 * 40 && 2 * best_diff < second_diff ? best : -1;
}
#endif /* PHOTOS_SLIDE_TURNED */

/* On the UI's thread, at Updating Library: the list made anew of the
   database as now, of the photos whose frames their files hold as files
   has them (slides_stale()), the other threads let run every 32 photos; on
   the iPod photo the way its frames lie told after */
static void slides_make(const uint32_t now[2],
                        const struct frames_files *files)
{
    const long started = current_tick;
    struct slides_header h = {
        .magic = SLIDES_MAGIC, .version = SLIDES_VERSION,
        .stamp = { now[0], now[1] }, .format = PHOTOS_SLIDE_FORMAT,
        .way = WAY_ROWS, .told = 0,
        .frames = { files->stamp[0], files->stamp[1] },
    };
    uint32_t left_out = 0;
#ifdef PHOTOS_SLIDE_TURNED
    h.way = WAY_ANTICLOCKWISE;
    struct way_ref refs[WAY_TRIES];
    int refs_n = 0;
#endif
    /* nothing read from the old one meanwhile (photos_slide_read()) */
    album_header_reader_wait();
    const int out = open(SLIDES_NEW, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (out < 0)
        return;
    bool ok = write(out, &h, sizeof(h)) == sizeof(h);
    unsigned char small[WINDOW_SMALL];
    struct window w = { .fd = -1, .buf = small, .size = sizeof(small),
                        .pos = 0, .len = 0 };
    const int handle = audio_status() ? 0 : core_alloc(WINDOW_BIG);
    if (handle > 0)
    {
        core_pin(handle);
        w.buf = core_get_data(handle);
        w.size = WINDOW_BIG;
    }
    w.fd = open(PHOTOS_DIR "/" PHOTO_DB_NAME, O_RDONLY);
    uint32_t header, total;
    const off_t section = w.fd >= 0 ? images_section(w.fd, &header, &total)
                                    : -1;
    if (section >= 0)
    {
        /* images_section() found the section within the file */
        const off_t end = section + total;
        const off_t list = next_record(section, header, end);
        const unsigned char *p = list >= 0 ? window_get(&w, list, 12) : NULL;
        if (p && !memcmp(p, "mhli", 4))
        {
            const uint32_t count = le32(p + 8);
            off_t at = next_record(list, le32(p + 4), end);
            struct photos_slide slides[32];
            int n = 0;
            cpu_boost(true);
            for (uint32_t i = 0; ok && at >= 0 && i < count; i++)
            {
                if ((i & 31) == 31)
                {
                    yield();
                    hang_ui_alive();
                }
                p = window_get(&w, at, 12);
                const off_t next = p && !memcmp(p, "mhii", 4)
                                   ? record_end(at, p, end) : -1;
                if (next < 0)
                    break;
#ifdef PHOTOS_SLIDE_TURNED
                /* the first photos with a 1015 too, to tell the way by */
                struct way_ref ref;
                struct way_ref *const want = refs_n < WAY_TRIES ? &ref : NULL;
#else
                struct way_ref *const want = NULL;
#endif
                const bool found = slide_of(&w, at, next, &slides[n], want);
                if (found && !frame_there(files, &slides[n]))
                    left_out++;
                else if (found)
                {
                    h.count++;
#ifdef PHOTOS_SLIDE_TURNED
                    if (want && ref.file > 0)
                    {
                        ref.slide = slides[n];
                        ref.no = h.count;
                        refs[refs_n++] = ref;
                    }
#endif
                    if (++n == (int)ARRAYLEN(slides))
                    {
                        ok = write(out, slides, sizeof(slides))
                             == sizeof(slides);
                        n = 0;
                    }
                }
                at = next;
            }
            cpu_boost(false);
            if (ok && n > 0)
                ok = write(out, slides, n * sizeof(*slides))
                     == (ssize_t)(n * sizeof(*slides));
        }
    }
    if (w.fd >= 0)
        close(w.fd);
#ifdef PHOTOS_SLIDE_TURNED
    /* through the window's buffer, free now: told by the first that tells */
    int tried = 0;
    cpu_boost(true);
    for (int i = 0; ok && i < refs_n && !h.told; i++, tried++)
    {
        hang_ui_alive();
        const int way = tell_way(&refs[i], w.buf, w.size);
        if (way >= 0)
        {
            h.way = way;
            h.told = refs[i].no;
        }
        yield();
    }
    cpu_boost(false);
#endif
    if (handle > 0)
    {
        core_unpin(handle);
        core_free(handle);
    }
    ok = ok && lseek(out, 0, SEEK_SET) == 0
         && write(out, &h, sizeof(h)) == sizeof(h);
    close(out);
    if (!ok)
    {
        remove(SLIDES_NEW);
        return;
    }
    remove(PHOTOS_SLIDES_FILE);
    if (rename(SLIDES_NEW, PHOTOS_SLIDES_FILE) < 0)
    {
        remove(SLIDES_NEW);
        return;
    }
    slides_id++;
    slides_made++;
    health_note("photos' slides: %lu of the database's, in %ld ms",
                (unsigned long)h.count, (current_tick - started) * 1000 / HZ);
    if (left_out)
        health_note("photos' slides: %lu of the database's left out, their "
                    "frames past their files' end or their files missing",
                    (unsigned long)left_out);
#ifdef PHOTOS_SLIDE_TURNED
    health_note("photos' slides: their frames' way %lu, told by photo %lu"
                " of %d tried (0: by none, the description's way)",
                (unsigned long)h.way, (unsigned long)h.told, tried);
#endif
}

#define SLIDE_PART_ROWS 48 /* the screen's rows read at a time, 30 KiB of
                              320 pixels */

/* The frame at slide into pixels, lying the way the list's header has it:
   the iPod photo's turned through stage */
static int frame_read(const struct photos_slide slide, uint32_t way,
                      fb_data *pixels, fb_data *stage, bool (*go_on)(void))
{
    char path[48];
    snprintf(path, sizeof(path), PHOTOS_DIR "/Thumbs/F%d_%lu.ithmb",
             PHOTOS_SLIDE_FORMAT, (unsigned long)slide.file);
    const int fd = frame_open(path, slide.offset, SLIDE_BYTES);
    if (fd < 0)
        return PHOTOS_SLIDE_FAILED;
    int result = PHOTOS_SLIDE_READ;
    /* big-endian: each pixel's bytes the other way round */
    const bool swap = way >= WAY_TURNS;
#ifdef PHOTOS_SLIDE_TURNED
    const int turn = way % WAY_TURNS;
    /* turned: the frame's row m the screen's column W - 1 - m, top down, or
       column m, bottom up, a stage of them at a time */
    const int stored_row = PHOTOS_SLIDE_H * sizeof(fb_data);
    for (int m = 0; turn != WAY_ROWS && result == PHOTOS_SLIDE_READ
                    && m < PHOTOS_SLIDE_W; m += PHOTOS_SLIDE_STAGE_ROWS)
    {
        if (m && !go_on())
        {
            result = PHOTOS_SLIDE_GIVEN_UP;
            break;
        }
        const int rows = MIN(PHOTOS_SLIDE_STAGE_ROWS, PHOTOS_SLIDE_W - m);
        if (read(fd, stage, rows * stored_row) != rows * stored_row)
        {
            result = PHOTOS_SLIDE_FAILED;
            break;
        }
        for (int k = 0; k < rows; k++)
        {
            const fb_data *from = stage + k * PHOTOS_SLIDE_H;
            const bool anticlockwise = turn == WAY_ANTICLOCKWISE;
            fb_data *to = pixels + (anticlockwise
                                    ? PHOTOS_SLIDE_W - 1 - (m + k) : m + k);
            for (int y = 0; y < PHOTOS_SLIDE_H; y++)
            {
                const fb_data v = from[anticlockwise ? y
                                                     : PHOTOS_SLIDE_H - 1 - y];
                to[y * PHOTOS_SLIDE_W] = swap ? (fb_data)(v << 8 | v >> 8) : v;
            }
        }
    }
    if (turn == WAY_ROWS)
#else
    (void)stage;
#endif
    {
        /* the screen's rows, read into place */
        const int row = PHOTOS_SLIDE_W * sizeof(fb_data);
        for (int y = 0; result == PHOTOS_SLIDE_READ && y < PHOTOS_SLIDE_H;
             y += SLIDE_PART_ROWS)
        {
            if (y && !go_on())
            {
                result = PHOTOS_SLIDE_GIVEN_UP;
                break;
            }
            const int rows = MIN(SLIDE_PART_ROWS, PHOTOS_SLIDE_H - y);
            fb_data *to = pixels + y * PHOTOS_SLIDE_W;
            if (read(fd, to, rows * row) != rows * row)
                result = PHOTOS_SLIDE_FAILED;
            for (int k = 0; swap && k < rows * PHOTOS_SLIDE_W; k++)
                to[k] = (fb_data)(to[k] << 8 | to[k] >> 8);
        }
    }
    close(fd);
    return result;
}

int photos_slide_read(uint32_t (*pick)(uint32_t count, unsigned id),
                      fb_data *pixels, fb_data *stage, bool (*go_on)(void))
{
    uint32_t now[2];
    database_stamp(now);
    struct slides_header h;
    struct photos_slide slide;
    int fd = open(PHOTOS_SLIDES_FILE, O_RDONLY);
    if (fd < 0)
        return PHOTOS_SLIDE_NONE;
    if (read(fd, &h, sizeof(h)) != sizeof(h) || !slides_head_ok(&h, now)
        || h.count == 0)
    {
        close(fd);
        return PHOTOS_SLIDE_NONE;
    }
    const uint32_t i = pick(h.count, slides_id);
    const off_t at = (off_t)sizeof(h) + (off_t)i * sizeof(slide);
    const bool found = i < h.count && lseek(fd, at, SEEK_SET) == at
                       && read(fd, &slide, sizeof(slide)) == sizeof(slide);
    close(fd);
    if (!found)
        return PHOTOS_SLIDE_FAILED;
    return frame_read(slide, h.way, pixels, stage, go_on);
}

#ifndef PHOTOS_SLIDE_TURNED
int photos_slide_read_at(const struct photos_slide *slide, fb_data *pixels,
                         bool (*go_on)(void))
{
    return frame_read(*slide, WAY_ROWS, pixels, NULL, go_on);
}
#endif
#endif /* HAVE_PHOTOS_SLIDES */

bool photos_panel_stale(void)
{
    uint32_t now[2];
    database_stamp(now);
    /* the count read again of the database as it is now, as the theme next
       shows it (root_menu.c reads it at once) */
    if (remembered_count >= 0
        && memcmp(now, remembered_stamp, sizeof(remembered_stamp)))
        remembered_count = -1;
#ifdef HAVE_PHOTOS_SLIDES
    struct frames_files files;
    return slides_stale(now, &files);
#else
    return false;
#endif
}

void photos_panel_update(void)
{
#ifdef HAVE_PHOTOS_SLIDES
    uint32_t now[2];
    database_stamp(now);
    struct frames_files files;
    if (slides_stale(now, &files))
        slides_make(now, &files);
#endif
}

static int shown_count = -1;

int photos_panel_shown_count(void)
{
    return shown_count >= 0 ? shown_count : photos_panel_count();
}

void photos_panel_slides(int key, const struct photos_slide *list, int count,
                         int photos)
{
    const int was = photos_panel_shown_count();
    shown_count = key > 0 ? MAX(photos, 0) : -1;
    const bool caption = photos_panel_shown_count() != was;
#ifdef HAVE_PHOTOS_MENU_SLIDES
    const bool again = menu_slideshow_photos(key, list, count, caption);
#else
    /* no slideshow beside the plugin's menu: the caption alone */
    (void)list;
    (void)count;
    const bool again = caption;
#endif
    if (key >= 0 && again)
        viewportmanager_redraw_unshown();
}
