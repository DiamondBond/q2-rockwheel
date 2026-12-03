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

/* The car's table on the disk (iap2.h): its format alone. What the stamp is
 * made of, and when the copy is written or read, is library.c's.
 *
 * The file: a head, then the table's arrays as they are in memory, each its
 * used part only: keys[entries], order[live], lists[lists_n],
 * list_first[lists_n], pool[used]. The head's crc is of the arrays and then
 * of the head before it. Nothing but this firmware reads it: a copy of
 * another format, or written by another firmware, has another stamp. */

#include <stddef.h>
#include <string.h>
#include "config.h"
#include "system.h"
#include "file.h"
#include "crc32.h"
#include "file_write.h"
#include "iap2.h"

#define COPY_MAGIC   0x49325442 /* "I2TB" */
#define COPY_VERSION 1

struct copy_head
{
    uint32_t magic, version;
    uint64_t stamp;
    uint32_t entries, live, lists_n, used;
    uint32_t dbids, revision;
    uint32_t list_size;         /* sizeof(struct iap2_list) */
    uint32_t crc;
};

/* the arrays, in the file's order */
struct part
{
    void *data;
    size_t size;
};

static int parts_of(const struct iap2_table *t, const struct copy_head *h,
                    struct part p[5])
{
    p[0] = (struct part){ t->keys, h->entries * sizeof(*t->keys) };
    p[1] = (struct part){ t->order, h->live * sizeof(*t->order) };
    p[2] = (struct part){ t->lists, h->lists_n * sizeof(*t->lists) };
    p[3] = (struct part){ t->list_first, h->lists_n * sizeof(*t->list_first) };
    p[4] = (struct part){ t->pool, h->used * sizeof(*t->pool) };
    return 5;
}

static uint32_t head_crc(const struct copy_head *h, uint32_t crc)
{
    return crc_32(h, offsetof(struct copy_head, crc), crc);
}

bool iap2_copy_save(const char *file, const struct iap2_table *t,
                    uint64_t stamp)
{
    struct copy_head h = {
        .magic = COPY_MAGIC, .version = COPY_VERSION, .stamp = stamp,
        .entries = t->entries, .live = t->live, .lists_n = t->lists_n,
        .used = t->used, .dbids = t->dbids, .revision = t->revision,
        .list_size = sizeof(struct iap2_list),
    };
    struct part p[5];
    const int n = parts_of(t, &h, p);
    uint32_t crc = 0xffffffff;
    for (int i = 0; i < n; i++)
        crc = crc_32(p[i].data, p[i].size, crc);
    h.crc = head_crc(&h, crc);
    /* without a buffer: the arrays are written as they are */
    struct fw w;
    bool ok = fw_open(&w, file, FW_CACHE, NULL, 0)
              && fw_put(&w, &h, sizeof(h));
    for (int i = 0; ok && i < n; i++)
        if (p[i].size)
            ok = fw_put(&w, p[i].data, p[i].size);
    return fw_close(&w, ok);
}

static bool head_read(int fd, struct copy_head *h)
{
    return read(fd, h, sizeof(*h)) == sizeof(*h) && h->magic == COPY_MAGIC
           && h->version == COPY_VERSION
           && h->list_size == sizeof(struct iap2_list);
}

bool iap2_copy_stamp(const char *file, uint64_t *stamp)
{
    const int fd = open(file, O_RDONLY);
    if (fd < 0)
        return false;
    struct copy_head h;
    const bool whole = head_read(fd, &h);
    close(fd);
    if (whole)
        *stamp = h.stamp;
    return whole;
}

/* the arrays as library.c makes them, read whole: a crc that matches by
   chance, or a file written by something else, never gives a car a key
   twice, an entry past the table or a list past its pool */
static bool table_valid(const struct iap2_table *t, const struct copy_head *h)
{
    /* the songs: each key once, in order, and the only keys there are */
    uint32_t keyed = 0;
    for (uint32_t i = 0; i < h->entries; i++)
        if (t->keys[i])
            keyed++;
    if (keyed != h->live)
        return false;
    for (uint32_t i = 0; i < h->live; i++)
    {
        const uint32_t idx = t->order[i];
        if (idx >= h->entries || !t->keys[idx]
            || (i && t->keys[t->order[i - 1]] >= t->keys[idx]))
            return false;
    }
    /* the lists, one after another over the whole pool, none empty */
    uint32_t first = 0;
    for (uint32_t j = 0; j < h->lists_n; j++)
    {
        const struct iap2_list *l = &t->lists[j];
        if (t->list_first[j] != first || !l->count
            || l->count > h->used - first
            || !memchr(l->name, '\0', sizeof(l->name)))
            return false;
        first += l->count;
    }
    if (first != h->used)
        return false;
    for (uint32_t k = 0; k < h->used; k++)
        if (t->pool[k] >= h->entries || !t->keys[t->pool[k]])
            return false;
    return true;
}

enum iap2_copy_result iap2_copy_load(const char *file, struct iap2_table *t,
                                     uint64_t stamp, int entries,
                                     int capacity)
{
    const int fd = open(file, O_RDONLY);
    if (fd < 0)
        return IAP2_COPY_NONE;
    enum iap2_copy_result rc = IAP2_COPY_DAMAGED;
    struct copy_head h;
    if (!head_read(fd, &h))
        goto out;
    if (h.stamp != stamp || h.entries != (uint32_t)entries)
    {
        rc = IAP2_COPY_STALE;
        goto out;
    }
    if (entries < 0 || h.entries > (uint32_t)capacity || h.live > h.entries
        || h.lists_n > IAP2_LISTS_MAX || h.used > IAP2_POOL_MAX)
        goto out;
    struct part p[5];
    const int n = parts_of(t, &h, p);
    uint32_t crc = 0xffffffff;
    for (int i = 0; i < n; i++)
    {
        if (p[i].size && read(fd, p[i].data, p[i].size) != (ssize_t)p[i].size)
            goto out;
        crc = crc_32(p[i].data, p[i].size, crc);
    }
    /* and nothing after them */
    uint8_t more;
    if (read(fd, &more, 1) != 0 || head_crc(&h, crc) != h.crc
        || !table_valid(t, &h))
        goto out;
    t->entries = h.entries;
    t->live = h.live;
    t->lists_n = h.lists_n;
    t->used = h.used;
    t->dbids = h.dbids;
    t->revision = h.revision;
    rc = IAP2_COPY_LOADED;
out:
    close(fd);
    return rc;
}
