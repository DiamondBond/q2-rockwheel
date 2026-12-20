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
 * A car's lists over USB iAP1 (the extended interface, lingo 4): libiap and
 * firmware/usbstack/iap/platform.c as they are, against the library of
 * db_library.c and a playlists' folder on the Mac's disk (simfs.c), driven
 * as usb_iap.c's worker drives them. Each list is read in pages of several
 * sizes and checked against the library itself, and what each reading
 * walked is checked where a list is read again. The lists are read again
 * with their names far apart in their tags' files, which platform.c reads
 * in passes.
 *
 *   test_iap_db [--dump <file>] [--costs <file>] <scratch folder>
 *
 * --dump writes each request and its replies, to set one tree's against
 * another's; --costs what each reading walked, and the most one of its
 * pages did.
 *
 ****************************************************************************/
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "dir.h"
#include "acclog.h"
#include "audio.h"
#include "button.h"
#include "buffering.h"
#include "metadata.h"
#include "misc.h"
#include "pathfuncs.h"
#include "pcm_mixer.h"
#include "playback.h"
#include "playlist.h"
#include "powermgmt.h"
#include "settings.h"
#include "sound.h"
#include "string-extra.h"
#include "timefuncs.h"
#include "tagcache.h"
#include "library_playlists.h"
#include "usb_drv.h"
#include "usb_iap.h"
#include "iap/platform.h"
#include "libiap/constants.h"
#include "libiap/endian.h"
#include "libiap/iap.h"
#include "libiap/spec/hid.h"
#include "libiap/spec/iap.h"
#include "stubs.h"
#include "check.h"
#include "db_library.h"

/* the Mac's, for the scratch folder */
#undef mkdir

/** what platform.c calls, played here **/

struct stubs stubs;
bool stub_ram_loaded;
volatile long current_tick;
struct user_settings global_settings;
struct system_status global_status;
bool iap_initialized = true;
struct usb_class_driver_ep_allocation usb_iap_ep_allocs[2];
enum charge_state_type charge_state;

static struct IAPContext ctx;
static struct Platform platform;
static long dir_opens, dir_reads, sorts;

/* The queue, played here once a case sets model: a car's play makes it of
   the songs it inserts and starts it where playlist_start() is told.
   Otherwise there is none, and the calls that would make one fail, as the
   lists' cases have it. */
#define Q_SONGS 1100
static struct {
    bool model;
    int amount;     /* playlist_amount() */
    int first;      /* playlist_get_first_index() */
    int status;     /* audio_status() */
    int inserted;   /* by the insert under way */
    int starts;     /* playlist_start()s */
    int start;      /* the last one's place */
    char song[Q_SONGS][160]; /* the paths inserted */
    uint32_t ahead; /* the songs of a playlist's index ahead of its file */
    uint32_t gone;  /* the one of them deleted since */
} q;

unsigned long iap_debug_timestamp(void) { return 0; }
void yield(void) {}
unsigned sleep(unsigned ticks) { current_tick += ticks; return 0; }
void debugf(const char *fmt, ...) { (void)fmt; }

void acclog_note(const char *fmt, ...) { (void)fmt; }

void acclog_packet(int direction, int source, const void *data, size_t len)
{
    (void)direction; (void)source; (void)data; (void)len;
}

/* the session's, taken back whole as the next begins, as usb_iap.c has it */
static uint8_t arena[16 * 1024];
static size_t arena_used;
void *iap_arena_alloc(size_t size, bool uncached)
{
    (void)uncached;
    size = (size + 7) & ~(size_t)7;
    if (arena_used + size > sizeof(arena))
        return NULL;
    void *p = arena + arena_used;
    arena_used += size;
    memset(p, 0, size);
    return p;
}

void iap_audio_configure_samprs(uint8_t sampr_mask) { (void)sampr_mask; }
struct IAPContext *_iap_acquire_ctx(bool lock) { (void)lock; return &ctx; }
void _iap_release_ctx(void) {}
void iap_worker_wake(void) {}
void iap_worker_identified(void) {}
bool iap_worker_autoplay_due(void) { return false; }
unsigned int iap_worker_session(void) { return 1; }
bool iap_session_live(unsigned int gen) { return gen == 1; }

int audio_status(void) { return q.status; }
struct mp3entry *audio_current_track(void) { return NULL; }
void audio_flush_and_reload_tracks(void) {}
void audio_next_dir(void) {}
void audio_prev_dir(void) {}
void audio_resume(void) {}
void audio_skip(int direction) { (void)direction; }
void adjust_volume(int steps) { (void)steps; }
int battery_level(void) { return 50; }

ssize_t bufgetdata(int handle_id, size_t size, void **data)
{
    (void)handle_id; (void)size; (void)data;
    return -1;
}

bool button_hold(void) { return false; }
bool button_queue_try_post(long button, int data) { (void)button; (void)data; return true; }
void copy_mp3entry(struct mp3entry *dest, const struct mp3entry *orig) { *dest = *orig; }

bool get_metadata(struct mp3entry *id3, int fd, const char *trackname)
{
    (void)id3; (void)fd; (void)trackname;
    return false;
}

struct tm *get_time(void)
{
    static struct tm tm = { .tm_year = 126, .tm_mon = 11, .tm_mday = 12 };
    return &tm;
}

/* every playlist's index ahead of its file once q.ahead is set: its songs
   /Music/Ahead/NN.mp3, but q.gone */
bool lp_ahead_open(struct lp_ahead *a, const char *file)
{
    (void)file;
    if (!q.ahead)
        return false;
    a->fd = 1;
    a->count = q.ahead;
    a->commitid = tagcache_get_commitid();
    return true;
}

void lp_ahead_close(struct lp_ahead *a) { a->fd = -1; }

long lp_ahead_song(struct lp_ahead *a, uint32_t i)
{
    return i < a->count && i != q.gone ? (long)i : -1;
}

bool lp_ahead_path(struct lp_ahead *a, uint32_t i, char *buf, size_t size)
{
    if (i >= a->count || i == q.gone)
        return false;
    snprintf(buf, size, "/Music/Ahead/%02u.mp3", (unsigned)i);
    return true;
}

bool mixer_switch_sink(enum pcm_sink_ids sink) { (void)sink; return true; }
int playback_current_aa_hid(int slot) { (void)slot; return -1; }
bool playlist_allow_dirplay(const struct playlist_info *playlist) { (void)playlist; return false; }
int playlist_amount(void) { return q.amount; }
bool playlist_check(int steps) { (void)steps; return false; }
void playlist_check_resume(void) {}

int playlist_create(const char *dir, const char *file)
{
    (void)dir; (void)file;
    if (!q.model)
        return -1;
    q.amount = q.inserted = 0;
    return 0;
}

struct playlist_info *playlist_get_current(void) { return NULL; }
int playlist_get_display_index(void) { return 0; }
int playlist_get_first_index(const struct playlist_info *playlist) { (void)playlist; return q.first; }

int playlist_get_track_info(struct playlist_info *playlist, int index,
                            struct playlist_track_info *info)
{
    (void)playlist; (void)index; (void)info;
    return -1;
}

int playlist_insert_context_create(struct playlist_info *playlist,
                                   struct playlist_insert_context *context,
                                   int position, bool queue, bool progress)
{
    (void)playlist; (void)context; (void)position; (void)queue; (void)progress;
    return q.model ? 0 : -1;
}

int playlist_insert_context_add(struct playlist_insert_context *context,
                                const char *filename)
{
    (void)context;
    if (!q.model)
        return -1;
    if (q.inserted < Q_SONGS)
        snprintf(q.song[q.inserted], sizeof(q.song[0]), "%s", filename);
    q.inserted++;
    return 0;
}

void playlist_insert_context_release(struct playlist_insert_context *context) { (void)context; }
int playlist_next(int steps) { (void)steps; return -1; }
bool playlist_preload(void) { return false; }
void playlist_reorder_asked(int mode, bool mix_again) { (void)mode; (void)mix_again; }

/* a playlist's lines are the library's paths */
ssize_t playlist_resolve_path(char *dest, size_t size, const char *line,
                              const char *dir)
{
    (void)dir;
    return (ssize_t)strlcpy(dest, line, size);
}

void playlist_resume_track(int start_index, unsigned int crc,
                           unsigned long elapsed, unsigned long offset)
{
    (void)start_index; (void)crc; (void)elapsed; (void)offset;
}

bool playlist_resumed(void) { return false; }

int playlist_shuffle(int random_seed, int start_index)
{
    (void)random_seed;
    return start_index;
}

void playlist_start(int start_index, unsigned long elapsed, unsigned long offset)
{
    (void)elapsed; (void)offset;
    q.starts++;
    q.start = start_index;
}

void playlist_sync(struct playlist_info *playlist)
{
    (void)playlist;
    if (q.model)
        q.amount = q.inserted;
}
int settings_save(void) { return 0; }

char *skip_whitespace(char *const str)
{
    char *s = str;
    while (*s == ' ' || *s == '\t')
        s++;
    return s;
}

int sound_max(int setting) { (void)setting; return 6; }
int sound_min(int setting) { (void)setting; return -74; }

/* a byte at a time, as tests/lib/stubs.c's */
int read_line(int fd, char *buffer, int buffer_size)
{
    if (!buffer || buffer_size-- <= 0)
        return -1;
    int count = 0, num_read = 0;
    ssize_t n = 0;
    while (count < buffer_size)
    {
        unsigned char c;
        n = read(fd, &c, 1);
        if (n <= 0)
            break;
        num_read++;
        if (c == '\n')
            break;
        if (c == '\r')
            continue;
        buffer[count++] = c;
    }
    buffer[count] = '\0';
    return n >= 0 ? num_read : -1;
}

/* platform.c's folders (-Dsim_opendir=test_opendir ...) and sorts
   (-Dqsort=test_qsort), counted */
DIR *test_opendir(const char *name)
{
    dir_opens++;
    return sim_opendir(name);
}

struct sim_dirent *test_readdir(DIR *dir)
{
    dir_reads++;
    return sim_readdir(dir);
}

void test_qsort(void *base, size_t n, size_t size,
                int (*cmp)(const void *, const void *))
{
    sorts++;
    qsort(base, n, size, cmp);
}

/** the car: its requests, and the packets the HID reports bring it **/

struct reply {
    uint16_t command; /* a lingo's but the extended interface's: | 0x8000 */
    uint8_t payload[600];
    size_t len;
};
#define QUEUE 8
static struct reply queue[QUEUE];
static unsigned int q_in, q_out;
static bool in_flight; /* a report sent, its completion not yet told */
static uint8_t tx[1200];
static size_t tx_len;

int usb_drv_send_nonblocking(int endpoint, void *ptr, int length)
{
    (void)endpoint;
    const uint8_t *rep = ptr;
    CHECK(!in_flight);
    CHECK(length >= 2);
    in_flight = true;
    if (!(rep[1] & IAPHIDReportLinkControlBits_Continue))
        tx_len = 0;
    if (tx_len + length - 2 > sizeof(tx))
    {
        CHECK(false);
        return 0;
    }
    memcpy(tx + tx_len, rep + 2, length - 2);
    tx_len += length - 2;
    if (rep[1] & IAPHIDReportLinkControlBits_MoreToFollow)
        return 0;
    /* a packet: its start, length, lingo, command, transaction, payload */
    size_t pos = 1, len = tx[pos++];
    if (len == 0)
    {
        len = (size_t)tx[pos] << 8 | tx[pos + 1];
        pos += 2;
    }
    const size_t end = pos + len;
    CHECK(tx_len >= end + 1);
    CHECK(q_in - q_out < QUEUE);
    struct reply *r = &queue[q_in++ % QUEUE];
    const uint8_t lingo = tx[pos++];
    if (lingo == IAPLingoID_ExtendedInterface)
    {
        r->command = (uint16_t)(tx[pos] << 8 | tx[pos + 1]);
        pos += 2;
    }
    else
        r->command = tx[pos++] | 0x8000;
    if (ctx.trans_id_support == 1)
        pos += 2;
    r->len = end > pos ? end - pos : 0;
    CHECK(r->len <= sizeof(r->payload));
    memcpy(r->payload, tx + pos, MIN(r->len, sizeof(r->payload)));
    return 0;
}

/* what usb_iap.c's worker does after each call into libiap */
static void after(void)
{
    iap_platform_after_event(&ctx);
    iap_platform_run_job();
    current_tick += 1;
}

/* the report in flight gone out: false if none was */
static bool pump(void)
{
    if (!in_flight)
        return false;
    in_flight = false;
    CHECK(iap_notify_send_complete(&ctx));
    after();
    return true;
}

/* the car's next packet, NULL once none comes */
static struct reply got;
static const struct reply *next_reply(void)
{
    while (q_in == q_out)
        if (!pump())
            return NULL;
    got = queue[q_out++ % QUEUE];
    return &got;
}

static uint16_t trans_id;
static void send(uint8_t lingo, uint16_t cmd, const void *payload, size_t len)
{
    uint8_t buf[300];
    size_t pos = 0;
    buf[pos++] = IAP_SOF_BYTE;
    buf[pos++] = (uint8_t)(1 + (lingo == IAPLingoID_ExtendedInterface ? 2 : 1) + 2 + len);
    buf[pos++] = lingo;
    if (lingo == IAPLingoID_ExtendedInterface)
        buf[pos++] = (uint8_t)(cmd >> 8);
    buf[pos++] = (uint8_t)cmd;
    trans_id++;
    buf[pos++] = (uint8_t)(trans_id >> 8);
    buf[pos++] = (uint8_t)trans_id;
    memcpy(buf + pos, payload, len);
    pos += len;
    uint8_t sum = 0;
    for (size_t i = 1; i < pos; i++)
        sum += buf[i];
    buf[pos++] = (uint8_t)(0x100 - sum);
    CHECK(_iap_feed_packet(&ctx, buf, pos));
    after();
}

/* the replies a request has, until none comes */
static void drain(void)
{
    while (next_reply())
        ;
}

static FILE *dump, *costs;
static void out(const char *fmt, ...)
{
    if (!dump)
        return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(dump, fmt, ap);
    va_end(ap);
}

static const char *type_name(uint8_t type)
{
    static const char *const names[] = { "top", "playlist", "artist", "album",
        "genre", "track", "composer", "audiobook", "podcast", "nested" };
    return type < ARRAYLEN(names) ? names[type] : "?";
}

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static bool is_record(const struct reply *r)
{
    return r && r->command == IAPExtendedInterfaceCommandID_ReturnCategorizedDatabaseRecords
           && r->len >= 5;
}

/* an ack's status, -1 for a packet of another command */
static int ack_of(const struct reply *r)
{
    return r && r->command == IAPExtendedInterfaceCommandID_IPodAck && r->len >= 1
           ? r->payload[0] : -1;
}

/* what the library and the disk have done, for a reading's part of it */
struct cost {
    long searches, nexts, scanned, sorts, opens, dirreads, reads;
};

static struct cost cost_now(void)
{
    return (struct cost){ lib_counts.searches, lib_counts.nexts, lib_counts.scanned,
                          sorts, dir_opens, dir_reads, stubs.reads };
}

static struct cost cost_since(struct cost before)
{
    const struct cost now = cost_now();
    return (struct cost){ now.searches - before.searches, now.nexts - before.nexts,
                          now.scanned - before.scanned, now.sorts - before.sorts,
                          now.opens - before.opens, now.dirreads - before.dirreads,
                          now.reads - before.reads };
}

/* the most a page of a reading's has done: searches, songs looked at */
static struct cost page_most;

static struct cost note_cost(const char *what, struct cost before)
{
    const struct cost c = cost_since(before);
    if (costs)
        fprintf(costs, "%s: %s: searches %ld, names %ld, songs looked at %ld, "
                "sorts %ld, folders opened %ld, entries read %ld, file reads %ld; "
                "a page at most: searches %ld, songs looked at %ld\n",
                check_case, what, c.searches, c.nexts, c.scanned, c.sorts,
                c.opens, c.dirreads, c.reads, page_most.searches, page_most.scanned);
    page_most = (struct cost){ 0 };
    return c;
}

/* a header in the dump and the costs */
static void section(const char *fmt, ...)
{
    va_list ap;
    for (int f = 0; f < 2; f++)
    {
        FILE *const to = f ? costs : dump;
        if (!to)
            continue;
        va_start(ap, fmt);
        vfprintf(to, fmt, ap);
        va_end(ap);
    }
}

static void reset(void)
{
    send(IAPLingoID_ExtendedInterface, IAPExtendedInterfaceCommandID_ResetDBSelection, NULL, 0);
    const int status = ack_of(next_reply());
    CHECK_EQ(status, 0);
    out("reset -> %d\n", status);
    drain();
}

static int select_record(uint8_t type, uint32_t index)
{
    uint8_t p[5] = { type, index >> 24, index >> 16, index >> 8, index };
    send(IAPLingoID_ExtendedInterface, IAPExtendedInterfaceCommandID_SelectDBRecord, p, sizeof(p));
    const int status = ack_of(next_reply());
    out("select %s %ld -> %d\n", type_name(type), (long)(int32_t)index, status);
    drain();
    return status;
}

static long count_of(uint8_t type)
{
    send(IAPLingoID_ExtendedInterface, IAPExtendedInterfaceCommandID_GetNumberCategorizedDBRecords,
         &type, 1);
    const struct reply *r = next_reply();
    long n = -1;
    if (r && r->command == IAPExtendedInterfaceCommandID_ReturnNumberCategorizedDBRecords && r->len >= 4)
        n = be32(r->payload);
    CHECK(n >= 0);
    out("count %s -> %ld\n", type_name(type), n);
    drain();
    return n;
}

static void send_retrieve(uint8_t type, uint32_t start, uint32_t n)
{
    uint8_t p[9] = { type, start >> 24, start >> 16, start >> 8, start,
                     n >> 24, n >> 16, n >> 8, n };
    send(IAPLingoID_ExtendedInterface, IAPExtendedInterfaceCommandID_RetrieveCategorizedDatabaseRecords,
         p, sizeof(p));
}

/* One Retrieve of n records (0xffffffff: to the end) from start, their
   names into names, by index. The records it gave, an ack's status
   negative */
#define NAMES_MAX 12000
static char names_a[NAMES_MAX][64], names_b[NAMES_MAX][64];
static long retrieve_page(uint8_t type, uint32_t start, uint32_t n, char (*names)[64])
{
    send_retrieve(type, start, n);
    const struct reply *r = next_reply();
    if (!is_record(r))
    {
        out("retrieve %s %u %u -> ack %d\n", type_name(type), start, n, ack_of(r));
        drain();
        return -100 - ack_of(r);
    }
    out("retrieve %s %u %u:", type_name(type), start, n);
    long given = 0;
    for (; r; r = next_reply())
    {
        CHECK(is_record(r));
        if (!is_record(r))
            break;
        const uint32_t index = be32(r->payload);
        const char *name = (const char *)r->payload + 4;
        CHECK_EQ(index, start + given);
        out(" %u=%s", index, name);
        if (index < NAMES_MAX)
            snprintf(names[index], sizeof(names[0]), "%s", name);
        given++;
    }
    out("\n");
    return given;
}

/* A list as the car reads it, from first in pages of page records
   (0xffffffff: all at once). The records it gave, the first page's ack's
   status negative */
static long retrieve(uint8_t type, uint32_t first, uint32_t page, char (*names)[64])
{
    long given = 0;
    for (uint32_t start = first;; start += page)
    {
        const struct cost before = cost_now();
        const long n = retrieve_page(type, start, page, names);
        const struct cost c = cost_since(before);
        if (c.searches > page_most.searches)
            page_most.searches = c.searches;
        if (c.scanned > page_most.scanned)
            page_most.scanned = c.scanned;
        if (n < 0)
            return given ? given : n;
        given += n;
        if (page == 0xffffffffu || (uint32_t)n < page)
            return given;
    }
}

/* names a's first n each once */
static void check_once(long n)
{
    long twice = 0;
    for (long i = 0; i < n; i++)
        for (long k = 0; k < i; k++)
            if (!strcmp(names_a[i], names_a[k]))
            {
                twice++;
                break;
            }
    CHECK_EQ(twice, 0);
}

/* the list's count, then the list read in pages of 10 and of 7 and, if it
   isn't long, at once: each the same, into names_a, each name once. The
   count. A list read again is counted without a walk. */
static long list(uint8_t type)
{
    struct cost before = cost_now();
    page_most = (struct cost){ 0 };
    const long n = count_of(type);
    if (n <= 0)
        return n;
    CHECK(n <= NAMES_MAX);
    char what[64];
    snprintf(what, sizeof(what), "%s, %ld counted", type_name(type), n);
    note_cost(what, before);
    snprintf(what, sizeof(what), "%s, %ld in pages of 10", type_name(type), n);
    before = cost_now();
    CHECK_EQ(retrieve(type, 0, 10, names_a), n);
    note_cost(what, before);
    CHECK_EQ(retrieve(type, 0, 7, names_b), n);
    for (long i = 0; i < n; i++)
        CHECK_EQ(strcmp(names_a[i], names_b[i]), 0);
    if (n <= 400)
    {
        CHECK_EQ(retrieve(type, 0, 0xffffffffu, names_b), n);
        for (long i = 0; i < n; i++)
            CHECK_EQ(strcmp(names_a[i], names_b[i]), 0);
    }
    /* but a playlist's name, which an .m3u and an .m3u8 can have */
    if (type != IAPDatabaseType_Track && type != IAPDatabaseType_Playlist && n <= 3000)
        check_once(n);
    before = cost_now();
    CHECK_EQ(count_of(type), n);
    CHECK_EQ(cost_since(before).nexts, 0);
    return n;
}

/** what the lists are to be, from the library itself **/

static int expected_n;
static const char *expected[NAMES_MAX];

static bool has(const char *name)
{
    for (int i = 0; i < expected_n; i++)
        if (!strcmp(expected[i], name))
            return true;
    return false;
}

static bool same(int song, int other, int tag)
{
    return other < 0 || !strcmp(lib_name(song, tag), lib_name(other, tag));
}

/* a filtered list's names in the database's order, each once: songs of
   kind with the names those of artist, genre, album and composer (songs,
   -1 for any) have */
static void expect_names(int tag, int kind, int artist, int genre, int album, int composer)
{
    expected_n = 0;
    for (int i = 0; i < lib_songs(); i++)
    {
        if (lib_deleted(i) || lib_kind(i) != kind || !same(i, artist, tag_artist)
            || !same(i, genre, tag_genre) || !same(i, album, tag_album)
            || !same(i, composer, tag_composer))
            continue;
        const char *name = lib_name(i, tag);
        if (strcmp(name, UNTAGGED) && !has(name))
            expected[expected_n++] = name;
    }
}

static int cmp_name(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void check_expected(long n)
{
    CHECK_EQ(n, expected_n);
    for (long i = 0; i < n && i < expected_n; i++)
        CHECK_EQ(strcmp(names_a[i], expected[i]), 0);
}

/* the first song with that name of the tag, -1 */
static int song_of(int tag, const char *name)
{
    for (int i = 0; i < lib_songs(); i++)
        if (!strcmp(lib_name(i, tag), name))
            return i;
    return -1;
}

static int names_index(long n, const char *name)
{
    for (long i = 0; i < n; i++)
        if (!strcmp(names_a[i], name))
            return (int)i;
    return -1;
}

/* an album's songs as the iPod lists them: by disc, track number, then the
   database's order; past the region's 1024, the database's order */
static int album_song_cmp(const void *a, const void *b)
{
    const int x = *(const int *)a, y = *(const int *)b;
    const long kx = lib_number(x, tag_discnumber) << 16 | lib_number(x, tag_tracknumber);
    const long ky = lib_number(y, tag_discnumber) << 16 | lib_number(y, tag_tracknumber);
    return kx != ky ? (kx > ky) - (kx < ky) : (x > y) - (x < y);
}

static void expect_album(int album, int artist, int genre)
{
    static int songs[NAMES_MAX];
    int n = 0;
    for (int i = 0; i < lib_songs(); i++)
        if (!lib_deleted(i) && lib_kind(i) == 0 && same(i, album, tag_album)
            && same(i, artist, tag_artist) && same(i, genre, tag_genre))
            songs[n++] = i;
    if (n <= 1024)
        qsort(songs, n, sizeof(songs[0]), album_song_cmp);
    expected_n = n;
    for (int i = 0; i < n; i++)
        expected[i] = lib_name(songs[i], tag_title);
}

/** the cases **/

static void open_session(void)
{
    arena_used = 0;
    q_in = q_out = 0;
    in_flight = false;
    trans_id = 0;
    const struct IAPOpts opts = { .usb_highspeed = iap_true, .ignore_hid_report_id = iap_true };
    CHECK(iap_init_ctx(&ctx, opts, &platform));
    platform.aa_slot = -1;
    iap_platform_session_open(&platform);
    const struct IAPIdentifyDeviceLingoesPayload id = {
        .lingoes_bits = swap_32(IAPIdentifyDeviceLingoesLingoBits_General |
                                IAPIdentifyDeviceLingoesLingoBits_SimpleRemote |
                                IAPIdentifyDeviceLingoesLingoBits_ExtendedInterface),
        .options = swap_32(IAPIdentifyDeviceLingoesOptions_NoAuth),
    };
    send(IAPLingoID_General, IAPGeneralCommandID_IdentifyDeviceLingoes, &id, sizeof(id));
    drain();
}

static void close_session(void)
{
    drain();
    CHECK(iap_deinit_ctx(&ctx));
    iap_platform_session_close(&platform);
    CHECK_EQ(lib_counts.holds, 0);
}

static int tag_of(uint8_t type)
{
    switch (type)
    {
    case IAPDatabaseType_Genre:    return tag_genre;
    case IAPDatabaseType_Artist:   return tag_artist;
    case IAPDatabaseType_Album:    return tag_album;
    case IAPDatabaseType_Composer: return tag_composer;
    default:                       return tag_title;
    }
}

/* Music's lists of each kind, without a selection */
static void case_top_lists(void)
{
    check_case = lib_ram ? "top lists, in memory" : "top lists, from the disk";
    out("== %s\n", check_case);
    reset();
    static const uint8_t types[] = { IAPDatabaseType_Genre, IAPDatabaseType_Artist,
        IAPDatabaseType_Album, IAPDatabaseType_Composer, IAPDatabaseType_Audiobook,
        IAPDatabaseType_Podcast, IAPDatabaseType_Track };
    for (size_t t = 0; t < ARRAYLEN(types); t++)
    {
        const long n = list(types[t]);
        CHECK(n > 0);
        if (types[t] == IAPDatabaseType_Podcast)
        {
            expect_names(tag_album, 1, -1, -1, -1, -1);
            check_expected(n);
        }
        else if (types[t] == IAPDatabaseType_Audiobook)
        {
            expect_names(tag_title, 2, -1, -1, -1, -1);
            check_expected(n);
        }
        else if (lib_ram && tag_of(types[t]) != tag_title)
        {
            /* the tag's names that music has, sorted */
            expect_names(tag_of(types[t]), 0, -1, -1, -1, -1);
            qsort(expected, expected_n, sizeof(expected[0]), cmp_name);
            check_expected(n);
        }
    }
}

/* an artist's albums and those albums' songs, under a selection made */
static void artists_albums(long artists, int genre, int composer, int step)
{
    for (long a = 0; a < artists && a < 3 * step; a += step)
    {
        CHECK_EQ(retrieve(IAPDatabaseType_Artist, 0, 10, names_a), artists);
        const int artist = song_of(tag_artist, names_a[a]);
        CHECK_EQ(select_record(IAPDatabaseType_Artist, a), 0);
        const long albums = list(IAPDatabaseType_Album);
        expect_names(tag_album, 0, artist, genre, -1, composer);
        check_expected(albums);
        static char album_names[64][64];
        for (long b = 0; b < albums && b < 64; b++)
            strcpy(album_names[b], names_a[b]);
        for (long b = 0; b < albums && b < 3; b++)
        {
            /* the list gone back to, counted again as a car does: its
               selection under the artist's (db_browsed_mask) */
            CHECK_EQ(count_of(IAPDatabaseType_Album), albums);
            CHECK_EQ(select_record(IAPDatabaseType_Album, b), 0);
            const long songs = list(IAPDatabaseType_Track);
            CHECK_EQ(retrieve(IAPDatabaseType_Track, 0, 3, names_b), songs);
            if (composer < 0)
            {
                expect_album(song_of(tag_album, album_names[b]), artist, genre);
                check_expected(songs);
            }
            CHECK_EQ(select_record(IAPDatabaseType_Album, 0xffffffffu), 0);
        }
        CHECK_EQ(select_record(IAPDatabaseType_Artist, 0xffffffffu), 0);
    }
}

/* a genre's artists, albums, composers and songs; some of its artists'
   albums and their songs */
static void case_genre(const char *genre_name)
{
    check_case = "a genre's lists";
    out("== genre %s, %s\n", genre_name, lib_ram ? "memory" : "disk");
    reset();
    const long genres = count_of(IAPDatabaseType_Genre);
    CHECK_EQ(retrieve(IAPDatabaseType_Genre, 0, 10, names_a), genres);
    const int g = names_index(genres, genre_name);
    CHECK(g >= 0);
    const int genre = song_of(tag_genre, genre_name);
    CHECK_EQ(select_record(IAPDatabaseType_Genre, g), 0);
    const long artists = list(IAPDatabaseType_Artist);
    expect_names(tag_artist, 0, -1, genre, -1, -1);
    check_expected(artists);
    expect_names(tag_album, 0, -1, genre, -1, -1);
    check_expected(list(IAPDatabaseType_Album));
    expect_names(tag_composer, 0, -1, genre, -1, -1);
    check_expected(list(IAPDatabaseType_Composer));
    list(IAPDatabaseType_Track);
    artists_albums(artists, genre, -1, 5);
    CHECK_EQ(select_record(IAPDatabaseType_Genre, 0xffffffffu), 0);
}

/* albums from the top: some, the one of more songs than the region holds,
   those whose name two artists' albums share */
static void case_albums(void)
{
    check_case = "albums' songs";
    out("== albums, %s\n", lib_ram ? "memory" : "disk");
    reset();
    const long albums = count_of(IAPDatabaseType_Album);
    CHECK_EQ(retrieve(IAPDatabaseType_Album, 0, 10, names_a), albums);
    static char album_names[NAMES_MAX][64];
    for (long b = 0; b < albums; b++)
        strcpy(album_names[b], names_a[b]);
    for (long b = 0; b < albums; b++)
    {
        if (b % 37 && strcmp(album_names[b], "Big Compilation")
            && strcmp(album_names[b], "Greatest Hits"))
            continue;
        reset();
        CHECK_EQ(select_record(IAPDatabaseType_Album, b), 0);
        const long songs = list(IAPDatabaseType_Track);
        expect_album(song_of(tag_album, album_names[b]), -1, -1);
        check_expected(songs);
        /* a page after the first: neither walked nor sorted again */
        if (songs > 4)
        {
            char what[96];
            snprintf(what, sizeof(what), "%s, %ld songs: records 2-4", album_names[b], songs);
            const struct cost before = cost_now();
            CHECK_EQ(retrieve_page(IAPDatabaseType_Track, 2, 3, names_b), 3);
            const struct cost c = note_cost(what, before);
            CHECK_EQ(c.sorts, 0);
            if (songs <= 1024)
                CHECK_EQ(c.scanned, 0);
            for (int i = 2; i < 5; i++)
                CHECK_EQ(strcmp(names_b[i], names_a[i]), 0);
        }
    }
}

/* a composer's albums and their songs; a podcast's episodes, an
   audiobook's */
static void case_composer_podcast(void)
{
    check_case = "a composer's, a podcast's";
    out("== composer, podcast, %s\n", lib_ram ? "memory" : "disk");
    reset();
    const long composers = count_of(IAPDatabaseType_Composer);
    CHECK_EQ(retrieve(IAPDatabaseType_Composer, 0, 10, names_a), composers);
    const int composer = song_of(tag_composer, names_a[3]);
    CHECK_EQ(select_record(IAPDatabaseType_Composer, 3), 0);
    expect_names(tag_artist, 0, -1, -1, -1, composer);
    const long artists = list(IAPDatabaseType_Artist);
    check_expected(artists);
    expect_names(tag_album, 0, -1, -1, -1, composer);
    check_expected(list(IAPDatabaseType_Album));
    CHECK_EQ(select_record(IAPDatabaseType_Album, 0), 0);
    list(IAPDatabaseType_Track);
    CHECK_EQ(select_record(IAPDatabaseType_Album, 0xffffffffu), 0);
    CHECK_EQ(count_of(IAPDatabaseType_Artist), artists);
    artists_albums(artists, -1, composer, 1);
    reset();
    CHECK_EQ(list(IAPDatabaseType_Podcast), 4);
    CHECK_EQ(select_record(IAPDatabaseType_Podcast, 1), 0);
    CHECK_EQ(list(IAPDatabaseType_Track), 12);
    reset();
    CHECK_EQ(list(IAPDatabaseType_Audiobook), 25);
}

/* the records of a stream, each that of its index in names_a; the count
   it gave meanwhile, -1 */
static long stream_rest(const char *what)
{
    long count = -1;
    out("%s:", what);
    for (const struct reply *r; (r = next_reply()) != NULL;)
    {
        if (r->command == IAPExtendedInterfaceCommandID_ReturnNumberCategorizedDBRecords)
        {
            count = be32(r->payload);
            out(" count=%ld", count);
            continue;
        }
        CHECK(is_record(r));
        if (!is_record(r))
            break;
        const uint32_t index = be32(r->payload);
        out(" %u=%s", index, (const char *)r->payload + 4);
        CHECK(index < NAMES_MAX);
        if (index < NAMES_MAX)
            CHECK_EQ(strcmp((const char *)r->payload + 4, names_a[index]), 0);
    }
    out("\n");
    return count;
}

/* requests sent while a stream's records go out: a count, which leaves the
   stream as it is, and a Retrieve, which ends it */
static void case_overlap(void)
{
    check_case = "requests among a stream";
    out("== overlap, %s\n", lib_ram ? "memory" : "disk");
    reset();
    const uint8_t type = IAPDatabaseType_Track;
    const long n = count_of(type);
    CHECK(n > 40);
    CHECK_EQ(retrieve(type, 0, 10, names_a), n);
    send_retrieve(type, 0, 20);
    out("stream:");
    for (int i = 0; i < 5; i++)
    {
        const struct reply *r = next_reply();
        CHECK(is_record(r));
        if (!is_record(r))
            return;
        out(" %u=%s", be32(r->payload), (const char *)r->payload + 4);
        CHECK_EQ(be32(r->payload), i);
    }
    out("\n");
    const struct cost before = cost_now();
    send(IAPLingoID_ExtendedInterface, IAPExtendedInterfaceCommandID_GetNumberCategorizedDBRecords,
         &type, 1);
    CHECK_EQ(stream_rest("count among it"), n);
    const struct cost c = note_cost("a count among a stream, and the stream's rest", before);
    CHECK_EQ(c.searches, 0);
    /* a Retrieve over another's records */
    send_retrieve(type, 0, 20);
    for (int i = 0; i < 3; i++)
        next_reply();
    send_retrieve(type, 30, 5);
    stream_rest("second among the first");
    send_retrieve(type, (uint32_t)n - 3, 10);
    stream_rest("to the end");
    send_retrieve(type, (uint32_t)n, 1);
    out("past the end -> %d\n", ack_of(next_reply()));
    drain();
}

/* The database changed by a commit, and a song deleted since: each list of
   the database as it is */
static void case_changes(void)
{
    check_case = "the database changed";
    out("== changes, %s\n", lib_ram ? "memory" : "disk");
    reset();
    CHECK_EQ(select_record(IAPDatabaseType_Album, 5), 0);
    const long songs = list(IAPDatabaseType_Track);
    CHECK(songs > 1);
    int song = -1;
    for (int i = 0; i < lib_songs() && song < 0; i++)
        if (!lib_deleted(i) && !strcmp(lib_name(i, tag_title), names_a[1]))
            song = i;
    CHECK(song >= 0);
    if (song < 0)
        return;
    lib_retitle(song, "Retitled by a commit");
    CHECK_EQ(list(IAPDatabaseType_Track), songs);
    CHECK(names_index(songs, "Retitled by a commit") >= 0);
    reset();
    const long all = list(IAPDatabaseType_Track);
    lib_retitle(song, "Again");
    CHECK_EQ(list(IAPDatabaseType_Track), all);
    CHECK(names_index(all, "Again") >= 0);
    /* deleted without a commit, as the UI's Delete leaves it: a record of
       it not found, the list counted again */
    CHECK_EQ(select_record(IAPDatabaseType_Album, 5), 0);
    CHECK_EQ(count_of(IAPDatabaseType_Track), songs);
    lib_delete(song);
    const long left = retrieve(IAPDatabaseType_Track, 0, 0xffffffffu, names_b);
    out("album after a delete: %ld given\n", left);
    CHECK_EQ(list(IAPDatabaseType_Track), songs - 1);
    reset();
    const long kept = retrieve(IAPDatabaseType_Track, 0, 0xffffffffu, names_b);
    out("all after a delete: %ld given\n", kept);
    CHECK_EQ(list(IAPDatabaseType_Track), all - 1);
    CHECK(names_index(all - 1, "Again") < 0);
    /* a genre's artists after a commit, then with the song the first of
       them was given for deleted: given for its next song */
    reset();
    const long genres = count_of(IAPDatabaseType_Genre);
    CHECK_EQ(retrieve(IAPDatabaseType_Genre, 0, 10, names_a), genres);
    const int genre = song_of(tag_genre, "Genre 07");
    CHECK_EQ(select_record(IAPDatabaseType_Genre, names_index(genres, "Genre 07")), 0);
    expect_names(tag_artist, 0, -1, genre, -1, -1);
    check_expected(list(IAPDatabaseType_Artist));
    lib_retitle(song, "Once more");
    check_expected(list(IAPDatabaseType_Artist));
    int first = -1;
    for (int i = 0; i < lib_songs() && first < 0; i++)
        if (!lib_deleted(i) && lib_kind(i) == 0 && same(i, genre, tag_genre)
            && !strcmp(lib_name(i, tag_artist), names_a[0]))
            first = i;
    CHECK(first >= 0);
    lib_delete(first);
    expect_names(tag_artist, 0, -1, genre, -1, -1);
    check_expected(list(IAPDatabaseType_Artist));
}

/* A commit between a list's walks: a count then is refused, as one during
   a commit is, or right, never another; the list after it as it is */
static void case_commit_between(void)
{
    check_case = "a commit between walks";
    out("== commit between walks\n");
    reset();
    const long genres = count_of(IAPDatabaseType_Genre);
    CHECK_EQ(retrieve(IAPDatabaseType_Genre, 0, 10, names_a), genres);
    const int genre = song_of(tag_genre, "Genre 22");
    CHECK_EQ(select_record(IAPDatabaseType_Genre, names_index(genres, "Genre 22")), 0);
    expect_names(tag_artist, 0, -1, genre, -1, -1);
    lib_commit_in = 3;
    const uint8_t type = IAPDatabaseType_Artist;
    send(IAPLingoID_ExtendedInterface, IAPExtendedInterfaceCommandID_GetNumberCategorizedDBRecords,
         &type, 1);
    const struct reply *r = next_reply();
    if (r && r->command == IAPExtendedInterfaceCommandID_ReturnNumberCategorizedDBRecords && r->len >= 4)
    {
        out("count artist during a commit -> %ld\n", (long)be32(r->payload));
        CHECK_EQ(be32(r->payload), expected_n);
    }
    else
    {
        out("count artist during a commit -> ack %d\n", ack_of(r));
        CHECK(ack_of(r) > 0);
    }
    drain();
    CHECK_EQ(lib_commit_in, 0);
    lib_commit_in = 0;
    check_expected(list(IAPDatabaseType_Artist));
}

/* Shuffle and Repeat set with Restore on Exit, each run a session: what the
   accessory sets (acc1, acc2) and what the user chooses on the iPod between
   them (user), in that order, -1 for none, then the mode the session's end
   leaves. A mode chosen on the iPod stays, and is the one put back after
   the accessory's next change. */
static void case_restore_on_exit(void)
{
    enum { NONE = -1 };
    static const struct {
        int acc1, user, acc2, shuffle_end;
    } shuffles[] = {
        { IAPIPodStateShuffleSettingState_Tracks, NONE, NONE, SHUFFLE_OFF },
        { IAPIPodStateShuffleSettingState_Tracks, SHUFFLE_ALBUMS, NONE,
          SHUFFLE_ALBUMS },
        { IAPIPodStateShuffleSettingState_Tracks, SHUFFLE_ALBUMS,
          IAPIPodStateShuffleSettingState_Off, SHUFFLE_ALBUMS },
        { IAPIPodStateShuffleSettingState_Tracks, NONE,
          IAPIPodStateShuffleSettingState_Albums, SHUFFLE_OFF },
    };
    static const struct {
        int acc1, user, acc2, repeat_end;
    } repeats[] = {
        { IAPIPodStateRepeatSettingState_All, NONE, NONE, REPEAT_OFF },
        { IAPIPodStateRepeatSettingState_All, REPEAT_ONE, NONE, REPEAT_ONE },
        { IAPIPodStateRepeatSettingState_All, REPEAT_ONE,
          IAPIPodStateRepeatSettingState_Off, REPEAT_ONE },
        { IAPIPodStateRepeatSettingState_All, NONE,
          IAPIPodStateRepeatSettingState_One, REPEAT_OFF },
    };
    for (size_t i = 0; i < ARRAYLEN(shuffles); i++)
    {
        check_case = "restore on exit, shuffle";
        global_settings.playlist_shuffle = SHUFFLE_OFF;
        open_session();
        CHECK(iap_platform_set_shuffle_setting(&ctx, shuffles[i].acc1, iap_true));
        if (shuffles[i].user != NONE)
            global_settings.playlist_shuffle = shuffles[i].user;
        if (shuffles[i].acc2 != NONE)
            CHECK(iap_platform_set_shuffle_setting(&ctx, shuffles[i].acc2,
                                                   iap_true));
        close_session();
        CHECK_EQ(global_settings.playlist_shuffle, shuffles[i].shuffle_end);
    }
    for (size_t i = 0; i < ARRAYLEN(repeats); i++)
    {
        check_case = "restore on exit, repeat";
        global_settings.repeat_mode = REPEAT_OFF;
        open_session();
        CHECK(iap_platform_set_repeat_setting(&ctx, repeats[i].acc1, iap_true));
        if (repeats[i].user != NONE)
            global_settings.repeat_mode = repeats[i].user;
        if (repeats[i].acc2 != NONE)
            CHECK(iap_platform_set_repeat_setting(&ctx, repeats[i].acc2,
                                                  iap_true));
        close_session();
        CHECK_EQ(global_settings.repeat_mode, repeats[i].repeat_end);
    }
}

/* The database loaded into memory with the lists kept: no commit and no
   states change, but the names' marks and the kinds it has there. Each
   count after the load is the list's in memory, and its last record is
   read: the lists of the names, a genre's artists, which the names far
   apart read in passes, and an album's songs. */
static void case_ram_load(void)
{
    check_case = "the database loaded into memory";
    static const uint8_t types[] = { IAPDatabaseType_Album, IAPDatabaseType_Artist,
                                     IAPDatabaseType_Genre };
    for (size_t t = 0; t < ARRAYLEN(types); t++)
    {
        lib_ram = false;
        reset();
        const long disk = count_of(types[t]);
        lib_ram = true;
        const long after = count_of(types[t]);
        CHECK(after > 0 && after < disk);
        CHECK_EQ(retrieve_page(types[t], (uint32_t)after - 1, 1, names_b), 1);
        reset();
        CHECK_EQ(count_of(types[t]), after);
    }
    lib_ram = false;
    reset();
    const long genres = list(IAPDatabaseType_Genre);
    CHECK_EQ(select_record(IAPDatabaseType_Genre, names_index(genres, "Podcast")), 0);
    const long hosts = count_of(IAPDatabaseType_Artist);
    lib_ram = true;
    expect_names(tag_artist, 0, -1, song_of(tag_genre, "Podcast"), -1, -1);
    CHECK(hosts > expected_n);
    CHECK_EQ(count_of(IAPDatabaseType_Artist), expected_n);
    lib_ram = false;
    reset();
    const long albums = list(IAPDatabaseType_Album);
    CHECK_EQ(select_record(IAPDatabaseType_Album, names_index(albums, "Show 0")), 0);
    const long episodes = count_of(IAPDatabaseType_Track);
    lib_ram = true;
    expect_album(song_of(tag_album, "Show 0"), -1, -1);
    CHECK(episodes > expected_n);
    CHECK_EQ(count_of(IAPDatabaseType_Track), expected_n);
}

/* the playlists' folder: the top's, then each folder's below it */
static const char *const playlist_files[] = {
    "Road.m3u8", "Mix.m3u", "Mix.m3u8", "Zeta.m3u", "._Road.m3u8",
    "Finder/A.m3u8", "Finder/B.m3u8", "Finder/Deep/D.m3u", "Other/C.m3u",
    "Other/notes.txt", "Empty/", "Third/E.m3u8",
};

static void make_playlists(const char *root)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/Playlists", root);
    mkdir(path, 0777);
    for (size_t i = 0; i < ARRAYLEN(playlist_files); i++)
    {
        snprintf(path, sizeof(path), "%s/Playlists/%s", root, playlist_files[i]);
        for (char *s = strchr(path + strlen(root) + 1, '/'); s; s = strchr(s + 1, '/'))
        {
            *s = '\0';
            mkdir(path, 0777);
            *s = '/';
        }
        if (path[strlen(path) - 1] == '/')
            continue;
        FILE *f = fopen(path, "w");
        CHECK(f != NULL);
        if (!f)
            continue;
        fprintf(f, "#EXTM3U\n");
        for (size_t k = 0; k < 3 + i * 4; k++)
            fprintf(f, "/Music/Album %03zu/01-%02zu Song %zu-%zu.mp3\n", i, k + 1, i, k);
        fclose(f);
    }
}

static void case_playlists(void)
{
    check_case = "playlists";
    out("== playlists\n");
    reset();
    file_change_note("/Playlists/Road.m3u8");
    struct cost before = cost_now();
    const long n = count_of(IAPDatabaseType_Playlist);
    const struct cost c = note_cost("the catalogue read", before);
    CHECK_EQ(c.opens, 2 + 4);
    CHECK_EQ(list(IAPDatabaseType_Playlist), n);
    CHECK_EQ(n, 8);
    static const char *const sorted[] = { "Finder/A", "Finder/B", "Mix", "Mix",
                                          "Other/C", "Road", "Third/E", "Zeta" };
    for (long i = 0; i < n && i < 8; i++)
        CHECK_EQ(strcmp(names_a[i], sorted[i]), 0);
    for (long p = 0; p < n; p++)
    {
        CHECK_EQ(select_record(IAPDatabaseType_Playlist, p), 0);
        before = cost_now();
        const long songs = list(IAPDatabaseType_Track);
        CHECK(songs >= 3);
        char what[64];
        snprintf(what, sizeof(what), "playlist %ld (%s), %ld songs", p, names_a[0], songs);
        note_cost(what, before);
        before = cost_now();
        CHECK_EQ(count_of(IAPDatabaseType_Track), songs);
        CHECK_EQ(cost_since(before).reads, 0);
    }
    /* a file changed: the catalogue and its counts read again */
    file_change_note("/Playlists/Road.m3u8");
    before = cost_now();
    CHECK_EQ(count_of(IAPDatabaseType_Playlist), n);
    CHECK(cost_since(before).opens > 0);
    CHECK_EQ(select_record(IAPDatabaseType_Playlist, 0), 0);
    before = cost_now();
    count_of(IAPDatabaseType_Track);
    CHECK(cost_since(before).reads > 0);
}

/** an accessory's numbers at their edges **/

/* the 32 bits a car may send for a song of a list of n: the list's edges,
   the int's and the wire's, 0xffffffff its "none" */
static uint32_t edges[7];
static void edges_of(uint32_t n)
{
    const uint32_t e[] = { 0, n - 1, n, 0x7fffffffu, 0x80000000u, 0xfffffffeu,
                           0xffffffffu };
    memcpy(edges, e, sizeof(edges));
}

/* PlayCurrentSelection of the song index: its ack's status */
static int play_at(uint32_t index)
{
    const uint8_t p[4] = { index >> 24, index >> 16, index >> 8, index };
    send(IAPLingoID_ExtendedInterface, IAPExtendedInterfaceCommandID_PlayCurrentSelection,
         p, sizeof(p));
    const int status = ack_of(next_reply());
    drain();
    return status;
}

/* the path of the song the queue has at place, "" for a place it hasn't */
static const char *queued(int place)
{
    return place >= 0 && place < q.amount && place < Q_SONGS ? q.song[place] : "";
}

/* and its title */
static const char *queued_title(int place)
{
    const char *path = queued(place);
    for (int i = 0; path[0] && i < lib_songs(); i++)
        if (!strcmp(lib_name(i, tag_filename), path))
            return lib_name(i, tag_title);
    return "";
}

/* A queue made for the list, of its n songs, and started at its song
   index if it has that one, else at its first: that place, among the
   songs */
static long check_new_queue(uint32_t index, long n)
{
    const long want = index < (uint32_t)n ? (long)index : 0;
    const int starts = q.starts;
    CHECK_EQ(play_at(index), 0);
    CHECK_EQ(q.starts, starts + 1);
    CHECK_EQ(q.amount, n);
    CHECK(q.start >= 0 && q.start < q.amount);
    CHECK_EQ(q.start, want);
    return want;
}

/* PlayCurrentSelection with no database: the queue as it is, of ten songs
   whose first is at the raw place 0, then 3; stopped, then playing */
static void play_queue_as_it_is(void)
{
    lib_usable = false;
    q.amount = 10;
    edges_of(10);
    static const int firsts[] = { 0, 3 };
    for (size_t f = 0; f < ARRAYLEN(firsts); f++)
    {
        q.first = firsts[f];
        for (size_t i = 0; i < ARRAYLEN(edges); i++)
        {
            const uint32_t v = edges[i];
            const bool in = v < 10;
            q.status = 0;
            int starts = q.starts;
            CHECK_EQ(play_at(v), 0);
            /* stopped, past the queue: from the raw place 0 */
            CHECK_EQ(q.starts, starts + 1);
            CHECK(q.start >= 0 && q.start < 10);
            CHECK_EQ(q.start, in ? (long)(v + firsts[f]) % 10 : 0);
            /* playing, past the queue: nothing moved */
            q.status = AUDIO_STATUS_PLAY;
            starts = q.starts;
            CHECK_EQ(play_at(v), 0);
            CHECK_EQ(q.starts, starts + (in ? 1 : 0));
            if (in)
                CHECK_EQ(q.start, (long)(v + firsts[f]) % 10);
        }
    }
    q.status = 0;
    q.first = 0;
    lib_usable = true;
}

/* a playlist's songs, from its file, then from its index ahead of it with
   its fifth song deleted since */
static void play_playlist(void)
{
    reset();
    const long n = list(IAPDatabaseType_Playlist);
    const int zeta = names_index(n, "Zeta");
    CHECK(zeta >= 0);
    CHECK_EQ(select_record(IAPDatabaseType_Playlist, zeta), 0);
    const long songs = count_of(IAPDatabaseType_Track);
    CHECK_EQ(songs, 15);
    edges_of(songs);
    for (size_t i = 0; i < ARRAYLEN(edges); i++)
    {
        const long k = check_new_queue(edges[i], songs);
        /* Zeta.m3u, the fourth file made: Album 003's */
        char path[96];
        snprintf(path, sizeof(path), "/Music/Album 003/01-%02ld Song 3-%ld.mp3", k + 1, k);
        CHECK_EQ(strcmp(queued(q.start), path), 0);
    }
    q.ahead = 12;
    q.gone = 4;
    edges_of(q.ahead);
    const uint32_t more[] = { q.gone, q.gone + 2 };
    for (size_t i = 0; i < ARRAYLEN(edges) + ARRAYLEN(more); i++)
    {
        const uint32_t v = i < ARRAYLEN(edges) ? edges[i] : more[i - ARRAYLEN(edges)];
        const int starts = q.starts;
        CHECK_EQ(play_at(v), 0);
        CHECK_EQ(q.starts, starts + 1);
        CHECK_EQ(q.amount, (long)q.ahead - 1);
        CHECK(q.start >= 0 && q.start < q.amount);
        /* the deleted one's place is its next song's */
        const uint32_t want = v >= q.ahead ? 0 : v == q.gone ? v + 1 : v;
        char path[96];
        snprintf(path, sizeof(path), "/Music/Ahead/%02u.mp3", (unsigned)want);
        CHECK_EQ(strcmp(queued(q.start), path), 0);
    }
    q.ahead = 0;
}

/* an album's songs, in its order; a genre's, in the walk's */
static void play_album_and_genre(void)
{
    reset();
    const long albums = count_of(IAPDatabaseType_Album);
    CHECK(albums > 2);
    CHECK_EQ(select_record(IAPDatabaseType_Album, 2), 0);
    long songs = count_of(IAPDatabaseType_Track);
    CHECK(songs > 1);
    CHECK_EQ(retrieve(IAPDatabaseType_Track, 0, 0xffffffffu, names_a), songs);
    edges_of(songs);
    for (size_t i = 0; i < ARRAYLEN(edges); i++)
    {
        const long want = check_new_queue(edges[i], songs);
        CHECK_EQ(strcmp(queued_title(q.start), names_a[want]), 0);
    }
    reset();
    const long genres = count_of(IAPDatabaseType_Genre);
    CHECK_EQ(retrieve(IAPDatabaseType_Genre, 0, 10, names_a), genres);
    CHECK_EQ(select_record(IAPDatabaseType_Genre, names_index(genres, "Genre 07")), 0);
    songs = count_of(IAPDatabaseType_Track);
    CHECK(songs > 1 && songs <= 1024);
    CHECK_EQ(retrieve(IAPDatabaseType_Track, 0, 0xffffffffu, names_a), songs);
    edges_of(songs);
    for (size_t i = 0; i < ARRAYLEN(edges); i++)
    {
        const long want = check_new_queue(edges[i], songs);
        CHECK_EQ(strcmp(queued_title(q.start), names_a[want]), 0);
    }
}

/* all of Music's songs, from the one chosen; one past them is none */
static void play_all_songs(void)
{
    reset();
    const long songs = count_of(IAPDatabaseType_Track);
    CHECK(songs > 128);
    CHECK_EQ(retrieve(IAPDatabaseType_Track, 0, 0xffffffffu, names_a), songs);
    edges_of(songs);
    for (size_t i = 0; i < ARRAYLEN(edges); i++)
    {
        const uint32_t v = edges[i];
        const uint32_t from = v == 0xffffffffu ? 0 : v;
        const int starts = q.starts;
        q.amount = 0; /* none queued: "none" is then Music's first */
        const int status = play_at(v);
        if (from >= (uint32_t)songs)
        {
            CHECK(status > 0);
            CHECK_EQ(q.starts, starts);
            continue;
        }
        CHECK_EQ(status, 0);
        CHECK_EQ(q.starts, starts + 1);
        CHECK_EQ(q.start, 0);
        CHECK_EQ(q.amount, MIN(songs - (long)from, 128));
        CHECK_EQ(strcmp(queued_title(0), names_a[from]), 0);
    }
}

/* PlayCurrentSelection's song, whatever 32 bits the car sends: a song of
   the list it is of, or none */
static void case_play_index(void)
{
    check_case = "PlayCurrentSelection's index";
    q.model = true;
    /* past the play guard of the car's identification */
    current_tick += 7 * HZ;
    play_queue_as_it_is();
    play_playlist();
    play_album_and_genre();
    play_all_songs();
    q.model = false;
    q.amount = 0;
}

/* SelectDBRecord of a genre's artist, the artists counted first as a car
   counts them: one of them, else one of every artist's, else refused; one
   past INT32_MAX refused with the genre's selection kept */
static void select_artist_edges(void)
{
    reset();
    const long all = count_of(IAPDatabaseType_Artist);
    const long genres = count_of(IAPDatabaseType_Genre);
    CHECK_EQ(retrieve(IAPDatabaseType_Genre, 0, 10, names_a), genres);
    const int g = names_index(genres, "Genre 07");
    CHECK(g >= 0);
    CHECK_EQ(select_record(IAPDatabaseType_Genre, g), 0);
    const long artists = count_of(IAPDatabaseType_Artist);
    CHECK(artists > 1);
    edges_of(artists);
    for (size_t i = 0; i < ARRAYLEN(edges); i++)
    {
        const uint32_t v = edges[i];
        const int status = select_record(IAPDatabaseType_Artist, v);
        if (v < (uint32_t)artists || v == 0xffffffffu)
        {
            /* chosen, or "none": the genre's artists again after it */
            CHECK_EQ(status, 0);
            if (v != 0xffffffffu)
                CHECK_EQ(select_record(IAPDatabaseType_Artist, 0xffffffffu), 0);
            CHECK_EQ(count_of(IAPDatabaseType_Artist), artists);
            continue;
        }
        CHECK_EQ(status == 0, v < (uint32_t)all);
        if (v > 0x7fffffffu)
        {
            CHECK_EQ(count_of(IAPDatabaseType_Artist), artists);
            continue;
        }
        /* past the genre's: one of every artist's, as for a car whose list
           wasn't the selection's, or none with the selection let go */
        CHECK_EQ(select_record(IAPDatabaseType_Genre, g), 0);
        CHECK_EQ(count_of(IAPDatabaseType_Artist), artists);
    }
}

/* Retrieve's start and count at their edges, start + count past 32 bits
   among them: the list's records, else refused */
static void retrieve_edges(uint8_t type)
{
    const long n = count_of(type);
    CHECK(n > 3);
    edges_of(n);
    for (size_t i = 0; i < ARRAYLEN(edges); i++)
    {
        const long got = retrieve_page(type, edges[i], 1, names_b);
        if (edges[i] < (uint32_t)n)
            CHECK_EQ(got, 1);
        else
            CHECK(got < 0);
    }
    static const uint32_t counts[] = { 0x7fffffffu, 0x80000000u, 0xfffffffeu, 0xffffffffu };
    for (size_t i = 0; i < ARRAYLEN(counts); i++)
    {
        CHECK_EQ(retrieve_page(type, (uint32_t)n - 3, counts[i], names_b), 3);
        CHECK(retrieve_page(type, (uint32_t)n, counts[i], names_b) < 0);
        CHECK(retrieve_page(type, 0xffffffffu, counts[i], names_b) < 0);
    }
    CHECK(retrieve_page(type, 0, 0, names_b) < 0);
}

/* the playing queue's song by its index: SetCurrentPlayingTrack, its title,
   its record without the database */
static void queue_edges(void)
{
    q.amount = 10;
    q.first = 3;
    q.status = 0;
    edges_of(10);
    for (size_t i = 0; i < ARRAYLEN(edges); i++)
    {
        const uint32_t v = edges[i];
        const bool in = v < 10;
        const uint8_t p[4] = { v >> 24, v >> 16, v >> 8, v };
        const int starts = q.starts;
        send(IAPLingoID_ExtendedInterface, IAPExtendedInterfaceCommandID_SetCurrentPlayingTrack,
             p, sizeof(p));
        const int status = ack_of(next_reply());
        drain();
        CHECK_EQ(status == 0, in);
        CHECK_EQ(q.starts, starts + (in ? 1 : 0));
        if (in)
            CHECK_EQ(q.start, (long)(v + 3) % 10);
        send(IAPLingoID_ExtendedInterface, IAPExtendedInterfaceCommandID_GetIndexedPlayingTrackTitle,
             p, sizeof(p));
        const struct reply *r = next_reply();
        CHECK_EQ(r && r->command == IAPExtendedInterfaceCommandID_ReturnIndexedPlayingTrackTitle, in);
        if (!in)
            CHECK(ack_of(r) > 0);
        drain();
    }
    lib_usable = false;
    reset();
    retrieve_edges(IAPDatabaseType_Track);
    lib_usable = true;
    q.amount = 0;
    q.first = 0;
}

/* SelectDBRecord of one of Music's songs, its list read: played from it */
static void select_song_edges(void)
{
    reset();
    const long songs = count_of(IAPDatabaseType_Track);
    CHECK_EQ(retrieve(IAPDatabaseType_Track, 0, 0xffffffffu, names_a), songs);
    edges_of(songs);
    for (size_t i = 0; i < ARRAYLEN(edges); i++)
    {
        const uint32_t v = edges[i];
        const int starts = q.starts;
        const int status = select_record(IAPDatabaseType_Track, v);
        if (v == 0xffffffffu)
        {
            CHECK_EQ(status, 0);
            CHECK_EQ(q.starts, starts);
            continue;
        }
        if (v >= (uint32_t)songs)
        {
            CHECK(status > 0);
            CHECK_EQ(q.starts, starts);
            continue;
        }
        CHECK_EQ(status, 0);
        CHECK_EQ(q.starts, starts + 1);
        CHECK_EQ(q.start, 0);
        CHECK_EQ(strcmp(queued_title(0), names_a[v]), 0);
    }
}

/* every other number a car sends for a record or a song, at its edges */
static void case_record_index(void)
{
    check_case = lib_spread ? "a record's index, read in passes" : "a record's index";
    q.model = true;
    current_tick += 7 * HZ;
    select_artist_edges();
    reset();
    retrieve_edges(IAPDatabaseType_Artist);
    retrieve_edges(IAPDatabaseType_Playlist);
    if (!lib_spread)
    {
        queue_edges();
        select_song_edges();
    }
    q.model = false;
    q.amount = 0;
}

int main(int argc, char **argv)
{
    const char *dir = NULL;
    for (int i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "--dump") && i + 1 < argc)
            dump = fopen(argv[++i], "w");
        else if (!strcmp(argv[i], "--costs") && i + 1 < argc)
            costs = fopen(argv[++i], "w");
        else
            dir = argv[i];
    }
    if (!dir)
    {
        fprintf(stderr, "test_iap_db [--dump <file>] [--costs <file>] <scratch folder>\n");
        return 2;
    }
    check_time_limit(120);
    mkdir(dir, 0777);
    simfs_root(dir);
    make_playlists(dir);
    strcpy((char *)global_settings.playlist_catalog_dir, "/Playlists");

    /* the lists, then the same with their names far apart in the files:
       artists' and albums' past what a walk keeps given once, read in
       passes */
    static const int spreads[] = { 0, 4096 };
    for (size_t sp = 0; sp < ARRAYLEN(spreads); sp++)
        for (int ram = 1; ram >= 0; ram--)
        {
            lib_ram = ram;
            lib_spread = spreads[sp];
            lib_make(12345, 60);
            section("=== names %d bytes apart at least, %s\n", lib_spread,
                    ram ? "memory" : "disk");
            open_session();
            case_top_lists();
            case_genre("Genre 07");
            case_genre("Genre 22");
            case_albums();
            case_composer_podcast();
            case_overlap();
            case_changes();
            if (ram && !lib_spread)
                case_playlists();
            close_session();
        }
    /* apart from the others: the earlier code makes one walk of the list */
    lib_ram = true;
    lib_spread = 4096;
    lib_make(12345, 60);
    section("=== a commit between walks, names %d bytes apart at least, memory\n",
            lib_spread);
    open_session();
    case_commit_between();
    close_session();
    /* a genre of 2,100 artists, each once, and the same in passes */
    static const int huge_spreads[] = { 0, 1024 };
    for (size_t sp = 0; sp < ARRAYLEN(huge_spreads); sp++)
        for (int ram = 1; ram >= 0; ram--)
        {
            lib_ram = ram;
            lib_spread = huge_spreads[sp];
            lib_make(777, 2100);
            section("=== huge, names %d bytes apart at least, %s\n", lib_spread,
                    ram ? "memory" : "disk");
            open_session();
            case_genre("Huge");
            close_session();
        }
    /* the database loaded into memory between requests, with the kinds
       read 0 off it as tagcache.c's are: apart from the dump and the
       costs, whose sections base and tree are compared by */
    FILE *const kept_dump = dump, *const kept_costs = costs;
    dump = costs = NULL;
    lib_kinds_ram_only = true;
    for (size_t sp = 0; sp < ARRAYLEN(spreads); sp++)
    {
        lib_ram = true;
        lib_spread = spreads[sp];
        lib_make(12345, 60);
        open_session();
        case_ram_load();
        close_session();
    }
    lib_kinds_ram_only = false;
    lib_ram = true;
    lib_spread = 0;
    /* an accessory's numbers at their edges: apart from the dump and the
       costs too */
    lib_make(12345, 60);
    open_session();
    case_play_index();
    close_session();
    for (size_t sp = 0; sp < ARRAYLEN(spreads); sp++)
    {
        lib_spread = spreads[sp];
        lib_make(12345, 60);
        open_session();
        case_record_index();
        close_session();
    }
    lib_spread = 0;
    case_restore_on_exit();
    dump = kept_dump;
    costs = kept_costs;
    if (dump)
        fclose(dump);
    if (costs)
        fclose(costs);
    return check_done("iap_db");
}
