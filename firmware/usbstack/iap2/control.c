/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Ported from PodBox's firmware/usbstack/usb_iap2_control.c (GPLv2+).
 * Message IDs and identification parameters from lvalen91/carplayd (public
 * domain), rust/carplayd/crates/iap2-core/src/spec.rs; now playing and HID
 * parameter layouts from usenocturne/nocturne, crates/iap2/src/csm/, for
 * facts only; message order and what an iPhone fills, from an iPhone in
 * PodBox's car. PodBox's docs/podbox/iap2-sources.md gives every source.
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

/* iAP2's control session, with the iPod as the phone. A message is 40 40,
 * its length and its ID, then parameters, each its length, its ID and its
 * data; a group parameter's data is more parameters. On the worker (iap2.h).
 *
 * - building and reading messages;
 * - the conversation, in the order a car takes it: once the link is up the
 *   iPod asks for the car's certificate, sends a challenge and accepts
 *   whatever answers it (the car proves itself to the phone, so no secret
 *   is needed and nothing is verified), asks the car to identify itself and
 *   accepts that too, then sends what an iPhone sends next. The car then
 *   starts what it wants: USB audio, now playing, its buttons;
 * - USB audio: the iAP sink takes playback, and the iPod announces the
 *   stream's rate, again whenever the car sets another;
 * - power: the answer to the car's StartPowerUpdates;
 * - the media library: every track in the table, sent as the link has
 *   room, then the playlists, each with its tracks as a file transfer; the
 *   tracks the car picks are played;
 * - now playing: the attributes the car asked for, whenever the track
 *   changes, its playback attributes whenever the state changes or the
 *   position jumps, the position twice a second, and the cover as a file
 *   transfer;
 * - the car's buttons: its HID report descriptor read for the consumer
 *   controls, and a control's press posted as the multimedia button the
 *   iPod's own remotes use;
 * - what waits for room: the answers and the changes told once that find
 *   the link full go as it empties, in order; one past OWED_MAX waiting
 *   is dropped, and logged. */

#include <stdio.h>
#include <string.h>
#include "config.h"
#include "system.h"
#include "kernel.h"

#include "iap2.h"

#define REQUEST_CERTIFICATE        0xAA00
#define CERTIFICATE                0xAA01
#define REQUEST_CHALLENGE_RESPONSE 0xAA02
#define CHALLENGE_RESPONSE         0xAA03
#define AUTHENTICATION_SUCCEEDED   0xAA05
#define START_IDENTIFICATION       0x1D00
#define IDENTIFICATION_INFORMATION 0x1D01
#define IDENTIFICATION_ACCEPTED    0x1D02
#define START_BLUETOOTH_PAIRING    0x0B00
#define STOP_BLUETOOTH_PAIRING     0x0B03
#define START_BT_CONNECTION        0x4E03
#define BT_CONNECTION_UPDATE       0x4E04
#define START_LIBRARY_INFORMATION  0x4C00
#define LIBRARY_INFORMATION        0x4C01
#define START_LIBRARY_UPDATES      0x4C03
#define LIBRARY_UPDATE             0x4C04
#define STOP_LIBRARY_UPDATES       0x4C05
#define PLAY_CURRENT_SELECTION     0x4C06
#define PLAY_LIBRARY_ITEMS         0x4C07
#define PLAY_LIBRARY_COLLECTION    0x4C08
#define PLAY_LIBRARY_SPECIAL       0x4C09
#define DEVICE_INFORMATION_UPDATE  0x4E09
#define DEVICE_LANGUAGE_UPDATE     0x4E0A
#define DEVICE_UUID_UPDATE         0x4E0C
#define CARPLAY_AVAILABILITY       0x4300
#define POWER_SOURCE_UPDATE        0xAE03
#define START_POWER_UPDATES        0xAE00
#define POWER_UPDATE               0xAE01
#define START_NOW_PLAYING          0x5000
#define NOW_PLAYING_UPDATE         0x5001
#define STOP_NOW_PLAYING           0x5002
#define SET_NOW_PLAYING            0x5003
#define START_HID                  0x6800
#define ACCESSORY_HID_REPORT       0x6802
#define STOP_HID                   0x6803
#define START_USB_AUDIO            0xDA00
#define USB_AUDIO_INFORMATION      0xDA01
#define STOP_USB_AUDIO             0xDA02

/* The iPod's UUID and its library's ID, RockWheel's own in an iPhone's
 * form, the last digits the iPod's (iap2_device_id()), so that a car tells
 * two apart. The library's is a UUID, then -MPN- for the device's own
 * library, then a version. Keep that form: PodBox found an ID ending
 * otherwise may be what silenced its car, and nothing has ruled that out. */
#define ID_LEN (36 + 1)
#define LIBRARY_ID_LEN (36 + 12 + 1)
static char device_uuid[ID_LEN];
static char library_id[LIBRARY_ID_LEN];

static void make_ids(void)
{
    const unsigned long id = iap2_device_id();
    snprintf(device_uuid, sizeof(device_uuid),
             "52570000-6970-6F64-2D77-%08lX0001", id);
    snprintf(library_id, sizeof(library_id),
             "52570000-6970-6F64-2D77-%08lX0002-MPN-26.6.2", id);
}

/* The car's choice of songs to play (PlayMediaLibraryItems) is not taken
 * for this long after it identifies: cars send one at once, which would
 * replace what the user was listening to. Its plain Play resumes in place
 * meanwhile, as later (RevisionOS's idea; this is RockWheel's own code). */
#define PLAY_GUARD (6 * HZ)

/* the iPod's name, read as the car identifies */
static char device_name[32];

/* ---- building and reading messages -------------------------------------- */

static struct
{
    uint8_t *b;
    size_t len, room, group;
    uint16_t id;
    bool ok;
} m;

static void event(const char *what, unsigned long c, unsigned long d)
{
    iap2_log("iap2 %s %lu %lu", what, c, d);
}

static bool msg_start(uint16_t id)
{
    m.b = iap2_message_start(&m.room);
    if (!m.b)
    {
        event("dropped", id, 0);
        return false;
    }
    m.b[0] = 0x40;
    m.b[1] = 0x40;
    m.b[4] = id >> 8;
    m.b[5] = id;
    m.len = 6;
    m.id = id;
    m.ok = true;
    return true;
}

static void param(uint16_t id, const void *data, size_t n)
{
    if (m.len + 4 + n > m.room)
    {
        m.ok = false;
        return;
    }
    m.b[m.len] = (4 + n) >> 8;
    m.b[m.len + 1] = 4 + n;
    m.b[m.len + 2] = id >> 8;
    m.b[m.len + 3] = id;
    if (n)
        memcpy(m.b + m.len + 4, data, n);
    m.len += 4 + n;
}

static void param_u8(uint16_t id, uint8_t v)
{
    param(id, &v, 1);
}

static void param_u16(uint16_t id, uint16_t v)
{
    uint8_t b[2] = {v >> 8, v};
    param(id, b, 2);
}

static void param_u32(uint16_t id, uint32_t v)
{
    uint8_t b[4] = {v >> 24, v >> 16, v >> 8, v};
    param(id, b, 4);
}

static void param_u64(uint16_t id, uint64_t v)
{
    uint8_t b[8];
    for (int i = 0; i < 8; i++)
        b[i] = v >> (56 - 8 * i);
    param(id, b, 8);
}

/* NUL-terminated, cut at 200 bytes on a character boundary */
static void param_str(uint16_t id, const char *s)
{
    size_t n = strlen(s);
    if (n > 200)
    {
        n = 200;
        while (n && ((uint8_t)s[n] & 0xC0) == 0x80)
            n--;
    }
    if (m.len + 4 + n + 1 > m.room)
    {
        m.ok = false;
        return;
    }
    param(id, s, n);
    m.b[m.len++] = 0;
    m.b[m.len - n - 5] = (4 + n + 1) >> 8;
    m.b[m.len - n - 4] = 4 + n + 1;
}

static void group_start(uint16_t id)
{
    m.group = m.len;
    param(id, NULL, 0);
}

/* not for a group that didn't fit: its start may be past the room */
static void group_end(void)
{
    if (!m.ok)
        return;
    const size_t n = m.len - m.group;
    m.b[m.group] = n >> 8;
    m.b[m.group + 1] = n;
}

/* quiet: not logged, as each of the library's updates and the position
 * twice a second, which would push the session's start out of the log */
static bool msg_send_as(bool quiet)
{
    if (!m.ok)
    {
        event("too long", m.id, m.len);
        return false;
    }
    m.b[2] = m.len >> 8;
    m.b[3] = m.len;
    if (!quiet)
        iap2_log_packet(true, m.b, m.len);
    iap2_message_send(m.len);
    return true;
}

static bool msg_send(void)
{
    return msg_send_as(false);
}

static void send_empty(uint16_t id)
{
    if (msg_start(id))
        msg_send();
}

/* the first parameter id in data[0..len), or NULL */
static const uint8_t *find(const uint8_t *data, size_t len, uint16_t id,
                           size_t *n)
{
    size_t off = 0;
    while (off + 4 <= len)
    {
        const size_t plen = data[off] << 8 | data[off + 1];
        if (plen < 4 || off + plen > len)
            break;
        if ((data[off + 2] << 8 | data[off + 3]) == id)
        {
            *n = plen - 4;
            return data + off + 4;
        }
        off += plen;
    }
    return NULL;
}

static uint32_t get_be(const uint8_t *p, size_t n)
{
    uint32_t v = 0;
    while (n--)
        v = v << 8 | *p++;
    return v;
}

/* ---- state -------------------------------------------------------------- */

static uint16_t car_receives[64];  /* what identification says it takes */
static size_t car_receives_n, car_sends_n;
static int bt_component = -1;      /* the car's Bluetooth component, or -1 */
static bool identified;
static long identified_at;
static long availability_due;      /* when to send CarPlayAvailability, or 0 */
static unsigned car_current;       /* mA PowerSourceUpdate offers, or 0 */
/* An iPhone waits about 20 ms after the car's AuthenticationResponse to
 * accept it, and 24 to 81 ms after its identification to accept that (its
 * logs, with PodBox's Mazda and a Lexus); the iPod does the same */
static long auth_due, ident_due;   /* when to send each, or 0 */

/* a time for the tick to act at, which is made to come then */
static long due_in(long ticks)
{
    const long due = current_tick + ticks;
    iap2_port_tick_soon(ticks);
    return due ? due : 1;
}

static uint8_t next_transfer = 0x80; /* file transfer IDs run 80 to FF */
static uint8_t artwork;            /* the artwork transfer just named, or 0 */
/* the cover's transfer: see the now playing part */
enum { ART_IDLE, ART_MAKING, ART_SETUP, ART_ANNOUNCED, ART_SENDING };
static struct
{
    int phase;
    uint8_t id;             /* 0 while a late cover has no transfer yet */
    uint8_t blank;          /* an empty transfer awaiting the car, or 0 */
    bool late;              /* the cover missed the first transfer */
    bool mid;               /* a cover after the session's first */
    bool again;             /* the session's first asked for already */
    uint32_t size, sent;
    long changed;           /* when the track's cover was asked for */
    long started;           /* when the making, or the setup, began */
} aw;
/* How long a cover is waited for, mid-session, before its track's transfer
 * goes empty and the cover late, as at a session's start after 300 ms. A
 * song's JPEG's head comes in tens of milliseconds from a disk that spins or
 * a flash one, a cover made in about half a second; a hard disk asleep
 * takes 1 to 2 s to spin up, longer than this: woken before a track's end
 * for the next one's (WAKE_BEFORE_END), at a skip its cover goes late. Not
 * longer: a car may hold its Now Playing screen while a transfer it was
 * told of isn't open, or time it out. Each cover's note gives the time it
 * took, to tune this by (the owner's choice, 1 s). */
#define COVER_WAIT HZ
/* How long before the playing track's end, in ms, a hard disk is woken for
 * the next track's cover, read at the change: 1 to 2 s of spin-up, and the
 * disk then on for its usual idle time, through the change. A crossfade's
 * change comes its fade-out earlier, and so does the wake. */
#define WAKE_BEFORE_END 3000
static uint32_t woken_for;        /* the track whose end the disk was woken for */
static bool no_file_session;      /* a file packet found the link without one */
/* the library on its way to the car: see the media library part */
static struct
{
    bool active;            /* the tracks are going */
    bool reset;             /* the next update opens with a reset */
    bool waiting;           /* for the table, to send it unasked */
    int lists;              /* LS_*: the playlists' progress */
    int next, slots;        /* the slot to send next, of */
    int n, rec, xfer;       /* playlists; the next record, the next tracks */
    uint32_t mask;          /* the item properties the car asked for */
    uint32_t tracks;        /* sent */
    uint32_t table;         /* iap2_lib_table_gen() of what is sent */
    char rev[24];           /* the revision once all is sent */
} lib;
enum { LS_IDLE, LS_RECORDS, LS_TRACKS };
static uint8_t list_ids[IAP2_LISTS_MAX];
/* a playlist on its way as a file transfer of track keys */
enum { LX_IDLE, LX_ANNOUNCED, LX_SENDING };
static struct
{
    int phase;
    const struct iap2_list *l;
    uint8_t id;
    uint32_t sent;          /* keys sent */
    long since;             /* when it was set up */
} lx;

/* the revision on the way, which no whole library has */
#define PARTIAL_REVISION "0"

static bool audio_on;
static unsigned long rate_sent;

static bool now_playing;
static uint32_t media_mask, playback_mask;
static uint32_t np_hash;           /* the track last described */
static int np_state;
static int np_modes;               /* shuffle << 2 | repeat, as last sent */
static unsigned long np_elapsed;
static long np_tick;
static bool np_full;

#define MAX_CONTROLS 24
struct control
{
    uint8_t report;     /* report ID, or 0 */
    uint16_t bit;       /* offset from the report's data */
    uint8_t size;
    uint8_t count;      /* > 1: an array of usages */
    uint16_t usage;     /* a bit's usage, or an array's first */
};
static struct control controls[MAX_CONTROLS];
static size_t n_controls;
static bool report_ids;
static uint8_t last_report[4][16];
static uint16_t last_report_id[4];  /* the ID + 1, 0 for a free slot */

/* the answers waiting for room, oldest first: see what waits for room */
enum
{
    OWE_POWER,          /* PowerUpdate: its attribute */
    OWE_AVAILABILITY,   /* CarPlayAvailability */
    OWE_BT_UPDATE,      /* BluetoothConnectionUpdate: the component */
    OWE_LIBRARY_INFO,   /* MediaLibraryInformation */
    OWE_LIBRARY_FLAG,   /* a library update of a flag: its ID << 8, value */
    OWE_LIBRARY_NOW,    /* the one of the playing track, without the table */
    OWE_LIBRARY_KEPT,   /* the one of the revision the car holds */
    OWE_FILE_END,       /* a file transfer's empty last piece: its ID */
    OWE_FILE_CANCEL,    /* a file transfer cancelled: its ID */
};
#define OWED_MAX 24 /* every kind at once, with room to spare */
static struct
{
    uint8_t what;
    uint16_t arg;
} owed[OWED_MAX];
static unsigned owed_first, owed_n;
static void owe(uint8_t what, uint16_t arg);
static void owed_pump(void);

/* The slots the library, the playlists, the cover, now playing and the
 * stream's rate may take: none while an answer waits, which goes first */
static size_t free_slots(void)
{
    return owed_n ? 0 : iap2_room();
}

static bool car_takes(uint16_t id)
{
    for (size_t i = 0; i < car_receives_n; i++)
        if (car_receives[i] == id)
            return true;
    return false;
}

static uint8_t transfer_id(void)
{
    const uint8_t id = next_transfer;
    next_transfer = next_transfer == 0xFF ? 0x80 : next_transfer + 1;
    return id;
}

void iap2_control_reset(void)
{
    owed_first = owed_n = 0;
    identified = false;
    aw.again = false;
    availability_due = 0;
    car_current = 0;
    auth_due = ident_due = 0;
    artwork = 0;
    if (aw.phase != ART_IDLE)
        iap2_art_stop();
    aw.phase = ART_IDLE;
    aw.blank = 0;
    woken_for = 0;
    no_file_session = false;
    lib.active = false;
    lib.waiting = false;
    lib.lists = LS_IDLE;
    lx.phase = LX_IDLE;
    car_receives_n = 0;
    now_playing = false;
    n_controls = 0;
    memset(last_report_id, 0, sizeof(last_report_id));
    rate_sent = 0;
    iap2_jobs_reset();
    /* the switch pauses, under the unplug setting: the track would
     * otherwise go on unheard at the jack */
    if (audio_on)
    {
        audio_on = false;
        iap2_port_audio(false);
    }
}

/* ---- USB audio ---------------------------------------------------------- */

/* The rate as an index into an iPhone's nine, in a uint8; an iPhone at
 * 44100 sends 7. It follows that with two uint32s, both 0 from the iPhone,
 * whose meaning is unknown. The stream is the iAP1 one's, at 32, 44.1 or
 * 48 kHz. */
static const unsigned long rates[] = {
    8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000,
};

/* not while the link is full or an answer waits: the tick sends it then,
 * the rate sent not being the stream's */
static void send_rate(unsigned long rate)
{
    size_t i = 0;
    while (i < ARRAYLEN(rates) - 1 && rates[i] != rate)
        i++;
    if (!free_slots() || !msg_start(USB_AUDIO_INFORMATION))
        return;
    param_u8(0, i);
    param_u32(1, 0);
    param_u32(2, 0);
    msg_send();
    rate_sent = rate;
}

/* The rate is the stream's own, the sink's as playback sets it (the
 * Playback Frequency setting and the track), told at each start, by the
 * tick if the link has no room now, and again whenever it changes; the car
 * then sets the stream to it, 44.1 kHz said while the rate is not known.
 * Then the music resumes as an iAP1 car's would at its session's start: at
 * the first connection, and after a bus reset that paused it
 * (iap2_player_autoplay()). */
static void start_audio(void)
{
    audio_on = true;
    iap2_port_audio(true);
    const unsigned long rate = iap2_port_rate();
    rate_sent = 0;
    send_rate(rate ? rate : 44100);
    iap2_player_autoplay();
}

static void stop_audio(void)
{
    if (!audio_on)
        return;
    audio_on = false;
    iap2_port_audio(false);
}

/* ---- power -------------------------------------------------------------- */

/* StartPowerUpdates lists the attributes the car wants, as a group of empty
 * parameters like StartNowPlayingUpdates'. An iPhone answers each one asked
 * for in a message of its own, 4, 5, 0, 1 and then 6: 4 `01`; 5 `02` at full
 * charge, read as the charging state (0 none, 1 charging, 2 charged);
 * 0 `uint16` 1500; 1 `01`; 6 `uint16` 100 at full charge, read as the
 * battery percentage. Attribute 0 is never more than the car's
 * PowerSourceUpdate offers: an iPhone gives a Lexus offering 1000 mA 1000,
 * and PodBox's Mazda, offering 3000, 1500. Each waits for room, the values
 * read as it goes: the Honda Civic asked behind its library's first
 * updates, and lost the battery's two to a full link. */
static void power_update(unsigned a)
{
    if (!msg_start(POWER_UPDATE))
        return;
    if (a == 5) /* on the car's power, not charging means charged */
        param_u8(a, iap2_player_charging() == 1 ? 1 : 2);
    else if (a == 0)
        param_u16(a, car_current ? MIN(car_current, 1500u) : 1500);
    else if (a == 6)
        param_u16(a, iap2_player_battery());
    else
        param_u8(a, 1);
    msg_send();
}

static void send_power_update(uint32_t wanted_mask)
{
    static const uint8_t order[] = {4, 5, 0, 1, 6};
    for (size_t i = 0; i < ARRAYLEN(order); i++)
        if (wanted_mask & 1u << order[i])
            owe(OWE_POWER, order[i]);
}

/* ---- media library ------------------------------------------------------ */

/* The library: 4C01 is a group per library (0 name, 1 ID, 2 type, 0 the
 * device's own). To 4C03, which names the revision the car holds and the
 * item properties it wants (parameter 2), the 4C04s an iPhone sends: the
 * first with 8 `00`, the second 9 `01`; then, unless the car holds this
 * revision already, the items (parameter 2, a group each) in updates of up
 * to a packet, the first opening with 6, a reset; the last carries the
 * revision and 7, the progress, 100. An update on the way carries the
 * revision before this one and progress 0, so a car cut off mid-way asks
 * again from the start. Every track goes, by its key, from the table in
 * memory, as fast as packets leave and a few slots short of full; without
 * the table the library is the playing track alone. An iPhone's own library
 * always holds tracks, and PodBox's car read nothing more after an empty
 * one.
 *
 * The playlists follow the tracks, each as parameter 3, a group of 0 its
 * ID, 1 its name, 2 the folder it is in, 3 0 and 4 whether it is a folder,
 * then 5 the ID of the file transfer that sends its tracks: [ID, 04, 8-byte
 * size, 00 04, the playlist's 8-byte ID, the library ID and a 0], then the
 * tracks' keys, 8 bytes each in order. The car plays one by sending those
 * keys back. They go as many to an update as a packet holds, each update
 * complete in itself with a revision of its own and progress 100, as an
 * iPhone sends a change. Trap: PodBox's car reloads its library at every
 * complete update, and holding 100 back leaves it reading. */

static void send_library_information(void)
{
    if (!msg_start(LIBRARY_INFORMATION))
        return;
    group_start(0);
    param_str(0, device_name);
    param_str(1, library_id);
    param_u8(2, 0);
    group_end();
    msg_send();
}

/* a name and its ID, where the track has the name */
static void named(uint32_t mask, unsigned id_param, uint64_t id,
                  const char *name)
{
    if (!name || !*name)
        return;
    if ((mask & 1u << id_param) && id)
        param_u64(id_param, id);
    if (mask & 1u << (id_param + 1))
        param_str(id_param + 1, name);
}

static void put_track(const struct iap2_track *t, uint32_t mask)
{
    group_start(2);
    if (mask & 1u << 0)
        param_u64(0, t->key);   /* now playing's ID for it too */
    if ((mask & 1u << 1) && t->title)
        param_str(1, t->title);
    if (mask & 1u << 2)
        param_u8(2, 0);
    if (mask & 1u << 3)
        param_u8(3, 0);
    if ((mask & 1u << 4) && t->length)
        param_u32(4, t->length);
    named(mask, 5, t->album_id, t->album);
    if ((mask & 1u << 7) && t->tracknum > 0)
        param_u16(7, t->tracknum);
    if ((mask & 1u << 9) && t->discnum > 0)
        param_u16(9, t->discnum);
    named(mask, 11, t->artist_id, t->artist);
    named(mask, 13, t->albumartist_id, t->albumartist);
    named(mask, 15, t->genre_id, t->genre);
    named(mask, 17, t->composer_id, t->composer);
    if (mask & 1u << 19)
        param_u8(19, 0);
    if (mask & 1u << 25)
        param_u8(25, 1);
    if (mask & 1u << 27)
        param_u16(27, 0);
    group_end();
}

static uint32_t hash(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s)
        h = (h ^ (uint8_t)*s++) * 16777619u;
    return h;
}

/* the playing track, for a library without the table */
static bool track_now(struct iap2_track *t)
{
    struct iap2_now np;
    memset(t, 0, sizeof(*t));
    if (!iap2_player_now(&np))
        return false;
    t->key = np.key;
    t->title = np.title;
    t->album = np.album;
    t->artist = np.artist;
    t->albumartist = np.albumartist;
    t->album_id = t->album ? hash(t->album) : 0;
    t->artist_id = t->artist ? hash(t->artist) : 0;
    t->albumartist_id = t->albumartist ? hash(t->albumartist) : 0;
    t->length = np.length;
    t->tracknum = np.tracknum;
    return true;
}

static void library_flag(unsigned id, uint8_t value)
{
    if (msg_start(LIBRARY_UPDATE))
    {
        param_str(0, library_id);
        param_u8(id, value);
        msg_send();
    }
}

static void lists_start(void);
static void lists_stop(void);

/* without the table, the playing track: always revision 1, as the track
 * goes again at every connection */
static void library_now(void)
{
    struct iap2_track t;
    if (!msg_start(LIBRARY_UPDATE))
        return;
    param_str(0, library_id);
    if (track_now(&t))
        put_track(&t, lib.mask);
    param_str(1, "1");
    param_u8(7, 100);
    msg_send();
}

/* the revision the car holds, now complete with the playlists that follow */
static void library_kept(void)
{
    if (!msg_start(LIBRARY_UPDATE))
        return;
    param_str(0, library_id);
    param_str(1, lib.rev);
    param_u8(7, 100);
    msg_send();
}

/* updates while there is room, each as many tracks as a packet holds */
static void library_pump(void)
{
    if (lib.active && lib.table != iap2_lib_table_gen())
    {
        lib.active = false;
        lib.waiting = true;
    }
    while (lib.active && free_slots() > 2 && msg_start(LIBRARY_UPDATE))
    {
        int items = 0;
        param_str(0, library_id);
        if (lib.reset)
        {
            param(6, NULL, 0);
            lib.reset = false;
        }
        while (lib.next < lib.slots)
        {
            struct iap2_track t;
            if (!iap2_lib_track(lib.next, &t))
            {
                /* the table is being made again: the tick sends it again,
                 * from the start, once it is back */
                lib.active = false;
                lib.waiting = true;
                break;
            }
            if (!t.key)
            {
                lib.next++;
                continue;
            }
            const size_t mark = m.len;
            put_track(&t, lib.mask);
            /* room left for the revision and the progress after it */
            if (!m.ok || m.len + 4 + sizeof(lib.rev) + 5 > m.room)
            {
                m.len = mark;
                m.ok = true;
                if (!items)
                    lib.next++; /* a track no packet holds */
                break;
            }
            lib.next++;
            items++;
        }
        lib.tracks += items;
        const bool done = lib.active && lib.next >= lib.slots;
        param_str(1, done ? lib.rev : PARTIAL_REVISION);
        param_u8(7, done ? 100 : 0);
        /* the first and the last of them in the log */
        msg_send_as(!lib.reset && !done && lib.tracks != (uint32_t)items);
        if (done)
        {
            lib.active = false;
            event("library sent, tracks", lib.tracks, lib.slots);
            lists_start();
        }
    }
}

static void library_start(uint32_t revision, uint32_t mask,
                          const char *car_revision);

/* Each of the answer's own messages waits for room, and the tracks or the
 * playlists after them */
static void send_library_updates(uint32_t mask, const char *car_revision)
{
    const uint32_t revision = iap2_lib_revision();

    owe(OWE_LIBRARY_FLAG, 8 << 8 | 0);
    owe(OWE_LIBRARY_FLAG, 9 << 8 | 1);
    if (!revision)
    {
        /* The table may come later (Updating Library at a start); the car's
         * request is a subscription, so the whole library follows unasked
         * when it can, as an iPhone sends a change. */
        lib.waiting = true;
        lib.mask = mask;
        owe(OWE_LIBRARY_NOW, 0);
        return;
    }
    library_start(revision, mask, car_revision);
}

/* The whole library, or the playlists alone to a car that holds these
 * tracks already. The revision is the tracks' and a stamp of this sending:
 * the playlists, unlike the tracks, may have changed. */
static void library_start(uint32_t revision, uint32_t mask,
                          const char *car_revision)
{
    char tracks[12];
    const size_t n = snprintf(tracks, sizeof(tracks), "%lu",
                              (unsigned long)revision);

    lib.waiting = false;
    lib.mask = mask;
    lib.table = iap2_lib_table_gen();
    snprintf(lib.rev, sizeof(lib.rev), "%s.%lu", tracks,
             (unsigned long)current_tick);
    if (car_revision && !strncmp(car_revision, tracks, n) &&
        (car_revision[n] == '\0' || car_revision[n] == '.'))
    {
        owe(OWE_LIBRARY_KEPT, 0);
        event("library kept by the car, revision", revision, 0);
        lists_start();
        return;
    }
    lib.active = true;
    lib.reset = true;
    lib.next = 0;
    lib.tracks = 0;
    lib.slots = iap2_lib_slots();
    library_pump();
}

static bool file_packet(uint8_t id, uint8_t op, const uint8_t *data,
                        size_t n);
static size_t file_room(void);

/* [ID, 04, size, 00 04], its ID and the library's */
static void start_transfer(uint8_t id, const struct iap2_list *l)
{
    uint8_t b[8 + 2 + 8 + LIBRARY_ID_LEN];
    const uint32_t size = l->count * 8;
    size_t n = 0;

    memset(b, 0, 4);
    n = 4;
    b[n++] = size >> 24;
    b[n++] = size >> 16;
    b[n++] = size >> 8;
    b[n++] = size;
    b[n++] = 0;
    b[n++] = 4;
    for (int i = 56; i >= 0; i -= 8)
        b[n++] = l->id >> i;
    const size_t id_len = strlen(library_id) + 1;
    memcpy(b + n, library_id, id_len);
    n += id_len;
    lx.id = id;
    lx.l = l;
    lx.sent = 0;
    lx.since = current_tick;
    lx.phase = LX_ANNOUNCED;
    file_packet(id, 0x04, b, n);
}

/* As many playlists' records as a packet holds, in one update. False to
 * try again when there is room. */
static bool send_records(const struct iap2_list *all)
{
    char rev[sizeof(lib.rev) + 6];
    int records = 0;

    if (free_slots() < 3 || !msg_start(LIBRARY_UPDATE))
        return false;
    param_str(0, library_id);
    while (lib.rec < lib.n)
    {
        const struct iap2_list *l = &all[lib.rec];
        const size_t mark = m.len;
        group_start(3);
        param_u64(0, l->id);
        param_str(1, l->name);
        param_u64(2, 0);
        param_u8(3, 0);
        param_u8(4, 0);
        list_ids[lib.rec] = transfer_id();
        param_u8(5, list_ids[lib.rec]);
        group_end();
        /* room left for the revision and the progress after it */
        if (!m.ok || m.len + 4 + sizeof(rev) + 5 > m.room)
        {
            m.len = mark;
            m.ok = true;
            if (!records)
                lib.rec++;  /* one no packet holds */
            break;
        }
        lib.rec++;
        records++;
    }
    snprintf(rev, sizeof(rev), "%s.%d", lib.rev, lib.rec);
    param_str(1, rev);
    param_u8(7, 100);
    msg_send();
    return true;
}

static void list_done(void)
{
    lib.xfer++;
    lx.phase = LX_IDLE;
}

/* the playlists, as far as the link has room */
static void list_pump(void)
{
    const struct iap2_list *all;

    /* the playlists of a table made again since their round began: the
     * transfer under way ended, the whole library sent again as the tick
     * sends it once the table is back */
    if (lib.lists != LS_IDLE && lib.table != iap2_lib_table_gen())
    {
        lists_stop();
        lib.waiting = true;
        return;
    }
    while (lib.lists == LS_RECORDS && lib.rec < lib.n)
    {
        if (iap2_lib_playlists(&all) < 0 || !send_records(all))
            return;
    }
    if (lib.lists == LS_RECORDS)
        lib.lists = LS_TRACKS;

    if (lx.phase == LX_IDLE && lib.lists == LS_TRACKS)
    {
        if (iap2_lib_playlists(&all) < 0 || lib.xfer >= lib.n)
        {
            event("playlists sent", lib.n, 0);
            lib.lists = LS_IDLE;
        }
        else if (free_slots() > 0)
            start_transfer(list_ids[lib.xfer], &all[lib.xfer]);
    }
    /* a car that never answers the setup does not hold up the rest */
    if (lx.phase == LX_ANNOUNCED && TIME_AFTER(current_tick, lx.since + 5 * HZ))
    {
        owe(OWE_FILE_CANCEL, lx.id);
        list_done();
    }
    while (lx.phase == LX_SENDING && free_slots() > 1)
    {
        const struct iap2_list *l = lx.l;
        size_t room;
        uint8_t *b = iap2_file_start(&room);
        if (!b || room < 2 + 8)
            break;
        const uint32_t n = MIN(l->count - lx.sent, (uint32_t)((room - 2) / 8));
        for (uint32_t i = 0; i < n; i++)
        {
            const uint64_t key = iap2_lib_list_key(l, lx.sent + i);
            for (int k = 0; k < 8; k++)
                b[2 + i * 8 + k] = key >> (56 - k * 8);
        }
        const bool first = !lx.sent, last = lx.sent + n >= l->count;
        /* a key read while the table was being made again is 0 */
        if (lib.table != iap2_lib_table_gen())
        {
            lists_stop();
            lib.waiting = true;
            break;
        }
        b[0] = lx.id;
        b[1] = first ? (last ? 0xC0 : 0x80) : (last ? 0x40 : 0x00);
        if (!iap2_file_send(2 + n * 8))
        {
            no_file_session = true;
            lx.phase = LX_IDLE;
            lib.lists = LS_IDLE;
            break;
        }
        lx.sent += n;
        if (last)
            list_done();
    }
}

/* ends the playlists' round, and the transfer under way */
static void lists_stop(void)
{
    if (lx.phase != LX_IDLE)
    {
        owe(OWE_FILE_CANCEL, lx.id);
        lx.phase = LX_IDLE;
    }
    lib.lists = LS_IDLE;
}

static void lists_start(void)
{
    lists_stop();
    lib.n = iap2_lib_playlists(NULL);
    if (lib.n <= 0 || no_file_session)
        return;
    lib.rec = lib.xfer = 0;
    lib.lists = LS_RECORDS;
    list_pump();
}

static void artwork_pump(void);

void iap2_control_room(void)
{
    owed_pump();
    artwork_pump();
    library_pump();
    list_pump();
}

/* ---- now playing -------------------------------------------------------- */

/* MediaItemAttributes and PlaybackAttributes sub-parameters */
#define MI_PERSISTENT_ID 0x00
#define MI_TITLE         0x01
#define MI_DURATION      0x04
#define MI_ALBUM         0x06
#define MI_TRACK_NUMBER  0x07
#define MI_ARTIST        0x0C
#define MI_ALBUM_ARTIST  0x0E
#define MI_LIKE_SUPPORTED 0x15 /* 0x15 to 0x18: like and ban, bools */
#define MI_BANNED        0x18
#define MI_ARTWORK       0x1A /* a file transfer's ID */
#define MI_CHAPTER_COUNT 0x1B
#define PB_STATE         0x00
#define PB_POSITION      0x01
#define PB_QUEUE_INDEX   0x02
#define PB_QUEUE_COUNT   0x03
#define PB_CHAPTER_INDEX 0x04
#define PB_SHUFFLE       0x05
#define PB_REPEAT        0x06
#define PB_APP_NAME      0x07
#define PB_LIBRARY       0x08 /* the library the track is in */
#define PB_SPEED         0x0C /* percent */
#define PB_SEEKABLE      0x0D
#define PB_QUEUE_LIST    0x0E /* 1: the queue's list follows */
#define PB_APP_BUNDLE    0x10

/* The app playing, as an iPhone names its Music app: what every head unit
 * has been made against, as with "iPod USB Interface". PodBox sends its
 * own name and bundle, which its one car took too. */
#define APP_NAME   "Music"
#define APP_BUNDLE "com.apple.Music"

#define DEFAULT_MEDIA \
    (1u << MI_PERSISTENT_ID | 1u << MI_TITLE | 1u << MI_DURATION | \
     1u << MI_ALBUM | 1u << MI_ARTIST)
#define DEFAULT_PLAYBACK \
    (1u << PB_STATE | 1u << PB_POSITION | 1u << PB_QUEUE_INDEX | \
     1u << PB_QUEUE_COUNT)

/* the attribute IDs a StartNowPlayingUpdates group lists, as a mask */
static uint32_t wanted(const uint8_t *g, size_t len, uint32_t fallback)
{
    if (!g)
        return fallback;
    uint32_t mask = 0;
    for (size_t off = 0; off + 4 <= len;)
    {
        const size_t plen = g[off] << 8 | g[off + 1];
        const unsigned id = g[off + 2] << 8 | g[off + 3];
        if (plen < 4)
            break;
        if (id < 32)
            mask |= 1u << id;
        off += plen;
    }
    return mask;
}

/* Artwork goes on the file transfer session, a transfer named by its ID in
 * the track's attribute 26. An iPhone opens one with every track, even with
 * nothing to send: [ID, 04 setup, 8-byte size, 00 02 for artwork]; the car
 * answers [ID, 01] to go; the data follows in pieces of [ID, op, bytes], op
 * C0 for the only piece, else 80 the first, 00 the middle ones and 40 the
 * last; the car answers [ID, 05], and [ID, 02] cancels either way. Without
 * it PodBox's car waited half a second before its media library. The cover
 * (artwork.c) is fetched at each change of track, the song's own JPEG or one
 * made from ArtworkDB, and its setup, which states its size, goes when it
 * has come. At a session's start the transfer goes empty after 300 ms if it
 * hasn't, for that half second; later the cover is waited for up to
 * COVER_WAIT, as a car may miss a late cover after an empty transfer (the
 * Honda Civic's covers came only now and then). A cover that comes after an
 * empty one follows as an iPhone sends one: the track's attribute 26 again,
 * naming a new transfer, and the cover in that. Trap: a track left with only
 * the empty one shows the car's own picture, often the artist's. The pieces
 * are as long as the car takes packets, up to IAP2_MAX_PACKET at high speed
 * and a control message's at full speed (link.c). Each cover's setup is
 * noted with what it is and how long it took, and the car's answers to
 * it. Op values for pieces after the first from Nocturne
 * (session/file_transfer.rs), facts only. */

/* False when it did not go: no free slot, more than a packet holds, or no
 * file transfer session on the link */
static bool file_packet(uint8_t id, uint8_t op, const uint8_t *data,
                        size_t n)
{
    size_t room;
    uint8_t *b = iap2_file_start(&room);
    if (!b || n + 2 > room)
        return false;
    b[0] = id;
    b[1] = op;
    if (n)
        memcpy(b + 2, data, n);
    if (!iap2_file_send(n + 2))
    {
        no_file_session = true;
        return false;
    }
    return true;
}

/* the data bytes the next file packet has room for, after its [ID, op] */
static size_t file_room(void)
{
    size_t room;
    return iap2_file_start(&room) && room > 2 ? room - 2 : 0;
}

/* A setup that finds no free slot, or an answer waiting, is ART_SETUP, sent
 * again by the pump for five seconds (PodBox df287ce13f) */
static void announce_artwork(uint32_t size)
{
    const uint8_t setup[10] = {0, 0, 0, 0, size >> 24, size >> 16,
                               size >> 8, size, 0, 2};
    aw.size = size;
    if (!free_slots() || !file_packet(aw.id, 0x04, setup, sizeof(setup)))
    {
        if (no_file_session)
        {
            iap2_art_stop();
            aw.phase = ART_IDLE;
        }
        else if (aw.phase != ART_SETUP)
        {
            aw.phase = ART_SETUP;
            aw.started = current_tick;
        }
        return;
    }
    iap2_log("iap2 cover %02x: %s, %lu bytes, setup %ld ms after the track",
             aw.id, size ? iap2_art_source() : "none", (unsigned long)size,
             (current_tick - aw.changed) * 1000 / HZ);
    aw.started = current_tick;
    aw.phase = ART_ANNOUNCED;
}

/* a new track's transfer, the last one cancelled if it is still going */
static void start_artwork(uint8_t id)
{
    if (aw.phase != ART_IDLE)
    {
        iap2_art_stop();
        if (aw.id)
            owe(OWE_FILE_CANCEL, aw.id);
        aw.phase = ART_IDLE;
    }
    /* no cover goes without a file transfer session */
    if (no_file_session)
        return;
    aw.id = id;
    aw.sent = 0;
    aw.late = false;
    aw.changed = current_tick;
    aw.mid = aw.again;
    aw.again = true;
    if (iap2_art_start())
    {
        aw.phase = ART_MAKING;
        aw.started = current_tick;
        /* come already: its setup now */
        if (iap2_art_ready())
            artwork_pump();
    }
    else
        announce_artwork(0);
}

/* the empty transfer, while the cover is still being fetched; tried again
 * at the next pump if the link had no room */
static void blank_artwork(void)
{
    static const uint8_t setup[10] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 2};
    if (!file_packet(aw.id, 0x04, setup, sizeof(setup)))
        return;
    iap2_log("iap2 cover %02x: empty, %ld ms after the track; the cover late",
             aw.id, (current_tick - aw.changed) * 1000 / HZ);
    aw.blank = aw.id;
    aw.id = 0;
    aw.late = true;
}

/* The cover made late: attribute 26 again, then its setup. False to try
 * again when there is room. */
static bool announce_late_artwork(uint32_t size)
{
    if (!now_playing || !(media_mask & 1u << MI_ARTWORK))
    {
        iap2_art_stop();
        aw.phase = ART_IDLE;
        return true;
    }
    if (free_slots() < 3 || !msg_start(NOW_PLAYING_UPDATE))
        return false;
    aw.id = transfer_id();
    group_start(0);
    param_u8(MI_ARTWORK, aw.id);
    group_end();
    msg_send();
    announce_artwork(size);
    return true;
}

static void artwork_pump(void)
{
    if (aw.phase == ART_SETUP)
    {
        if (TIME_AFTER(current_tick, aw.started + 5 * HZ))
        {
            iap2_art_stop();
            aw.phase = ART_IDLE;
        }
        else
            announce_artwork(aw.size);
    }
    if (aw.phase == ART_MAKING)
    {
        if (iap2_art_ready())
        {
            const size_t size = iap2_art_size();
            if (!size)
            {
                if (aw.late)
                    aw.phase = ART_IDLE;
                else
                    announce_artwork(0);
            }
            else if (!aw.late)
                announce_artwork(size);
            else if (!announce_late_artwork(size))
                return;
        }
        /* mid-session the track's own transfer waits for its cover, a while;
         * at the session's start it goes empty after 300 ms, as PodBox's
         * car waited for it before its library */
        else if (!aw.late && free_slots() > 0 &&
                 TIME_AFTER(current_tick, aw.started
                            + (aw.mid ? COVER_WAIT : HZ * 3 / 10)))
            blank_artwork();
    }
    /* a car that never answers the setup does not hold up the next */
    if (aw.phase == ART_ANNOUNCED &&
        TIME_AFTER(current_tick, aw.started + 5 * HZ))
    {
        iap2_log("iap2 cover %02x: no answer from the car", aw.id);
        owe(OWE_FILE_CANCEL, aw.id);
        iap2_art_stop();
        aw.phase = ART_IDLE;
    }
    /* each piece as it has come: a file's JPEG is read as it goes, and the
     * reader wakes the worker as it has read more */
    while (aw.phase == ART_SENDING && free_slots() > 1)
    {
        const uint8_t *data;
        const size_t room = file_room();
        const long take = room ? iap2_art_piece(aw.sent,
                                                MIN(aw.size - aw.sent, room),
                                                &data) : 0;
        if (take < 0)
        {
            /* the file's read failed on its way, or was cut by a plugin's
             * start, artwork.c's note says which: the transfer cancelled */
            iap2_log("iap2 cover %02x: cancelled, at %lu of %lu bytes",
                     aw.id, (unsigned long)aw.sent, (unsigned long)aw.size);
            owe(OWE_FILE_CANCEL, aw.id);
            iap2_art_stop();
            aw.phase = ART_IDLE;
            break;
        }
        if (!take)
            break;
        const bool first = !aw.sent, last = aw.sent + take >= aw.size;
        if (!file_packet(aw.id,
                         first ? (last ? 0xC0 : 0x80) : (last ? 0x40 : 0x00),
                         data, take))
            break;
        aw.sent += take;
        iap2_art_taken(aw.sent);
        if (last)
        {
            aw.phase = ART_IDLE;    /* the car's 05 needs no answer */
            event("cover sent, bytes", aw.size, 0);
            iap2_art_stop();        /* its file closed */
        }
    }
}

/* the car's answer to a cover's transfer, for the log */
static void cover_answer(uint8_t id, uint8_t op)
{
    iap2_log("iap2 cover %02x: the car %s %02x", id,
             op == 0x01 ? "says go" : op == 0x02 ? "cancels"
             : op == 0x05 ? "has it" : "answers", op);
}

void iap2_control_file(const uint8_t *data, size_t len)
{
    if (len < 2)
        return;
    if (lx.phase >= LX_ANNOUNCED && data[0] == lx.id)
    {
        if (data[1] == 0x01 && lx.phase == LX_ANNOUNCED)
        {
            lx.phase = LX_SENDING;
            list_pump();
        }
        else if (data[1] == 0x02)
            list_done();
        return;
    }
    if ((aw.blank && data[0] == aw.blank) || (aw.id && data[0] == aw.id))
        cover_answer(data[0], data[1]);
    if (aw.blank && data[0] == aw.blank)
    {
        if (data[1] == 0x01)
            owe(OWE_FILE_END, aw.blank);
        if (data[1] == 0x01 || data[1] == 0x02)
            aw.blank = 0;
        return;
    }
    if (!aw.id || data[0] != aw.id)
        return;
    if (data[1] == 0x01 && aw.phase == ART_ANNOUNCED)
    {
        if (aw.size)
        {
            aw.phase = ART_SENDING;
            artwork_pump();
        }
        else
        {
            owe(OWE_FILE_END, aw.id);
            aw.phase = ART_IDLE;
        }
    }
    else if (data[1] == 0x02 && aw.phase != ART_IDLE)
    {
        iap2_art_stop();
        aw.phase = ART_IDLE;
    }
}

static void send_now_playing(bool media)
{
    struct iap2_now np;
    const bool have = iap2_player_now(&np);
    if (!msg_start(NOW_PLAYING_UPDATE))
        return;
    if (media && have)
    {
        group_start(0);
        if (media_mask & 1u << MI_PERSISTENT_ID)
            param_u64(MI_PERSISTENT_ID, np.key);
        if ((media_mask & 1u << MI_TITLE) && np.title)
            param_str(MI_TITLE, np.title);
        if (media_mask & 1u << MI_DURATION)
            param_u32(MI_DURATION, np.length);
        if ((media_mask & 1u << MI_ALBUM) && np.album)
            param_str(MI_ALBUM, np.album);
        if ((media_mask & 1u << MI_TRACK_NUMBER) && np.tracknum > 0)
            param_u16(MI_TRACK_NUMBER, np.tracknum);
        if ((media_mask & 1u << MI_ARTIST) && np.artist)
            param_str(MI_ARTIST, np.artist);
        if ((media_mask & 1u << MI_ALBUM_ARTIST) && np.albumartist)
            param_str(MI_ALBUM_ARTIST, np.albumartist);
        for (unsigned a = MI_LIKE_SUPPORTED; a <= MI_BANNED; a++)
            if (media_mask & 1u << a)
                param_u8(a, 0);
        if (media_mask & 1u << MI_CHAPTER_COUNT)
            param_u16(MI_CHAPTER_COUNT, 0);
        if (media_mask & 1u << MI_ARTWORK)
        {
            artwork = transfer_id();
            param_u8(MI_ARTWORK, artwork);
        }
        group_end();
    }
    group_start(1);
    if (playback_mask & 1u << PB_STATE)
        param_u8(PB_STATE, np_state);
    if (playback_mask & 1u << PB_POSITION)
        param_u32(PB_POSITION, np_elapsed);
    if (playback_mask & 1u << PB_QUEUE_INDEX)
        param_u32(PB_QUEUE_INDEX, iap2_player_queue_index());
    if (playback_mask & 1u << PB_QUEUE_COUNT)
        param_u32(PB_QUEUE_COUNT, iap2_player_queue_count());
    if (playback_mask & 1u << PB_CHAPTER_INDEX)
        param_u32(PB_CHAPTER_INDEX, 0);
    if (playback_mask & 1u << PB_SHUFFLE)
        param_u8(PB_SHUFFLE, iap2_player_shuffle());
    if (playback_mask & 1u << PB_REPEAT)
        param_u8(PB_REPEAT, iap2_player_repeat());
    if (playback_mask & 1u << PB_APP_NAME)
        param_str(PB_APP_NAME, APP_NAME);
    if (playback_mask & 1u << PB_LIBRARY)
        param_str(PB_LIBRARY, library_id);
    if (playback_mask & 1u << PB_SPEED)
        param_u16(PB_SPEED, 100);
    if (playback_mask & 1u << PB_SEEKABLE)
        param_u8(PB_SEEKABLE, 1);
    /* No list of the queue goes: an iPhone sends 0 when the car chose what
     * plays, and the car then shows the queue by its index and count. */
    if (playback_mask & 1u << PB_QUEUE_LIST)
        param_u8(PB_QUEUE_LIST, 0);
    if (playback_mask & 1u << PB_APP_BUNDLE)
        param_str(PB_APP_BUNDLE, APP_BUNDLE);
    group_end();
    msg_send();
    if (artwork)
        start_artwork(artwork);
    artwork = 0;
}

/* The position alone, as an iPhone sends it about twice a second while
 * playing: PodBox's car does not run the position on itself, and its
 * progress bar stays at 0:00 without. False when the link has no slot to
 * spare: one is kept for a change of track or state (PodBox df287ce13f). */
static bool send_position(unsigned long elapsed)
{
    if (!(playback_mask & 1u << PB_POSITION))
        return true;
    if (free_slots() < 2 || !msg_start(NOW_PLAYING_UPDATE))
        return false;
    group_start(1);
    param_u32(PB_POSITION, elapsed);
    group_end();
    return msg_send_as(true);
}

/* A hard disk woken, or kept on, WAKE_BEFORE_END before the playing
 * track's end for the next track's cover: while covers go to the car, the
 * music plays and another track follows by itself. Once on a track's way to
 * its end, again only if it is wound back before that. The wake is posted to
 * the storage's thread, not waited for here. */
static void wake_for_next_cover(const struct iap2_now *np, int state)
{
    if (!np->length || !(media_mask & 1u << MI_ARTWORK) || no_file_session)
        return;
    const uint32_t left = np->length > np->elapsed ? np->length - np->elapsed
                                                   : 0;
    if (left > WAKE_BEFORE_END + iap2_player_change_lead())
    {
        woken_for = 0;
        return;
    }
    if (np->hash == woken_for || state != 1 || !iap2_player_next_follows())
        return;
    woken_for = np->hash;
    const int disk = iap2_player_wake_disk();
    if (disk)
        iap2_log("iap2 cover: the disk %s for the next, %lu ms before the end",
                 disk == 1 ? "woken" : "kept on", (unsigned long)left);
}

/* What changed since the last update: the track, the state, or a position
 * more than three seconds from where the last one runs on to; and while
 * playing, the position every half second. */
static void poll_now_playing(void)
{
    struct iap2_now np;
    const bool have = iap2_player_now(&np);
    const uint32_t key = have ? np.hash : 0;
    const int state = iap2_player_state();
    if (have)
        wake_for_next_cover(&np, state);
    const unsigned long elapsed = have ? np.elapsed : 0;
    unsigned long expected = np_elapsed;
    if (np_state == 1)
        expected += (current_tick - np_tick) * 1000 / HZ;
    const long drift = (long)elapsed - (long)expected;
    const bool track = key != np_hash || np_full;
    const int modes = iap2_player_shuffle() << 2 | iap2_player_repeat();
    if (!track && state == np_state && modes == np_modes &&
        drift < 3000 && drift > -3000)
    {
        if (state == 1 && TIME_AFTER(current_tick, np_tick + HZ / 2) &&
            send_position(elapsed))
        {
            np_elapsed = elapsed;
            np_tick = current_tick;
        }
        return;
    }
    /* not with no free slot, or an answer waiting: what changed is still to
     * send at the next */
    if (!free_slots())
        return;
    np_hash = key;
    np_state = state;
    np_modes = modes;
    np_elapsed = elapsed;
    np_tick = current_tick;
    np_full = false;
    send_now_playing(track);
}

/* ---- the car's buttons -------------------------------------------------- */

/* The input controls of a HID report descriptor on the consumer page: each
 * one-bit variable as itself, each array as its run of usages. */
static void parse_hid(const uint8_t *d, size_t len)
{
    uint32_t page = 0, size = 0, num = 0, id = 0, logical_min = 0;
    uint32_t usages[16], usage_min = 0;
    size_t n_usages = 0;
    uint32_t bits[8] = {0}; /* per report ID, mod 8 */

    n_controls = 0;
    report_ids = false;
    for (size_t i = 0; i < len;)
    {
        const uint8_t prefix = d[i];
        if (prefix == 0xFE) /* a long item */
        {
            i += 3 + (i + 1 < len ? d[i + 1] : 0);
            continue;
        }
        const size_t n = (prefix & 3) == 3 ? 4 : prefix & 3;
        if (i + 1 + n > len)
            break;
        const uint32_t v = n == 4 ? d[i + 1] | d[i + 2] << 8 |
                                    (uint32_t)d[i + 3] << 16 |
                                    (uint32_t)d[i + 4] << 24
                         : n == 2 ? (uint32_t)(d[i + 1] | d[i + 2] << 8)
                         : n == 1 ? d[i + 1] : 0u;
        i += 1 + n;
        switch (prefix & 0xFC)
        {
        case 0x04: page = v; break;          /* Usage Page */
        case 0x14: logical_min = v; break;   /* Logical Minimum */
        case 0x74: size = v; break;          /* Report Size */
        case 0x84: id = v; report_ids = true; break;
        case 0x94: num = v; break;           /* Report Count */
        case 0x08:                           /* Usage */
            if (n_usages < ARRAYLEN(usages))
                usages[n_usages++] = n == 4 ? v : page << 16 | v;
            break;
        case 0x18: usage_min = v; break;     /* Usage Minimum */
        case 0x80:                           /* Input */
        {
            uint32_t *at = &bits[id & 7];
            if (!(v & 1) && page == 0x0C && n_controls < MAX_CONTROLS)
            {
                if (v & 2)
                {
                    for (uint32_t k = 0; k < num && k < n_usages; k++)
                        if (size == 1 && usages[k] >> 16 == 0x0C &&
                            n_controls < MAX_CONTROLS)
                            controls[n_controls++] = (struct control){
                                id, *at + k, 1, 1, usages[k] & 0xFFFF};
                }
                /* field() reads at most 32 bits, and each report is
                 * compared count squared times */
                else if (size && size <= 32 && num <= 16)
                    controls[n_controls++] = (struct control){
                        id, *at, size, num, usage_min - logical_min};
            }
            *at += size * num;
        }
            /* fall through - a main item clears the local items */
        case 0x90: case 0xB0: case 0xA0: case 0xC0:
            n_usages = 0;
            usage_min = 0;
            break;
        }
    }
}

static uint32_t field(const uint8_t *r, size_t len, unsigned bit,
                      unsigned size)
{
    uint32_t v = 0;
    for (unsigned i = 0; i < size; i++, bit++)
        if (bit / 8 < len && (r[bit / 8] >> (bit % 8) & 1))
            v |= 1u << i;
    return v;
}

/* each control that is down now and was not in this report's last copy */
static void take_hid_report(const uint8_t *r, size_t len)
{
    uint8_t id = 0;
    if (report_ids && len)
    {
        id = *r++;
        len--;
    }
    size_t slot = 0;
    while (slot < 4 && last_report_id[slot] != id + 1)
        slot++;
    if (slot == 4)
    {
        slot = 0;
        while (slot < 3 && last_report_id[slot])
            slot++;
        last_report_id[slot] = id + 1;
        memset(last_report[slot], 0, sizeof(last_report[slot]));
    }
    uint8_t *last = last_report[slot];
    len = MIN(len, sizeof(last_report[slot]));

    for (size_t i = 0; i < n_controls; i++)
    {
        const struct control *c = &controls[i];
        if (c->report != id)
            continue;
        if (c->count == 1 && c->size == 1)
        {
            if (field(r, len, c->bit, 1) && !field(last, len, c->bit, 1))
                iap2_player_press(c->usage);
            continue;
        }
        for (unsigned k = 0; k < c->count; k++)
        {
            const uint32_t v = field(r, len, c->bit + k * c->size, c->size);
            bool was = false;
            for (unsigned j = 0; j < c->count && v; j++)
                was |= field(last, len, c->bit + j * c->size, c->size) == v;
            if (v && !was)
                iap2_player_press(c->usage + v);
        }
    }
    memcpy(last, r, len);
}

/* ---- the conversation --------------------------------------------------- */

static uint32_t rnd;

static void send_challenge(size_t cert_len)
{
    /* MFi 2.0 certificates run about 900 bytes and sign a 20-byte
     * challenge; 3.0 ones about 600, and 32 bytes. Nothing is checked: the
     * car proves itself to a phone, and the iPod takes its word. */
    const size_t n = cert_len > 800 ? 20 : 32;
    uint8_t challenge[32];
    if (!rnd)
        rnd = (uint32_t)current_tick * 2654435761u | 1;
    for (size_t i = 0; i < n; i++)
    {
        rnd ^= rnd << 13;
        rnd ^= rnd >> 17;
        rnd ^= rnd << 5;
        challenge[i] = rnd;
    }
    if (msg_start(REQUEST_CHALLENGE_RESPONSE))
    {
        param(0, challenge, n);
        msg_send();
    }
}

/* CarPlay is never available: an iPhone with it switched off, for a car to
 * fall back to plain USB audio. Groups 0 (wired) and 1 (wireless) each hold
 * Available, a bool in sub-parameter 0. */
static void carplay_availability(void)
{
    if (!msg_start(CARPLAY_AVAILABILITY))
        return;
    group_start(0);
    param_u8(0, 0);
    group_end();
    group_start(1);
    param_u8(0, 0);
    group_end();
    msg_send();
}

static void send_carplay_availability(void)
{
    availability_due = 0;
    owe(OWE_AVAILABILITY, 0);
}

/* an iPhone answers StartBluetoothConnectionUpdates with the component and
 * an empty parameter 1, no Bluetooth profile connected */
static void bt_connection_update(uint16_t component)
{
    if (!msg_start(BT_CONNECTION_UPDATE))
        return;
    param_u16(0, component);
    param(1, NULL, 0);
    msg_send();
}

/* the car's lists and Bluetooth component, kept for accept_identification()
 * from the tick */
static void take_identification(const uint8_t *p, size_t len)
{
    size_t n;
    const uint8_t *list = find(p, len, 7, &n);
    car_receives_n = 0;
    for (size_t i = 0; list && i + 1 < n &&
                       car_receives_n < ARRAYLEN(car_receives); i += 2)
        car_receives[car_receives_n++] = list[i] << 8 | list[i + 1];
    car_sends_n = 0;
    if (find(p, len, 6, &car_sends_n))
        car_sends_n /= 2;
    const uint8_t *bt = find(p, len, 17, &n);
    bt_component = bt && (bt = find(bt, n, 0, &n)) && n == 2
                       ? (int)get_be(bt, 2) : -1;
    ident_due = due_in(HZ * 3 / 100);
}

static void accept_identification(void)
{
    iap2_player_name(device_name, sizeof(device_name));
    send_empty(IDENTIFICATION_ACCEPTED);
    identified = true;
    identified_at = current_tick;
    iap2_player_identified();
    event("identified: messages sent, taken", car_sends_n, car_receives_n);

    /* What an iPhone sends a car's identification, in its order, a packet
     * each (PodBox's car read only the first message of a packet); that car
     * resets without the UUID. */
    if (car_takes(DEVICE_UUID_UPDATE) && msg_start(DEVICE_UUID_UPDATE))
    {
        param_str(0, device_uuid);
        msg_send();
    }
    if (car_takes(DEVICE_LANGUAGE_UPDATE) && msg_start(DEVICE_LANGUAGE_UPDATE))
    {
        param_str(0, "en");
        msg_send();
    }
    if (car_takes(DEVICE_INFORMATION_UPDATE) &&
        msg_start(DEVICE_INFORMATION_UPDATE))
    {
        param_str(0, device_name);
        msg_send();
    }

    /* The iPhone then starts pairing with the car's Bluetooth component and
     * stops it at once, the stop carrying an empty parameter 2. */
    if (bt_component >= 0 &&
        car_takes(START_BLUETOOTH_PAIRING) && car_takes(STOP_BLUETOOTH_PAIRING))
    {
        const uint16_t component = bt_component;
        if (msg_start(START_BLUETOOTH_PAIRING))
        {
            param_u16(0, component);
            msg_send();
        }
        if (msg_start(STOP_BLUETOOTH_PAIRING))
        {
            param_u16(0, component);
            param(2, NULL, 0);
            msg_send();
        }
    }
}

void iap2_control_link_up(void)
{
    make_ids();
    send_empty(REQUEST_CERTIFICATE);
}

/* the car's choice just after it identified: see PLAY_GUARD */
static bool guarded(uint16_t id)
{
    if (!identified || !TIME_BEFORE(current_tick, identified_at + PLAY_GUARD))
        return false;
    event("play guarded", id, (current_tick - identified_at) * 1000 / HZ);
    return true;
}

void iap2_control_receive(const uint8_t *msg, size_t len)
{
    const uint16_t id = msg[4] << 8 | msg[5];
    const uint8_t *p = msg + 6;
    const size_t plen = len - 6;
    const uint8_t *v;
    size_t n;

    /* the HID reports of a held button come again and again: the log
     * counts them on one line */
    iap2_log_packet(false, msg, len);

    switch (id)
    {
    case CERTIFICATE:
        send_challenge(find(p, plen, 0, &n) ? n : 0);
        break;
    case CHALLENGE_RESPONSE:
        auth_due = due_in(HZ / 50);
        break;
    case IDENTIFICATION_INFORMATION:
        take_identification(p, plen);
        break;
    case START_POWER_UPDATES:
        /* This and the other Start requests are answered whatever the car's
         * identification lists, as an iPhone does: a Lexus lists neither
         * power message, sends this, and an iPhone answers it */
        send_power_update(wanted(p, plen, 0));
        break;
    case POWER_SOURCE_UPDATE:
        /* CarPlayAvailability before this, or within a millisecond of it,
         * and PodBox's car went quiet after StartHID; 10 ms after, behind
         * StartHID, and it went on to StartPowerUpdates. An iPhone sends it
         * 8 to 115 ms after accepting identification. Sent from the tick,
         * 50 to 150 ms on, or at StartHID if that comes first. */
        if ((v = find(p, plen, 0, &n)) && n == 2)
            car_current = get_be(v, 2);
        if (identified && car_takes(CARPLAY_AVAILABILITY))
            availability_due = current_tick + HZ / 20;
        break;
    case START_BT_CONNECTION:
        if ((v = find(p, plen, 0, &n)) && n == 2)
            owe(OWE_BT_UPDATE, get_be(v, 2));
        break;
    case START_LIBRARY_INFORMATION:
        owe(OWE_LIBRARY_INFO, 0);
        break;
    case START_LIBRARY_UPDATES:
        {
            const uint8_t *rev = find(p, plen, 1, &n);
            const bool has_rev = rev && n && !rev[n - 1];
            v = find(p, plen, 2, &n);
            send_library_updates(wanted(v, v ? n : 0, 0x0A0FFFFF),
                                 has_rev ? (const char *)rev : NULL);
        }
        break;
    case STOP_LIBRARY_UPDATES:
        lib.active = false;
        lib.waiting = false;
        lists_stop();
        break;
    case PLAY_LIBRARY_ITEMS:
        /* 0 the tracks' keys back to back, 1 the index to start at */
        if (!guarded(id) && (v = find(p, plen, 0, &n)) && n >= 8)
        {
            const uint8_t *s;
            size_t sn;
            const uint32_t start = (s = find(p, plen, 1, &sn)) && sn == 4
                                   ? get_be(s, 4) : 0;
            if (!iap2_lib_play_keys(v, n / 8, start))
                event("nothing to play of keys", n / 8, start);
        }
        break;
    case PLAY_CURRENT_SELECTION:
    case PLAY_LIBRARY_COLLECTION:
    case PLAY_LIBRARY_SPECIAL:
        /* What plays goes on, resumed in place if it isn't playing, as an
         * iAP1 car's Play: these replace nothing, so the guard leaves them
         * be. A collection or a "special" one is not taken as a choice. */
        if (iap2_player_state() != 1)
            iap2_player_resume();
        break;
    case START_USB_AUDIO:
        start_audio();
        break;
    case STOP_USB_AUDIO:
        stop_audio();
        break;
    case START_NOW_PLAYING:
        v = find(p, plen, 0, &n);
        media_mask = wanted(v, v ? n : 0, DEFAULT_MEDIA);
        v = find(p, plen, 1, &n);
        playback_mask = wanted(v, v ? n : 0, DEFAULT_PLAYBACK);
        now_playing = true;
        np_full = true;
        poll_now_playing();
        break;
    case STOP_NOW_PLAYING:
        now_playing = false;
        break;
    case SET_NOW_PLAYING:
        if ((v = find(p, plen, 0, &n)) && n == 4)
            iap2_player_seek(get_be(v, 4));
        break;
    case START_HID:
        if ((v = find(p, plen, 4, &n)))
            parse_hid(v, n);
        event("buttons", n_controls, v ? n : 0);
        if (availability_due)
            send_carplay_availability();
        break;
    case ACCESSORY_HID_REPORT:
        if ((v = find(p, plen, 1, &n)))
            take_hid_report(v, n);
        break;
    case STOP_HID:
        n_controls = 0;
        break;
    }
}

void iap2_control_tick(void)
{
    owed_pump();
    if (auth_due && !TIME_BEFORE(current_tick, auth_due))
    {
        auth_due = 0;
        send_empty(AUTHENTICATION_SUCCEEDED);
        send_empty(START_IDENTIFICATION);
    }
    if (ident_due && !TIME_BEFORE(current_tick, ident_due))
    {
        ident_due = 0;
        accept_identification();
    }
    if (availability_due && TIME_AFTER(current_tick, availability_due))
        send_carplay_availability();
    const unsigned long rate = iap2_port_rate();
    if (audio_on && rate && rate != rate_sent)
        send_rate(rate);
    if (identified && now_playing)
        poll_now_playing();
    iap2_art_work();
    artwork_pump();
    list_pump();
    if (lib.waiting && !lib.active)
    {
        const uint32_t revision = iap2_lib_revision();
        if (revision)
            library_start(revision, lib.mask, NULL);
    }
    library_pump();
}

/* ---- what waits for room ------------------------------------------------ */

/* An answer to the car's request, or a change it is told once, that finds the
 * link full waits here and goes as the link has room again, in the order owed,
 * ahead of what the library, the playlists, the cover, now playing and the
 * stream's rate send, which wait while one does (free_slots()): the car gets
 * every one, but past OWED_MAX waiting at once, more than every kind of them,
 * which only a car that has stopped reading its link makes: that one is
 * dropped, and logged. The Honda Civic lost two PowerUpdates to a full link,
 * behind its library's first updates. Each is built as it goes, from the state
 * then; one owed again while it waits goes once. PodBox df287ce13f's idea, the
 * state kept and sent again, as the cover's setup has it.
 *
 * The conversation's start, from the certificate's request to what follows
 * IdentificationAccepted, is sent without: the car answers each of the
 * iPod's messages there before the next, its answer acknowledging them, so
 * the link holds the six after identification at most, of its eight. */

static void send_owed(uint8_t what, uint16_t arg)
{
    switch (what)
    {
    case OWE_POWER:
        power_update(arg);
        break;
    case OWE_AVAILABILITY:
        carplay_availability();
        break;
    case OWE_BT_UPDATE:
        bt_connection_update(arg);
        break;
    case OWE_LIBRARY_INFO:
        send_library_information();
        break;
    case OWE_LIBRARY_FLAG:
        library_flag(arg >> 8, arg & 0xff);
        break;
    case OWE_LIBRARY_NOW:
        library_now();
        break;
    case OWE_LIBRARY_KEPT:
        library_kept();
        break;
    case OWE_FILE_END:
        file_packet(arg, 0xC0, NULL, 0);
        break;
    case OWE_FILE_CANCEL:
        file_packet(arg, 0x02, NULL, 0);
        break;
    }
}

/* the oldest first, while there is room */
static void owed_pump(void)
{
    while (owed_n && iap2_room())
    {
        const uint8_t what = owed[owed_first].what;
        const uint16_t arg = owed[owed_first].arg;
        owed_first = (owed_first + 1) % OWED_MAX;
        owed_n--;
        send_owed(what, arg);
    }
}

/* Sent now if nothing waits and there is room, else as there is. Lost, and
 * logged as before, only past OWED_MAX waiting: more than every kind owed
 * at once, as a car that has stopped reading its link might make. */
static void owe(uint8_t what, uint16_t arg)
{
    for (unsigned i = 0; i < owed_n; i++)
    {
        const unsigned k = (owed_first + i) % OWED_MAX;
        if (owed[k].what == what && owed[k].arg == arg)
            return;
    }
    if (owed_n == OWED_MAX)
    {
        static const uint16_t ids[] = {
            [OWE_POWER] = POWER_UPDATE,
            [OWE_AVAILABILITY] = CARPLAY_AVAILABILITY,
            [OWE_BT_UPDATE] = BT_CONNECTION_UPDATE,
            [OWE_LIBRARY_INFO] = LIBRARY_INFORMATION,
            [OWE_LIBRARY_FLAG] = LIBRARY_UPDATE,
            [OWE_LIBRARY_NOW] = LIBRARY_UPDATE,
            [OWE_LIBRARY_KEPT] = LIBRARY_UPDATE,
        };
        if (what >= OWE_FILE_END)
            event("file packet dropped", arg,
                  what == OWE_FILE_END ? 0xC0 : 0x02);
        else
            event("dropped", ids[what], arg);
        return;
    }
    const unsigned k = (owed_first + owed_n) % OWED_MAX;
    owed[k].what = what;
    owed[k].arg = arg;
    owed_n++;
    owed_pump();
}
