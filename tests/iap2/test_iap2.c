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

/* iAP2 without a car: the test plays one against the link layer and the
 * control session (firmware/usbstack/iap2/link.c and control.c), as they
 * are, through HID reports. The library, the player and the port are
 * stand-ins. It goes through the probe, the link's SYN and its parameters,
 * the authentication with the iPod in the phone's place, identification,
 * power, now playing, the media library, Play with its guard, the car's
 * buttons and retransmission; then what a car asks for while the link is
 * full, which waits for room rather than being lost; then the covers at
 * each change of track, the song's own JPEG as it is or one made, through
 * artwork.c as it is, the playback buffer, ArtworkDB and the covers' reader
 * stood in for. */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

#include "system.h"
#include "kernel.h"
#include "lcd.h"
#include "metadata.h"
#include "itunesdb.h"
#include "usb_iap2.h"
#include "iap2.h"
#include "../lib/check.h"

long current_tick = 1000;

/* ---- the port and the memory -------------------------------------------- */

static struct iap2_link_mem link_mem;
static uint8_t report_buf[IAP2_REPORT_MAX];
static bool highspeed = true;
static bool verbose;

struct iap2_link_mem *iap2_link_mem(void) { return &link_mem; }
uint8_t *iap2_report_buf(void) { return report_buf; }
bool iap2_session_begin(void) { return true; }
void iap2_session_end(void) { }

/* the reports the iPod sent, one in flight at a time */
static uint8_t sent[IAP2_REPORT_MAX];
static size_t sent_len;
static bool in_flight;
static int reports_sent;

int iap2_port_send(const uint8_t *report, size_t len)
{
    CHECK(!in_flight);
    CHECK(len <= sizeof(sent));
    memcpy(sent, report, len);
    sent_len = len;
    in_flight = true;
    reports_sent++;
    return 0;
}

bool iap2_port_highspeed(void) { return highspeed; }
void iap2_port_tick_soon(long ticks) { (void)ticks; }
static int audio_switches;
static bool audio_now;
void iap2_port_audio(bool on) { audio_now = on; audio_switches++; }
/* the iAP sink's rate, as playback sets it */
static unsigned long sink_rate = 44100;
unsigned long iap2_port_rate(void) { return sink_rate; }
unsigned long iap2_device_id(void) { return 0x1234ABCD; }

/* the packets logged as the probe's, 00 EE as libiap logs it: in, and out */
static int probe_logged[2];

void iap2_log_packet(bool out, const uint8_t *p, size_t len)
{
    if (len == 2 && p[0] == 0x00 && p[1] == 0xEE)
        probe_logged[out]++;
}

/* lines saying a message was lost; the last lines, to look in */
static int dropped_lines;
static char log_lines[64][128];
static int log_n;

void iap2_log(const char *fmt, ...)
{
    char line[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (strstr(line, "dropped"))
        dropped_lines++;
    snprintf(log_lines[log_n++ % 64], sizeof(log_lines[0]), "%s", line);
    if (verbose)
        puts(line);
}

/* a line logged among the last since the mark, with this in it */
static bool logged_since(int mark, const char *what)
{
    for (int i = MAX(mark, log_n - 64); i < log_n; i++)
        if (strstr(log_lines[i % 64], what))
            return true;
    return false;
}

/* ---- the library and the player ----------------------------------------- */

#define TRACKS 300
static uint64_t track_key(int n) { return 0x1000000000000000ull + n * 7919; }

int iap2_lib_slots(void) { return TRACKS; }

bool iap2_lib_track(int n, struct iap2_track *t)
{
    static char title[32];
    memset(t, 0, sizeof(*t));
    if (n < 0 || n >= TRACKS)
        return false;
    snprintf(title, sizeof(title), "Song %d", n);
    t->key = track_key(n);
    t->title = title;
    t->album = "An Album";
    t->artist = "An Artist";
    t->album_id = 11;
    t->artist_id = 12;
    t->length = 180000 + n;
    t->tracknum = n % 12 + 1;
    return true;
}

/* 0: no table yet */
static uint32_t lib_revision = 4242;
uint32_t iap2_lib_revision(void) { return lib_revision; }

static int played_keys = -1;
static uint64_t played_first;
static uint32_t played_start;

bool iap2_lib_play_keys(const uint8_t *keys, size_t n, uint32_t start)
{
    played_keys = n;
    played_first = 0;
    for (int b = 0; b < 8; b++)
        played_first = played_first << 8 | keys[b];
    played_start = start;
    return true;
}

static struct iap2_list lists[2] = {
    { 0x504C000000000001ull, "Road Trip", 3 },
    { 0x504C000000000002ull, "Morning", 2 },
};
int iap2_lib_playlists(const struct iap2_list **all)
{
    if (all)
        *all = lists;
    return 2;
}
/* 0 past the list's count, as library.c's */
uint64_t iap2_lib_list_key(const struct iap2_list *l, uint32_t i)
{
    return i < l->count ? track_key((l - lists) * 10 + i) : 0;
}
/* one more at each of the table's rebuilds */
static uint32_t lib_gen = 1;
uint32_t iap2_lib_table_gen(void) { return lib_gen; }

static uint32_t path_hash_of(const char *p)
{
    uint32_t h = 2166136261u;
    while (*p)
        h = (h ^ (uint8_t)*p++) * 16777619u;
    return h;
}

static int state = 1;
static uint32_t elapsed = 5000;
static uint32_t now_hash = 77;  /* another for another track */
bool iap2_player_now(struct iap2_now *np)
{
    memset(np, 0, sizeof(*np));
    np->key = track_key(7);
    np->hash = now_hash;
    np->title = "Song 7";
    np->album = "An Album";
    np->artist = "An Artist";
    np->length = 180007;
    np->elapsed = elapsed;
    np->tracknum = 8;
    return true;
}
int iap2_player_state(void) { return state; }
int iap2_player_queue_index(void) { return 6; }
int iap2_player_queue_count(void) { return 12; }
int iap2_player_shuffle(void) { return 0; }
int iap2_player_repeat(void) { return 0; }
static bool next_follows = true;
static uint32_t change_lead;
static int disk_wakes;
bool iap2_player_next_follows(void) { return next_follows; }
uint32_t iap2_player_change_lead(void) { return change_lead; }
int iap2_player_wake_disk(void) { disk_wakes++; return 1; }
static uint16_t pressed[16];
static int presses;
void iap2_player_press(uint16_t usage)
{
    if (presses < 16)
        pressed[presses] = usage;
    presses++;
}
static long seeked = -1;
void iap2_player_seek(uint32_t ms) { seeked = ms; }
void iap2_player_identified(void) { }
static int resumes, autoplays;
void iap2_player_resume(void) { resumes++; }
void iap2_player_autoplay(void) { autoplays++; }
void iap2_player_name(char *buf, size_t size) { snprintf(buf, size, "Sergei's iPod"); }
int iap2_player_charging(void) { return 1; }
int iap2_player_battery(void) { return 80; }

/* ---- the covers: the playing track, the playback buffer, ArtworkDB ------ */

/* the playing track, as audio_current_track() and audio_peek_track() give
 * it, its path a file the test writes; the reader's copy */
static struct mp3entry now_id3, reader_id3;
struct mp3entry *iap2_reader_id3(void) { return &reader_id3; }
struct mp3entry *audio_current_track(void) { return &now_id3; }
bool audio_peek_track(struct mp3entry *id3, int offset)
{
    if (offset != 0 || !now_id3.path[0])
        return false;
    *id3 = now_id3;
    return true;
}
void yield(void) { }

/* the cover's room in the reserved block, and the files artwork.c opens,
 * counted to see each closed */
static struct iap2_cover_mem cover_mem;
struct iap2_cover_mem *iap2_cover_mem(void) { return &cover_mem; }
void iap2_port_wake(void) { }
static int open_files;
#undef open
#undef close
int test_open(const char *path, int flags, ...)
{
    const int fd = open(path, flags);
    if (fd >= 0)
        open_files++;
    return fd;
}
int test_close(int fd)
{
    open_files--;
    return close(fd);
}

/* ArtworkDB: the playing song's frame and large frame, if it has them */
static bool art_found, large_found;
bool itunesdb_find_track_art(const struct mp3entry *id3, const char *path,
                             struct itunesdb_art *art)
{
    (void)id3; (void)path;
    memset(art, 0, sizeof(*art));
    art->width = art->height = 200;
    return art_found;
}
bool itunesdb_find_large_of(const char *path, const struct itunesdb_art *art,
                            struct itunesdb_large_art *large)
{
    (void)path; (void)art;
    memset(large, 0, sizeof(*large));
    large->width = large->height = large->pitch = 240;
    return large_found;
}
/* rows y on of a w by h picture: a gradient, red across, green down */
static void fill_rows(fb_data *px, int w, int h, int y, int rows)
{
    for (int r = 0; r < rows; r++)
        for (int x = 0; x < w; x++)
            px[r * w + x] = (x * 31 / w) << 11 | ((y + r) * 63 / h) << 5 | 7;
}
/* the large frame's band from this row on noise, as itunesdb.c finds it
 * (cover_noise.h); -1 for none */
static int large_noise_at = -1;
int itunesdb_load_large_art_rows(const struct itunesdb_large_art *art,
                                 int y, int rows, void *pixels)
{
    if (large_noise_at >= 0 && y + rows > large_noise_at)
        return -1;
    fill_rows(pixels, art->width, art->height, y, rows);
    return art->width * rows * 2;
}
int itunesdb_load_art_rows(const struct itunesdb_art *art, int y, int rows,
                           void *pixels)
{
    fill_rows(pixels, art->width, art->height, y, rows);
    return art->width * rows * 2;
}

/* the largest picture the buffer holds of the playing track, if any */
static fb_data buffer_px[64 * 48];
static struct bitmap buffer_bmp = { 64, 48, (unsigned char *)buffer_px };
static bool buffer_has;
struct bitmap *playback_largest_art_at(int offset, const char *path)
{
    return buffer_has && offset == 0 && !strcmp(path, now_id3.path)
           ? &buffer_bmp : NULL;
}

/* the covers' reader, as album_header.c's thread: started, and running
 * its steps until it has none, at once, or not before the time the test
 * holds it to, as a disk would at a change of track */
static bool reader_on;
static long reader_hold;
static void run_reader(void)
{
    if (!reader_on || TIME_BEFORE(current_tick, reader_hold))
        return;
    while (iap2_cover_to_read())
        iap2_cover_read();
    reader_on = false;
}
static int reader_starts;
bool album_header_reader_start_beside(void)
{
    reader_starts++;
    reader_on = true;
    run_reader();
    return true;
}
/* a plugin running, which the reader is held from a car's cover for */
static bool plugin_held;
bool album_header_reader_held(void) { return plugin_held; }
void iap2_jobs_reset(void) { }

/* ---- the car's side ----------------------------------------------------- */

static uint8_t sum_neg(const uint8_t *b, size_t n)
{
    uint8_t s = 0;
    while (n--)
        s += *b++;
    return -s;
}

/* the packets the iPod sent, reassembled from its reports */
struct packet {
    uint8_t control, seq, ack, session;
    uint8_t payload[4200];
    size_t len;
};
static struct packet got[400];
static int got_n;
static uint8_t asm_buf[9000];
static size_t asm_len;
static bool echo_seen;

static void take_report(void)
{
    const uint8_t lc = sent[1];
    const size_t n = sent_len - 2;
    if (!(lc & 0x01))
        asm_len = 0;
    memcpy(asm_buf + asm_len, sent + 2, n);
    asm_len += n;
    if (lc & 0x02)
        return;
    /* a whole one: the echo, or a packet and its padding */
    if (asm_len >= 6 && !memcmp(asm_buf, "\xFF\x55\x02\x00\xEE\x10", 6))
    {
        echo_seen = true;
        return;
    }
    CHECK(asm_len >= 9);
    CHECK_EQ(asm_buf[0], 0xFF);
    CHECK_EQ(asm_buf[1], 0x5A);
    CHECK_EQ(sum_neg(asm_buf, 9), 0);
    const size_t len = asm_buf[2] << 8 | asm_buf[3];
    CHECK(len <= asm_len);
    if (got_n >= (int)ARRAYLEN(got))
        return;
    struct packet *p = &got[got_n++];
    p->control = asm_buf[4];
    p->seq = asm_buf[5];
    p->ack = asm_buf[6];
    p->session = asm_buf[7];
    p->len = len > 9 ? len - 10 : 0;
    if (p->len)
    {
        CHECK_EQ(sum_neg(asm_buf + 9, p->len + 1), 0);
        memcpy(p->payload, asm_buf + 9, p->len);
    }
}

/* the endpoint taking every report the iPod has queued */
static void drain(void)
{
    while (in_flight)
    {
        in_flight = false;
        take_report();
        iap2_link_sent();
    }
}

static int max_report = 0x3F;  /* the car's reports' data, from the link byte */

/* a packet from the car, in as many reports as it takes */
static void car_send(const uint8_t *data, size_t len)
{
    size_t off = 0;
    do
    {
        uint8_t r[0x100];
        const size_t take = MIN(len - off, (size_t)max_report - 1);
        memset(r, 0, sizeof(r));
        r[0] = 0x15;
        r[1] = (off ? 0x01 : 0) | (off + take < len ? 0x02 : 0);
        memcpy(r + 2, data + off, take);
        off += take;
        /* padded to the report's size, as a car does */
        CHECK(iap2_link_report(r, 2 + max_report - 1));
        drain();
    } while (off < len);
}

static uint8_t car_seq = 0x2A, car_ack;
static uint8_t ctl_session = 10, file_session = 11;
/* A car whose link retransmits acknowledges what it is sent, else the
 * iPod's window fills and it sends its packets again, then gives the link
 * up: the test's car does so after each of its own and at each tick */
static bool car_acks;

static void car_packet(uint8_t control, uint8_t session, const uint8_t *payload,
                       size_t n, bool next_seq);

static void settle(void)
{
    for (int i = 0; car_acks && got_n && i < 64; i++)
    {
        if (car_ack == got[got_n - 1].seq)
            return;
        car_ack = got[got_n - 1].seq;
        car_packet(0x40, 0, NULL, 0, false);
    }
}

static void car_packet(uint8_t control, uint8_t session, const uint8_t *payload,
                       size_t n, bool next_seq)
{
    uint8_t p[9000];
    const size_t len = 9 + (n ? n + 1 : 0);
    if (next_seq)
        car_seq++;
    p[0] = 0xFF; p[1] = 0x5A; p[2] = len >> 8; p[3] = len;
    p[4] = control; p[5] = car_seq; p[6] = car_ack; p[7] = session;
    p[8] = sum_neg(p, 8);
    if (n)
    {
        memcpy(p + 9, payload, n);
        p[9 + n] = sum_neg(payload, n);
    }
    car_send(p, len);
}

/* a control message, ACKing what the iPod sent last */
static void car_message(uint16_t id, const uint8_t *params, size_t n)
{
    uint8_t m[8192];
    m[0] = 0x40; m[1] = 0x40; m[2] = (6 + n) >> 8; m[3] = 6 + n;
    m[4] = id >> 8; m[5] = id;
    memcpy(m + 6, params, n);
    if (got_n)
        car_ack = got[got_n - 1].seq;
    car_packet(0x40, ctl_session, m, 6 + n, true);
    settle();
}

static size_t put_param(uint8_t *b, uint16_t id, const void *data, size_t n)
{
    b[0] = (4 + n) >> 8; b[1] = 4 + n; b[2] = id >> 8; b[3] = id;
    memcpy(b + 4, data, n);
    return 4 + n;
}

/* the control messages the iPod sent since mark, by ID */
static int find_message(int from, uint16_t id, const uint8_t **params,
                        size_t *n)
{
    for (int i = from; i < got_n; i++)
    {
        const struct packet *p = &got[i];
        if (p->session != ctl_session || p->len < 6)
            continue;
        if ((p->payload[4] << 8 | p->payload[5]) == id)
        {
            if (params)
                *params = p->payload + 6;
            if (n)
                *n = p->len - 6;
            return i;
        }
    }
    return -1;
}

static int count_messages(int from, uint16_t id)
{
    int n = 0;
    for (int i = from; (i = find_message(i, id, NULL, NULL)) >= 0; i++)
        n++;
    return n;
}

static const uint8_t *param_of(const uint8_t *p, size_t n, uint16_t id,
                               size_t *len)
{
    size_t off = 0;
    while (off + 4 <= n)
    {
        const size_t pl = p[off] << 8 | p[off + 1];
        if (pl < 4 || off + pl > n)
            return NULL;
        if ((p[off + 2] << 8 | p[off + 3]) == id)
        {
            *len = pl - 4;
            return p + off + 4;
        }
        off += pl;
    }
    return NULL;
}

static void tick_for(long ticks)
{
    for (long i = 0; i < ticks; i++)
    {
        current_tick++;
        run_reader();
        iap2_link_tick();
        drain();
        settle();
    }
}

/* ---- the session ------------------------------------------------------- */

/* the car's SYN, as connect_car() sent it, and the longest packet it takes */
static uint8_t syn[16];
static uint16_t syn_max = 1024;

/* A car through the probe, the link's SYN with its window and timeouts,
 * authentication and identification, acknowledging all it is sent */
static void connect_car(uint8_t window, uint8_t retries, uint16_t rto_ms,
                        uint16_t cack_ms)
{
    got_n = 0;
    car_acks = retries != 0;
    echo_seen = false;
    reports_sent = 0;
    car_seq = 0x2A;
    car_ack = 0;
    iap2_link_connect();

    /* before the probe, every report is libiap's */
    uint8_t r[16] = {0x15, 0x00, 0xFF, 0x55, 0x04, 0x00, 0x02, 0x00, 0x00};
    CHECK(!iap2_link_report(r, sizeof(r)));
    CHECK(!iap2_link_seen());

    /* the probe, echoed; both in the log as Standard logs the probe */
    const uint8_t probe[] = {0x15, 0x00, 0xFF, 0x55, 0x02, 0x00, 0xEE, 0x10,
                             0, 0, 0, 0};
    memset(probe_logged, 0, sizeof(probe_logged));
    CHECK(iap2_link_report(probe, sizeof(probe)));
    drain();
    CHECK(echo_seen);
    CHECK(iap2_link_seen());
    CHECK_EQ(probe_logged[0], 1);
    CHECK_EQ(probe_logged[1], 1);

    /* the SYN: the window, 1024 bytes, the timeouts, the sessions */
    const uint8_t syn_now[] = {1, window, syn_max >> 8, syn_max & 0xff,
                               rto_ms >> 8, rto_ms,
                               cack_ms >> 8, cack_ms, retries, 3,
                               ctl_session, 0, 1, file_session, 1, 1};
    memcpy(syn, syn_now, sizeof(syn));
    car_packet(0x80, 0, syn, sizeof(syn), false);
    CHECK_EQ(got_n, 1);
    CHECK_EQ(got[0].control, 0xC0);
    CHECK_EQ(got[0].ack, car_seq);
    CHECK_EQ(got[0].len, sizeof(syn));
    /* the car's parameters echoed, the window 0x7F to one that retransmits */
    CHECK_EQ(got[0].payload[1], retries ? 0x7F : window);
    CHECK(!memcmp(got[0].payload + 2, syn + 2, sizeof(syn) - 2));

    /* the car's ACK of the SYN+ACK: the link up, the certificate asked for */
    car_ack = got[0].seq;
    car_packet(0x40, 0, NULL, 0, false);
    CHECK(find_message(0, 0xAA00, NULL, NULL) >= 0);

    /* the certificate, of 600 bytes: a challenge of 32 */
    uint8_t cert[700];
    memset(cert, 0x5C, sizeof(cert));
    uint8_t params[2048];
    size_t pn = put_param(params, 0, cert, 600);
    int mark = got_n;
    car_message(0xAA01, params, pn);
    const uint8_t *v;
    size_t vn;
    int at = find_message(mark, 0xAA02, &v, &vn);
    CHECK(at >= 0);
    const uint8_t *ch = at >= 0 ? param_of(v, vn, 0, &vn) : NULL;
    CHECK(ch != NULL);
    CHECK_EQ(vn, 32);

    /* the answer: taken 20 ms on, without a look */
    mark = got_n;
    pn = put_param(params, 0, cert, 64);
    car_message(0xAA03, params, pn);
    CHECK_EQ(find_message(mark, 0xAA05, NULL, NULL), -1);
    tick_for(3);
    CHECK(find_message(mark, 0xAA05, NULL, NULL) >= 0);
    CHECK(find_message(mark, 0x1D00, NULL, NULL) >= 0);

    /* identification: the messages it takes, 30 ms on accepted, then the
     * UUID, the language and the name */
    uint8_t takes[] = {0x4E, 0x0C, 0x4E, 0x0A, 0x4E, 0x09, 0x43, 0x00,
                       0x50, 0x01, 0x4C, 0x04};
    uint8_t sends[] = {0x50, 0x00, 0x4C, 0x03, 0x68, 0x00};
    pn = put_param(params, 6, sends, sizeof(sends));
    pn += put_param(params + pn, 7, takes, sizeof(takes));
    mark = got_n;
    car_message(0x1D01, params, pn);
    tick_for(4);
    CHECK(find_message(mark, 0x1D02, NULL, NULL) >= 0);
    at = find_message(mark, 0x4E0C, &v, &vn);
    CHECK(at >= 0);
    const uint8_t *uuid = at >= 0 ? param_of(v, vn, 0, &vn) : NULL;
    CHECK(uuid && vn == 37 && !memcmp(uuid + 24, "1234ABCD0001", 12));
    CHECK(find_message(mark, 0x4E0A, NULL, NULL) >= 0);
    at = find_message(mark, 0x4E09, &v, &vn);
    const uint8_t *name = at >= 0 ? param_of(v, vn, 0, &vn) : NULL;
    CHECK(name && !strcmp((const char *)name, "Sergei's iPod"));
}

static void session(uint8_t retries, uint16_t rto_ms, uint16_t cack_ms)
{
    uint8_t params[2048];
    const uint8_t *v;
    size_t vn, pn;
    int mark, at;

    connect_car(4, retries, rto_ms, cack_ms);

    /* the car's choice of songs at once after identification is not taken;
     * its plain Play is, resuming in place */
    uint8_t keys[16], play[64];
    for (int b = 0; b < 8; b++)
    {
        keys[b] = track_key(3) >> (56 - 8 * b);
        keys[8 + b] = track_key(4) >> (56 - 8 * b);
    }
    size_t play_n = put_param(play, 0, keys, 16);
    const uint8_t start[4] = {0, 0, 0, 1};
    play_n += put_param(play + play_n, 1, start, 4);
    played_keys = -1;
    car_message(0x4C07, play, play_n);
    CHECK_EQ(played_keys, -1);
    state = 2;
    resumes = 0;
    car_message(0x4C06, NULL, 0);
    CHECK_EQ(resumes, 1);
    state = 1;

    /* power: the five attributes asked for, a message each */
    pn = 0;
    for (uint16_t a = 0; a < 7; a++)
        if (a != 2 && a != 3)
            pn += put_param(params + pn, a, NULL, 0);
    mark = got_n;
    car_message(0xAE00, params, pn);
    CHECK_EQ(count_messages(mark, 0xAE01), 5);

    /* USB audio: the sink taken, its rate 44.1 kHz as index 7, the music
     * resumed as iAP1's at a session's start; then a 48 kHz track: told
     * again, index 8, at the next tick */
    mark = got_n;
    autoplays = 0;
    sink_rate = 44100;
    car_message(0xDA00, NULL, 0);
    CHECK(audio_now);
    CHECK_EQ(autoplays, 1);
    at = find_message(mark, 0xDA01, &v, &vn);
    const uint8_t *rate = at >= 0 ? param_of(v, vn, 0, &vn) : NULL;
    CHECK(rate && vn == 1 && rate[0] == 7);
    mark = got_n;
    sink_rate = 48000;
    tick_for(1);
    at = find_message(mark, 0xDA01, &v, &vn);
    rate = at >= 0 ? param_of(v, vn, 0, &vn) : NULL;
    CHECK(rate && vn == 1 && rate[0] == 8);
    mark = got_n;
    tick_for(2);
    CHECK_EQ(find_message(mark, 0xDA01, NULL, NULL), -1);

    /* now playing: the attributes asked for, then the position twice a
     * second while playing */
    uint8_t media[64], playback[64];
    size_t mn = 0, bn = 0;
    const uint16_t mi[] = {0, 1, 4, 6, 0x0C};
    for (size_t i = 0; i < (size_t)ARRAYLEN(mi); i++)
        mn += put_param(media + mn, mi[i], NULL, 0);
    for (uint16_t a = 0; a < 4; a++)
        bn += put_param(playback + bn, a, NULL, 0);
    pn = put_param(params, 0, media, mn);
    pn += put_param(params + pn, 1, playback, bn);
    mark = got_n;
    car_message(0x5000, params, pn);
    at = find_message(mark, 0x5001, &v, &vn);
    CHECK(at >= 0);
    const uint8_t *g = at >= 0 ? param_of(v, vn, 0, &vn) : NULL;
    CHECK(g != NULL);
    size_t tn;
    const uint8_t *title = g ? param_of(g, vn, 1, &tn) : NULL;
    CHECK(title && !strcmp((const char *)title, "Song 7"));
    mark = got_n;
    elapsed += 1000;
    tick_for(110);
    CHECK(count_messages(mark, 0x5001) >= 2);

    /* the library: its information, then every track and the playlists */
    mark = got_n;
    car_message(0x4C00, NULL, 0);
    CHECK(find_message(mark, 0x4C01, NULL, NULL) >= 0);
    uint8_t props[64];
    size_t prn = 0;
    for (uint16_t a = 0; a < 8; a++)
        prn += put_param(props + prn, a, NULL, 0);
    pn = put_param(params, 0, "x", 2);
    pn += put_param(params + pn, 2, props, prn);
    mark = got_n;
    car_message(0x4C03, params, pn);
    /* the car acknowledges as it reads, and the link has room again */
    for (int i = 0; i < 400 && got_n < (int)ARRAYLEN(got); i++)
    {
        car_ack = got[got_n - 1].seq;
        car_packet(0x40, 0, NULL, 0, false);
        tick_for(1);
    }
    int items = 0, last_update = -1;
    bool done = false;
    for (int i = mark; (i = find_message(i, 0x4C04, &v, &vn)) >= 0; i++)
    {
        last_update = i;
        size_t off = 0;
        while (off + 4 <= vn)
        {
            const size_t pl = v[off] << 8 | v[off + 1];
            const uint16_t id = v[off + 2] << 8 | v[off + 3];
            if (pl < 4)
                break;
            if (id == 2)
                items++;
            if (id == 7 && v[off + 4] == 100)
                done = true;
            off += pl;
        }
    }
    CHECK(last_update >= 0);
    CHECK_EQ(items, TRACKS);
    CHECK(done);
    /* the playlists' tracks as file transfers: set up, the car says go */
    int setups = 0;
    for (int i = mark; i < got_n; i++)
        if (got[i].session == file_session && got[i].len >= 2
            && got[i].payload[1] == 0x04)
            setups++;
    CHECK(setups >= 1);

    /* Play six seconds after identification, past the guard: it plays */
    tick_for(600);
    played_keys = -1;
    car_message(0x4C07, play, play_n);
    CHECK_EQ(played_keys, 2);
    CHECK(played_first == track_key(3));
    CHECK_EQ(played_start, 1);

    /* the car's buttons: a consumer page descriptor, play/pause and next */
    const uint8_t desc[] = {
        0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x15, 0x00, 0x25, 0x01,
        0x75, 0x01, 0x95, 0x02, 0x09, 0xCD, 0x09, 0xB5, 0x81, 0x02,
        0x95, 0x06, 0x81, 0x03, 0xC0,
    };
    const uint8_t c2[2] = {0, 1};
    pn = put_param(params, 0, c2, 2);
    pn += put_param(params + pn, 4, desc, sizeof(desc));
    car_message(0x6800, params, pn);
    presses = 0;
    uint8_t rep = 0x01;
    pn = put_param(params, 0, c2, 2);
    pn += put_param(params + pn, 1, &rep, 1);
    car_message(0x6802, params, pn);
    rep = 0x00;
    pn = put_param(params, 0, c2, 2);
    pn += put_param(params + pn, 1, &rep, 1);
    car_message(0x6802, params, pn);
    rep = 0x02;
    pn = put_param(params, 0, c2, 2);
    pn += put_param(params + pn, 1, &rep, 1);
    car_message(0x6802, params, pn);
    CHECK_EQ(presses, 2);
    CHECK_EQ(pressed[0], 0xCD);
    CHECK_EQ(pressed[1], 0xB5);

    /* a seek from the car's progress bar */
    uint8_t pos[4] = {0, 0, 0x75, 0x30};
    pn = put_param(params, 0, pos, 4);
    car_message(0x5003, params, pn);
    CHECK_EQ(seeked, 30000);

    /* a packet with a bad checksum is dropped, the next one taken */
    {
        uint8_t m[] = {0x40, 0x40, 0x00, 0x06, 0xDA, 0x02, 0x00};
        uint8_t p[32];
        const size_t len = 9 + 6 + 1;
        car_seq++;
        p[0] = 0xFF; p[1] = 0x5A; p[2] = 0; p[3] = len; p[4] = 0x40;
        p[5] = car_seq; p[6] = car_ack; p[7] = ctl_session;
        p[8] = sum_neg(p, 8);
        memcpy(p + 9, m, 6);
        p[15] = sum_neg(m, 6) + 1;
        car_send(p, len);
        CHECK(audio_now);
        /* a car that retransmits sends that packet again; one that doesn't
         * goes on with the next, which the iPod takes over the gap */
        if (retries)
            car_seq--;
        car_message(0xDA02, NULL, 0);
        CHECK(!audio_now);
    }

    /* a packet lost on the way, never received: a car that never
     * retransmits goes on, and its next is taken; for one that does, the
     * next is out of order and dropped until it sends the lost one again */
    {
        car_seq++;          /* the lost one */
        car_message(0xDA00, NULL, 0);
        CHECK_EQ(audio_now, !retries);
        if (retries)
        {
            car_seq -= 2;   /* the lost one, sent again, then the next */
            car_message(0x6803, NULL, 0);
            car_message(0xDA00, NULL, 0);
            CHECK(audio_now);
        }
        car_message(0xDA02, NULL, 0);
        CHECK(!audio_now);
    }

    /* retransmission: the car stops acknowledging, and a car that gives
     * retries sees the packet again after its timeout; one that gives none
     * never does */
    car_acks = false;
    mark = got_n;
    car_message(0x4C00, NULL, 0);
    const int first = find_message(mark, 0x4C01, NULL, NULL);
    CHECK(first >= 0);
    const int before = got_n;
    tick_for(rto_ms / 10 + 20);
    int again = 0;
    for (int i = before; i < got_n; i++)
        if (first >= 0 && got[i].seq == got[first].seq && got[i].len)
            again++;
    if (retries)
        CHECK(again >= 1);
    else
        CHECK_EQ(again, 0);

    /* a RST, and the link is down: a new SYN brings it back */
    car_packet(0x10, 0, NULL, 0, false);
    mark = got_n;
    car_packet(0x80, 0, syn, sizeof(syn), false);
    CHECK_EQ(got[mark].control, 0xC0);
}

/* ---- a full link -------------------------------------------------------- */

/* A control message that acknowledges nothing new, as from a car that reads
 * its link late */
static void car_quiet(uint16_t id, const uint8_t *params, size_t n)
{
    uint8_t m[2048];
    m[0] = 0x40; m[1] = 0x40; m[2] = (6 + n) >> 8; m[3] = 6 + n;
    m[4] = id >> 8; m[5] = id;
    memcpy(m + 6, params, n);
    car_packet(0x40, ctl_session, m, 6 + n, true);
}

/* a file transfer's packet from the car, as quiet */
static void car_file_quiet(uint8_t id, uint8_t op)
{
    const uint8_t b[2] = {id, op};
    car_packet(0x40, file_session, b, 2, true);
}

/* the car acknowledging all it has been sent, a tick after each time */
static void car_catch_up(int rounds)
{
    for (int i = 0; i < rounds; i++)
    {
        car_ack = got[got_n - 1].seq;
        car_packet(0x40, 0, NULL, 0, false);
        tick_for(1);
    }
}

/* the library's information asked for until that many slots are free */
static void fill_link(size_t leave)
{
    for (int i = 0; i < 16 && iap2_room() > leave; i++)
        car_quiet(0x4C00, NULL, 0);
    CHECK_EQ(iap2_room(), leave);
}

/* the first packet from from on that carries data with that sequence
 * number, or -1 */
static int by_seq(int from, uint8_t seq)
{
    for (int i = from; i < got_n; i++)
        if (got[i].seq == seq && got[i].len)
            return i;
    return -1;
}

static uint16_t message_id(int i)
{
    return i < 0 || got[i].session != ctl_session || got[i].len < 6 ? 0
           : got[i].payload[4] << 8 | got[i].payload[5];
}

/* a file transfer's packet [id, op], or -1 */
static int find_file(int from, uint8_t id, uint8_t op)
{
    for (int i = from; i < got_n; i++)
        if (got[i].session == file_session && got[i].len >= 2
            && got[i].payload[0] == id && got[i].payload[1] == op)
            return i;
    return -1;
}

/* a file transfer's setup, of a cover (type 2), or -1 */
static int find_cover_setup(int from, uint8_t not_id)
{
    for (int i = from; i < got_n; i++)
        if (got[i].session == file_session && got[i].len >= 12
            && got[i].payload[1] == 0x04 && got[i].payload[11] == 2
            && got[i].payload[0] != not_id)
            return i;
    return -1;
}

static size_t library_props(uint8_t *params, const char *revision)
{
    uint8_t props[64];
    size_t prn = 0, pn = 0;
    for (uint16_t a = 0; a < 8; a++)
        prn += put_param(props + prn, a, NULL, 0);
    if (revision)
        pn = put_param(params, 1, revision, strlen(revision) + 1);
    return pn + put_param(params + pn, 2, props, prn);
}

/* The Honda Civic's case: a car with a window of 5 that retransmits asks
 * for the battery while the library's first updates fill the link, and for
 * more besides. Each answer waits and comes as the car acknowledges, in the
 * order asked and the five in an iPhone's, ahead of the library's next
 * updates; none is dropped. */
static void full_link_answers(void)
{
    uint8_t params[256];
    size_t pn, vn;
    const uint8_t *v;

    connect_car(5, 3, 1000, 0);
    car_acks = false;
    dropped_lines = 0;
    CHECK_EQ(iap2_room(), IAP2_SLOTS);

    /* the library: its two flags, then updates while two slots are spare */
    pn = library_props(params, NULL);
    car_quiet(0x4C03, params, pn);
    CHECK_EQ(iap2_room(), 2);
    fill_link(0);

    /* the battery, the power source, Bluetooth, the library's information
     * and USB audio, asked for while the link is full: none goes yet */
    const int mark = got_n;
    pn = 0;
    const uint16_t attrs[] = {0, 1, 4, 5, 6};
    for (size_t i = 0; i < ARRAYLEN(attrs); i++)
        pn += put_param(params + pn, attrs[i], NULL, 0);
    car_quiet(0xAE00, params, pn);
    const uint8_t ma[2] = {0x03, 0xE8};
    pn = put_param(params, 0, ma, 2);
    car_quiet(0xAE03, params, pn);
    const uint8_t component[2] = {0, 2};
    pn = put_param(params, 0, component, 2);
    car_quiet(0x4E03, params, pn);
    car_quiet(0x4C00, NULL, 0);
    sink_rate = 44100;
    car_quiet(0xDA00, NULL, 0);
    CHECK(audio_now);
    /* CarPlayAvailability, 50 ms after the power source */
    tick_for(10);
    CHECK_EQ(got_n, mark);
    CHECK_EQ(iap2_room(), 0);
    CHECK_EQ(dropped_lines, 0);

    /* the car reads on: each in the order owed, one after another */
    car_catch_up(40);
    const int first = find_message(mark, 0xAE01, &v, &vn);
    CHECK(first >= 0);
    if (first < 0)
        return;
    static const uint16_t order[] = {0xAE01, 0xAE01, 0xAE01, 0xAE01, 0xAE01,
                                     0x4E04, 0x4C01, 0x4300};
    static const uint8_t power[5][2] = {{4, 1}, {5, 1}, {0, 0}, {1, 1},
                                        {6, 0}};
    int last = first;
    for (size_t k = 0; k < ARRAYLEN(order); k++)
    {
        const int i = by_seq(mark, got[first].seq + k);
        CHECK_EQ(message_id(i), order[k]);
        if (i < 0)
            continue;
        last = i;
        const uint8_t *pp = got[i].payload + 6;
        const size_t pl = got[i].len - 6;
        size_t n;
        const uint8_t *a;
        if (k < 5)
        {
            /* one attribute a message, its value as the iPod has it then:
             * the source's 1000 mA, the charging state, the battery's 80 */
            CHECK_EQ(pp[3], power[k][0]);
            a = param_of(pp, pl, power[k][0], &n);
            CHECK(a != NULL);
            if (a && n == 1)
                CHECK_EQ(a[0], power[k][1]);
            else if (a && power[k][0] == 0)
                CHECK_EQ(a[0] << 8 | a[1], 1000);
            else if (a)
                CHECK_EQ(a[0] << 8 | a[1], 80);
        }
        else if (order[k] == 0x4E04)
        {
            a = param_of(pp, pl, 0, &n);
            CHECK(a && n == 2 && a[1] == 2);
        }
    }
    CHECK_EQ(count_messages(mark, 0xAE01), 5);
    /* the rate after them, as the library goes on */
    const int rate = find_message(mark, 0xDA01, &v, &vn);
    CHECK(rate > last);
    CHECK_EQ(dropped_lines, 0);

    /* the whole library still arrives, to its last update */
    car_catch_up(60);
    bool done = false;
    for (int i = mark; (i = find_message(i, 0x4C04, &v, &vn)) >= 0; i++)
    {
        size_t n;
        const uint8_t *p7 = param_of(v, vn, 7, &n);
        if (p7 && n == 1 && p7[0] == 100)
            done = true;
    }
    CHECK(done);

    /* USB audio stopped and started again at the same rate, the link full:
     * the rate is told again, as the link has room */
    car_quiet(0xDA02, NULL, 0);
    CHECK(!audio_now);
    car_catch_up(2);
    fill_link(0);
    const int again = got_n;
    car_quiet(0xDA00, NULL, 0);
    CHECK(audio_now);
    CHECK_EQ(find_message(again, 0xDA01, NULL, NULL), -1);
    car_catch_up(5);
    CHECK(find_message(again, 0xDA01, NULL, NULL) >= 0);
    CHECK_EQ(dropped_lines, 0);
}

/* the parameter's byte in the n'th 4C04 from i on, or -1 */
static int update_flag(int i, uint16_t param)
{
    size_t n;
    const uint8_t *a = message_id(i) == 0x4C04
                       ? param_of(got[i].payload + 6, got[i].len - 6, param, &n)
                       : NULL;
    return a && n == 1 ? a[0] : -1;
}

/* StartMediaLibraryUpdates while the link is full: its two flags, then the
 * playing track, the table not made yet; later, with the table, the flags
 * and the revision the car holds, then its playlists. Each waits and comes
 * in order. */
static void full_link_library(void)
{
    uint8_t params[256];
    size_t pn, n;

    connect_car(5, 3, 1000, 0);
    car_acks = false;
    dropped_lines = 0;

    fill_link(0);
    lib_revision = 0;
    int mark = got_n;
    pn = library_props(params, NULL);
    car_quiet(0x4C03, params, pn);
    CHECK_EQ(got_n, mark);
    car_catch_up(10);
    int i = find_message(mark, 0x4C04, NULL, NULL);
    CHECK(i >= 0);
    if (i < 0)
        return;
    CHECK_EQ(update_flag(i, 8), 0);
    const int i9 = by_seq(mark, got[i].seq + 1);
    CHECK_EQ(update_flag(i9, 9), 1);
    const int now = by_seq(mark, got[i].seq + 2);
    CHECK_EQ(update_flag(now, 7), 100);
    const uint8_t *r = now >= 0 ? param_of(got[now].payload + 6,
                                           got[now].len - 6, 1, &n) : NULL;
    CHECK(r && !strcmp((const char *)r, "1"));
    CHECK(now >= 0 && param_of(got[now].payload + 6, got[now].len - 6, 2,
                               &n) != NULL);
    /* not waiting for the table any more */
    car_quiet(0x4C05, NULL, 0);
    car_catch_up(2);

    lib_revision = 4242;
    fill_link(0);
    mark = got_n;
    pn = library_props(params, "4242.77");
    car_quiet(0x4C03, params, pn);
    CHECK_EQ(got_n, mark);
    car_catch_up(10);
    i = find_message(mark, 0x4C04, NULL, NULL);
    CHECK(i >= 0);
    if (i < 0)
        return;
    CHECK_EQ(update_flag(i, 8), 0);
    CHECK_EQ(update_flag(by_seq(mark, got[i].seq + 1), 9), 1);
    const int kept = by_seq(mark, got[i].seq + 2);
    CHECK_EQ(update_flag(kept, 7), 100);
    r = kept >= 0 ? param_of(got[kept].payload + 6, got[kept].len - 6, 1, &n)
                  : NULL;
    CHECK(r && !strncmp((const char *)r, "4242.", 5));
    /* no tracks, the car holding them; the playlists' records after */
    CHECK(kept >= 0 && param_of(got[kept].payload + 6, got[kept].len - 6, 2,
                                &n) == NULL);
    const int records = by_seq(mark, got[i].seq + 3);
    CHECK(records >= 0 && param_of(got[records].payload + 6,
                                   got[records].len - 6, 3, &n) != NULL);
    CHECK_EQ(dropped_lines, 0);
}

/* The file transfers' answers: the empty last piece of a cover the car said
 * to send, and the cancel of a cover's transfer a new track replaces, each
 * while the link is full, waiting and coming first */
static void full_link_files(void)
{
    uint8_t params[256], media[64];
    size_t pn, mn = 0;

    connect_car(5, 3, 1000, 0);
    car_acks = false;
    dropped_lines = 0;

    /* now playing with its cover, which the stand-in makes empty: a setup
     * of size 0 at once */
    const uint16_t mi[] = {0, 1, 0x1A};
    for (size_t k = 0; k < ARRAYLEN(mi); k++)
        mn += put_param(media + mn, mi[k], NULL, 0);
    pn = put_param(params, 0, media, mn);
    int mark = got_n;
    car_quiet(0x5000, params, pn);
    car_catch_up(2);
    int at = find_cover_setup(mark, 0);
    CHECK(at >= 0);
    if (at < 0)
        return;
    const uint8_t first = got[at].payload[0];

    /* the car says go while the link is full: the empty piece waits */
    fill_link(0);
    mark = got_n;
    car_file_quiet(first, 0x01);
    CHECK_EQ(find_file(mark, first, 0xC0), -1);
    car_catch_up(10);
    CHECK(find_file(mark, first, 0xC0) >= 0);

    /* another track: its cover's transfer set up */
    now_hash = 78;
    mark = got_n;
    tick_for(1);
    car_catch_up(2);
    at = find_cover_setup(mark, first);
    CHECK(at >= 0);
    if (at < 0)
        return;
    const uint8_t second = got[at].payload[0];

    /* a third before the car answers, one slot free: the update takes it,
     * the second's cancel waits, then goes before the third's setup */
    fill_link(1);
    mark = got_n;
    now_hash = 79;
    tick_for(1);
    CHECK_EQ(find_file(mark, second, 0x02), -1);
    car_catch_up(10);
    const int cancel = find_file(mark, second, 0x02);
    const int third = find_cover_setup(mark, second);
    CHECK(cancel >= 0);
    CHECK(third > cancel);
    CHECK_EQ(dropped_lines, 0);
    now_hash = 77;
}

/* Past OWED_MAX waiting: the five PowerUpdates and 20 Bluetooth updates of
 * as many components asked for while the link is full, 25 of 24: the last
 * is dropped and logged, the rest go in order */
static void full_link_overflow(void)
{
    uint8_t params[64];
    size_t pn = 0;

    connect_car(5, 3, 1000, 0);
    car_acks = false;
    dropped_lines = 0;
    fill_link(0);
    const int mark = got_n;
    const uint16_t attrs[] = {0, 1, 4, 5, 6};
    for (size_t i = 0; i < ARRAYLEN(attrs); i++)
        pn += put_param(params + pn, attrs[i], NULL, 0);
    car_quiet(0xAE00, params, pn);
    for (int c = 1; c <= 20; c++)
    {
        const uint8_t component[2] = {0, c};
        pn = put_param(params, 0, component, 2);
        car_quiet(0x4E03, params, pn);
    }
    CHECK_EQ(dropped_lines, 1);
    car_catch_up(40);
    CHECK_EQ(count_messages(mark, 0xAE01), 5);
    CHECK_EQ(count_messages(mark, 0x4E04), 19);
    /* in the order owed: the components one to 19, one after another */
    const int first = find_message(mark, 0x4E04, NULL, NULL);
    CHECK(first >= 0);
    for (int c = 1; first >= 0 && c <= 19; c++)
    {
        const int i = by_seq(mark, got[first].seq + c - 1);
        size_t n;
        const uint8_t *a = i >= 0 && message_id(i) == 0x4E04
            ? param_of(got[i].payload + 6, got[i].len - 6, 0, &n) : NULL;
        CHECK(a && n == 2 && a[1] == c);
    }
    CHECK_EQ(dropped_lines, 1);
}

/* A link reset while answers wait: they go with the link, none sent to the
 * car's new one, which begins again with the certificate's request */
static void full_link_reset(void)
{
    uint8_t params[64];
    size_t pn = 0;

    connect_car(5, 3, 1000, 0);
    car_acks = false;
    dropped_lines = 0;
    fill_link(0);
    const uint16_t attrs[] = {0, 1, 4, 5, 6};
    for (size_t i = 0; i < ARRAYLEN(attrs); i++)
        pn += put_param(params + pn, attrs[i], NULL, 0);
    car_quiet(0xAE00, params, pn);
    const int mark = got_n;
    car_packet(0x10, 0, NULL, 0, false);
    car_packet(0x80, 0, syn, sizeof(syn), false);
    CHECK(got_n > mark && got[got_n - 1].control == 0xC0);
    car_ack = got[got_n - 1].seq;
    car_packet(0x40, 0, NULL, 0, false);
    CHECK(find_message(mark, 0xAA00, NULL, NULL) >= 0);
    car_catch_up(10);
    CHECK_EQ(count_messages(mark, 0xAE01), 0);
    CHECK_EQ(dropped_lines, 0);
}

/* ---- covers ------------------------------------------------------------- */

static char cover_dir[64];
static uint8_t jpeg[6000];

/* A JPEG of n bytes, baseline or progressive: SOI, its segments, a scan of
 * bytes that hold no marker, EOI */
static size_t make_jpeg(uint8_t *b, size_t n, bool progressive)
{
    static const uint8_t head[] = {
        0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0, 1, 1, 0,
        0, 1, 0, 1, 0, 0,
        0xFF, 0xC0, 0x00, 0x11, 0x08, 0x02, 0x58, 0x02, 0x58, 0x03, 0x01,
        0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01,
        0xFF, 0xDA, 0x00, 0x0C, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11,
        0x00, 0x3F, 0x00,
    };
    memcpy(b, head, sizeof(head));
    if (progressive)
        b[21] = 0xC2;
    for (size_t i = sizeof(head); i < n - 2; i++)
        b[i] = (uint8_t)(i * 7 + 3) % 0xF0;
    b[n - 2] = 0xFF;
    b[n - 1] = 0xD9;
    return n;
}

/* The playing track, its file holding a picture of n bytes at 100 of this
 * type, or none */
static void play(const char *name, int type, const uint8_t *pic, size_t n)
{
    memset(&now_id3, 0, sizeof(now_id3));
    snprintf(now_id3.path, sizeof(now_id3.path), "%s/%s", cover_dir, name);
    FILE *f = fopen(now_id3.path, "wb");
    CHECK(f != NULL);
    if (f)
    {
        uint8_t pad[100];
        memset(pad, 0x55, sizeof(pad));
        fwrite(pad, 1, sizeof(pad), f);
        if (pic)
            fwrite(pic, 1, n, f);
        fwrite(pad, 1, sizeof(pad), f);
        fclose(f);
    }
    now_id3.has_embedded_albumart = type != 0;
    now_id3.albumart.type = type;
    now_id3.albumart.size = n;
    now_id3.albumart.pos = 100;
    now_hash = path_hash_of(now_id3.path);
}

/* the cover's transfer named by the last Now Playing update from from on:
 * its ID, or 0 */
static uint8_t named_transfer(int from)
{
    uint8_t id = 0;
    const uint8_t *v;
    size_t vn, gn, an;
    for (int i = from; (i = find_message(i, 0x5001, &v, &vn)) >= 0; i++)
    {
        const uint8_t *g = param_of(v, vn, 0, &gn);
        const uint8_t *a = g ? param_of(g, gn, 0x1A, &an) : NULL;
        if (a && an == 1)
            id = a[0];
    }
    return id;
}

/* the setup of transfer id from from on, its size; -1 for none */
static long setup_size(int from, uint8_t id, int *at)
{
    const int i = find_file(from, id, 0x04);
    if (at)
        *at = i;
    if (i < 0 || got[i].len < 12)
        return -1;
    const uint8_t *p = got[i].payload;
    return (long)p[6] << 24 | p[7] << 16 | p[8] << 8 | p[9];
}

/* The car says go to transfer id and takes its pieces: their bytes put
 * together into out, and the longest piece */
static size_t take_transfer(int from, uint8_t id, uint8_t *out, size_t room,
                            size_t *longest)
{
    car_file_quiet(id, 0x01);
    car_catch_up(80);
    size_t n = 0;
    *longest = 0;
    for (int i = from; i < got_n; i++)
    {
        const struct packet *p = &got[i];
        if (p->session != file_session || p->len < 2 || p->payload[0] != id
            || p->payload[1] == 0x04 || p->payload[1] == 0x02)
            continue;
        const size_t k = p->len - 2;
        if (n + k <= room)
            memcpy(out + n, p->payload + 2, k);
        n += k;
        *longest = MAX(*longest, k);
    }
    return n;
}

/* the frame's size an encoded cover's SOF0 states */
static bool frame_size(const uint8_t *b, size_t n, int *w, int *h)
{
    for (size_t i = 2; i + 8 < n; i++)
        if (b[i] == 0xFF && b[i + 1] == 0xC0)
        {
            *h = b[i + 5] << 8 | b[i + 6];
            *w = b[i + 7] << 8 | b[i + 8];
            return true;
        }
    return false;
}

/* the longest file piece the car is sent: its packets', at full speed no
 * longer than a control message's */
static size_t longest_piece(bool hs)
{
    return MIN(syn_max, hs ? 4096 : 1024) - 12;
}

/* A change of track mid-session, the reader held delay ticks (a disk spun
 * up): the cover in the track's own transfer, with no empty one first, its
 * bytes checked against want (the file's) or its frame's size (one made);
 * the file closed after */
static void change_to(const char *name, int type, const uint8_t *pic,
                      size_t n, long delay, const uint8_t *want, int w,
                      int h, const char *source)
{
    static uint8_t out[600 * 1024];
    const int mark = got_n, logs = log_n;
    play(name, type, pic, n);
    reader_hold = current_tick + 1 + delay;
    tick_for(1);
    const uint8_t id = named_transfer(mark);
    CHECK(id != 0);
    /* nothing but the cover's own setup, once it has come */
    tick_for(delay + 2);
    int at;
    const long size = setup_size(mark, id, &at);
    CHECK(size > 0);
    if (size <= 0)
        return;
    size_t longest;
    const size_t got_bytes = take_transfer(at, id, out, sizeof(out),
                                           &longest);
    CHECK_EQ(got_bytes, size);
    CHECK(longest <= longest_piece(highspeed));
    if ((size_t)size > longest_piece(highspeed))
        CHECK_EQ(longest, longest_piece(highspeed));
    if (want)
        CHECK(got_bytes == n && !memcmp(out, want, n));
    else
    {
        int fw = 0, fh = 0;
        CHECK(out[0] == 0xFF && out[1] == 0xD8);
        CHECK(out[size - 2] == 0xFF && out[size - 1] == 0xD9);
        CHECK(frame_size(out, size, &fw, &fh));
        CHECK_EQ(fw, w);
        CHECK_EQ(fh, h);
        if (verbose)
        {
            /* kept, for a look with an image viewer */
            char path[128];
            snprintf(path, sizeof(path), "%s/%s.jpg", cover_dir, name);
            FILE *f = fopen(path, "wb");
            if (f)
            {
                fwrite(out, 1, size, f);
                fclose(f);
                printf("cover written: %s\n", path);
            }
        }
    }
    CHECK(logged_since(logs, source));
    CHECK(logged_since(logs, "ms after the track"));
    tick_for(2);
    CHECK(!reader_on);
    CHECK_EQ(open_files, 0);
}

/* A song's JPEG of n bytes on its way: the track played, its setup, the car
 * says go and takes what the ring holds, the reader then held as a disk
 * that is slow to answer; the transfer's ID */
static uint8_t start_big(const char *name, const uint8_t *pic, size_t n,
                         int *mark)
{
    *mark = got_n;
    play(name, AA_TYPE_JPG, pic, n);
    reader_hold = 0;
    tick_for(3);
    const uint8_t id = named_transfer(*mark);
    CHECK_EQ(setup_size(*mark, id, NULL), (long)n);
    reader_hold = current_tick + 100000;
    car_file_quiet(id, 0x01);
    car_catch_up(3);
    return id;
}

/* the reader let go on, and run */
static void release_reader(void)
{
    reader_hold = 0;
    run_reader();
}

/* the bytes of transfer id sent from from on */
static size_t bytes_sent(int from, uint8_t id)
{
    size_t n = 0;
    for (int i = from; i < got_n; i++)
        if (got[i].session == file_session && got[i].len >= 2
            && got[i].payload[0] == id && got[i].payload[1] != 0x04
            && got[i].payload[1] != 0x02)
            n += got[i].len - 2;
    return n;
}

/* The disk woken for the next track's cover 3 s before the playing one's
 * end, a crossfade's fade-out earlier: once on the way to the end, again
 * after a wind back; not while paused, nor with no next track */
static void disk_wake(void)
{
    const uint32_t len = 180007;
    const int logs = log_n;
    disk_wakes = 0;
    elapsed = 5000;
    change_to("a.mp3", AA_TYPE_JPG, jpeg, sizeof(jpeg), 5, jpeg, 0, 0,
              "the file's JPEG");
    elapsed = len - 3100;
    tick_for(3);
    CHECK_EQ(disk_wakes, 0);
    elapsed = len - 2900;
    tick_for(3);
    CHECK_EQ(disk_wakes, 1);
    CHECK(logged_since(logs, "the disk woken for the next"));
    elapsed = len - 1000;
    tick_for(3);
    CHECK_EQ(disk_wakes, 1);
    elapsed = len - 60000;
    tick_for(3);
    elapsed = len - 2000;
    tick_for(3);
    CHECK_EQ(disk_wakes, 2);

    elapsed = 5000;
    change_to("b.mp3", AA_TYPE_JPG, jpeg, sizeof(jpeg), 5, jpeg, 0, 0,
              "the file's JPEG");
    state = 2;
    elapsed = len - 2000;
    tick_for(3);
    CHECK_EQ(disk_wakes, 2);
    state = 1;
    tick_for(3);
    CHECK_EQ(disk_wakes, 3);

    /* the playlist's end, or repeat one */
    elapsed = 5000;
    change_to("c.mp3", AA_TYPE_JPG, jpeg, sizeof(jpeg), 5, jpeg, 0, 0,
              "the file's JPEG");
    next_follows = false;
    elapsed = len - 2000;
    tick_for(3);
    CHECK_EQ(disk_wakes, 3);
    next_follows = true;

    /* a crossfade of 5 s */
    change_lead = 5000;
    elapsed = len - 8100;
    tick_for(3);
    CHECK_EQ(disk_wakes, 3);
    elapsed = len - 7900;
    tick_for(3);
    CHECK_EQ(disk_wakes, 4);
    change_lead = 0;
    elapsed = 5000;
}

static void covers(uint16_t max, bool hs)
{
    static uint8_t big[200 * 1024];
    uint8_t params[256], media[64], prog[6000];
    size_t mn = 0;

    syn_max = max;
    highspeed = hs;
    max_report = hs ? 0xFF : 0x3F;
    art_found = large_found = buffer_has = false;
    memset(&now_id3, 0, sizeof(now_id3));
    connect_car(5, 3, 1000, 0);
    car_acks = true;
    dropped_lines = 0;
    make_jpeg(jpeg, sizeof(jpeg), false);

    /* the session's first: the file's JPEG, read at once, in the track's
     * first transfer, its size stated, no empty one */
    play("a.mp3", AA_TYPE_JPG, jpeg, sizeof(jpeg));
    reader_hold = 0;
    const uint16_t mi[] = {0, 1, 0x1A};
    for (size_t k = 0; k < ARRAYLEN(mi); k++)
        mn += put_param(media + mn, mi[k], NULL, 0);
    const size_t pn = put_param(params, 0, media, mn);
    int mark = got_n;
    car_message(0x5000, params, pn);
    const uint8_t first = named_transfer(mark);
    CHECK(first != 0);
    CHECK_EQ(setup_size(mark, first, NULL), (long)sizeof(jpeg));

    /* a next, a back, a jump: each cover a while in coming, in the
     * track's own transfer all the same */
    change_to("b.mp3", AA_TYPE_JPG, jpeg, sizeof(jpeg), 30, jpeg, 0, 0,
              "the file's JPEG");
    change_to("a.mp3", AA_TYPE_JPG, jpeg, sizeof(jpeg), 10, jpeg, 0, 0,
              "the file's JPEG");
    change_to("c.mp3", AA_TYPE_JPG, jpeg, sizeof(jpeg), 60, jpeg, 0, 0,
              "the file's JPEG");
    /* one many times the ring, streamed through it, byte for byte */
    make_jpeg(big, 40000, false);
    change_to("s.mp3", AA_TYPE_JPG, big, 40000, 10, big, 0, 0,
              "the file's JPEG");

    /* the guards, each to the encoder: progressive, from Finder's large
     * frame at its own 240; a PNG, from the 200 px frame; an oversized
     * JPEG, from the large frame; no picture and nothing in ArtworkDB,
     * from the buffer's */
    make_jpeg(prog, sizeof(prog), true);
    art_found = large_found = true;
    change_to("d.mp3", AA_TYPE_JPG, prog, sizeof(prog), 20, NULL, 240, 240,
              "progressive");
    /* 70 empty segments before the frame: past the walk's 64 */
    static uint8_t segs[6000];
    make_jpeg(segs, sizeof(segs), false);
    memmove(segs + 2 + 70 * 4, segs + 2, sizeof(segs) - 2 - 70 * 4 - 2);
    for (int k = 0; k < 70; k++)
        memcpy(segs + 2 + k * 4, "\xFF\xE1\x00\x02", 4);
    segs[sizeof(segs) - 2] = 0xFF;
    segs[sizeof(segs) - 1] = 0xD9;
    change_to("m.mp3", AA_TYPE_JPG, segs, sizeof(segs), 20, NULL, 240, 240,
              "too many segments");
    large_found = false;
    change_to("e.m4a", AA_TYPE_PNG, jpeg, sizeof(jpeg), 20, NULL, 200, 200,
              "ArtworkDB 200");
    large_found = true;
    change_to("f.mp3", AA_TYPE_JPG, NULL, IAP2_COVER_FILE_MAX + 1, 20,
              NULL, 240, 240, "ArtworkDB large");
    /* a band of the large frame noise, past its first: the 200 px frame,
     * made from the start */
    large_noise_at = 100;
    change_to("n.mp3", AA_TYPE_JPG, NULL, IAP2_COVER_FILE_MAX + 1, 20,
              NULL, 200, 200, "ArtworkDB 200");
    large_noise_at = -1;
    art_found = large_found = false;
    buffer_has = true;
    change_to("g.flac", 0, NULL, 0, 20, NULL, 64, 48, "the buffer's");
    buffer_has = false;

    /* A cover that takes longer than COVER_WAIT: the track's transfer goes
     * empty at a second, and the cover follows late in a transfer of its
     * own */
    mark = got_n;
    play("h.mp3", AA_TYPE_JPG, jpeg, sizeof(jpeg));
    reader_hold = current_tick + 1 + 200;
    tick_for(1);
    const uint8_t id = named_transfer(mark);
    tick_for(90);
    CHECK_EQ(setup_size(mark, id, NULL), -1);
    tick_for(20);
    CHECK_EQ(setup_size(mark, id, NULL), 0);
    car_file_quiet(id, 0x02);
    tick_for(120);
    const uint8_t late = named_transfer(mark);
    CHECK(late != 0 && late != id);
    CHECK_EQ(setup_size(mark, late, NULL), (long)sizeof(jpeg));
    car_file_quiet(late, 0x02);
    tick_for(2);
    CHECK_EQ(open_files, 0);

    /* A skip in the middle of a transfer: the old one cancelled, its file
     * closed, the new track's cover sent whole */
    make_jpeg(big, sizeof(big), false);
    const uint8_t old = start_big("u.mp3", big, sizeof(big), &mark);
    const size_t before = bytes_sent(mark, old);
    CHECK(before > 0 && before < sizeof(big));
    CHECK_EQ(open_files, 1);
    /* on its way: the reader's thread kept for it */
    CHECK(iap2_cover_waits());
    int at, later = got_n;
    play("v.mp3", AA_TYPE_JPG, jpeg, sizeof(jpeg));
    tick_for(1);
    const uint8_t next = named_transfer(later);
    CHECK(next != 0 && next != old);
    release_reader();
    tick_for(3);
    CHECK(find_file(mark, old, 0x02) >= 0);
    CHECK_EQ(bytes_sent(mark, old), before);
    CHECK_EQ(setup_size(later, next, &at), (long)sizeof(jpeg));
    if (at >= 0)
    {
        static uint8_t out[8192];
        size_t longest;
        CHECK_EQ(take_transfer(at, next, out, sizeof(out), &longest),
                 sizeof(jpeg));
        CHECK(!memcmp(out, jpeg, sizeof(jpeg)));
    }
    tick_for(2);
    CHECK_EQ(open_files, 0);
    CHECK(!iap2_cover_waits());

    /* A read that fails on its way: the transfer cancelled, noted, the file
     * closed */
    int logs = log_n;
    const uint8_t cut = start_big("w.mp3", big, sizeof(big), &mark);
    char path[128];
    snprintf(path, sizeof(path), "%s/w.mp3", cover_dir);
    CHECK(truncate(path, 100 + 30000) == 0);
    release_reader();
    car_catch_up(60);
    CHECK(logged_since(logs, "the file's read failed"));
    CHECK(logged_since(logs, "cancelled, at"));
    CHECK(find_file(mark, cut, 0x02) >= 0);
    CHECK(bytes_sent(mark, cut) <= 30000);
    CHECK_EQ(open_files, 0);

    /* A plugin starting in the middle of a transfer: the reader held, the
     * transfer cancelled, the file closed by the worker; then a change of
     * track meanwhile, its cover made on the worker from the buffer's
     * picture, the reader never started; then the plugin gone, a file's
     * JPEG as before */
    logs = log_n;
    const uint8_t cutp = start_big("p.mp3", big, sizeof(big), &mark);
    plugin_held = true;
    const int starts = reader_starts;
    car_catch_up(10);
    CHECK(logged_since(logs, "a plugin started"));
    CHECK(!logged_since(logs, "read failed"));
    CHECK(find_file(mark, cutp, 0x02) >= 0);
    CHECK_EQ(open_files, 0);
    buffer_has = true;
    const int held_mark = got_n;
    play("q.mp3", AA_TYPE_JPG, jpeg, sizeof(jpeg));
    tick_for(6);
    const uint8_t made = named_transfer(held_mark);
    const long made_size = setup_size(held_mark, made, &at);
    CHECK(made_size > 0);
    if (made_size > 0)
    {
        static uint8_t out[8192];
        size_t longest;
        int fw = 0, fh = 0;
        const size_t n = take_transfer(at, made, out, sizeof(out), &longest);
        CHECK_EQ(n, made_size);
        CHECK(frame_size(out, n, &fw, &fh) && fw == 64 && fh == 48);
    }
    CHECK(logged_since(logs, "a plugin runs"));
    CHECK_EQ(reader_starts, starts);
    plugin_held = false;
    buffer_has = false;
    release_reader();
    change_to("r.mp3", AA_TYPE_JPG, jpeg, sizeof(jpeg), 5, jpeg, 0, 0,
              "the file's JPEG");

    disk_wake();

    /* The session ending in the middle of a transfer: the file closed */
    start_big("x.mp3", big, sizeof(big), &mark);
    CHECK_EQ(open_files, 1);
    iap2_link_connect();
    release_reader();
    CHECK_EQ(open_files, 0);

    CHECK_EQ(dropped_lines, 0);
    reader_hold = 0;
    highspeed = true;
    max_report = 0xFF;
    memset(&now_id3, 0, sizeof(now_id3));
    now_hash = 77;
}

/* A playlist's keys on their way when Updating Library makes the table
 * again, its lists shorter: the transfer ends with its cancel, not a piece
 * of keys of no song or a count other than the one set up, and the whole
 * library goes again */
static void lists_rebuilt(void)
{
    uint8_t params[256];
    size_t pn, n;

    connect_car(5, 3, 1000, 0);
    car_acks = false;
    lists[0].count = 300;   /* more than a packet holds */
    pn = library_props(params, "4242.77");
    int mark = got_n;
    car_quiet(0x4C03, params, pn);
    car_catch_up(10);
    int setup = -1;
    for (int i = mark; i < got_n && setup < 0; i++)
        if (got[i].session == file_session && got[i].len >= 12
            && got[i].payload[1] == 0x04 && got[i].payload[11] == 4)
            setup = i;
    CHECK(setup >= 0);
    if (setup < 0)
        return;
    const uint8_t id = got[setup].payload[0];
    CHECK_EQ(got[setup].payload[8] << 8 | got[setup].payload[9], 300 * 8);

    /* the car says go with room for one piece, which waits in the link */
    fill_link(2);
    mark = got_n;
    car_file_quiet(id, 0x01);
    tick_for(1);
    CHECK_EQ(iap2_room(), 1);

    /* the rebuild, with the list now of 5 songs; then the car reads on */
    lib_gen++;
    lists[0].count = 5;
    car_catch_up(10);
    const int piece = find_file(mark, id, 0x80);
    const int cancel = find_file(mark, id, 0x02);
    CHECK(piece >= 0);
    CHECK(cancel > piece);
    /* the pieces after the first, up to its cancel, and their keys of no
     * song */
    int rest = 0, zero_keys = 0;
    for (int i = piece; i >= 0 && i < (cancel >= 0 ? cancel : got_n); i++)
        if (got[i].session == file_session && got[i].len >= 2
            && got[i].payload[0] == id && !(got[i].payload[1] & 0x3F))
        {
            rest += i != piece;
            for (size_t k = 2; k + 8 <= got[i].len; k += 8)
            {
                uint64_t key = 0;
                for (int b = 0; b < 8; b++)
                    key = key << 8 | got[i].payload[k + b];
                zero_keys += !key;
            }
        }
    CHECK_EQ(rest, 0);
    CHECK_EQ(zero_keys, 0);
    /* the library again, from its reset */
    bool reset = false;
    for (int i = mark; (i = find_message(i, 0x4C04, NULL, NULL)) >= 0; i++)
        reset |= param_of(got[i].payload + 6, got[i].len - 6, 6, &n) != NULL;
    CHECK(reset);
    lists[0].count = 3;
}

/* The tracks on their way when the table is made again: sent again from
 * their reset, as the car would otherwise hold some of each table */
static void tracks_rebuilt(void)
{
    uint8_t params[256];
    size_t pn, n;

    connect_car(5, 3, 1000, 0);
    car_acks = false;
    pn = library_props(params, NULL);
    int mark = got_n;
    car_quiet(0x4C03, params, pn);
    car_catch_up(2);
    int resets = 0;
    for (int i = mark; (i = find_message(i, 0x4C04, NULL, NULL)) >= 0; i++)
        resets += param_of(got[i].payload + 6, got[i].len - 6, 6, &n) != NULL;
    CHECK_EQ(resets, 1);

    lib_gen++;
    mark = got_n;
    car_catch_up(60);
    resets = 0;
    int done = -1;
    for (int i = mark; (i = find_message(i, 0x4C04, NULL, NULL)) >= 0; i++)
    {
        const uint8_t *p = param_of(got[i].payload + 6, got[i].len - 6, 6, &n);
        resets += p != NULL;
        p = param_of(got[i].payload + 6, got[i].len - 6, 7, &n);
        if (p && *p == 100 && done < 0)
            done = resets;
    }
    CHECK_EQ(resets, 1);
    CHECK_EQ(done, 1);
}

/* A control in a report of ID 255 held down: one press, as in another
 * report */
static void hid_report_255(void)
{
    uint8_t params[64];
    size_t pn;
    const uint8_t desc[] = {
        0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0xFF, 0x15, 0x00,
        0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x09, 0xCD, 0x81, 0x02,
        0x95, 0x07, 0x81, 0x03, 0xC0,
    };
    const uint8_t c2[2] = {0, 1};

    connect_car(5, 3, 1000, 0);
    pn = put_param(params, 0, c2, 2);
    pn += put_param(params + pn, 4, desc, sizeof(desc));
    car_message(0x6800, params, pn);
    presses = 0;
    static const uint8_t reports[][2] = {
        {0xFF, 0x01}, {0xFF, 0x01}, {0xFF, 0x01}, {0xFF, 0x00}, {0xFF, 0x01},
    };
    for (size_t i = 0; i < ARRAYLEN(reports); i++)
    {
        pn = put_param(params, 0, c2, 2);
        pn += put_param(params + pn, 1, reports[i], 2);
        car_message(0x6802, params, pn);
    }
    CHECK_EQ(presses, 2);
}

int main(int argc, char **argv)
{
    verbose = argc > 1 && !strcmp(argv[1], "-v");
    check_time_limit(60);

    /* PodBox's Mazda: no retransmission, no cumulative ACK timeout; at
     * high speed, in the largest reports */
    check_case = "no retries, high speed";
    highspeed = true;
    max_report = 0xFF;
    session(0, 0, 0);

    /* a Lexus-like car: retries, a timeout, bare ACKs; at full speed, in
     * 64-byte reports */
    check_case = "retries, full speed";
    highspeed = false;
    max_report = 0x3F;
    current_tick = 5000;
    session(3, 1000, 20);

    /* a car with a window of 5 that retransmits, the Honda Civic's: what
     * it asks for while the link is full */
    highspeed = true;
    max_report = 0xFF;
    check_case = "full link, answers";
    current_tick = 20000;
    full_link_answers();
    check_case = "full link, library";
    current_tick = 30000;
    full_link_library();
    lib_revision = 4242;
    check_case = "full link, overflow";
    current_tick = 42000;
    full_link_overflow();
    check_case = "full link, reset";
    current_tick = 44000;
    full_link_reset();
    check_case = "full link, file transfers";
    current_tick = 40000;
    full_link_files();
    check_case = "playlists, the table made again";
    current_tick = 46000;
    lists_rebuilt();
    check_case = "tracks, the table made again";
    current_tick = 47000;
    tracks_rebuilt();
    check_case = "HID, report 255";
    current_tick = 48000;
    hid_report_255();

    /* covers: the file's JPEG as it is, or one made, at each change of
     * track, to a car that takes 4096-byte packets and to one of 1024 */
    char dir[] = "/tmp/iap2-covers-XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    snprintf(cover_dir, sizeof(cover_dir), "%s", dir);
    check_case = "covers, 4096";
    current_tick = 50000;
    covers(4096, true);
    check_case = "covers, 1024";
    current_tick = 60000;
    covers(1024, true);
    check_case = "covers, full speed";
    current_tick = 70000;
    covers(4096, false);
    syn_max = 1024;
    if (!verbose)
    {
        static const char *const names[] = {
            "a.mp3", "b.mp3", "c.mp3", "d.mp3", "e.m4a", "f.mp3", "g.flac",
            "h.mp3", "s.mp3", "u.mp3", "v.mp3", "w.mp3", "x.mp3", "m.mp3",
            "p.mp3", "q.mp3", "r.mp3",
        };
        for (size_t i = 0; i < ARRAYLEN(names); i++)
        {
            char path[128];
            snprintf(path, sizeof(path), "%s/%s", cover_dir, names[i]);
            unlink(path);
        }
        rmdir(cover_dir);
    }

    return check_done("iap2");
}
