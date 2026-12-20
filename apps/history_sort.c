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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "file.h"
#include "dir.h"
#include "listening_history.h"
#include "history_sort.h"

#ifdef HAVE_LISTENING_HISTORY

static uint64_t files_used;
static bool failed, stopped;
static bool (*stop_fn)(void);
static uint32_t since_asked;
/* each file's descriptor + 1, 0 if closed: closed by xs_clean() whatever
   the stream left; streams name their file, never a descriptor, as one may
   be closed for another's (XS_FDS) */
static int file_fd[XS_FILES];
static uint32_t file_used_at[XS_FILES], use_clock;

static void file_path(char *path, size_t size, int i)
{
    snprintf(path, size, XS_DIR "/tmp-%02d.dat", i);
}

static void fd_close(int file)
{
    if (file >= 0 && file < XS_FILES && file_fd[file])
    {
        close(file_fd[file] - 1);
        file_fd[file] = 0;
    }
}

/* the least recently used closed if XS_FDS are open */
static void fd_room(void)
{
    int open_n = 0, lru = -1;
    for (int i = 0; i < XS_FILES; i++)
        if (file_fd[i])
        {
            open_n++;
            if (lru < 0 || file_used_at[i] < file_used_at[lru])
                lru = i;
        }
    if (open_n >= XS_FDS)
        fd_close(lru);
}

static int fd_opened(int file, int fd)
{
    file_fd[file] = fd + 1;
    file_used_at[file] = ++use_clock;
    return fd;
}

/* the file's descriptor, opened again if closed meanwhile; -1 if it can't
   be */
static int fd_of(int file)
{
    if (file < 0 || file >= XS_FILES || !(files_used & (1ull << file)))
        return -1;
    if (file_fd[file])
    {
        file_used_at[file] = ++use_clock;
        return file_fd[file] - 1;
    }
    fd_room();
    char path[MAX_PATH];
    file_path(path, sizeof(path), file);
    const int fd = open(path, O_RDWR);
    return fd < 0 ? -1 : fd_opened(file, fd);
}

static int file_new(void)
{
    for (int i = 0; i < XS_FILES; i++)
    {
        if (files_used & (1ull << i))
            continue;
        fd_room();
        char path[MAX_PATH];
        file_path(path, sizeof(path), i);
        const int f = open(path, O_RDWR | O_CREAT | O_TRUNC, 0666);
        if (f < 0)
            break;
        files_used |= 1ull << i;
        fd_opened(i, f);
        return i;
    }
    failed = true;
    return -1;
}

static void file_free(int *file)
{
    if (*file >= 0)
    {
        fd_close(*file);
        char path[MAX_PATH];
        file_path(path, sizeof(path), *file);
        remove(path);
        files_used &= ~(1ull << *file);
    }
    *file = -1;
}

void xs_clean(void)
{
    uint64_t left = files_used;
    for (int i = 0; i < XS_FILES; i++)
    {
        if (file_fd[i])
            close(file_fd[i] - 1);
        file_fd[i] = 0;
    }
    /* those the folder lists: every phase cleans, so a lookup of each
       name would cost every Updating Library */
    DIR *dir = opendir(XS_DIR);
    if (dir)
    {
        struct dirent *e;
        while ((e = readdir(dir)))
        {
            int i;
            char rest[8];
            if (!strncasecmp(e->d_name, "tmp-", 4)
                && sscanf(e->d_name + 4, "%2d%7s", &i, rest) == 2
                && !strcasecmp(rest, ".dat") && i >= 0 && i < XS_FILES)
                left |= 1ull << i;
        }
        closedir(dir);
    }
    else
        left = ~0ull;
    for (int i = 0; i < XS_FILES; i++)
    {
        if (!(left & (1ull << i)))
            continue;
        char path[MAX_PATH];
        file_path(path, sizeof(path), i);
        remove(path);
    }
    files_used = 0;
    failed = stopped = false;
    stop_fn = NULL;
    since_asked = 0;
}

void xs_begin(bool (*stop)(void))
{
    xs_clean();
    stop_fn = stop;
}

bool xs_failed(void)
{
    return failed;
}

bool xs_stopped(void)
{
    return stopped;
}

/* a record's step: false once failed, the stop asked every so many */
static bool go_on(void)
{
    if (++since_asked >= XS_STOP_EVERY)
    {
        since_asked = 0;
        if (stop_fn && !failed && stop_fn())
            failed = stopped = true;
    }
    return !failed;
}

static bool put_at(int file, uint64_t at, const void *p, size_t n)
{
    const int fd = failed ? -1 : fd_of(file);
    if (fd < 0 || lseek(fd, at, SEEK_SET) != (off_t)at
        || write(fd, p, n) != (ssize_t)n)
    {
        failed = true;
        return false;
    }
    return true;
}

static bool get_at(int file, uint64_t at, void *p, size_t n)
{
    const int fd = failed ? -1 : fd_of(file);
    if (fd < 0 || lseek(fd, at, SEEK_SET) != (off_t)at
        || read(fd, p, n) != (ssize_t)n)
    {
        failed = true;
        return false;
    }
    return true;
}

/** Records in order **/

void xs_seq_open(struct xs_seq *q, uint32_t rec, void *buf, size_t cap)
{
    memset(q, 0, sizeof(*q));
    q->rec = rec;
    q->buf = buf;
    q->cap = rec ? cap / rec * rec : 0;
    q->file = -1;
}

bool xs_seq_put(struct xs_seq *q, const void *r)
{
    if (q->reading || !q->cap)
    {
        failed = true;
        return false;
    }
    if (!go_on())
        return false;
    if (q->len + q->rec > q->cap)
    {
        if (q->file < 0 && (q->file = file_new()) < 0)
            return false;
        if (!put_at(q->file, (q->count - q->len / q->rec) * q->rec, q->buf,
                    q->len))
            return false;
        q->len = 0;
    }
    memcpy(q->buf + q->len, r, q->rec);
    q->len += q->rec;
    q->count++;
    return true;
}

bool xs_seq_rewind(struct xs_seq *q)
{
    if (!q->reading)
    {
        q->reading = true;
        if (q->file >= 0 && q->len)
        {
            if (!put_at(q->file, (q->count - q->len / q->rec) * q->rec, q->buf,
                        q->len))
                return false;
            q->len = 0;
        }
    }
    else if (q->file >= 0)
        q->len = 0;
    q->at = 0;
    q->done = 0;
    return !failed;
}

const void *xs_seq_get(struct xs_seq *q)
{
    if (!q->reading || q->done >= q->count || !go_on())
        return NULL;
    if (q->at + q->rec > q->len)
    {
        if (q->file < 0)
            return NULL;
        const uint64_t left = (q->count - q->done) * q->rec;
        const size_t n = left < q->cap ? (size_t)left : q->cap;
        if (!get_at(q->file, q->done * q->rec, q->buf, n))
            return NULL;
        q->len = n;
        q->at = 0;
    }
    const uint8_t *p = q->buf + q->at;
    q->at += q->rec;
    q->done++;
    return p;
}

void xs_seq_close(struct xs_seq *q)
{
    file_free(&q->file);
    q->count = q->len = 0;
}

bool xs_seq_park(struct xs_seq *q)
{
    if (q->file < 0 && (q->file = file_new()) < 0)
        return false;
    if (!q->reading && q->len
        && !put_at(q->file, (q->count - q->len / q->rec) * q->rec, q->buf,
                   q->len))
        return false;
    q->reading = true;
    q->buf = NULL;
    q->cap = q->len = q->at = 0;
    q->done = 0;
    /* parked, its file stays without a descriptor: few may be open */
    fd_close(q->file);
    return !failed;
}

bool xs_seq_unpark(struct xs_seq *q, void *buf, size_t cap)
{
    q->buf = buf;
    q->cap = cap / q->rec * q->rec;
    q->len = q->at = 0;
    q->done = 0;
    q->reading = true;
    if (!q->cap)
        failed = true;
    return !failed;
}

/** Bytes **/

void xs_blob_open(struct xs_blob *b, void *buf, size_t cap)
{
    memset(b, 0, sizeof(*b));
    b->buf = buf;
    b->cap = cap;
    b->file = -1;
}

static bool blob_flush(struct xs_blob *b)
{
    if (!b->len)
        return true;
    if (b->file < 0 && (b->file = file_new()) < 0)
        return false;
    if (!put_at(b->file, b->size - b->len, b->buf, b->len))
        return false;
    b->len = 0;
    return true;
}

int64_t xs_blob_put(struct xs_blob *b, const void *p, size_t n)
{
    const int64_t at = b->size;
    if (!go_on() || n > b->cap)
    {
        failed = true;
        return -1;
    }
    if (b->len + n > b->cap && !blob_flush(b))
        return -1;
    memcpy(b->buf + b->len, p, n);
    b->len += n;
    b->size += n;
    return at;
}

bool xs_blob_get(struct xs_blob *b, uint64_t at, void *p, size_t n)
{
    if (!go_on())
        return false;
    if (at + n > b->size)
    {
        failed = true;
        return false;
    }
    /* what is still in the buffer, else the file's */
    const uint64_t in_buf = b->size - b->len;
    if (at >= in_buf)
    {
        memcpy(p, b->buf + (at - in_buf), n);
        return true;
    }
    if (at + n > in_buf && !blob_flush(b))
        return false;
    if (n > b->rcap)
        return get_at(b->file, at, p, n);
    if (at < b->rat || at + n > b->rat + b->rlen)
    {
        const uint64_t left = b->size - b->len - at;
        b->rat = at;
        b->rlen = left < b->rcap ? (size_t)left : b->rcap;
        if (!get_at(b->file, at, b->rbuf, b->rlen))
        {
            b->rlen = 0;
            return false;
        }
    }
    memcpy(p, b->rbuf + (at - b->rat), n);
    return true;
}

void xs_blob_reader(struct xs_blob *b, void *rbuf, size_t rcap)
{
    b->rbuf = rbuf;
    b->rcap = rbuf ? rcap : 0;
    b->rlen = 0;
    b->rat = 0;
}

void xs_blob_close(struct xs_blob *b)
{
    file_free(&b->file);
    b->len = 0;
    b->size = 0;
}

/** Sorted: runs of the buffer, merged **/

static void run_out(struct xs_sort *s, uint64_t *file_end)
{
    qsort(s->buf, s->len / s->rec, s->rec, s->cmp);
    if (s->file < 0 && (s->file = file_new()) < 0)
        return;
    struct xs_run *r = &s->runs[s->n_runs++];
    r->at = *file_end;
    r->end = *file_end + s->len;
    if (put_at(s->file, r->at, s->buf, s->len))
        *file_end = r->end;
    s->len = 0;
}

/* run i's next bytes into its buffer, false at its end */
static bool run_fill(struct xs_sort *s, int file, struct xs_run *r,
                     size_t room)
{
    (void)s;
    if (r->at >= r->end)
        return false;
    const uint64_t left = r->end - r->at;
    const size_t n = left < room ? (size_t)left : room;
    if (!get_at(file, r->at, r->buf, n))
        return false;
    r->at += n;
    r->len = n;
    r->pos = 0;
    return true;
}

static bool heap_less(struct xs_sort *s, int a, int b)
{
    const struct xs_run *x = &s->runs[a], *y = &s->runs[b];
    return s->cmp(x->buf + x->pos, y->buf + y->pos) < 0;
}

static void heap_down(struct xs_sort *s, int i)
{
    for (;;)
    {
        const int l = 2 * i + 1, r = l + 1;
        int m = i;
        if (l < s->n_heap && heap_less(s, s->heap[l], s->heap[m]))
            m = l;
        if (r < s->n_heap && heap_less(s, s->heap[r], s->heap[m]))
            m = r;
        if (m == i)
            return;
        const uint8_t t = s->heap[i];
        s->heap[i] = s->heap[m];
        s->heap[m] = t;
        i = m;
    }
}

/* runs [first, first + k) ready to merge, each a share of room */
static bool merge_begin(struct xs_sort *s, int file, int first, int k,
                        uint8_t *room, size_t share)
{
    s->n_heap = 0;
    for (int i = 0; i < k; i++)
    {
        struct xs_run *r = &s->runs[first + i];
        r->buf = room + (size_t)i * share;
        if (run_fill(s, file, r, share))
            s->heap[s->n_heap++] = first + i;
        else if (failed)
            return false;
    }
    for (int i = s->n_heap / 2; i-- > 0;)
        heap_down(s, i);
    return true;
}

/* the least record of the merge, into out; false at its end */
static bool merge_next(struct xs_sort *s, int file, size_t share, void *out)
{
    if (!s->n_heap || !go_on())
        return false;
    struct xs_run *r = &s->runs[s->heap[0]];
    memcpy(out, r->buf + r->pos, s->rec);
    r->pos += s->rec;
    if (r->pos >= r->len && !run_fill(s, file, r, share))
        s->heap[0] = s->heap[--s->n_heap];
    if (s->n_heap)
        heap_down(s, 0);
    return true;
}

/* how many runs one merge takes, each with XS_READ_MIN at least */
static int sort_ways(const struct xs_sort *s, bool writing)
{
    const size_t parts = s->cap / XS_READ_MIN;
    int ways = (int)(parts > (size_t)XS_RUNS_MAX ? XS_RUNS_MAX : parts)
               - (writing ? 1 : 0);
    return ways < 2 ? 2 : ways;
}

/* The runs merged into fewer, through a second file, until one merge
   takes them all */
static bool runs_reduce(struct xs_sort *s, int ways)
{
    while (s->n_runs > ways && !failed)
    {
        const int nfile = file_new();
        if (nfile < 0)
            return false;
        const size_t share = s->cap / (ways + 1) / s->rec * s->rec;
        uint8_t *wbuf = s->buf + (size_t)ways * share;
        int n_out = 0;
        uint64_t end = 0;
        /* merged run n_out is written in runs[n_out] once its runs, from
           n_out * ways on, are read */
        for (int first = 0; first < s->n_runs && !failed; first += ways)
        {
            const int k = s->n_runs - first < ways ? s->n_runs - first : ways;
            if (!merge_begin(s, s->file, first, k, s->buf, share))
                break;
            const uint64_t start = end;
            size_t w = 0;
            while (merge_next(s, s->file, share, wbuf + w))
            {
                w += s->rec;
                if (w + s->rec > share)
                {
                    if (!put_at(nfile, end, wbuf, w))
                        break;
                    end += w;
                    w = 0;
                }
            }
            if (w && put_at(nfile, end, wbuf, w))
                end += w;
            s->runs[n_out].at = start;
            s->runs[n_out++].end = end;
        }
        file_free(&s->file);
        s->file = nfile;
        s->n_runs = n_out;
    }
    return !failed;
}

void xs_sort_open(struct xs_sort *s, uint32_t rec, xs_cmp cmp, void *buf,
                  size_t cap)
{
    memset(s, 0, sizeof(*s));
    s->rec = rec;
    s->cmp = cmp;
    s->file = -1;
    /* the runs' 64-bit offsets aligned, then the out record, the heap */
    uint8_t *p = buf;
    const size_t skip = (8 - ((uintptr_t)p & 7)) & 7;
    const size_t meta = skip + XS_RUNS_MAX * sizeof(struct xs_run)
                        + XS_REC_MAX + XS_RUNS_MAX;
    if (!p || cap < meta + XS_REC_MAX)
        return;
    s->runs = (struct xs_run *)(p + skip);
    s->out = (uint64_t *)(s->runs + XS_RUNS_MAX);
    s->heap = (uint8_t *)s->out + XS_REC_MAX;
    s->buf = s->heap + XS_RUNS_MAX;
    cap -= meta;
    s->cap = rec && rec <= XS_REC_MAX ? cap / rec * rec : 0;
}

static uint64_t sort_file_end(const struct xs_sort *s)
{
    return s->n_runs ? s->runs[s->n_runs - 1].end : 0;
}

bool xs_sort_put(struct xs_sort *s, const void *r)
{
    if (s->ended || !s->cap || !go_on())
    {
        failed = true;
        return false;
    }
    if (s->len + s->rec > s->cap)
    {
        uint64_t end = sort_file_end(s);
        run_out(s, &end);
        if (s->n_runs == XS_RUNS_MAX && !runs_reduce(s, sort_ways(s, true)))
            return false;
        if (failed)
            return false;
    }
    memcpy(s->buf + s->len, r, s->rec);
    s->len += s->rec;
    s->count++;
    return true;
}

bool xs_sort_end(struct xs_sort *s)
{
    s->ended = true;
    s->pos = 0;
    if (failed)
        return false;
    if (!s->n_runs)
    {
        qsort(s->buf, s->len / s->rec, s->rec, s->cmp);
        return true;
    }
    if (s->len)
    {
        uint64_t end = sort_file_end(s);
        run_out(s, &end);
    }
    if (!runs_reduce(s, sort_ways(s, true)) || failed)
        return false;
    s->merging = true;
    const size_t share = s->cap / s->n_runs / s->rec * s->rec;
    return merge_begin(s, s->file, 0, s->n_runs, s->buf, share);
}

const void *xs_sort_get(struct xs_sort *s)
{
    if (!s->ended)
        return NULL;
    if (!s->merging)
    {
        if (s->pos + s->rec > s->len || !go_on())
            return NULL;
        const uint8_t *p = s->buf + s->pos;
        s->pos += s->rec;
        return p;
    }
    const size_t share = s->cap / s->n_runs / s->rec * s->rec;
    return merge_next(s, s->file, share, s->out) ? s->out : NULL;
}

void xs_sort_close(struct xs_sort *s)
{
    file_free(&s->file);
    s->len = 0;
    s->n_runs = s->n_heap = 0;
}

#endif /* HAVE_LISTENING_HISTORY */
