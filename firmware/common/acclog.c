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

#include "config.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "rbpaths.h"
#include "timefuncs.h"
#include "version.h"
#include "acclog.h"

#define ACCLOG_FILE     ROCKBOX_DIR "/accessory.log"
#define ACCLOG_OLD_FILE ROCKBOX_DIR "/accessory.old.log"
#define ACCLOG_FILE_MAX (64 * 1024) /* set aside as the old one from this size */

/* The records since the last flush: the first ones in the head, which keeps
   how an accessory identified itself, then the latest in the tail, a ring
   whose oldest are overwritten */
#define LOG_SIZE  8192
#define LOG_HEAD  2048
#define LOG_TAIL  (LOG_SIZE - LOG_HEAD)
#define DATA_MAX  48  /* a packet's bytes kept */
#define NOTE_MAX  96  /* a note's characters kept */
#define HASH_MAX  512 /* a packet's bytes compared for a repeat */

#define KIND_NOTE 0x80 /* else a packet: direction | source << 1 */

struct rec
{
    uint32_t tick;    /* current_tick as it came */
    uint16_t until;   /* ticks from it to its last repeat, saturating */
    uint16_t repeats; /* the same packet again right after it, saturating */
    uint16_t len;     /* the packet's length, saturating; a note's */
    uint8_t kind;
    uint8_t kept;     /* the bytes that follow */
};

#define REC_SIZE(kept) ALIGN_UP(sizeof(struct rec) + (kept), 4)

static unsigned char log_buf[LOG_SIZE];
static unsigned char *const tail = log_buf + LOG_HEAD;
static size_t head_used;
static bool head_full;      /* one found no room: the rest go to the tail */
static size_t tail_first;   /* the oldest record's offset in the tail */
static size_t tail_used;
static unsigned int dropped;      /* records overwritten since the flush */
static uint32_t dropped_from, dropped_to;
static unsigned int lost;   /* records that came while a flush wrote */
static bool flushing;
/* An accessory sent a packet since the last flush, or was heard
   (acclog_mark()): without one, the notes and the iPod's own packets, as a
   probe of a dock that turned out empty, are dropped at the flush rather
   than written */
static volatile bool spoke;

void acclog_mark(void)
{
    spoke = true;
}

/* The last record, whose repeats are counted on it: at pos, in the head
   below LOG_HEAD, else in the tail at pos - LOG_HEAD */
static struct
{
    bool valid;
    uint8_t kind;
    size_t len;
    uint32_t hash;
    size_t pos;
} last;

static void ring_put(size_t off, const void *src, size_t n)
{
    const size_t first = MIN(n, LOG_TAIL - off);
    memcpy(tail + off, src, first);
    memcpy(tail, (const unsigned char *)src + first, n - first);
}

static void ring_get(size_t off, void *dst, size_t n)
{
    const size_t first = MIN(n, LOG_TAIL - off);
    memcpy(dst, tail + off, first);
    memcpy((unsigned char *)dst + first, tail, n - first);
}

static void rec_get(size_t pos, struct rec *h)
{
    if (pos < LOG_HEAD)
        memcpy(h, log_buf + pos, sizeof(*h));
    else
        ring_get(pos - LOG_HEAD, h, sizeof(*h));
}

static void rec_set(size_t pos, const struct rec *h)
{
    if (pos < LOG_HEAD)
        memcpy(log_buf + pos, h, sizeof(*h));
    else
        ring_put(pos - LOG_HEAD, h, sizeof(*h));
}

/* With interrupts off */
static void put_record(const struct rec *h, const void *data)
{
    const size_t size = REC_SIZE(h->kept);
    if (!head_full)
    {
        if (head_used + size <= LOG_HEAD)
        {
            memcpy(log_buf + head_used, h, sizeof(*h));
            memcpy(log_buf + head_used + sizeof(*h), data, h->kept);
            last.pos = head_used;
            head_used += size;
            return;
        }
        head_full = true; /* the time order kept: no later one goes there */
    }
    while (LOG_TAIL - tail_used < size)
    {
        struct rec old;
        ring_get(tail_first, &old, sizeof(old));
        if (!dropped++)
            dropped_from = old.tick;
        dropped_to = old.tick + old.until;
        const size_t old_size = REC_SIZE(old.kept);
        tail_first = (tail_first + old_size) % LOG_TAIL;
        tail_used -= old_size;
    }
    const size_t off = (tail_first + tail_used) % LOG_TAIL;
    ring_put(off, h, sizeof(*h));
    ring_put((off + sizeof(*h)) % LOG_TAIL, data, h->kept);
    last.pos = LOG_HEAD + off;
    tail_used += size;
}

static uint32_t hash_of(const unsigned char *p, size_t n)
{
    uint32_t h = 2166136261u; /* FNV-1a */
    while (n--)
    {
        h ^= *p++;
        h *= 16777619u;
    }
    return h;
}

void acclog_packet(int direction, int source, const void *data, size_t len)
{
    if (!data)
        len = 0;
    const uint8_t kind = (direction & 1) | (source & 1) << 1;
    const uint32_t hash = hash_of(data, MIN(len, HASH_MAX));
    const struct rec h =
    {
        .tick = current_tick,
        .len = MIN(len, 0xffff),
        .kind = kind,
        .kept = MIN(len, DATA_MAX),
    };

    const int oldlevel = disable_irq_save();
    if (direction == ACCLOG_IN)
        spoke = true;
    if (flushing)
        lost++;
    else if (last.valid && last.kind == kind && last.len == len
             && last.hash == hash)
    {
        struct rec prev;
        rec_get(last.pos, &prev);
        if (prev.repeats < 0xffff)
            prev.repeats++;
        prev.until = MIN(h.tick - prev.tick, 0xffff);
        rec_set(last.pos, &prev);
    }
    else
    {
        put_record(&h, data);
        last.valid = true;
        last.kind = kind;
        last.len = len;
        last.hash = hash;
    }
    restore_irq(oldlevel);
}

void acclog_note(const char *fmt, ...)
{
    char text[NOTE_MAX];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    n = MIN(n, (int)sizeof(text) - 1);
    const struct rec h =
    {
        .tick = current_tick,
        .len = n,
        .kind = KIND_NOTE,
        .kept = n,
    };

    const int oldlevel = disable_irq_save();
    if (flushing)
        lost++;
    else
    {
        put_record(&h, text);
        last.valid = false; /* a packet after it is a line of its own */
    }
    restore_irq(oldlevel);
}

/* "12.34" for a tick */
static int time_text(char *buf, size_t size, uint32_t tick)
{
    return snprintf(buf, size, "%lu.%02lu", (unsigned long)(tick / HZ),
                    (unsigned long)(tick % HZ * 100 / HZ));
}

static bool write_line(int fd, const char *line, int len)
{
    return write(fd, line, len) == len;
}

/* A record's line; false if it couldn't be written */
static bool write_record(int fd, const struct rec *h,
                         const unsigned char *data)
{
    char line[256];
    const int size = sizeof(line) - 1; /* the newline's room */
    int n = time_text(line, size, h->tick);
    if (h->kind & KIND_NOTE)
        n += snprintf(line + n, size - n, " %.*s", (int)h->kept,
                      (const char *)data);
    else
    {
        n += snprintf(line + n, size - n, " %s %s",
                      (h->kind >> 1 & 1) == ACCLOG_USB ? "usb" : "serial",
                      (h->kind & 1) == ACCLOG_OUT ? "out" : "in ");
        for (int i = 0; i < h->kept && n < size; i++)
            n += snprintf(line + n, size - n, " %02x", data[i]);
        if (h->len > h->kept && n < size)
            n += snprintf(line + n, size - n, " ... (%u bytes)",
                          (unsigned int)h->len);
        if (h->repeats && n < size)
        {
            char until[16];
            time_text(until, sizeof(until), h->tick + h->until);
            n += snprintf(line + n, size - n, ", %u more times until %s",
                          (unsigned int)h->repeats, until);
        }
    }
    n = MIN(n, size); /* cut: it still ends its line */
    line[n++] = '\n';
    return write_line(fd, line, n);
}

/* With interrupts off */
static void forget_records(void)
{
    head_used = 0;
    head_full = false;
    tail_first = 0;
    tail_used = 0;
    dropped = 0;
    last.valid = false;
}

void acclog_flush(void)
{
    int oldlevel = disable_irq_save();
    if (!spoke)
    {
        /* nothing from an accessory: nothing written, and what the iPod
           noted or sent meanwhile goes */
        forget_records();
        lost = 0;
        restore_irq(oldlevel);
        return;
    }
    /* one that speaks while this writes marks the next flush */
    spoke = false;
    flushing = true; /* records that come now are counted, not kept */
    const unsigned int lost_before = lost;
    restore_irq(oldlevel);

    int fd = open(ACCLOG_FILE, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0 && ffilesize(fd) >= ACCLOG_FILE_MAX)
    {
        close(fd);
        /* begun again all the same if it can't be set aside */
        remove(ACCLOG_OLD_FILE);
        rename(ACCLOG_FILE, ACCLOG_OLD_FILE);
        fd = open(ACCLOG_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    }
    bool ok = fd >= 0;
    const off_t size = ok ? ffilesize(fd) : 0;

    char text[128];
    int n;
    if (ok)
    {
        const struct tm *tm = get_time();
        if (valid_time(tm))
            n = snprintf(text, sizeof(text),
                         "--- %04d-%02d-%02d %02d:%02d:%02d, %ld s after"
                         " start, %s\n", tm->tm_year + 1900, tm->tm_mon + 1,
                         tm->tm_mday, tm->tm_hour, tm->tm_min, tm->tm_sec,
                         current_tick / HZ, rbversion);
        else
            n = snprintf(text, sizeof(text), "--- %ld s after start, %s\n",
                         current_tick / HZ, rbversion);
        ok = write_line(fd, text, MIN(n, (int)sizeof(text) - 1));
    }
    if (ok && lost_before)
    {
        n = snprintf(text, sizeof(text), "%u more came while the log was"
                     " written last time\n", lost_before);
        ok = write_line(fd, text, n);
    }

    /* no record is added while flushing is set: the buffer holds still */
    struct rec h;
    for (size_t pos = 0; ok && pos < head_used; pos += REC_SIZE(h.kept))
    {
        memcpy(&h, log_buf + pos, sizeof(h));
        ok = write_record(fd, &h, log_buf + pos + sizeof(h));
    }
    if (ok && dropped)
    {
        char from[16], to[16];
        time_text(from, sizeof(from), dropped_from);
        time_text(to, sizeof(to), dropped_to);
        n = snprintf(text, sizeof(text), "--- %u more from %s to %s, not"
                     " kept\n", dropped, from, to);
        ok = write_line(fd, text, n);
    }
    for (size_t done = 0, off = tail_first; ok && done < tail_used; )
    {
        unsigned char data[MAX(DATA_MAX, NOTE_MAX)];
        ring_get(off, &h, sizeof(h));
        ring_get((off + sizeof(h)) % LOG_TAIL, data, h.kept);
        ok = write_record(fd, &h, data);
        done += REC_SIZE(h.kept);
        off = (off + REC_SIZE(h.kept)) % LOG_TAIL;
    }

    if (fd >= 0)
    {
        /* none of it rather than a part: it is all written again next time */
        if (!ok)
            ftruncate(fd, size);
        if (close(fd) < 0)
            ok = false;
    }

    oldlevel = disable_irq_save();
    if (ok)
    {
        forget_records();
        lost -= lost_before;
    }
    else
        spoke = true; /* all of it written again next time */
    flushing = false;
    restore_irq(oldlevel);
}
