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

/* The songs' copyrights (album_copyright.h). Each file is a header, the
 * texts, each ended by a zero, then the entries sorted by hash, each with
 * the place of its text. In Finder's, an album's songs, read one after
 * another, share their text's place; the scan's merge, which goes by hash,
 * shares a place only between neighbours, so others' texts repeat. Written
 * to "<file>.tmp" and put in place whole (file_write.h). */

#include "config.h"
#include <string.h>
#include <stdlib.h>
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "core_alloc.h"
#include "audio.h"
#include "rbpaths.h"
#include "misc.h"
#include "file_write.h"
#include "itunesdb.h"
#include "album_copyright.h"

#define FINDER_FILE  ROCKBOX_DIR "/itunesdb_copyright.dat"
#define FILES_FILE   ROCKBOX_DIR "/copyright_files.dat"
/* the scan's notes of the songs whose tags it read, until merged */
#define SCAN_FILE    ROCKBOX_DIR "/copyright_scan.dat"
/* the notes kept from scans before at most, their merges put off again and
   again, as with the disk full: past it they're dropped, as notes lost */
#define SCAN_KEEP_MAX (4L * 1024 * 1024)
#define COPYRIGHT_MAGIC   0x52434252 /* "RBCR" */
#define COPYRIGHT_VERSION 1

struct copyright_header {
    uint32_t magic;
    uint32_t version;
    uint32_t db_size;   /* Finder's: of the iTunesDB they are from; 0 */
    uint32_t db_mtime;
    uint32_t count;     /* of entries */
    uint32_t entries;   /* where they start, after the texts */
};

struct copyright_entry {
    uint64_t hash;      /* itunesdb_path_hash() of the song's path */
    uint32_t mtime;     /* of its file, as the scan read it; 0 for Finder's */
    uint32_t text;      /* the place of its text in the file */
};

/* a song the scan read, in its notes: then len bytes of text, no end */
struct scan_note {
    uint64_t hash;
    uint32_t mtime;
    uint16_t len;       /* 0: none now */
    uint16_t unused;
};

static uint64_t text_hash(const char *text)
{
    uint64_t h = 0xcbf29ce484222325ull;
    while (*text)
        h = (h ^ (unsigned char)*text++) * 0x100000001b3ull;
    return h;
}

/** Finder's, written by an import **/

#define RECENT 8
static struct {
    struct fw w;
    bool on;
    uint32_t at;        /* where the next text goes */
    uint32_t count;
    struct copyright_header hdr;
    /* the last few texts, which an album's songs repeat */
    uint64_t recent_hash[RECENT];
    uint32_t recent_at[RECENT];
    int next;
} fin;
static char fin_buf[2048];

void album_copyright_finder_begin(uint32_t db_size, uint32_t db_mtime)
{
    memset(&fin, 0, sizeof(fin));
    fin.hdr.magic = COPYRIGHT_MAGIC;
    fin.hdr.version = COPYRIGHT_VERSION;
    fin.hdr.db_size = db_size;
    fin.hdr.db_mtime = db_mtime;
    fin.on = fw_open(&fin.w, FINDER_FILE, FW_CACHE, fin_buf, sizeof(fin_buf))
             && fw_put(&fin.w, &fin.hdr, sizeof(fin.hdr));
    fin.at = sizeof(fin.hdr);
}

uint32_t album_copyright_finder_text(const char *text)
{
    if (!fin.on || !text || !*text || fin.hdr.entries)
        return 0;
    const uint64_t h = text_hash(text);
    for (int i = 0; i < RECENT; i++)
    {
        if (fin.recent_at[i] && fin.recent_hash[i] == h)
            return fin.recent_at[i];
    }
    const size_t len = strlen(text) + 1;
    if (!fw_put(&fin.w, text, len))
    {
        fin.on = false;
        return 0;
    }
    const uint32_t at = fin.at;
    fin.at += len;
    fin.recent_hash[fin.next] = h;
    fin.recent_at[fin.next] = at;
    fin.next = (fin.next + 1) % RECENT;
    return at;
}

void album_copyright_finder_song(uint64_t hash, uint32_t text)
{
    if (!fin.on || !text)
        return;
    if (!fin.hdr.entries)
    {
        /* the entries aligned for their hashes, after the texts */
        static const char pad[8];
        const uint32_t room = ALIGN_UP(fin.at, 8) - fin.at;
        if (room && !fw_put(&fin.w, pad, room))
        {
            fin.on = false;
            return;
        }
        fin.at += room;
        fin.hdr.entries = fin.at;
    }
    const struct copyright_entry e = { hash, 0, text };
    if (!fw_put(&fin.w, &e, sizeof(e)))
    {
        fin.on = false;
        return;
    }
    fin.count++;
}

void album_copyright_finder_end(bool ok)
{
    if (!fin.w.path)
        return;
    if (!fin.hdr.entries)
        fin.hdr.entries = fin.at; /* none */
    fin.hdr.count = fin.count;
    ok = ok && fin.on && fw_seek(&fin.w, 0)
         && fw_put(&fin.w, &fin.hdr, sizeof(fin.hdr));
    fw_close(&fin.w, ok);
    memset(&fin, 0, sizeof(fin));
}

/** The others', noted by the scan and merged at its end **/

static int scan_fd = -1;
static char scan_buf[1024];
static size_t scan_used;
static bool scan_failed;

static void scan_flush(void)
{
    if (scan_fd >= 0 && scan_used
        && write(scan_fd, scan_buf, scan_used) != (ssize_t)scan_used)
        scan_failed = true;
    scan_used = 0;
}

static void scan_put(const void *data, size_t len)
{
    if (scan_used + len > sizeof(scan_buf))
        scan_flush();
    memcpy(scan_buf + scan_used, data, len);
    scan_used += len;
}

void album_copyright_scan_song(uint64_t hash, uint32_t mtime, const char *text)
{
    /* one lost, all are: the merge takes none of them */
    if (scan_failed)
        return;
    if (scan_fd < 0)
    {
        scan_fd = open(SCAN_FILE, O_WRONLY | O_CREAT | O_APPEND, 0666);
        if (scan_fd >= 0 && ffilesize(scan_fd) > SCAN_KEEP_MAX)
        {
            close(scan_fd);
            scan_fd = -1;
        }
        if (scan_fd < 0)
        {
            scan_failed = true;
            return;
        }
    }
    const size_t len = text ? MIN(strlen(text), ALBUM_COPYRIGHT_MAX - 1) : 0;
    const struct scan_note n = { hash, mtime, len, 0 };
    scan_put(&n, sizeof(n));
    if (len)
        scan_put(text, len);
}

void album_copyright_scan_close(void)
{
    scan_flush();
    if (scan_fd >= 0)
        close(scan_fd);
    scan_fd = -1;
}

/* a note's place in the scan's file, by its hash and its order there */
struct scan_ref {
    uint64_t hash;
    uint32_t pos;       /* of its note */
    uint32_t seq;
};

static int cmp_scan_ref(const void *a, const void *b)
{
    const struct scan_ref *x = a, *y = b;
    if (x->hash != y->hash)
        return x->hash < y->hash ? -1 : 1;
    return (x->seq > y->seq) - (x->seq < y->seq);
}

/* n bytes of a file at pos, a text that ends there or at its zero, into buf */
static bool read_text(int fd, uint32_t pos, size_t n, char *buf, size_t size)
{
    n = MIN(n, size - 1);
    if (lseek(fd, pos, SEEK_SET) != (off_t)pos)
        return false;
    const ssize_t got = read(fd, buf, n);
    if (got < 0)
        return false;
    buf[got] = '\0';
    return true;
}

static bool read_header(int fd, struct copyright_header *hdr)
{
    const off_t size = ffilesize(fd);
    return read(fd, hdr, sizeof(*hdr)) == sizeof(*hdr)
           && hdr->magic == COPYRIGHT_MAGIC
           && hdr->version == COPYRIGHT_VERSION
           && hdr->entries >= sizeof(*hdr)
           && hdr->count <= (1u << 20)
           && (off_t)hdr->entries + (off_t)hdr->count
              * (off_t)sizeof(struct copyright_entry) <= size;
}

/* the merge's state, the UI let run between its reads */
static struct {
    struct fw w;
    uint32_t at;
    struct copyright_entry *out;
    uint32_t outs;
} mg;
static char mg_buf[2048];
static char mg_text[ALBUM_COPYRIGHT_MAX];

/* a text to the new file, the same as the last one at its place */
static uint32_t merge_text(const char *text)
{
    static uint64_t last_hash;
    static uint32_t last_at;
    const uint64_t h = text_hash(text);
    if (mg.outs && last_at && h == last_hash)
        return last_at;
    const size_t len = strlen(text) + 1;
    if (!fw_put(&mg.w, text, len))
        return 0;
    last_hash = h;
    last_at = mg.at;
    mg.at += len;
    return last_at;
}

int album_copyright_scan_merge(void)
{
    album_copyright_scan_close();
    if (scan_failed)
    {
        /* a note lost, whose song no scan reads again until it changes */
        remove(SCAN_FILE);
        scan_failed = false;
        return -1;
    }
    const int sfd = open(SCAN_FILE, O_RDONLY);
    if (sfd < 0)
        return 1;
    /* nothing taken while music plays: the next scan's end merges them */
    if (audio_status() & AUDIO_STATUS_PLAY)
    {
        close(sfd);
        return 0;
    }
    const off_t ssize = ffilesize(sfd);
    /* the notes counted, then their places */
    uint32_t notes = 0;
    off_t pos = 0;
    struct scan_note n;
    while (pos + (off_t)sizeof(n) <= ssize)
    {
        if (lseek(sfd, pos, SEEK_SET) != pos || read(sfd, &n, sizeof(n)) != sizeof(n))
            break;
        pos += sizeof(n) + n.len;
        notes++;
    }
    const int ofd = open(FILES_FILE, O_RDONLY);
    struct copyright_header old;
    const bool has_old = ofd >= 0 && read_header(ofd, &old);
    const uint32_t olds = has_old ? old.count : 0;
    if (notes == 0)
    {
        if (ofd >= 0)
            close(ofd);
        close(sfd);
        remove(SCAN_FILE);
        return 1;
    }
    const size_t bytes = notes * sizeof(struct scan_ref)
                         + (notes + olds) * sizeof(struct copyright_entry);
    /* and music begun as they were counted: no yield from here to the
       allocation */
    if (audio_status() & AUDIO_STATUS_PLAY)
    {
        if (ofd >= 0)
            close(ofd);
        close(sfd);
        return 0;
    }
    const int handle = core_alloc(bytes);
    bool ok = handle > 0;
    struct scan_ref *refs = NULL;
    if (ok)
    {
        core_pin(handle);
        refs = core_get_data(handle);
        mg.out = (struct copyright_entry *)(refs + notes);
        pos = 0;
        for (uint32_t i = 0; i < notes; i++)
        {
            if (lseek(sfd, pos, SEEK_SET) != pos
                || read(sfd, &n, sizeof(n)) != sizeof(n))
            {
                ok = false;
                break;
            }
            refs[i].hash = n.hash;
            refs[i].pos = pos;
            refs[i].seq = i;
            pos += sizeof(n) + n.len;
        }
    }
    if (ok)
        qsort_yielding(refs, notes, sizeof(*refs), cmp_scan_ref);

    /* the songs of both in the order of their hashes, each its last note's
       if the scan read it, else the old file's entry */
    struct copyright_header hdr = { COPYRIGHT_MAGIC, COPYRIGHT_VERSION, 0, 0,
                                    0, 0 };
    mg.outs = 0;
    mg.at = sizeof(hdr);
    ok = ok && fw_open(&mg.w, FILES_FILE, FW_CACHE, mg_buf, sizeof(mg_buf))
         && fw_put(&mg.w, &hdr, sizeof(hdr));
    uint32_t i = 0, k = 0;
    struct copyright_entry e = { 0, 0, 0 };
    bool e_read = false;
    while (ok && (i < notes || k < olds))
    {
        if (k < olds && !e_read)
        {
            const off_t at = old.entries + (off_t)k * sizeof(e);
            ok = lseek(ofd, at, SEEK_SET) == at
                 && read(ofd, &e, sizeof(e)) == sizeof(e);
            e_read = true;
            if (!ok)
                break;
        }
        const bool take_note = i < notes && (k >= olds || refs[i].hash <= e.hash);
        if (take_note)
        {
            /* the last of this song's notes */
            while (i + 1 < notes && refs[i + 1].hash == refs[i].hash)
                i++;
            if (k < olds && e.hash == refs[i].hash)
            {
                k++;
                e_read = false;
            }
            ok = lseek(sfd, refs[i].pos, SEEK_SET) == (off_t)refs[i].pos
                 && read(sfd, &n, sizeof(n)) == sizeof(n)
                 && read_text(sfd, refs[i].pos + sizeof(n), n.len, mg_text,
                              sizeof(mg_text));
            if (ok && n.len && mg_text[0])
            {
                const uint32_t at = merge_text(mg_text);
                ok = at != 0;
                mg.out[mg.outs++] = (struct copyright_entry){ n.hash, n.mtime, at };
            }
            i++;
        }
        else
        {
            ok = read_text(ofd, e.text, ALBUM_COPYRIGHT_MAX, mg_text,
                           sizeof(mg_text));
            if (ok && mg_text[0])
            {
                const uint32_t at = merge_text(mg_text);
                ok = at != 0;
                mg.out[mg.outs++] = (struct copyright_entry){ e.hash, e.mtime, at };
            }
            k++;
            e_read = false;
        }
        if (!((i + k) & 63))
            yield();
    }
    if (ok)
    {
        static const char pad[8];
        const uint32_t room = ALIGN_UP(mg.at, 8) - mg.at;
        hdr.entries = mg.at + room;
        hdr.count = mg.outs;
        ok = (!room || fw_put(&mg.w, pad, room))
             && fw_put(&mg.w, mg.out, mg.outs * sizeof(*mg.out))
             && fw_seek(&mg.w, 0) && fw_put(&mg.w, &hdr, sizeof(hdr));
    }
    if (mg.w.path)
        ok = fw_close(&mg.w, ok) && ok;
    memset(&mg, 0, sizeof(mg));
    if (handle > 0)
    {
        core_unpin(handle);
        core_free(handle);
    }
    if (ofd >= 0)
        close(ofd);
    close(sfd);
    /* merged; or not, as with the disk full or no memory, and kept for the
       next scan's end (SCAN_KEEP_MAX) */
    if (ok)
        remove(SCAN_FILE);
    return ok ? 1 : 0;
}

/** Looked up as an album opens **/

bool album_copyright_find(uint64_t hash, bool finder, uint32_t mtime,
                          char *buf, size_t size)
{
    struct copyright_header hdr;
    const int fd = open(finder ? FINDER_FILE : FILES_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    bool found = false;
    uint32_t db_size, db_mtime;
    if (read_header(fd, &hdr)
        && (!finder || (itunesdb_stamp(&db_size, &db_mtime)
                        && db_size == hdr.db_size && db_mtime == hdr.db_mtime)))
    {
        int lo = 0, hi = (int)hdr.count - 1;
        while (lo <= hi)
        {
            const int mid = (lo + hi) / 2;
            struct copyright_entry e;
            const off_t at = hdr.entries + (off_t)mid * sizeof(e);
            if (lseek(fd, at, SEEK_SET) != at || read(fd, &e, sizeof(e)) != sizeof(e))
                break;
            if (e.hash == hash)
            {
                found = (finder || e.mtime == mtime)
                        && read_text(fd, e.text, size, buf, size) && buf[0];
                break;
            }
            if (e.hash < hash)
                lo = mid + 1;
            else
                hi = mid - 1;
        }
    }
    close(fd);
    return found;
}
