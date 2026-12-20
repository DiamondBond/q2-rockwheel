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
 * apps/history_sort.c: records in order and sorted, in memory and through
 * scratch files, merged in one pass and in several; ties of the key told
 * apart by the rest, empty runs, a run of one, a full disk, a build's stop
 * as records are put and in a merge, more streams than XS_FDS descriptors,
 * and no scratch file left behind.
 *
 ****************************************************************************/
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "check.h"
#include "stubs.h"
#include "history_sort.h"

static char host_dir[256];

struct rec { uint32_t key, seq; uint8_t pad[8]; };

static int cmp_rec(const void *a, const void *b)
{
    const struct rec *x = a, *y = b;
    if (x->key != y->key)
        return x->key < y->key ? -1 : 1;
    return x->seq < y->seq ? -1 : x->seq > y->seq;
}

/* scratch files left in the folder */
static int scratch_left(void)
{
    char p[512];
    snprintf(p, sizeof(p), "%s/.rockbox/history", host_dir);
    DIR *d = opendir(p);
    int n = 0;
    struct dirent *e;
    while (d && (e = readdir(d)))
        n += !strncmp(e->d_name, "tmp-", 4);
    if (d)
        closedir(d);
    return n;
}

/* the host's descriptors open */
static int fds_open(void)
{
    int n = 0;
    for (int fd = 0; fd < 1024; fd++)
        n += fcntl(fd, F_GETFD) != -1;
    return n;
}

static uint32_t rng = 12345;
static uint32_t next_rand(void)
{
    rng = rng * 1103515245u + 12345u;
    return rng >> 8;
}

/* n records of keys below range, sorted with cap bytes of buffer from
   skew bytes past an aligned address, against qsort() of the same; a
   buffer too small for a record fails the first */
static void sort_case(const char *name, uint32_t n, uint32_t range,
                      size_t cap, size_t skew)
{
    check_case = name;
    struct rec *in = malloc((n + 1) * sizeof(*in));
    uint8_t *mem = malloc(cap + skew), *buf = mem + skew;
    static struct xs_sort s;
    xs_sort_open(&s, sizeof(struct rec), cmp_rec, buf, cap);
    const bool room = cap > XS_SORT_META + XS_REC_MAX;
    for (uint32_t i = 0; i < n; i++)
    {
        in[i].key = range ? next_rand() % range : 7;
        in[i].seq = i;
        memset(in[i].pad, (int)i, sizeof(in[i].pad));
        if (!room)
            break;
        CHECK(xs_sort_put(&s, &in[i]));
    }
    if (!room)
    {
        CHECK(n && !xs_sort_put(&s, &in[0]));
        CHECK(xs_failed());
        xs_sort_close(&s);
        xs_clean();
        CHECK_EQ(scratch_left(), 0);
        free(mem);
        free(in);
        return;
    }
    CHECK(xs_sort_end(&s));
    qsort(in, n, sizeof(*in), cmp_rec);
    uint32_t got = 0;
    bool same = true;
    const struct rec *r;
    while ((r = xs_sort_get(&s)))
    {
        if (got >= n || memcmp(r, &in[got], sizeof(*r)))
            same = false;
        got++;
    }
    CHECK_EQ(got, n);
    CHECK(same);
    CHECK(!xs_failed());
    CHECK(xs_sort_get(&s) == NULL);
    xs_sort_close(&s);
    CHECK_EQ(scratch_left(), 0);
    free(mem);
    free(in);
}

/* a build's stop, saying so from its nth asking on */
static unsigned stop_asks, stop_at;
static bool stop_after(void)
{
    return ++stop_asks >= stop_at;
}

static void seq_case(const char *name, uint32_t n, size_t cap)
{
    check_case = name;
    uint8_t *buf = malloc(cap);
    struct xs_seq q;
    xs_seq_open(&q, sizeof(struct rec), buf, cap);
    for (uint32_t i = 0; i < n; i++)
    {
        struct rec r = { i * 3, i, { 0 } };
        CHECK(xs_seq_put(&q, &r));
    }
    for (int pass = 0; pass < 2; pass++)
    {
        CHECK(xs_seq_rewind(&q));
        uint32_t got = 0;
        bool same = true;
        const struct rec *r;
        while ((r = xs_seq_get(&q)))
        {
            same &= r->key == got * 3 && r->seq == got;
            got++;
        }
        CHECK_EQ(got, n);
        CHECK(same);
    }
    xs_seq_close(&q);
    CHECK_EQ(scratch_left(), 0);
    free(buf);
}

int main(void)
{
    check_time_limit(120);
    snprintf(host_dir, sizeof(host_dir), "/tmp/test_history_sort.XXXXXX");
    if (!mkdtemp(host_dir))
        return 2;
    char p[512];
    snprintf(p, sizeof(p), "%s/.rockbox", host_dir);
    mkdir(p, 0755);
    snprintf(p, sizeof(p), "%s/.rockbox/history", host_dir);
    mkdir(p, 0755);
    simfs_root(host_dir);
    xs_clean();

    seq_case("seq empty", 0, 4096);
    seq_case("seq in memory", 100, 4096);
    seq_case("seq spilled", 10000, 4096);
    seq_case("seq of a buffer exactly", 256, 4096);

    /* 64 KB of records is 4096 of them, the sort's own beside them */
    const size_t k64 = 64 * 1024 + XS_SORT_META;
    sort_case("sort empty", 0, 100, k64, 0);
    sort_case("sort one", 1, 100, k64, 0);
    sort_case("sort in memory", 3000, 100, k64, 0);
    sort_case("sort every key the same", 3000, 0, k64, 0);
    /* two runs, the last of one */
    sort_case("sort a run of one", 4097, 1000, k64, 0);
    sort_case("sort two runs exactly", 8192, 1000, k64, 0);
    sort_case("sort many runs, one merge", 40000, 5000, k64, 0);
    sort_case("sort of a buffer not aligned", 40000, 5000, k64, 3);
    /* runs past what one merge takes: merged through a second file */
    sort_case("sort merged twice", 300000, 1u << 30,
              2 * XS_READ_MIN + XS_SORT_META, 0);
    sort_case("sort past XS_RUNS_MAX runs", 200000, 50,
              16 * 1024 + XS_SORT_META, 0);
    sort_case("sort of a buffer too small", 10, 50, XS_SORT_META, 0);

    /* a full disk: the spill fails, and says so */
    check_case = "full disk";
    {
        stubs.full_for = "tmp-";
        uint8_t buf[4096];
        static struct xs_sort s;
        xs_sort_open(&s, sizeof(struct rec), cmp_rec, buf, sizeof(buf));
        bool ok = true;
        for (uint32_t i = 0; i < 1000 && ok; i++)
        {
            struct rec r = { i, i, { 0 } };
            ok = xs_sort_put(&s, &r);
        }
        CHECK(!ok);
        CHECK(xs_failed());
        xs_sort_close(&s);
        stubs.full_for = NULL;
        xs_clean();
        CHECK(!xs_failed());
        CHECK_EQ(scratch_left(), 0);
    }
    /* a stop as records are put: asked every XS_STOP_EVERY, it fails the
       put it is asked at, and every call after */
    check_case = "stopped as records are put";
    {
        xs_begin(stop_after);
        stop_asks = 0;
        stop_at = 3;
        uint8_t buf[4096];
        struct xs_seq q;
        xs_seq_open(&q, sizeof(struct rec), buf, sizeof(buf));
        uint32_t i;
        for (i = 0; i < 100000; i++)
        {
            struct rec r = { i, i, { 0 } };
            if (!xs_seq_put(&q, &r))
                break;
        }
        CHECK_EQ(i, 3 * XS_STOP_EVERY - 1);
        CHECK_EQ(stop_asks, 3);
        CHECK(xs_stopped());
        CHECK(xs_failed());
        CHECK(!xs_seq_rewind(&q));
        CHECK(xs_seq_get(&q) == NULL);
        xs_seq_close(&q);
        xs_clean();
        CHECK(!xs_stopped());
        CHECK(!xs_failed());
        CHECK_EQ(scratch_left(), 0);
    }
    /* a stop in a merge of the runs, which the caller doesn't see record
       by record: asked there too, the sort ends short and says so */
    check_case = "stopped in a merge";
    {
        const uint32_t n = 300000;
        const size_t cap = 2 * XS_READ_MIN + XS_SORT_META;
        uint8_t *buf = malloc(cap);
        static struct xs_sort s;
        xs_begin(stop_after);
        stop_asks = 0;
        stop_at = UINT32_MAX;
        xs_sort_open(&s, sizeof(struct rec), cmp_rec, buf, cap);
        bool ok = true;
        for (uint32_t i = 0; i < n && ok; i++)
        {
            struct rec r = { next_rand(), i, { 0 } };
            ok = xs_sort_put(&s, &r);
        }
        CHECK(ok);
        /* the merges' asks: the next one says stop */
        stop_at = stop_asks + 1;
        const unsigned put_asks = stop_asks;
        ok = xs_sort_end(&s);
        uint32_t got = 0;
        while (ok && xs_sort_get(&s))
            got++;
        CHECK(stop_asks == put_asks + 1);
        CHECK(got < n);
        CHECK(xs_stopped());
        CHECK(xs_failed());
        xs_sort_close(&s);
        free(buf);
        xs_clean();
        CHECK(!xs_stopped());
        CHECK_EQ(scratch_left(), 0);
        /* and without the stop, the same sort asks as it merges */
        buf = malloc(cap);
        xs_begin(stop_after);
        stop_asks = 0;
        stop_at = UINT32_MAX;
        xs_sort_open(&s, sizeof(struct rec), cmp_rec, buf, cap);
        for (uint32_t i = 0; i < n; i++)
        {
            struct rec r = { next_rand(), i, { 0 } };
            xs_sort_put(&s, &r);
        }
        const unsigned before_end = stop_asks;
        CHECK(xs_sort_end(&s));
        CHECK(stop_asks > before_end);
        got = 0;
        while (xs_sort_get(&s))
            got++;
        CHECK_EQ(got, n);
        CHECK(!xs_failed());
        /* a record asked at least once in XS_STOP_EVERY */
        CHECK(stop_asks >= 2 * n / XS_STOP_EVERY);
        xs_sort_close(&s);
        free(buf);
        xs_clean();
        CHECK_EQ(scratch_left(), 0);
    }
    /* more streams than descriptors: each spilled, written and read in
       turns, through at most XS_FDS of them open at once */
    check_case = "more streams than descriptors";
    {
        enum { STREAMS = 3 * XS_FDS, EACH = 5000 };
        static struct xs_seq q[STREAMS];
        static uint8_t bufs[STREAMS][1024];
        xs_clean();
        const int base = fds_open();
        int most = 0;
        for (int k = 0; k < STREAMS; k++)
            xs_seq_open(&q[k], sizeof(struct rec), bufs[k], sizeof(bufs[k]));
        bool ok = true;
        for (uint32_t i = 0; i < EACH && ok; i++)
            for (int k = 0; k < STREAMS && ok; k++)
            {
                struct rec r = { (uint32_t)k, i, { 0 } };
                ok = xs_seq_put(&q[k], &r);
                if (fds_open() - base > most)
                    most = fds_open() - base;
            }
        CHECK(ok);
        for (int k = 0; k < STREAMS; k++)
            CHECK(xs_seq_rewind(&q[k]));
        uint32_t wrong = 0, got = 0;
        for (uint32_t i = 0; i < EACH; i++)
            for (int k = 0; k < STREAMS; k++)
            {
                const struct rec *r = xs_seq_get(&q[k]);
                got += r != NULL;
                wrong += !r || r->key != (uint32_t)k || r->seq != i;
                if (fds_open() - base > most)
                    most = fds_open() - base;
            }
        CHECK_EQ(got, STREAMS * EACH);
        CHECK_EQ(wrong, 0);
        CHECK(!xs_failed());
        CHECK(most <= XS_FDS);
        CHECK(most > 0);
        CHECK_EQ(scratch_left(), STREAMS);
        for (int k = 0; k < STREAMS; k++)
            xs_seq_close(&q[k]);
        CHECK_EQ(fds_open(), base);
        xs_clean();
        CHECK_EQ(scratch_left(), 0);
    }
    /* a cut: files left behind are removed by the next build's clean */
    check_case = "left by a cut";
    {
        uint8_t buf[4096];
        struct xs_seq q;
        xs_seq_open(&q, sizeof(struct rec), buf, sizeof(buf));
        for (uint32_t i = 0; i < 1000; i++)
        {
            struct rec r = { i, i, { 0 } };
            xs_seq_put(&q, &r);
        }
        CHECK(scratch_left() > 0);
        xs_clean();
        CHECK_EQ(scratch_left(), 0);
    }
    /* a cut before this boot: files no stream of it opened, the last
       number's too; another file of the folder kept */
    check_case = "left before the boot";
    {
        static const char *const names[] = { "tmp-00.dat", "tmp-07.dat",
                                              "TMP-63.DAT", "tmp-64.dat",
                                              "songs.dat" };
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        {
            snprintf(p, sizeof(p), "%s/.rockbox/history/%s", host_dir,
                     names[i]);
            FILE *f = fopen(p, "w");
            CHECK(f != NULL);
            if (f)
                fclose(f);
        }
        CHECK_EQ(scratch_left(), 3);
        xs_clean();
        /* tmp-64.dat isn't a scratch file's name */
        CHECK_EQ(scratch_left(), 1);
        snprintf(p, sizeof(p), "%s/.rockbox/history/TMP-63.DAT", host_dir);
        CHECK(access(p, F_OK) != 0);
        snprintf(p, sizeof(p), "%s/.rockbox/history/songs.dat", host_dir);
        CHECK(access(p, F_OK) == 0);
        remove(p);
        snprintf(p, sizeof(p), "%s/.rockbox/history/tmp-64.dat", host_dir);
        remove(p);
    }
    check_case = NULL;
    snprintf(p, sizeof(p), "rm -rf '%s'", host_dir);
    if (system(p))
        return 2;
    return check_done("history_sort");
}
