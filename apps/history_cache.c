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
/* Listening History's caches read for its screens (history_cache.h): from
   the disk, through buffers on the stack */
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "system.h"
#include "file.h"
#include "crc32.h"
#include "rbendian.h"
#include "itunesdb.h"
#include "listening_history.h"
#include "history_cache.h"

#ifdef HAVE_LISTENING_HISTORY

#define CHUNK 512

static uint16_t le16(const uint8_t *p)
{
    return p[0] | p[1] << 8;
}

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

/* the crc of len bytes read from fd, from crc: false if fewer */
static bool crc_read(int fd, uint32_t len, uint32_t *crc)
{
    uint8_t buf[CHUNK];
    while (len)
    {
        const uint32_t n = MIN(len, sizeof(buf));
        if (read(fd, buf, n) != (ssize_t)n)
            return false;
        *crc = crc_32(buf, n, *crc);
        len -= n;
    }
    return true;
}

/* state.dat's head, whole and of this version; its rows' count */
static bool state_head(uint8_t *head, uint32_t *rows)
{
    const int fd = open(HISTORY_STATE_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    uint32_t crc = 0xffffffff;
    const off_t size = ffilesize(fd);
    bool ok = size >= HISTORY_STATE_HEAD
              && read(fd, head, HISTORY_STATE_HEAD) == HISTORY_STATE_HEAD
              && le32(head) == HISTORY_MAGIC('R','W','S','T')
              && le16(head + 4) == 1 && le16(head + 6) == HISTORY_STATE_HEAD
              && size == HISTORY_STATE_HEAD
                         + (off_t)le32(head + 8) * HISTORY_STATE_ROW;
    if (ok)
    {
        crc = crc_32(head + 16, HISTORY_STATE_HEAD - 16, crc);
        ok = crc_read(fd, size - HISTORY_STATE_HEAD, &crc)
             && crc == le32(head + 12);
    }
    close(fd);
    *rows = ok ? le32(head + 8) : 0;
    return ok;
}

/* the year's row of state.dat into row, or false */
static bool state_row(int year, uint8_t *row)
{
    uint8_t head[HISTORY_STATE_HEAD];
    uint32_t rows;
    if (!state_head(head, &rows))
        return false;
    const int fd = open(HISTORY_STATE_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    bool found = false;
    lseek(fd, HISTORY_STATE_HEAD, SEEK_SET);
    for (uint32_t i = 0; i < rows && !found; i++)
    {
        if (read(fd, row, HISTORY_STATE_ROW) != HISTORY_STATE_ROW)
            break;
        found = le16(row) == year;
    }
    close(fd);
    return found;
}

/* what state.dat says of a year's cache, or All Time's (0): its stamp and
   size, and its art's; false if none */
static bool cache_stamp(int year, uint32_t *stamp, uint32_t *size,
                        uint32_t *art, uint32_t *art_size)
{
    if (!year)
    {
        uint8_t head[HISTORY_STATE_HEAD];
        uint32_t rows;
        if (!state_head(head, &rows))
            return false;
        *stamp = le32(head + HISTORY_ST_ALLTIME);
        *size = le32(head + HISTORY_ST_ALLTIME_SIZE);
        *art = le32(head + HISTORY_ST_ART_ALL);
        *art_size = le32(head + HISTORY_ST_ART_ALL_SIZE);
        return *stamp && *size;
    }
    uint8_t row[HISTORY_STATE_ROW];
    if (!state_row(year, row) || !(le16(row + 2) & HISTORY_SR_FLAG_DATA))
        return false;
    *stamp = le32(row + HISTORY_SR_STAMP);
    *size = le32(row + HISTORY_SR_SIZE);
    *art = le32(row + HISTORY_SR_ART);
    *art_size = le32(row + HISTORY_SR_ART_SIZE);
    return *stamp && *size;
}

static void cache_path(int year, bool art, char *path, size_t size)
{
    if (year)
        snprintf(path, size, HISTORY_DIR "/%s-%04d.dat", art ? "art" : "year",
                 year);
    else
        snprintf(path, size, "%s", art ? HISTORY_ART_ALL_FILE
                                       : HISTORY_ALLTIME_FILE);
}

static uint32_t cache_magic(int year)
{
    return year ? HISTORY_MAGIC('R','W','Y','R') : HISTORY_MAGIC('R','W','A','T');
}

uint32_t history_report_built(void)
{
    uint8_t head[HISTORY_STATE_HEAD];
    uint32_t rows;
    return state_head(head, &rows) ? le32(head + HISTORY_ST_BUILT) : 0;
}

int history_report_years(uint16_t *years, int max)
{
    uint8_t head[HISTORY_STATE_HEAD];
    uint32_t rows;
    if (!state_head(head, &rows))
        return 0;
    const int fd = open(HISTORY_STATE_FILE, O_RDONLY);
    if (fd < 0)
        return 0;
    lseek(fd, HISTORY_STATE_HEAD, SEEK_SET);
    int n = 0;
    uint8_t row[HISTORY_STATE_ROW];
    for (uint32_t i = 0; i < rows && n < max; i++)
    {
        if (read(fd, row, HISTORY_STATE_ROW) != HISTORY_STATE_ROW)
            break;
        if (le16(row + 2) & HISTORY_SR_FLAG_DATA)
            years[n++] = le16(row);
    }
    close(fd);
    return n;
}

bool history_cache_check(int year)
{
    uint32_t stamp, size, art, art_size;
    if (!cache_stamp(year, &stamp, &size, &art, &art_size))
        return false;
    char path[MAX_PATH];
    cache_path(year, false, path, sizeof(path));
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return false;
    uint8_t head[HISTORY_YEAR_HEAD];
    uint32_t crc = 0xffffffff;
    bool ok = ffilesize(fd) == (off_t)size && size >= HISTORY_YEAR_HEAD
              && read(fd, head, HISTORY_YEAR_HEAD) == HISTORY_YEAR_HEAD
              && le32(head) == cache_magic(year)
              && le16(head + 4) == HISTORY_YEAR_VERSION
              && le16(head + 6) == HISTORY_YEAR_HEAD
              && le32(head + HISTORY_YH_STAMP) == stamp
              && HISTORY_YEAR_HEAD + (uint64_t)le32(head + 8) * 16 <= size;
    if (ok)
    {
        crc = crc_32(head + 16, HISTORY_YEAR_HEAD - 16, crc);
        ok = crc_read(fd, size - HISTORY_YEAR_HEAD, &crc)
             && crc == le32(head + 12);
    }
    close(fd);
    /* made again at the next request: the stale check finds it gone */
    if (!ok)
        remove(path);
    return ok;
}

bool history_cache_head(int year, uint8_t *head)
{
    char path[MAX_PATH];
    cache_path(year, false, path, sizeof(path));
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return false;
    const bool ok = read(fd, head, HISTORY_YEAR_HEAD) == HISTORY_YEAR_HEAD
                    && le32(head) == cache_magic(year);
    close(fd);
    return ok;
}

/* a 0-ended string at offset in fd into buf, cut to its size */
static bool read_string(int fd, off_t offset, char *buf, size_t size)
{
    if (!size)
        return false;
    buf[0] = 0;
    if (lseek(fd, offset, SEEK_SET) != offset)
        return false;
    const ssize_t got = read(fd, buf, size - 1);
    if (got < 0)
        return false;
    buf[got] = 0;
    return true;
}

bool history_cache_head_string(int year, uint32_t offset, char *buf,
                               size_t size)
{
    char path[MAX_PATH];
    cache_path(year, false, path, sizeof(path));
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return false;
    uint8_t head[HISTORY_YEAR_HEAD];
    bool ok = read(fd, head, HISTORY_YEAR_HEAD) == HISTORY_YEAR_HEAD
              && le32(head) == cache_magic(year);
    if (ok && size)
    {
        buf[0] = 0;
        if (offset)
            ok = read_string(fd, HISTORY_YEAR_HEAD + (off_t)le32(head + 8) * 16
                                 + offset, buf, size);
    }
    close(fd);
    return ok;
}

ssize_t history_cache_section(int year, int type, int key, void *buf,
                              size_t size, uint32_t *entries)
{
    char path[MAX_PATH];
    cache_path(year, false, path, sizeof(path));
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    uint8_t head[HISTORY_YEAR_HEAD];
    ssize_t result = -1;
    if (read(fd, head, HISTORY_YEAR_HEAD) == HISTORY_YEAR_HEAD
        && le32(head) == cache_magic(year))
    {
        const off_t file = ffilesize(fd);
        uint32_t left = le32(head + 8);
        uint8_t dir[16 * 32];
        while (left && result < 0)
        {
            const uint32_t n = MIN(left, sizeof(dir) / 16);
            if (read(fd, dir, n * 16) != (ssize_t)(n * 16))
                break;
            left -= n;
            for (uint32_t i = 0; i < n; i++)
            {
                const uint8_t *d = dir + i * 16;
                if (le16(d) != type || le16(d + 2) != key)
                    continue;
                const uint32_t off = le32(d + 8), len = le32(d + 12);
                if (len <= size && file >= 0
                    && (uint64_t)off + len <= (uint64_t)file
                    && lseek(fd, off, SEEK_SET) == (off_t)off
                    && read(fd, buf, len) == (ssize_t)len)
                {
                    *entries = le32(d + 4);
                    result = len;
                }
                left = 0;
                break;
            }
        }
    }
    close(fd);
    return result;
}

bool history_song_get(uint32_t index, struct history_song *song,
                      char *title, char *artist, char *album, char *path,
                      size_t size)
{
    char *const bufs[4] = { title, artist, album, path };
    static const int at[4] = { 16, 20, 24, 36 };
    for (int i = 0; i < 4; i++)
        if (bufs[i] && size)
            bufs[i][0] = 0;
    int fd = open(HISTORY_SONGS_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    uint8_t head[32], e[HISTORY_SONG_SIZE];
    bool ok = read(fd, head, 32) == 32
              && le32(head) == HISTORY_MAGIC('R','W','S','G')
              && le16(head + 4) == 1 && le16(head + 6) == 32
              && index < le32(head + 8)
              && lseek(fd, le16(head + 6) + (off_t)index * HISTORY_SONG_SIZE,
                       SEEK_SET) >= 0
              && read(fd, e, HISTORY_SONG_SIZE) == HISTORY_SONG_SIZE;
    close(fd);
    if (!ok)
        return false;
    if (song)
    {
        song->id = le32(e) | (uint64_t)le32(e + 4) << 32;
        song->length = le32(e + 8);
        song->year = le16(e + 12);
        song->flags = le16(e + 14);
    }
    const uint32_t used = le32(head + 16);
    fd = open(HISTORY_NAMES_FILE, O_RDONLY);
    if (fd < 0)
        return true;
    for (int i = 0; i < 4; i++)
    {
        const uint32_t off = le32(e + at[i]);
        if (bufs[i] && off && off < used)
        {
            read_string(fd, 16 + (off_t)off, bufs[i], size);
            /* a name cut by the end of what songs.dat uses */
            if (strlen(bufs[i]) > used - off)
                bufs[i][used - off] = 0;
        }
    }
    close(fd);
    return true;
}

#ifdef ITUNESDB_HAVE_ART
/* n pixels into px, or through a buffer on the stack if px is NULL, into
   the crc */
static bool art_pixels(int fd, uint16_t *px, uint32_t n, uint32_t *crc)
{
    if (!px)
        return crc_read(fd, n * 2, crc);
    if (read(fd, px, n * 2) != (ssize_t)(n * 2))
        return false;
    *crc = crc_32(px, n * 2, *crc);
#ifdef ROCKBOX_BIG_ENDIAN
    for (uint32_t i = 0; i < n; i++)
        px[i] = letoh16(px[i]);
#endif
    return true;
}
#endif

bool history_art_get(int year, uint16_t *big, uint16_t *small,
                     uint32_t *colours)
{
#ifdef ITUNESDB_HAVE_ART
    uint32_t stamp, size, art, art_size;
    if (!cache_stamp(year, &stamp, &size, &art, &art_size) || !art_size)
        return false;
    char path[MAX_PATH];
    cache_path(year, true, path, sizeof(path));
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return false;
    uint8_t head[HISTORY_ART_HEAD];
    uint32_t crc = 0xffffffff;
    const int b = ITUNESDB_SLIDE_SIZE, s = HISTORY_ART_SMALL;
    bool ok = ffilesize(fd) == (off_t)art_size
              && art_size == HISTORY_ART_HEAD + (uint32_t)(b * b + s * s) * 2
              && read(fd, head, HISTORY_ART_HEAD) == HISTORY_ART_HEAD
              && le32(head) == HISTORY_MAGIC('R','W','A','R')
              && le16(head + 6) == HISTORY_ART_HEAD
              && le16(head + 16) == b && le16(head + 18) == s
              && le32(head + 24) == art;
    if (ok)
    {
        crc = crc_32(head + 16, HISTORY_ART_HEAD - 16, crc);
        ok = art_pixels(fd, big, b * b, &crc) && art_pixels(fd, small, s * s, &crc)
             && crc == le32(head + 12);
    }
    close(fd);
    if (!ok)
    {
        remove(path);
        return false;
    }
    if (colours)
        for (int i = 0; i < HISTORY_HIGHLIGHTS; i++)
            colours[i] = le32(head + 28 + i * 4);
    return true;
#else
    (void)year;
    (void)big;
    (void)small;
    (void)colours;
    return false;
#endif
}

#endif /* HAVE_LISTENING_HISTORY */
