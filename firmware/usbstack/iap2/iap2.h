/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * The iAP2 link layer and control session are ported from PodBox
 * (firmware/usbstack/usb_iap2.c and usb_iap2_control.c, GPLv2+), whose
 * protocol facts come from lvalen91/carplayd (public domain) and, for facts
 * only, usenocturne/nocturne; PodBox's docs/podbox/iap2-sources.md lists
 * them. Adapted for RockWheel: its memory reserved by the setting, its log
 * the accessory log, its library the database.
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
#ifndef IAP2_INTERNAL_H
#define IAP2_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Between the parts of iAP2, all of them on one thread: usb_iap.c's
 * worker, "iap usb", without libiap's lock. link.c, control.c and the
 * protocol half of library.c touch no file and wait for nothing; what does
 * (starting playback) is a job, run after the reports and the tick are
 * answered (iap2_run_jobs()).
 *
 * - link.c: the HID reports, the link layer, the control session's framing;
 * - control.c: the control session's messages, the iPod in an iPhone's
 *   place;
 * - library.c: the memory, the library on the database, the player;
 * - artwork.c: the playing track's cover as a JPEG. */

/* ---- the memory ---------------------------------------------------------- */

/* The longest packet the iPod sends, a file transfer's piece, if the car
 * takes one so long (its SYN says): a cover's go four times as fast in
 * as many packets a window. The control session's messages stay within
 * IAP2_CONTROL_PACKET, as the library's updates were tested so. And the
 * longest packet the iPod takes, offered in its SYN+ACK: a car's
 * certificate, about 950 bytes, comes in one, and an identification with
 * many languages outgrows that. */
#define IAP2_MAX_PACKET     4096
#define IAP2_CONTROL_PACKET 1024
#define IAP2_RX_PACKET      8192
/* the iPod's packets awaiting acknowledgement */
#define IAP2_SLOTS      8
/* An input report: its ID, its link control byte, then up to 94 bytes, the
 * largest report usb_iap.c declares at full speed and the seventh at high
 * speed. Sent by DMA from uncached memory. */
#define IAP2_REPORT_MAX 96

struct iap2_slot
{
    uint8_t packet[IAP2_MAX_PACKET];
    uint16_t len;
    bool queued;            /* to go out, the first time or again */
    uint8_t tries;
    long sent;
};

struct iap2_link_mem
{
    uint8_t rx[IAP2_RX_PACKET + 256];   /* reports into packets */
    uint8_t cs[IAP2_RX_PACKET + 256];   /* control bytes into messages */
    struct iap2_slot slots[IAP2_SLOTS];
};

/* The reserved memory (library.c): the link's, the cover's room, then the
 * library's tables. NULL while iAP2 is off. */
struct iap2_link_mem *iap2_link_mem(void);
/* the input report buffer, uncached, IAP2_REPORT_MAX bytes */
uint8_t *iap2_report_buf(void);
/* A car's cover's room (artwork.c), fixed in the reserved block: the
 * song's own JPEG passes through a ring of pieces, the covers' reader
 * filling it and the worker sending from it; one made is encoded a band of
 * the picture's rows at a time into the coder's room, the JPEG kept there
 * while it is sent. And the reader's copy of the playing track's tags. */
#define IAP2_COVER_RING  (8 * 1024)     /* two of the longest pieces */
#define IAP2_COVER_OUT   (48 * 1024)    /* the coder, and a 240x240 JPEG */
#define IAP2_BAND_ROWS   16             /* a row of macroblocks */
#define IAP2_BAND_WIDTH  320            /* the widest picture made */
struct iap2_cover_mem
{
    uint8_t ring[IAP2_COVER_RING];
    uint32_t out[IAP2_COVER_OUT / sizeof(uint32_t)];
    uint16_t band[IAP2_BAND_ROWS * IAP2_BAND_WIDTH];    /* RGB565 */
};
struct iap2_cover_mem *iap2_cover_mem(void);
struct mp3entry;
struct mp3entry *iap2_reader_id3(void);
/* A car's connection holds the memory from its start to its end: false at
 * the start when iAP2 is off, and nothing else of it is called then. */
bool iap2_session_begin(void);
void iap2_session_end(void);

/* ---- the link layer (link.c), for the control session -------------------- */

/* A message is built in place in the next free packet: start returns where
 * it goes and how much fits, or NULL when the link is down or full; send
 * queues the n bytes built. */
uint8_t *iap2_message_start(size_t *room);
void iap2_message_send(size_t n);
/* As those, on the file transfer session, whose packets run to the car's
 * longest, up to IAP2_MAX_PACKET; send is false when the car's link has
 * none, and nothing is sent. */
uint8_t *iap2_file_start(size_t *room);
bool iap2_file_send(size_t n);
/* packets that can be queued now */
size_t iap2_room(void);

/* link.c's entry points, from port.c's hooks */
void iap2_link_connect(void);
bool iap2_link_report(const uint8_t *report, size_t len);
bool iap2_link_sent(void);
bool iap2_link_tick(void);
bool iap2_link_seen(void);

/* ---- the control session (control.c), for the link layer ----------------- */

void iap2_control_link_up(void);
void iap2_control_reset(void);
void iap2_control_receive(const uint8_t *msg, size_t len);
void iap2_control_file(const uint8_t *data, size_t len);
/* a packet has gone, and another can be queued */
void iap2_control_room(void);
void iap2_control_tick(void);

/* ---- the port (port.c) --------------------------------------------------- */

/* An input report on the HID endpoint: 0, or the driver's error */
int iap2_port_send(const uint8_t *report, size_t len);
bool iap2_port_highspeed(void);
/* a tick in that many ticks, ahead of the next tenth of a second */
void iap2_port_tick_soon(long ticks);
/* a tick for the worker at once, from any thread of the CPU: the covers'
 * reader has read more */
void iap2_port_wake(void);
/* the iAP sink takes playback, or gives it back to the iPod's own output */
void iap2_port_audio(bool on);
/* the rate the stream runs at: the iAP sink's, as playback sets it (from
 * the audio thread, usb_iap2_sink_rate()), 0 while not known */
unsigned long iap2_port_rate(void);
/* a number of the iPod's own, from its serial number */
unsigned long iap2_device_id(void);
/* the log: packets, and lines of events (acclog) */
void iap2_log_packet(bool out, const uint8_t *p, size_t len);
void iap2_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* ---- the library and the player (library.c), for the control session ----- */

/* A track as iAP2 sends it. Its key is persistent: iTunesDB's dbid for a
 * song Finder synced, else a hash of its path (library.c says why). The
 * names are good until the next call; NULL when untagged. */
struct iap2_track
{
    uint64_t key;           /* 0: no track in this slot, skip it */
    const char *title, *album, *artist, *albumartist, *genre, *composer;
    uint64_t album_id, artist_id, albumartist_id, genre_id, composer_id;
    uint32_t length;        /* ms */
    int tracknum, discnum;
};
/* Slots run from 0 to the count; false past the end, or when the table has
 * gone (a rebuild): the library is then sent again from the start. */
int iap2_lib_slots(void);
bool iap2_lib_track(int n, struct iap2_track *t);
/* Changes whenever the tracks or their keys do; 0 without a table. */
uint32_t iap2_lib_revision(void);
/* Changes whenever the table stops being ready: what was sent of it before
 * is of another table, even if the new one has the same revision. */
uint32_t iap2_lib_table_gen(void);
/* Plays the tracks named by n keys, big-endian, from the start'th, as a job.
 * False when none is known, or the last is still to be started. */
bool iap2_lib_play_keys(const uint8_t *keys, size_t n, uint32_t start);
/* The playlists for the car, in a pool the library fills. A list's keys
 * are got one at a time. */
#define IAP2_LISTS_MAX 48
struct iap2_list
{
    uint64_t id;            /* the same at every connection */
    char name[64];
    uint32_t count;
};
/* the playlists made at Updating Library: how many, -1 without the table */
int iap2_lib_playlists(const struct iap2_list **all);
uint64_t iap2_lib_list_key(const struct iap2_list *l, uint32_t i);
/* the playlists' songs, by their database entries */
#define IAP2_POOL_MAX 4096

/* ---- the table's copy on the disk (copy.c) ------------------------------- */

/* The table as library.c holds it, and as its copy has it: a key by
 * database entry, 0 for none; the songs' entries in order[], sorted by key,
 * each key once; the playlists, their songs in pool[], one list after
 * another. */
struct iap2_table
{
    uint64_t *keys;             /* entries of them */
    uint32_t *order;            /* live of them */
    int entries, live;
    struct iap2_list *lists;    /* lists_n of them, and list_first[] */
    uint32_t *list_first;
    uint32_t *pool;             /* used of them */
    int lists_n;
    uint32_t used;
    uint32_t dbids, revision;
};
/* The copy is of the table made of the library whose stamp it has, and
 * stands for it only while the library's stamp now is the same: library.c
 * makes the stamp of everything the table is made of. Written whole or not
 * at all (FW_CACHE). False if it isn't in place. */
bool iap2_copy_save(const char *file, const struct iap2_table *t,
                    uint64_t stamp);
/* The stamp of the copy there, false without a copy of this format */
bool iap2_copy_stamp(const char *file, uint64_t *stamp);
/* Read into t's arrays, which have room for capacity entries, IAP2_LISTS_MAX
 * lists and IAP2_POOL_MAX songs, if it has this stamp and this many
 * entries, and is whole: its crc and every index checked, each key once and
 * in order, each list and song within the table. Anything else leaves in
 * t's arrays what was read, which the caller makes again: never taken as a
 * table. */
enum iap2_copy_result {
    IAP2_COPY_LOADED,
    IAP2_COPY_NONE,         /* no file */
    IAP2_COPY_STALE,        /* of another library */
    IAP2_COPY_DAMAGED,      /* short, too large, or not as written */
};
enum iap2_copy_result iap2_copy_load(const char *file, struct iap2_table *t,
                                     uint64_t stamp, int entries,
                                     int capacity);

/* The playing track, for Now Playing: false when nothing is loaded. */
struct iap2_now
{
    uint64_t key;
    uint32_t hash;          /* of its path: a new track */
    const char *title, *album, *artist, *albumartist;
    uint32_t length, elapsed;   /* ms */
    int tracknum;
};
bool iap2_player_now(struct iap2_now *np);
/* 0 stopped, 1 playing, 2 paused */
int iap2_player_state(void);
int iap2_player_queue_index(void);
int iap2_player_queue_count(void);
/* 0 off, 1 songs, 2 albums, as iAP2 has them; Except Albums as songs, as
 * iAP1 tells it */
int iap2_player_shuffle(void);
/* 0 off, 1 one, 2 all, as iAP2 has them */
int iap2_player_repeat(void);
/* another track follows the playing one by itself: not at the playlist's
 * end, nor on repeat one or A-B */
bool iap2_player_next_follows(void);
/* how much earlier than the playing track's end the next takes over by
 * itself, in ms: a crossfade's fade-out, 0 without */
uint32_t iap2_player_change_lead(void);
/* a hard disk woken, or kept on for its idle time from now, for a read soon;
 * nothing read, nothing waited for: 0 on flash, 1 it was asleep, 2 on */
int iap2_player_wake_disk(void);
/* the car's buttons: a HID consumer usage pressed */
void iap2_player_press(uint16_t usage);
/* the music resumed in place, or unpaused, as an iAP1 car's Play */
void iap2_player_resume(void);
/* as the car takes the audio: resumed as iAP1 resumes it at a session's
 * start, at the connection's first and after a bus reset that paused it */
void iap2_player_autoplay(void);
void iap2_player_seek(uint32_t ms);
/* the car took or left playback: for the connect guard */
void iap2_player_identified(void);
/* the iPod's name, as Finder named it */
void iap2_player_name(char *buf, size_t size);
/* 0 not charging, 1 charging, 2 charged; the battery in % */
int iap2_player_charging(void);
int iap2_player_battery(void);

/* The playing track's cover as a JPEG (artwork.c), its file's own or one
 * made, fetched on the covers' reader thread, which may wait for the disk:
 * start asks for it, false when it can't be had; ready is false until it is
 * known, the file's checked or one made, or none; size its bytes then, 0 for
 * none. Piece gives the bytes from at on, up to most, as they have come: 0
 * while the next have yet to, -1 if they can't (a read failed, or the cover
 * was let go); good until the caller yields; taken gives back the room of
 * those up to upto, once sent. Source is what it is, for the log; stop lets
 * it go, sent or not. */
bool iap2_art_start(void);
bool iap2_art_ready(void);
size_t iap2_art_size(void);
long iap2_art_piece(size_t at, size_t most, const uint8_t **data);
void iap2_art_taken(size_t upto);
const char *iap2_art_source(void);
void iap2_art_stop(void);
/* from the tick: the reader started again if it couldn't be */
void iap2_art_work(void);
/* the reader in a step of a car's cover, using the reserved block's cover
 * room and tags: the block is given back only once it isn't (library.c) */
bool iap2_cover_reading(void);

/* ---- jobs ------------------------------------------------------------------ */

/* Work that waits for playback or the disk, posted by the protocol and run
 * by iap2_run_jobs() (usb_iap2.h); forgotten as the session ends */
void iap2_jobs_reset(void);
/* the session a job is asked in, and whether it is still open (usbiap's
 * count, iap_worker_session() and iap_session_live()) */
unsigned int iap2_port_session(void);
bool iap2_port_live(unsigned int gen);

#endif /* IAP2_INTERNAL_H */
