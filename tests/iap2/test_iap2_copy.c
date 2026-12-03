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

/* The car table's copy (firmware/usbstack/iap2/copy.c) over simfs.c, with
   file_write.c as it is. Tables made as library.c makes them: keys on some
   entries, the songs in order of key, playlists one after another over the
   pool. Each case reads the copy into arrays filled with other bytes first:
   - written, then read with its stamp: the same table byte for byte, its
     counts, dbids and revision; at the lists' and the pool's limits, and
     empty;
   - read with another stamp, or for another count of entries: stale;
   - no file: none;
   - cut at every length, a byte more, a bit or a byte changed anywhere:
     never taken;
   - written whole by copy.c but not as library.c makes tables (a key twice
     or out of order, an entry past the table, a key no song has, a list
     past its pool or empty, a name without its end), or with a head beyond
     the limits, its crc made right: damaged;
   - written again over another: the new one only. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "config.h"
#include "system.h"
#include "file.h"
#include "rbpaths.h"
#include "crc32.h"
#include "iap2.h"
#include "check.h"
#include "stubs.h"

#define COPY ROCKBOX_DIR "/iap2_table.dat"
#define E    600
#define CAP  (E + E / 16 + 64)

/* copy.c's head, to make one beyond the limits with its crc right */
struct copy_head
{
    uint32_t magic, version;
    uint64_t stamp;
    uint32_t entries, live, lists_n, used;
    uint32_t dbids, revision;
    uint32_t list_size;
    uint32_t crc;
};

struct arrays
{
    uint64_t keys[CAP];
    uint32_t order[CAP];
    struct iap2_list lists[IAP2_LISTS_MAX];
    uint32_t list_first[IAP2_LISTS_MAX];
    uint32_t pool[IAP2_POOL_MAX];
};
static struct arrays A, B;

static void view(struct iap2_table *t, struct arrays *a)
{
    memset(t, 0, sizeof(*t));
    t->keys = a->keys;
    t->order = a->order;
    t->lists = a->lists;
    t->list_first = a->list_first;
    t->pool = a->pool;
}

static uint64_t mix(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

static const uint64_t *sort_keys;

static int by_key(const void *a, const void *b)
{
    const uint64_t x = sort_keys[*(const uint32_t *)a];
    const uint64_t y = sort_keys[*(const uint32_t *)b];
    return x < y ? -1 : x > y;
}

/* A table of entries, with lists playlists over at most pool songs: one
   entry in five without a song, as a podcast or a deleted one */
static void make_table(struct iap2_table *t, struct arrays *a, int entries,
                       int lists, int pool, uint32_t seed)
{
    memset(a, 0, sizeof(*a));
    view(t, a);
    t->entries = entries;
    for (int i = 0; i < entries; i++)
        if ((i * 7 + seed) % 5)
        {
            a->keys[i] = mix(seed * 1000003ull + i) | 1;
            a->order[t->live++] = i;
        }
    sort_keys = a->keys;
    qsort(a->order, t->live, sizeof(*a->order), by_key);
    for (int j = 0; j < lists && t->live; j++)
    {
        const int left = pool - (int)t->used;
        int count = j == lists - 1 ? left : MIN(left, pool / lists);
        if (count <= 0)
            break;
        struct iap2_list *l = &a->lists[j];
        l->id = mix(seed + j);
        if (j == 0) /* a name as long as it goes */
            memset(l->name, 'n', sizeof(l->name) - 1);
        else
            snprintf(l->name, sizeof(l->name), "Playlist %d", j);
        l->count = count;
        a->list_first[j] = t->used;
        for (int k = 0; k < count; k++)
            a->pool[t->used++] = a->order[(k * 31 + j) % t->live];
        t->lists_n++;
    }
    t->dbids = t->live / 2;
    t->revision = 0x1234567u ^ seed;
}

static bool same(const struct iap2_table *x, const struct iap2_table *y)
{
    return x->entries == y->entries && x->live == y->live
        && x->lists_n == y->lists_n && x->used == y->used
        && x->dbids == y->dbids && x->revision == y->revision
        && !memcmp(x->keys, y->keys, x->entries * sizeof(*x->keys))
        && !memcmp(x->order, y->order, x->live * sizeof(*x->order))
        && !memcmp(x->lists, y->lists, x->lists_n * sizeof(*x->lists))
        && !memcmp(x->list_first, y->list_first,
                   x->lists_n * sizeof(*x->list_first))
        && !memcmp(x->pool, y->pool, x->used * sizeof(*x->pool));
}

/* read into B, which has other bytes first */
static enum iap2_copy_result load(struct iap2_table *t, uint64_t stamp,
                                  int entries, int capacity)
{
    memset(&B, 0xa5, sizeof(B));
    view(t, &B);
    return iap2_copy_load(COPY, t, stamp, entries, capacity);
}

static char host[MAX_PATH * 2];

static long host_read(unsigned char **data)
{
    FILE *f = fopen(host, "rb");
    if (!f)
        return -1;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    *data = malloc(size + 1);
    if (fread(*data, 1, size, f) != (size_t)size)
        abort();
    fclose(f);
    return size;
}

static void host_write(const unsigned char *data, long size)
{
    FILE *f = fopen(host, "wb");
    if (!f || fwrite(data, 1, size, f) != (size_t)size)
        abort();
    fclose(f);
}

static void written_then_read(void)
{
    static const struct { int entries, lists, pool; } shapes[] = {
        { E, 5, 700 },
        { E, IAP2_LISTS_MAX, IAP2_POOL_MAX },   /* the limits */
        { E, 0, 0 },
        { 100, 3, 50 },
        { 0, 0, 0 },                            /* an empty database */
    };
    for (size_t i = 0; i < ARRAYLEN(shapes); i++)
    {
        struct iap2_table t, r;
        make_table(&t, &A, shapes[i].entries, shapes[i].lists,
                   shapes[i].pool, 11 + i);
        const uint64_t stamp = mix(77 + i);
        CHECK(iap2_copy_save(COPY, &t, stamp));
        uint64_t had = 0;
        CHECK(iap2_copy_stamp(COPY, &had));
        CHECK(had == stamp);
        CHECK_EQ(load(&r, stamp, t.entries, CAP), IAP2_COPY_LOADED);
        CHECK(same(&t, &r));
        if (shapes[i].lists == IAP2_LISTS_MAX)
        {
            CHECK_EQ(r.lists_n, IAP2_LISTS_MAX);
            CHECK_EQ(r.used, IAP2_POOL_MAX);
        }
    }
    /* none of the songs music */
    struct iap2_table t, r;
    make_table(&t, &A, 50, 0, 0, 3);
    memset(A.keys, 0, sizeof(A.keys));
    t.live = 0;
    CHECK(iap2_copy_save(COPY, &t, 5));
    CHECK_EQ(load(&r, 5, 50, CAP), IAP2_COPY_LOADED);
    CHECK(same(&t, &r));
}

static void another_library(void)
{
    struct iap2_table t, r;
    make_table(&t, &A, E, 5, 700, 21);
    const uint64_t stamp = mix(21);
    CHECK(iap2_copy_save(COPY, &t, stamp));
    for (int bit = 0; bit < 64; bit++)
        CHECK_EQ(load(&r, stamp ^ (1ull << bit), E, CAP), IAP2_COPY_STALE);
    CHECK_EQ(load(&r, stamp, E - 1, CAP), IAP2_COPY_STALE);
    CHECK_EQ(load(&r, stamp, E + 1, CAP), IAP2_COPY_STALE);
    /* room for fewer than it has */
    CHECK_EQ(load(&r, stamp, E, E - 1), IAP2_COPY_DAMAGED);
    CHECK_EQ(load(&r, stamp, E, E), IAP2_COPY_LOADED);
    CHECK(same(&t, &r));
}

static void no_copy(void)
{
    struct iap2_table r;
    remove(COPY);
    CHECK_EQ(load(&r, 1, E, CAP), IAP2_COPY_NONE);
    uint64_t had;
    CHECK(!iap2_copy_stamp(COPY, &had));
    /* nor one written where there's no folder for it */
    struct iap2_table t;
    make_table(&t, &A, E, 2, 40, 4);
    CHECK(!iap2_copy_save("/nowhere/iap2_table.dat", &t, 1));
    CHECK(!file_exists("/nowhere/iap2_table.dat"));
}

static void cut_and_changed(void)
{
    struct iap2_table t, r;
    make_table(&t, &A, E, 6, 900, 31);
    const uint64_t stamp = mix(31);
    CHECK(iap2_copy_save(COPY, &t, stamp));
    unsigned char *data;
    const long size = host_read(&data);
    CHECK(size > (long)sizeof(struct copy_head));
    unsigned char *work = malloc(size + 1);

    /* cut at every length */
    int taken = 0;
    for (long len = 0; len < size; len++)
    {
        host_write(data, len);
        taken += load(&r, stamp, E, CAP) != IAP2_COPY_DAMAGED;
    }
    CHECK_EQ(taken, 0);
    /* a byte more */
    memcpy(work, data, size);
    work[size] = 0;
    host_write(work, size + 1);
    CHECK_EQ(load(&r, stamp, E, CAP), IAP2_COPY_DAMAGED);

    /* a bit, or the whole byte, changed anywhere: the head's stamp and
       count say another library, the rest is damaged */
    const long stamp_at = offsetof(struct copy_head, stamp);
    const long count_at = offsetof(struct copy_head, entries);
    taken = 0;
    int wrong = 0;
    for (long at = 0; at < size; at++)
    {
        for (int flip = 0; flip < 2; flip++)
        {
            memcpy(work, data, size);
            work[at] ^= flip ? 0xff : 0x01;
            host_write(work, size);
            const enum iap2_copy_result rc = load(&r, stamp, E, CAP);
            const bool head = (at >= stamp_at && at < stamp_at + 8)
                              || (at >= count_at && at < count_at + 4);
            taken += rc == IAP2_COPY_LOADED;
            wrong += rc != (head ? IAP2_COPY_STALE : IAP2_COPY_DAMAGED);
        }
    }
    CHECK_EQ(taken, 0);
    CHECK_EQ(wrong, 0);

    /* and whole again */
    host_write(data, size);
    CHECK_EQ(load(&r, stamp, E, CAP), IAP2_COPY_LOADED);
    CHECK(same(&t, &r));
    free(work);
    free(data);
}

/* copy.c writes what it's given: one not as library.c makes them, saved
   whole, is still never taken */
static void made_otherwise(void)
{
    enum { TWO_SWAPPED, KEY_TWICE, ORDER_PAST, KEY_WITHOUT_SONG, SONG_PAST,
           SONG_WITHOUT_KEY, LIST_GAP, LIST_EMPTY, POOL_LONGER,
           NAME_ENDLESS, LIVE_PAST, ORDER_ZERO_KEY, CASES };
    for (int c = 0; c < CASES; c++)
    {
        struct iap2_table t, r;
        make_table(&t, &A, E, 4, 400, 41 + c);
        int free_idx = -1;
        for (int i = 0; i < E && free_idx < 0; i++)
            if (!A.keys[i])
                free_idx = i;
        switch (c)
        {
        case TWO_SWAPPED:
        {
            const uint32_t x = A.order[10];
            A.order[10] = A.order[11];
            A.order[11] = x;
            break;
        }
        case KEY_TWICE:
            A.keys[A.order[11]] = A.keys[A.order[10]];
            break;
        case ORDER_PAST:
            A.order[t.live - 1] = E;
            break;
        case KEY_WITHOUT_SONG:
            A.keys[free_idx] = 5;
            break;
        case SONG_PAST:
            A.pool[17] = E + 3;
            break;
        case SONG_WITHOUT_KEY:
            A.pool[17] = free_idx;
            break;
        case LIST_GAP:
            A.list_first[2]++;
            break;
        case LIST_EMPTY:
            A.lists[1].count = 0;
            break;
        case POOL_LONGER:
            t.used++;
            A.pool[t.used - 1] = A.order[0];
            break;
        case NAME_ENDLESS:
            memset(A.lists[3].name, 'x', sizeof(A.lists[3].name));
            break;
        case LIVE_PAST:
            t.live = E + 1;
            break;
        case ORDER_ZERO_KEY:
            A.keys[A.order[5]] = 0;
            break;
        }
        CHECK(iap2_copy_save(COPY, &t, 9));
        check_case = "made otherwise";
        CHECK_EQ(load(&r, 9, E, CAP), IAP2_COPY_DAMAGED);
    }
}

/* a head beyond the limits or of another format, its crc made right */
static void head_beyond(void)
{
    struct iap2_table t, r;
    make_table(&t, &A, E, 4, 400, 51);
    CHECK(iap2_copy_save(COPY, &t, 3));
    unsigned char *data;
    const long size = host_read(&data);
    for (int c = 0; c < 6; c++)
    {
        unsigned char *work = malloc(size);
        memcpy(work, data, size);
        struct copy_head h;
        memcpy(&h, work, sizeof(h));
        /* the crc of the arrays alone, as copy.c chains it */
        uint32_t crc = crc_32(work + sizeof(h), size - sizeof(h), 0xffffffff);
        switch (c)
        {
        case 0: h.lists_n = IAP2_LISTS_MAX + 1; break;
        case 1: h.used = IAP2_POOL_MAX + 1; break;
        case 2: h.live = E + 1; break;
        case 3: h.version++; break;
        case 4: h.list_size++; break;
        case 5: h.magic ^= 1; break;
        }
        h.crc = crc_32(&h, offsetof(struct copy_head, crc), crc);
        memcpy(work, &h, sizeof(h));
        host_write(work, size);
        CHECK_EQ(load(&r, 3, E, CAP), IAP2_COPY_DAMAGED);
        free(work);
    }
    /* the head unchanged, its crc made so: taken, which says the cases
       above were refused for their fields */
    unsigned char *work = malloc(size);
    memcpy(work, data, size);
    host_write(work, size);
    CHECK_EQ(load(&r, 3, E, CAP), IAP2_COPY_LOADED);
    free(work);
    free(data);
}

static void written_again(void)
{
    struct iap2_table t1, t2, r;
    make_table(&t1, &A, E, 3, 300, 61);
    CHECK(iap2_copy_save(COPY, &t1, 100));
    static struct arrays A2;
    make_table(&t2, &A2, E - 7, 5, 500, 62);
    CHECK(iap2_copy_save(COPY, &t2, 200));
    CHECK_EQ(load(&r, 100, E, CAP), IAP2_COPY_STALE);
    CHECK_EQ(load(&r, 200, E - 7, CAP), IAP2_COPY_LOADED);
    CHECK(same(&t2, &r));
    /* nothing left beside it */
    CHECK(!file_exists(COPY ".tmp"));
}

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "usage: %s <empty folder>\n", argv[0]);
        return 2;
    }
    check_time_limit(120);
    char p[MAX_PATH * 2];
    mkdir(argv[1], 0777);
    simfs_root(argv[1]);
    mkdir(simfs_path(ROCKBOX_DIR, p, sizeof(p)), 0777);
    simfs_path(COPY, host, sizeof(host));

    check_case = "written, then read";
    written_then_read();
    check_case = "another library";
    another_library();
    check_case = "no copy";
    no_copy();
    check_case = "cut short or changed";
    cut_and_changed();
    made_otherwise();
    check_case = "a head beyond the limits";
    head_beyond();
    check_case = "written again";
    written_again();
    return check_done("iap2 copy");
}
