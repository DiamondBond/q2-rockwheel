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
 * full, which waits for room rather than being lost. */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "system.h"
#include "iap2.h"
#include "../lib/check.h"

long current_tick = 1000;

/* ---- the port and the memory -------------------------------------------- */

static struct iap2_link_mem link_mem;
static uint8_t report_buf[IAP2_REPORT_MAX];
static uint8_t jpeg_buf[64 * 1024];
static bool highspeed = true;
static bool verbose;

struct iap2_link_mem *iap2_link_mem(void) { return &link_mem; }
uint8_t *iap2_report_buf(void) { return report_buf; }
uint8_t *iap2_jpeg_buf(size_t *size) { *size = sizeof(jpeg_buf); return jpeg_buf; }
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

/* lines saying a message was lost */
static int dropped_lines;

void iap2_log(const char *fmt, ...)
{
    char line[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (strstr(line, "dropped"))
        dropped_lines++;
    if (verbose)
        puts(line);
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
uint64_t iap2_lib_list_key(const struct iap2_list *l, uint32_t i)
{
    return track_key((l - lists) * 10 + i);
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
bool iap2_player_shuffle(void) { return false; }
int iap2_player_repeat(void) { return 0; }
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

bool iap2_art_start(void) { return false; }
bool iap2_art_ready(void) { return true; }
size_t iap2_art_data(const uint8_t **data) { (void)data; return 0; }
void iap2_art_stop(void) { }
void iap2_art_work(void) { }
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
    uint8_t payload[2048];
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
        iap2_link_tick();
        drain();
        settle();
    }
}

/* ---- the session ------------------------------------------------------- */

/* the car's SYN, as connect_car() sent it */
static uint8_t syn[16];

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
    const uint8_t syn_now[] = {1, window, 0x04, 0x00, rto_ms >> 8, rto_ms,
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
    check_case = "full link, file transfers";
    current_tick = 40000;
    full_link_files();

    return check_done("iap2");
}
