/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2025 by Sho Tanimoto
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
#include <stdlib.h>
#include "acclog.h"
#include "audio.h"
#include "buffering.h"
#include "button.h"
#include "dir.h"
#include "file.h"
#include "kernel.h"
#include "metadata.h"
#include "misc.h"
#include "pathfuncs.h"
#include "pcm_mixer.h"
#include "pcm_sink.h"
#include "playback.h"
#include "playlist.h"
#include "powermgmt.h"
#include "settings.h"
#include "sound.h"
#include "string-extra.h"
#include "system.h"
#include "timefuncs.h"
#ifdef HAVE_TAGCACHE
#include "tagcache.h"
#include "library_playlists.h"
#endif
#include "usb.h"
#include "usb_drv.h"
#include <stdio.h>
#include <string.h>

#include "../usb_iap.h"
#include "debug.h"
#include "iap-index.h"
#include "iap-usb.h"
#include "libiap/constants.h"
#include "libiap/iap.h"
#include "macros.h"
#include "platform.h"

/* All of this runs on the USB iAP's worker thread (usb_iap.c), the
 * accessory's requests one at a time under the context's lock, but for
 * iap_usb_resume_ui(), on the UI thread, which shares only the resume flags
 * with it. Its memory is static: nothing is allocated as an accessory
 * connects or browses, which it may do while music plays. */

extern bool iap_initialized; /* usb_iap.c: the session is live */

/* the play and selection commands of an accessory that has just identified
 * resume the music where it was rather than replace it: cars send Play, or
 * select a song, as they connect */
#define PLAY_GUARD      (6 * HZ)
/* a PlayControl waiting for the music to start is answered by then */
#define PENDING_TIMEOUT (5 * HZ)
/* a stream of records' search let go once the accessory stops reading, and
 * held at most this long before it is let go and opened again at the same
 * place, so a commit or a power-off waiting on it gets in */
#define CURSOR_IDLE     (HZ)
#define CURSOR_MAX_AGE  (HZ)
/* songs queued from a selection, and from all of the songs */
#define DB_LIST_MAX     1024
#define DB_LIST_MAX_ALL 128

/* ---- memory -------------------------------------------------------- */

/* the playing queue's track asked about, or a playlist song's title */
static struct mp3entry shared_id3;
/* a name or a path read for one request */
static char name_buf[256];
static char path_buf[MAX_PATH];
static char line_buf[MAX_PATH];
static char resolved_buf[MAX_PATH];

#define SHARED_SIZE 8192
/* One region for what one request needs, in turn: a filtered list's names
 * already given (tagcache_search_set_uniqbits()), an album's songs sorted,
 * a long list's passes (pass), or the playlists' catalogue. The album's
 * songs, the passes' marks and the catalogue are kept across requests until
 * another use takes the region. */
struct album_song {
    uint32_t idx; /* its entry in the database */
    uint32_t key; /* disc << 16 | track */
};
static union {
    struct album_song album[SHARED_SIZE / sizeof(struct album_song)];
    uint8_t           bytes[SHARED_SIZE];
} shared;
enum shared_use {
    SHARED_NONE,
    SHARED_UNIQ,
    SHARED_ALBUM,
    SHARED_PASS,
    SHARED_CATALOG,
};
static enum shared_use shared_use;

static bool has_active_tag_filters(const struct IAPDBSelection* sel);
static bool in_play_guard(const struct Platform* plt);
static void resume_request(struct Platform* plt, const struct IAPPlatformPendingControl* pending);

/* ---- library routines --------------------------------------------- */

void* iap_platform_malloc(struct IAPContext* iap_ctx, size_t size, int flags) {
    (void)iap_ctx;
    return iap_arena_alloc(size, (flags & IAPPlatformMallocFlags_Uncached) != 0);
}

void iap_platform_free(struct IAPContext* iap_ctx, void* ptr) {
    (void)iap_ctx;
    (void)ptr;
    /* the arena is taken back whole as the next session begins */
}

int iap_platform_send_hid_report(struct IAPContext* iap_ctx, const void* ptr, size_t size) {
    (void)iap_ctx;
#if DEBUG_DUMP_TX == 1
    logf("==== dev ==== %p %u > %d", ptr, size, HID_EP_IN);
    iap_platform_dump_hex(ptr, MIN(size, 48));
#endif
    /* not after the session's end, its endpoint gone with it */
    if(!iap_initialized) {
        return -1;
    }
    const int ret = usb_drv_send_nonblocking(HID_EP_IN, (void*)ptr, size);
    return ret == 0 ? (int)size : ret;
}

void iap_platform_log_packet(struct IAPContext* iap_ctx, IAPBool from_accessory, const void* data, size_t size) {
    (void)iap_ctx;
    acclog_packet(from_accessory ? ACCLOG_IN : ACCLOG_OUT, ACCLOG_USB, data, size);
}

/* not cryptographic, which is enough while the signature of the
 * authentication challenge isn't verified */
void iap_platform_get_random(struct IAPContext* iap_ctx, void* ptr, size_t size) {
    (void)iap_ctx;
    uint8_t* p = ptr;
    while(size-- > 0) {
        *p++ = rand();
    }
}

IAPBool iap_platform_get_ipod_serial_num(struct IAPContext* iap_ctx, struct IAPSpan* serial) {
    (void)iap_ctx;
#if (defined(IPOD_COLOR) || defined(IPOD_6G)) && defined(USB_IPOD_IDENTITY) \
    && !defined(BOOTLOADER)
    char serial_buf[17];
    if(usb_storage_ipod_serial(serial_buf)) {
        return iap_span_append(serial, serial_buf, strlen(serial_buf) + 1);
    }
#elif defined(IPOD_VIDEO) && !defined(SIMULATOR)
    /* the FireWire GUID, which is also the USB serial number */
    const uint32_t* hw_serial = (const uint32_t*)0x20004034;
    if(hw_serial[0] != 0 || hw_serial[1] != 0) {
        char serial_buf[17];
        snprintf(serial_buf, sizeof(serial_buf), "%08lX%08lX", (unsigned long)hw_serial[1], (unsigned long)hw_serial[0]);
        return iap_span_append(serial, serial_buf, strlen(serial_buf) + 1);
    }
#endif
    static const char* serial_num = "000000000000";
    return iap_span_append(serial, serial_num, strlen(serial_num) + 1);
}

IAPBool iap_platform_get_play_status(struct IAPContext* iap_ctx, struct IAPPlatformPlayStatus* status) {
    struct Platform* plt = iap_ctx->platform;

    /* never leak uninitialized stack values (seen as tracks=1046596 when
     * stopped); the playback list size is valid even while stopped */
    memset(status, 0, sizeof(*status));
    const int amount    = playlist_amount();
    status->track_count = amount > 0 ? (uint32_t)amount : 0;
    status->track_index = (uint32_t)-1;
    status->state       = _iap_convert_play_status(audio_status());
    if(status->state == IAPIPodStatePlayStatus_PlaybackStopped) {
        return iap_true;
    }

    const int disp_idx   = playlist_get_display_index() - 1;
    status->track_index  = disp_idx >= 0 ? (uint32_t)disp_idx : 0;
    struct mp3entry* id3 = audio_current_track();
    if(id3 != NULL) {
        status->track_total_ms = id3->length;
        status->track_pos_ms   = id3->elapsed;
        /* a release date only for a track with a year, as on the dock */
        if(id3->year > 0) {
            status->track_caps |= IAPIPodStateTrackCapBits_HasReleaseDate;
        }
    }
    if(plt->aa_slot >= 0 && playback_current_aa_hid(plt->aa_slot) >= 0) {
        status->track_caps |= IAPIPodStateTrackCapBits_HasAlbumArts;
    }

    return iap_true;
}

/* ---- the database's lists ------------------------------------------ */

enum {
    DB_OK,   /* found, or counted */
    DB_NONE, /* no such record, or no database */
    DB_BUSY, /* a commit reads or writes the database: asked again later */
    DB_OVER, /* more songs than the region holds */
};

#ifdef HAVE_TAGCACHE
/* A walk's bits keep the names it has given, a bit for each 8 bytes of the
 * tag's file (tagcache_search_set_uniqbits()): the whole region's, those of
 * the file's first NAMES_SPAN bytes; a pass's, in its first half, those of
 * a window (tagcache_search_pass()). A pass marks PASS_SONGS songs in the
 * second half, a bit each (fewer in the test, for more passes). */
#define NAMES_SPAN ((int32_t)SHARED_SIZE * 64)
#ifndef PASS_SONGS
#define PASS_SONGS ((int32_t)SHARED_SIZE / 2 * 8)
#endif

/* how a list's walk gives its names */
enum walk_names {
    NAMES_ONCE, /* each once, those within NAMES_SPAN */
    NAMES_EACH, /* one for each song */
};

/* The list being walked. A search holds off the database's commits
 * (tagcache_hold()'s contract: "a second or two at most"), so none is held
 * while the worker waits for the next request, but for the records of one
 * RetrieveCategorizedDatabaseRecords, which the accessory reads one after
 * another: that search stays open as a cursor until the stream ends
 * (iap_platform_after_event()), another list needs it, the session ends or
 * the accessory has stopped reading for CURSOR_IDLE (iap_platform_tick()). */
static struct {
    struct tagcache_search        tcs;
    struct tagcache_search_clause kind_clause;
    bool                          open;
    bool                          keep; /* a stream's, kept to its next record */
    bool                          by_file;
    enum walk_names               names;
    bool                          bits; /* the region's, for NAMES_ONCE */
    bool                          past; /* a name past them met */
    int32_t                       song; /* NAMES_EACH: the last name's */
    int                           tag;
    int                           kind;
    struct IAPDBSelection         sel;
    uint32_t                      next_idx; /* the number of the next record */
    long                          used_tick;
    long                          open_tick;
} cur;

static void cursor_close(void) {
    if(cur.open) {
        tagcache_search_finish(&cur.tcs);
        cur.open = false;
    }
    cur.keep = false;
    cur.bits = false;
    if(shared_use == SHARED_UNIQ) {
        shared_use = SHARED_NONE;
    }
}

/* the database a kept list was read from: its commit; the changes that
 * make lists again without one, a song's Delete among them
 * (tagcache_states_generation()); and whether it was in memory, as the
 * lists are of the kinds and names' marks it has there, which its load
 * brings without either of the others */
struct db_stamp {
    int  commitid;
    long states;
    bool in_ram;
};

/* The count of the list last counted, which each Retrieve asks for before
 * its records: kept for the same list of the same database, so that the
 * count neither walks the list again nor closes the cursor a stream keeps.
 * Let go at ResetDBSelection, at the session's ends and when a record it
 * counted isn't found. */
static struct {
    bool                  valid;
    int                   tag;
    int                   kind;
    struct IAPDBSelection sel;
    struct db_stamp       stamp;
    uint32_t              count;
} kept;

/* a list's songs of one album, by disc and track number, as album_songs()
 * sorted them into the region: kept for its next requests while the region
 * has them, of the selection's filters and kind and of the same database.
 * over: more songs than the region holds, listed by db_query(). */
static struct {
    bool                  valid;
    bool                  over;
    struct IAPDBSelection sel;
    struct db_stamp       stamp;
    int                   n;
} album_list;

/* A list with names past NAMES_SPAN, read in passes (pass_mark()): its
 * records are the songs that give a name first, in the database's order;
 * those of the entries first..first + PASS_SONGS marked a bit each in the
 * region's second half, the others counted. Known so for the same list of
 * the same database; the marks kept while the region has them
 * (SHARED_PASS). */
static struct {
    bool                  valid;
    int                   tag;
    int                   kind;
    struct IAPDBSelection sel;
    struct db_stamp       stamp;
    int32_t               first;
    int32_t               then;   /* the first record's song past the marks */
    uint32_t              before; /* the records before first */
    uint32_t              n;      /* those marked */
    uint32_t              count;  /* all */
} pass;

static void lists_forget(void) {
    kept.valid       = false;
    album_list.valid = false;
    pass.valid       = false;
}

/* the songs a list is of: -1 in a selection is music, as Music's lists */
static int list_kind(int kind) {
    return kind < 0 ? 0 : kind;
}

static bool same_filters(const struct IAPDBSelection* a, const struct IAPDBSelection* b) {
    return a->artist_seek == b->artist_seek && a->album_seek == b->album_seek &&
           a->genre_seek == b->genre_seek && a->composer_seek == b->composer_seek;
}

static struct db_stamp db_stamp_now(void) {
#ifdef HAVE_TC_RAMCACHE
    const bool in_ram = tagcache_is_in_ram();
#else
    const bool in_ram = false;
#endif
    return (struct db_stamp){tagcache_get_commitid(), tagcache_states_generation(), in_ram};
}

/* the database still as it was then, and readable */
static bool db_stamp_holds(const struct db_stamp* stamp) {
    const struct db_stamp now = db_stamp_now();
    return stamp->commitid == now.commitid && stamp->states == now.states && stamp->in_ram == now.in_ram &&
           tagcache_is_usable();
}

static bool kept_count(const struct IAPDBSelection* sel, int tag, int kind, uint32_t* out_count) {
    if(!kept.valid || kept.tag != tag || kept.kind != kind || !same_filters(&kept.sel, sel) || !db_stamp_holds(&kept.stamp)) {
        return false;
    }
    *out_count = kept.count;
    return true;
}

static void keep_count(const struct IAPDBSelection* sel, int tag, int kind, const struct db_stamp* stamp, uint32_t count) {
    kept.valid = db_stamp_holds(stamp);
    kept.tag   = tag;
    kept.kind  = kind;
    kept.sel   = *sel;
    kept.stamp = *stamp;
    kept.count = count;
}

/* A list's search: tag's names, or tag_title's songs, under the selection's
 * filters but tag's own, of kind's songs. Music without a filter walks the
 * tag's own file, in its sorted order, passing over what isn't music
 * (walk_next()); a filter or another kind walks the database's songs, its
 * names given as names says. */
static bool walk_open_as(const struct IAPDBSelection* sel, int tag, int kind, enum walk_names names) {
    cursor_close();
    if(!tagcache_search(&cur.tcs, tag)) {
        return false;
    }
    const int  k        = list_kind(kind);
    const bool filtered = (tag != tag_artist && sel->artist_seek >= 0) || (tag != tag_album && sel->album_seek >= 0) ||
                          (tag != tag_genre && sel->genre_seek >= 0) || (tag != tag_composer && sel->composer_seek >= 0);
    /* a song's kind is told from memory only */
    cur.by_file = !filtered && k == 0 && (tag != tag_title || cur.tcs.ramsearch);
    if(!cur.by_file && tag != tag_title && tag != tag_filename && names == NAMES_ONCE) {
        shared_use = SHARED_UNIQ;
        cur.bits   = true;
        tagcache_search_set_uniqbits(&cur.tcs, shared.bytes, SHARED_SIZE, 0);
    }
    if(!cur.by_file) {
        if(tag != tag_artist && sel->artist_seek >= 0) {
            tagcache_search_add_filter(&cur.tcs, tag_artist, sel->artist_seek);
        }
        if(tag != tag_album && sel->album_seek >= 0) {
            tagcache_search_add_filter(&cur.tcs, tag_album, sel->album_seek);
        }
        if(tag != tag_genre && sel->genre_seek >= 0) {
            tagcache_search_add_filter(&cur.tcs, tag_genre, sel->genre_seek);
        }
        if(tag != tag_composer && sel->composer_seek >= 0) {
            tagcache_search_add_filter(&cur.tcs, tag_composer, sel->composer_seek);
        }
        cur.kind_clause.tag          = tag_virt_kind;
        cur.kind_clause.type         = clause_is;
        cur.kind_clause.numeric      = true;
        cur.kind_clause.source       = source_constant;
        cur.kind_clause.numeric_data = k;
        cur.kind_clause.str          = NULL;
        tagcache_search_add_clause(&cur.tcs, &cur.kind_clause);
    }
    cur.open      = true;
    cur.keep      = false;
    cur.names     = names;
    cur.past      = false;
    cur.song      = -1;
    cur.tag       = tag;
    cur.kind      = kind;
    cur.sel       = *sel;
    cur.next_idx  = 0;
    cur.open_tick = current_tick;
    return true;
}

static bool walk_open(const struct IAPDBSelection* sel, int tag, int kind) {
    return walk_open_as(sel, tag, kind, NAMES_ONCE);
}

/* a whole library's walk in memory takes some tens of ms: the other
 * threads run meanwhile, the search held */
static void walk_yield(void) {
    static unsigned int steps;
    if((++steps & 255) == 0) {
        yield();
    }
}

/* the open list's next record into buf: false at its end, or at a name past
 * the bits (past), which may have been given before */
static bool walk_next(char* buf, size_t size) {
    while(tagcache_get_next(&cur.tcs, buf, size)) {
        walk_yield();
        if(cur.bits && cur.tcs.result_seek >= NAMES_SPAN) {
            cur.past = true;
            return false;
        }
        if(cur.by_file) {
            if(cur.tag == tag_title) {
                /* a song of music, not deleted */
                struct tagcache_numbers n;
                if(!tagcache_get_numbers(cur.tcs.idx_id, &n) || n.kind != 0) {
                    continue;
                }
            } else if(strcmp(buf, UNTAGGED) == 0 ||
                      (tagcache_names_marked(cur.tag, false) && !tagcache_name_has_music(cur.tag, cur.tcs.result_seek, false))) {
                continue;
            }
        } else if(cur.tag != tag_title && strcmp(buf, UNTAGGED) == 0) {
            continue;
        }
        cur.next_idx += 1;
        return true;
    }
    return false;
}

static bool pass_known(const struct IAPDBSelection* sel, int tag, int kind) {
    return pass.valid && pass.tag == tag && pass.kind == kind && same_filters(&pass.sel, sel) && db_stamp_holds(&pass.stamp);
}

/* Searches held one after another since *since: let go a while once they
 * have been for CURSOR_MAX_AGE, as db_query()'s cursor, for a commit that
 * waits for the holds */
static void walks_let_go(long* since) {
    if(TIME_AFTER(current_tick, *since + CURSOR_MAX_AGE)) {
        sleep(HZ / 50);
        *since = current_tick;
    }
}

/* The list's records counted, and those of the songs from first marked: a
 * walk for each window of its names (tagcache_search_pass()), from the
 * file's start on to the next past it that the list has. */
static int pass_mark(const struct IAPDBSelection* sel, int tag, int kind, int32_t first, const struct db_stamp* stamp, long* since) {
    uint8_t* const marks = shared.bytes + SHARED_SIZE / 2;
    cursor_close();
    pass.valid = false;
    shared_use = SHARED_PASS;
    memset(marks, 0, SHARED_SIZE / 2);
    struct tagcache_pass p = {.first = first, .then = INT32_MAX, .more = true, .next = 0};
    while(p.more) {
        walks_let_go(since);
        if(tagcache_search_would_wait() || !walk_open_as(sel, tag, kind, NAMES_EACH)) {
            cursor_close();
            return tagcache_search_would_wait() ? DB_BUSY : DB_NONE;
        }
        tagcache_search_pass(&cur.tcs, shared.bytes, SHARED_SIZE / 2, p.next, marks, PASS_SONGS / 8, UNTAGGED, name_buf,
                             sizeof(name_buf), &p);
        cursor_close();
    }
    if(!db_stamp_holds(stamp)) {
        return tagcache_is_usable() ? DB_BUSY : DB_NONE; /* the database changed between walks */
    }
    pass.valid  = true;
    pass.tag    = tag;
    pass.kind   = kind;
    pass.sel    = *sel;
    pass.stamp  = *stamp;
    pass.first  = first;
    pass.then   = p.then;
    pass.before = p.before;
    pass.n      = p.marked;
    pass.count  = p.before + p.marked + p.after;
    return DB_OK;
}

/* the song of the marks' k-th record */
static int32_t pass_song(uint32_t k) {
    const uint8_t* const marks = shared.bytes + SHARED_SIZE / 2;
    for(int32_t i = 0; i < PASS_SONGS / 8; i++) {
        uint32_t bits = marks[i];
        uint32_t c    = 0;
        for(uint32_t b = bits; b != 0; b &= b - 1) {
            c += 1;
        }
        if(k >= c) {
            k -= c;
            continue;
        }
        for(int32_t bit = 0;; bit++, bits >>= 1) {
            if((bits & 1) && k-- == 0) {
                return pass.first + i * 8 + bit;
            }
        }
    }
    return -1;
}

/* db_query() of a list read in passes (pass): its record target's song
 * found in the marks, marked again from the list's start or on from them
 * as it needs, and the name it gives read by a walk of each song's, which
 * a stream keeps as the cursor its next record goes on from */
static int pass_query(const struct IAPDBSelection* sel, int tag, int kind, int32_t target, uint32_t* out_count, char* out_name,
                      size_t out_name_size, int32_t* out_seek, bool stream, const struct db_stamp* stamp, long since) {
    if(!pass_known(sel, tag, kind)) {
        const int r = pass_mark(sel, tag, kind, 0, stamp, &since);
        if(r != DB_OK) {
            return r;
        }
    }
    if(out_count != NULL) {
        *out_count = pass.count;
        keep_count(sel, tag, kind, stamp, pass.count);
    }
    if(target < 0) {
        return DB_OK; /* a stream's cursor kept */
    }
    if((uint32_t)target >= pass.count) {
        cursor_close();
        return DB_NONE;
    }
    if(shared_use != SHARED_PASS || (uint32_t)target < pass.before) {
        const int r = pass_mark(sel, tag, kind, 0, stamp, &since);
        if(r != DB_OK) {
            return r;
        }
    }
    while((uint32_t)target >= pass.before + pass.n) {
        const int r = pass_mark(sel, tag, kind, pass.then, stamp, &since);
        if(r != DB_OK) {
            return r;
        }
    }
    const int32_t song  = pass_song((uint32_t)target - pass.before);
    bool          reuse = cur.open && cur.keep && cur.names == NAMES_EACH && cur.tag == tag && cur.kind == kind &&
                 same_filters(&cur.sel, sel) && cur.song < song;
    if(reuse && TIME_AFTER(current_tick, cur.open_tick + CURSOR_MAX_AGE)) {
        cursor_close(); /* as db_query()'s */
        sleep(HZ / 50);
        reuse = false;
    }
    if(!reuse) {
        walks_let_go(&since);
        if(tagcache_search_would_wait() || !walk_open_as(sel, tag, kind, NAMES_EACH)) {
            cursor_close();
            return tagcache_search_would_wait() ? DB_BUSY : DB_NONE;
        }
    }
    cur.used_tick = current_tick;
    while(tagcache_get_next(&cur.tcs, name_buf, sizeof(name_buf))) {
        walk_yield();
        const int32_t s = tagcache_search_song(&cur.tcs);
        if(s < song) {
            continue;
        }
        if(s > song) {
            break;
        }
        if(out_name != NULL && out_name_size > 0) {
            strlcpy(out_name, name_buf, out_name_size);
        }
        if(out_seek != NULL) {
            *out_seek = cur.tcs.result_seek;
        }
        cur.song     = song;
        cur.next_idx = (uint32_t)target + 1;
        if(stream) {
            cur.keep = true;
        } else {
            cursor_close();
        }
        return DB_OK;
    }
    cursor_close();
    pass.valid = false; /* changed since it was marked */
    kept.valid = false;
    return DB_NONE;
}

/* The list's records counted, into out_count, or its record number target
 * found: its name and seek. A stream's search is kept as the cursor its
 * next record goes on from. */
static int db_query(const struct IAPDBSelection* sel, int tag, int kind, int32_t target, uint32_t* out_count, char* out_name,
                    size_t out_name_size, int32_t* out_seek, bool stream) {
    if(out_count != NULL) {
        *out_count = 0;
    }
    if(!tagcache_is_usable()) {
        cursor_close();
        return DB_NONE;
    }
    const bool counting = out_count != NULL && target < 0;
    if(counting) {
        if(tagcache_search_would_wait()) {
            cursor_close();
            return DB_BUSY;
        }
        if(kept_count(sel, tag, kind, out_count)) {
            return DB_OK;
        }
    }
    const struct db_stamp stamp = db_stamp_now();
    if(pass_known(sel, tag, kind)) {
        return pass_query(sel, tag, kind, target, out_count, out_name, out_name_size, out_seek, stream, &stamp, current_tick);
    }
    bool reuse = out_count == NULL && target >= 0 && cur.open && cur.keep && cur.names == NAMES_ONCE && cur.tag == tag &&
                 cur.kind == kind && same_filters(&cur.sel, sel) && (uint32_t)target >= cur.next_idx;
    if(reuse && TIME_AFTER(current_tick, cur.open_tick + CURSOR_MAX_AGE)) {
        /* held long enough: let go a while, for a commit or a power-off
         * that waits for the holds (it looks each tick), then opened again
         * and walked on to the same record */
        cursor_close();
        sleep(HZ / 50);
        reuse = false;
    }
    if(!reuse) {
        if(tagcache_search_would_wait()) {
            cursor_close();
            return DB_BUSY;
        }
        if(!walk_open(sel, tag, kind)) {
            return tagcache_search_would_wait() ? DB_BUSY : DB_NONE;
        }
    }
    cur.used_tick = current_tick;

    uint32_t count = 0;
    bool     found = false;
    while(walk_next(name_buf, sizeof(name_buf))) {
        const uint32_t i = cur.next_idx - 1;
        if(target >= 0 && i == (uint32_t)target) {
            if(out_name != NULL && out_name_size > 0) {
                strlcpy(out_name, name_buf, out_name_size);
            }
            if(out_seek != NULL) {
                *out_seek = cur.tcs.result_seek;
            }
            found = true;
            if(out_count == NULL) {
                if(stream) {
                    cur.keep = true;
                } else {
                    cursor_close();
                }
                return DB_OK;
            }
        }
        count = i + 1;
    }
    const bool past = cur.past;
    cursor_close();
    if(past) {
        return pass_query(sel, tag, kind, target, out_count, out_name, out_name_size, out_seek, stream, &stamp, cur.open_tick);
    }
    uint32_t counted;
    if(counting) {
        keep_count(sel, tag, kind, &stamp, count);
    } else if(!found && kept_count(sel, tag, kind, &counted)) {
        kept.valid = false; /* shorter than it was counted */
    }
    if(out_count != NULL) {
        *out_count = count;
        return target < 0 || found ? DB_OK : DB_NONE;
    }
    return DB_NONE;
}

static int cmp_album_song(const void* a, const void* b) {
    const struct album_song* x = a;
    const struct album_song* y = b;
    if(x->key != y->key) {
        return x->key < y->key ? -1 : 1;
    }
    return x->idx < y->idx ? -1 : x->idx > y->idx;
}

static uint32_t album_number(long n) {
    return n < 0 ? 0 : n > 0xffff ? 0xffff : (uint32_t)n;
}

static void keep_album(const struct IAPDBSelection* sel, const struct db_stamp* stamp, bool over, int n) {
    album_list.valid = db_stamp_holds(stamp);
    album_list.over  = over;
    album_list.sel   = *sel;
    album_list.stamp = *stamp;
    album_list.n     = n;
}

/* An album's songs as the iPod lists them, by disc and track number, into
 * the region, or as they are there already; the search left open for their
 * names and files. DB_OVER for more than it holds: that list is then the
 * database's order. */
static int album_songs(const struct IAPDBSelection* sel, int* out_n) {
    *out_n = 0;
    if(!tagcache_is_usable()) {
        cursor_close();
        return DB_NONE;
    }
    if(tagcache_search_would_wait()) {
        cursor_close();
        return DB_BUSY;
    }
    const struct db_stamp stamp = db_stamp_now();
    const bool known = album_list.valid && db_stamp_holds(&album_list.stamp) && album_list.sel.kind == sel->kind &&
                       same_filters(&album_list.sel, sel) && (album_list.over || shared_use == SHARED_ALBUM);
    if(known && album_list.over) {
        cursor_close();
        return DB_OVER;
    }
    if(known) {
        cursor_close();
        if(!tagcache_search(&cur.tcs, tag_title)) {
            return tagcache_search_would_wait() ? DB_BUSY : DB_NONE;
        }
        cur.open      = true;
        cur.by_file   = false;
        cur.tag       = tag_title;
        cur.kind      = sel->kind;
        cur.sel       = *sel;
        cur.next_idx  = 0;
        cur.open_tick = current_tick;
        *out_n        = album_list.n;
        return DB_OK;
    }
    album_list.valid = false;
    if(!walk_open(sel, tag_title, sel->kind)) {
        return tagcache_search_would_wait() ? DB_BUSY : DB_NONE;
    }
    shared_use = SHARED_ALBUM;
    int n = 0;
    while(walk_next(name_buf, sizeof(name_buf))) {
        if(n == (int)ARRAYLEN(shared.album)) {
            cursor_close();
            shared_use = SHARED_NONE;
            keep_album(sel, &stamp, true, 0);
            return DB_OVER;
        }
        shared.album[n].idx = cur.tcs.idx_id;
        shared.album[n].key = album_number(tagcache_get_numeric(&cur.tcs, tag_discnumber)) << 16 |
                              album_number(tagcache_get_numeric(&cur.tcs, tag_tracknumber));
        n += 1;
    }
    qsort(shared.album, n, sizeof(shared.album[0]), cmp_album_song);
    keep_album(sel, &stamp, false, n);
    *out_n = n;
    return DB_OK;
}

/* the songs of a list: an album's in its order, else the walk's */
static int db_songs(const struct IAPDBSelection* sel, int32_t target, uint32_t* out_count, char* out_name, size_t out_name_size, bool stream) {
    if(sel->album_seek >= 0) {
        int       n;
        const int r = album_songs(sel, &n);
        if(r != DB_OVER) {
            if(r != DB_OK) {
                if(out_count != NULL) {
                    *out_count = 0;
                }
                return r;
            }
            int ret = DB_OK;
            if(out_count != NULL) {
                *out_count = n;
            }
            if(target >= 0) {
                ret = target < n && tagcache_retrieve(&cur.tcs, shared.album[target].idx, tag_title, out_name, out_name_size) ? DB_OK
                                                                                                                              : DB_NONE;
                if(ret == DB_NONE) {
                    album_list.valid = false; /* a song deleted since */
                }
            }
            cursor_close();
            return ret;
        }
    }
    return db_query(sel, tag_title, sel->kind, target, out_count, out_name, out_name_size, NULL, stream);
}
#endif /* HAVE_TAGCACHE */

/* ---- the playlists' catalogue -------------------------------------- */

static bool has_playlist_ext(const char* name, size_t* stem_len) {
    const char* dot = strrchr(name, '.');
    if(dot == NULL || dot == name) {
        return false;
    }
    if(strcasecmp(dot, ".m3u8") != 0 && strcasecmp(dot, ".m3u") != 0) {
        return false;
    }
    if(stem_len != NULL) {
        *stem_len = (size_t)(dot - name);
    }
    return true;
}

static const char* get_playlist_catalog_dir(void) {
    return global_settings.playlist_catalog_dir[0] != '\0' ? (const char*)global_settings.playlist_catalog_dir : PLAYLIST_CATALOG_DEFAULT_DIR;
}

/* The catalogue's playlists, read once and sorted by name, a folder's as
 * "Folder/Name", in the region: from its start each one's extension's
 * kind and name, and from its end their places, in the names' order. Made
 * again after ResetDBSelection, a change to the files (file_change_count()),
 * or another use of the region. Folders deeper than one level aren't
 * read. */
static struct {
    bool         valid;
    bool         full;    /* playlists left out for want of room */
    unsigned int changes; /* file_change_count() as it was read */
    uint16_t     count;
    uint16_t     used;    /* of the names */
} catalog;

#define CAT_M3U8 0x01

/* The count of the playlist's songs last counted, kept as the database's
 * lists' is (kept): for the same playlist while no file has changed, nor
 * the database, which an index ahead of its file reads */
static struct {
    bool         valid;
    uint32_t     pl_idx;
    unsigned int changes;
    int          commitid;
    uint32_t     count;
} plcount;

static int plcount_commitid(void) {
#ifdef HAVE_TAGCACHE
    return tagcache_get_commitid();
#else
    return 0;
#endif
}

static uint16_t* catalog_offsets(void) {
    return (uint16_t*)(shared.bytes + SHARED_SIZE);
}

/* the i'th place, from the region's end */
#define CAT_OFFSET(i) (catalog_offsets()[-1 - (int)(i)])

static void catalog_add(const char* prefix, const char* stem, size_t stem_len, bool m3u8) {
    const size_t prefix_len = prefix != NULL ? strlen(prefix) + 1 : 0;
    const size_t need       = 1 + prefix_len + stem_len + 1;
    const size_t places     = (catalog.count + 1) * sizeof(uint16_t);
    if(catalog.used + need + places > SHARED_SIZE || catalog.count == 0xffff) {
        catalog.full = true;
        return;
    }
    uint8_t* p = shared.bytes + catalog.used;
    *p++       = m3u8 ? CAT_M3U8 : 0;
    if(prefix != NULL) {
        memcpy(p, prefix, prefix_len - 1);
        p += prefix_len - 1;
        *p++ = '/';
    }
    memcpy(p, stem, stem_len);
    p[stem_len]                 = '\0';
    CAT_OFFSET(catalog.count++) = catalog.used;
    catalog.used += need;
}

static void catalog_scan(const char* dir_path, const char* prefix) {
    DIR* dir = opendir(dir_path);
    if(dir == NULL) {
        return;
    }
    struct dirent* entry;
    while((entry = readdir(dir)) != NULL) {
        if(is_dotdir_name(entry->d_name) || is_macos_name(entry->d_name)) {
            continue;
        }
        struct dirinfo info = dir_get_info(dir, entry);
        if(info.attribute & ATTR_DIRECTORY) {
            continue;
        }
        size_t stem_len = 0;
        if(has_playlist_ext(entry->d_name, &stem_len)) {
            catalog_add(prefix, entry->d_name, stem_len, strcasecmp(entry->d_name + stem_len, ".m3u8") == 0);
        }
    }
    closedir(dir);
}

static const char* catalog_name_at(uint16_t offset) {
    return (const char*)shared.bytes + offset + 1;
}

static int cmp_catalog(const void* a, const void* b) {
    const char* x   = catalog_name_at(*(const uint16_t*)a);
    const char* y   = catalog_name_at(*(const uint16_t*)b);
    const int   cmp = strcasecmp(x, y);
    return cmp != 0 ? cmp : strcmp(x, y);
}

static bool catalog_read(void) {
    if(catalog.valid && shared_use == SHARED_CATALOG && catalog.changes == file_change_count()) {
        return true;
    }
#ifdef HAVE_TAGCACHE
    cursor_close();
#endif
    shared_use      = SHARED_CATALOG;
    catalog.valid   = false;
    catalog.full    = false;
    catalog.count   = 0;
    catalog.used    = 0;
    catalog.changes = file_change_count();

    const char* root = get_playlist_catalog_dir();
    /* the top level's playlists, then each folder's as a second reading of
     * the top level comes to it, that folder open beside it */
    catalog_scan(root, NULL);
    DIR* dir = opendir(root);
    if(dir != NULL) {
        struct dirent* entry;
        while((entry = readdir(dir)) != NULL) {
            if(is_dotdir_name(entry->d_name) || is_macos_name(entry->d_name)) {
                continue;
            }
            struct dirinfo info = dir_get_info(dir, entry);
            if(!(info.attribute & ATTR_DIRECTORY)) {
                continue;
            }
            strlcpy(name_buf, entry->d_name, sizeof(name_buf));
            snprintf(path_buf, sizeof(path_buf), "%s/%s", root, entry->d_name);
            catalog_scan(path_buf, name_buf);
        }
        closedir(dir);
    }
    /* sorted by name: the places only, as the names stay where they are */
    if(catalog.count > 1) {
        qsort(&CAT_OFFSET(catalog.count - 1), catalog.count, sizeof(uint16_t), cmp_catalog);
    }
    /* CAT_OFFSET counts down from the end, so the sorted places run the
     * other way: turn them round */
    for(int i = 0, j = catalog.count - 1; i < j; i++, j--) {
        const uint16_t t = CAT_OFFSET(i);
        CAT_OFFSET(i)    = CAT_OFFSET(j);
        CAT_OFFSET(j)    = t;
    }
    if(catalog.full) {
        acclog_note("iap: playlists past %u left out", (unsigned)catalog.count);
    }
    catalog.valid = true;
    return true;
}

static uint32_t catalog_count(void) {
    return catalog_read() ? catalog.count : 0;
}

static bool catalog_name(uint32_t i, char* buf, size_t size) {
    if(!catalog_read() || i >= catalog.count) {
        return false;
    }
    strlcpy(buf, catalog_name_at(CAT_OFFSET(i)), size);
    return true;
}

/* its file's path into path, and its folder's into dir if not NULL */
static bool catalog_path(uint32_t i, char* path, size_t size, char* dir, size_t dir_size) {
    if(!catalog_read() || i >= catalog.count) {
        return false;
    }
    const uint16_t off = CAT_OFFSET(i);
    const char*    ext = (shared.bytes[off] & CAT_M3U8) ? ".m3u8" : ".m3u";
    const char*    nm  = catalog_name_at(off);
    if(snprintf(path, size, "%s/%s%s", get_playlist_catalog_dir(), nm, ext) >= (int)size) {
        return false;
    }
    if(dir != NULL) {
        strlcpy(dir, path, dir_size);
        char* slash = strrchr(dir, '/');
        if(slash != NULL) {
            *slash = '\0';
        }
    }
    return true;
}

static void catalog_forget(void) {
    catalog.valid = false;
    plcount.valid = false;
}

/* ---- a playlist's songs -------------------------------------------- */

static void title_from_path(const char* path, char* title, size_t title_size) {
    if(title_size == 0) {
        return;
    }
#if defined(HAVE_TAGCACHE) && defined(HAVE_TC_RAMCACHE) && defined(HAVE_DIRCACHE)
    if(tagcache_is_usable()) {
        memset(&shared_id3, 0, sizeof(shared_id3));
        if(tagcache_fill_tags(&shared_id3, path) && shared_id3.title != NULL && shared_id3.title[0] != '\0') {
            strlcpy(title, shared_id3.title, title_size);
            return;
        }
    }
#endif
    const char* base = strrchr(path, '/');
    base             = base != NULL ? base + 1 : path;
    const char* dot  = strrchr(base, '.');
    if(dot != NULL && dot > base) {
        snprintf(title, title_size, "%.*s", (int)(dot - base), base);
    } else {
        strlcpy(title, base, title_size);
    }
}

/* The file being read for a stream of a playlist's songs, as the database's
 * cursor is, let go by the same rules. For one of the iPod's own smart ones
 * whose file is still to be written from its index, as after a sync moved
 * its songs, that index instead, its songs found in the database as it is
 * (lp_ahead_open()): the file would give their paths from before the sync
 * until the iPod plays, queues or edits it. */
static struct {
    int      fd;
    uint32_t pl_idx;
    uint32_t next_song; /* the number of the next song line */
    long     used_tick;
#ifdef HAVE_TAGCACHE
    bool            ahead; /* its index open, not its file */
    struct lp_ahead ah;
#endif
} plcur = {.fd = -1};

static bool plcur_ahead(void) {
#ifdef HAVE_TAGCACHE
    return plcur.ahead;
#else
    return false;
#endif
}

static bool plcur_is_open(void) {
    return plcur.fd >= 0 || plcur_ahead();
}

/* the open index still read, of the database as it is: one whose read
 * failed, or of a commit before, is opened again, which may find the file
 * has its songs now */
static bool plcur_current(void) {
#ifdef HAVE_TAGCACHE
    return !plcur.ahead || (plcur.ah.fd >= 0 && plcur.ah.commitid == tagcache_get_commitid());
#else
    return true;
#endif
}

static void plcur_close(void) {
    if(plcur.fd >= 0) {
        close(plcur.fd);
        plcur.fd = -1;
    }
#ifdef HAVE_TAGCACHE
    if(plcur.ahead) {
        lp_ahead_close(&plcur.ah);
        plcur.ahead = false;
    }
#endif
}

/* the catalogue's playlist pl_idx, whose file is path, open for its songs
 * from the first: its index if it is ahead of its file, else its file */
static bool plcur_open(uint32_t pl_idx, const char* path) {
    plcur_close();
#ifdef HAVE_TAGCACHE
    plcur.ahead = lp_ahead_open(&plcur.ah, path);
    if(!plcur.ahead)
#endif
    {
        plcur.fd = open(path, O_RDONLY);
        if(plcur.fd < 0) {
            return false;
        }
    }
    plcur.pl_idx    = pl_idx;
    plcur.next_song = 0;
    return true;
}

/* the next song line of the open file, its BOM and spaces passed over */
static char* plcur_next_line(void) {
    while(read_line(plcur.fd, line_buf, sizeof(line_buf)) > 0) {
        char* s = line_buf;
        if((unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) {
            s += 3;
        }
        s = skip_whitespace(s);
        if(s[0] == '\0' || s[0] == '#') {
            continue;
        }
        plcur.next_song += 1;
        return s;
    }
    return NULL;
}

#ifdef HAVE_TAGCACHE
/* the open index's song i's title, as its song's line in the file would
 * have it once written; none for a song deleted since */
static void ahead_title(uint32_t i, char* title, size_t title_size) {
    if(title_size == 0) {
        return;
    }
    title[0]       = '\0';
    const long idx = lp_ahead_song(&plcur.ah, i);
    if(idx < 0) {
        return;
    }
    if(tagcache_get_string(idx, tag_title, title, title_size) && title[0] != '\0') {
        return;
    }
    if(lp_ahead_path(&plcur.ah, i, resolved_buf, sizeof(resolved_buf))) {
        title_from_path(resolved_buf, title, title_size);
    }
}

/* playlist_songs() of the open index: as many songs as it has, the target
 * found without the songs before it read */
static bool ahead_songs(int32_t target, uint32_t* out_count, char* out_title, size_t out_title_size, bool stream) {
    const bool found = target >= 0 && (uint32_t)target < plcur.ah.count;
    if(found) {
        ahead_title((uint32_t)target, out_title, out_title_size);
        plcur.next_song = (uint32_t)target + 1;
    }
    if(out_count != NULL) {
        *out_count = plcur.ah.count;
        plcur_close();
        return target < 0 || found;
    }
    if(!stream || !found) {
        plcur_close();
    }
    return found;
}
#endif

static void plcount_keep(uint32_t pl_idx, unsigned int changes, int commitid, uint32_t count) {
    plcount.valid    = changes == file_change_count() && commitid == plcount_commitid();
    plcount.pl_idx   = pl_idx;
    plcount.changes  = changes;
    plcount.commitid = commitid;
    plcount.count    = count;
}

/* A playlist's songs counted, or its song number target's title */
static bool playlist_songs(uint32_t pl_idx, int32_t target, uint32_t* out_count, char* out_title, size_t out_title_size, bool stream) {
    if(out_count != NULL) {
        *out_count = 0;
    }
    char dir[MAX_PATH];
    if(!catalog_path(pl_idx, path_buf, sizeof(path_buf), dir, sizeof(dir))) {
        return false;
    }
    const bool counting = out_count != NULL && target < 0;
    if(counting && plcount.valid && plcount.pl_idx == pl_idx && plcount.changes == file_change_count() &&
       plcount.commitid == plcount_commitid()) {
        *out_count = plcount.count;
        return true;
    }
    const unsigned int changes  = file_change_count();
    const int          commitid = plcount_commitid();
    const bool reuse = out_count == NULL && target >= 0 && plcur_is_open() && plcur_current() && plcur.pl_idx == pl_idx && (uint32_t)target >= plcur.next_song;
    if(!reuse && !plcur_open(pl_idx, path_buf)) {
        return false;
    }
    plcur.used_tick = current_tick;
#ifdef HAVE_TAGCACHE
    if(plcur.ahead) {
        const bool ok = ahead_songs(target, out_count, out_title, out_title_size, stream);
        if(counting && ok) {
            plcount_keep(pl_idx, changes, commitid, *out_count);
        } else if(!ok) {
            plcount.valid = false;
        }
        return ok;
    }
#endif

    char* line;
    while((line = plcur_next_line()) != NULL) {
        const uint32_t i = plcur.next_song - 1;
        if(target >= 0 && i == (uint32_t)target) {
            if(playlist_resolve_path(resolved_buf, sizeof(resolved_buf), line, dir) >= 0) {
                title_from_path(resolved_buf, out_title, out_title_size);
            } else {
                title_from_path(line, out_title, out_title_size);
            }
            if(out_count == NULL) {
                if(!stream) {
                    plcur_close();
                }
                return true;
            }
        }
    }
    if(out_count != NULL) {
        *out_count = plcur.next_song;
    }
    plcur_close();
    if(counting) {
        plcount_keep(pl_idx, changes, commitid, *out_count);
    } else if(out_count == NULL) {
        plcount.valid = false; /* fewer songs than it was counted with */
    }
    return out_count != NULL && (target < 0 || (uint32_t)target < *out_count);
}

/* ---- the playing queue's tracks ------------------------------------ */

static void extract_album_or_dir(const struct mp3entry* id3, const char* filename, char* out, size_t size) {
    if(id3 != NULL && id3->album != NULL && id3->album[0] != '\0') {
        strlcpy(out, id3->album, size);
        return;
    }
    if(filename != NULL) {
        const char* slash = strrchr(filename, '/');
        if(slash != NULL && slash > filename) {
            const char* prev = slash - 1;
            while(prev > filename && *prev != '/') {
                prev--;
            }
            if(*prev == '/') {
                prev++;
            }
            snprintf(out, size, "%.*s", (int)(slash - prev), prev);
            return;
        }
    }
    if(size > 0) {
        out[0] = '\0';
    }
}

static void get_trackinfo_ex(const unsigned int track, struct mp3entry* id3, char* out_album, size_t out_album_size) {
    const int amount = playlist_amount();
    memset(id3, 0, sizeof(*id3));
    if(amount <= 0) {
        if(out_album != NULL && out_album_size > 0) {
            out_album[0] = '\0';
        }
        return;
    }

    const int        tracknum = ((int)track + playlist_get_first_index(NULL)) % amount;
    struct mp3entry* cur_id3  = (audio_status() != 0) ? audio_current_track() : NULL;
    if(cur_id3 != NULL && playlist_next(0) == tracknum) {
        /* not memcpy(): the copy's tags would point into the playing
           track's entry, which playback writes over at a track change */
        copy_mp3entry(id3, cur_id3);
        if(out_album != NULL) {
            extract_album_or_dir(id3, cur_id3->path, out_album, out_album_size);
        }
        return;
    }

    struct playlist_track_info info;
    if(playlist_get_track_info(NULL, tracknum, &info) != 0) {
        if(out_album != NULL && out_album_size > 0) {
            out_album[0] = '\0';
        }
        return;
    }
#if defined(HAVE_TAGCACHE) && defined(HAVE_TC_RAMCACHE) && defined(HAVE_DIRCACHE)
    if(!tagcache_is_usable() || !tagcache_fill_tags(id3, info.filename))
#endif
    {
        get_metadata(id3, -1, info.filename);
    }
    if(out_album != NULL) {
        extract_album_or_dir(id3, info.filename, out_album, out_album_size);
    }
}

static void get_trackinfo(const unsigned int track, struct mp3entry* id3) {
    get_trackinfo_ex(track, id3, NULL, 0);
}

/* ---- the work left for after the lock ------------------------------ */

/* What an accessory's command asks of playback: playlist_start(),
 * audio_skip() and the like wait for the playback threads, and those take
 * the context's lock themselves (sink_play()), so it runs on the worker once
 * the lock is let go (iap_platform_run_job()), and answers the accessory
 * then. A few may queue up from one event. */
enum job_kind {
    JOB_NONE,
    JOB_PLAY,          /* the selection, from its song track */
    JOB_SET_TRACK,     /* the queue's track arg */
    JOB_SKIP_ALBUM,    /* by arg, 1 or -1 */
    JOB_SKIP_PLAYLIST, /* by arg */
    JOB_REORDER,       /* the queue in Shuffle arg's order */
};

struct job {
    enum job_kind                    kind;
    unsigned int                     gen; /* the session it is of */
    bool                             answer;
    struct IAPPlatformPendingControl pending;
    struct IAPDBSelection            sel;
    uint32_t                         track;
    int                              arg;
};

static struct job jobs[4];
static int        job_count;
static struct Platform* job_plt;
static unsigned int     job_gen; /* the running job's session */

/* The session the running job is of is still open: the music isn't started
 * nor moved for a car that has gone, as it may while a list is built,
 * which yields. Asked before each playlist_start() and audio_skip(). */
static bool job_live(void) {
    return iap_session_live(job_gen);
}

/* Stopped, and the music can't start now: a database commit holds the
 * memory its buffer needs (tagcache_commit_holds_memory()). What would start
 * it is answered failed, the queue left as it is. */
static bool start_held_off(void) {
#ifdef HAVE_TAGCACHE
    return audio_status() == 0 && tagcache_commit_holds_memory();
#else
    return false;
#endif
}

static void job_answer(const struct job* j, bool ok) {
    if(!j->answer) {
        return;
    }
    struct IAPContext* ctx = _iap_acquire_ctx(true);
    /* not into a later session's endpoint */
    if(iap_session_live(j->gen)) {
        check_act(iap_control_response(ctx, j->pending, ok), );
    }
    _iap_release_ctx();
}

static void job_add(struct Platform* plt, const struct job* j) {
    job_plt = plt;
    if(job_count == (int)ARRAYLEN(jobs)) {
        /* answered as failed, as the lock is held here */
        if(j->answer) {
            struct IAPContext* ctx = _iap_acquire_ctx(false);
            check_act(iap_control_response(ctx, j->pending, iap_false), );
        }
        return;
    }
    jobs[job_count]       = *j;
    jobs[job_count++].gen = iap_worker_session();
}

static bool start_at(int start) {
    if(!job_live()) {
        return false;
    }
    if(global_settings.playlist_shuffle) {
        start = playlist_shuffle(current_tick, start);
    }
    playlist_start(start, 0, 0);
    return true;
}

/* The queue made of what add() gives, a song's path each time, NULL at the
 * list's end; rewind() takes it back to its start, finish() lets go of what
 * add() read, before the music starts. The list is gone through once first,
 * with the user's queue left as it is: a list that can't be read, or a car
 * that has gone meanwhile, as that pass yields, changes nothing. The queue
 * is then replaced, its inserts stopped if the car goes during them; there
 * is no copy of the old queue to put back then. */
static bool queue_new(const char* (*add)(void* data), bool (*rewind)(void* data), void (*finish)(void), void* data, uint32_t start) {
    int songs = 0;
    while(add(data) != NULL) {
        songs += 1;
        if((songs & 63) == 0 && !job_live()) {
            break;
        }
    }
    if(songs == 0 || !job_live() || !rewind(data)) {
        finish();
        return false;
    }
    const char* path = add(data);
    if(path == NULL || playlist_create(NULL, NULL) == -1) {
        finish();
        return false;
    }
    struct playlist_insert_context pl_ctx;
    if(playlist_insert_context_create(NULL, &pl_ctx, PLAYLIST_INSERT_LAST, false, false) < 0) {
        playlist_insert_context_release(&pl_ctx);
        finish();
        return false;
    }
    int inserted = 0;
    for(; path != NULL && job_live(); path = add(data)) {
        if(playlist_insert_context_add(&pl_ctx, path) < 0) {
            break;
        }
        inserted += 1;
    }
    finish();
    playlist_insert_context_release(&pl_ctx);
    if(inserted == 0) {
        return false;
    }
    playlist_sync(NULL);
    return start_at(iap_new_queue_start(start, inserted));
}

#ifdef HAVE_TAGCACHE
struct db_add {
    int                          n;    /* an album's songs in the region, or -1 for a walk */
    int                          i;
    uint32_t                     skip; /* a walk's songs passed over first */
    int                          max;
    const struct IAPDBSelection* sel;  /* a walk's */
};

static bool db_add_rewind(void* data) {
    struct db_add* d = data;
    d->i             = 0;
    if(d->n >= 0) {
        return true; /* the album's songs stay in the region */
    }
    return !tagcache_search_would_wait() && walk_open(d->sel, tag_title, d->sel->kind);
}

static const char* db_add_next(void* data) {
    struct db_add* d = data;
    while(d->i < d->max) {
        if(d->n >= 0) {
            if(d->i >= d->n) {
                return NULL;
            }
            const uint32_t idx = shared.album[d->i++].idx;
            if(tagcache_retrieve(&cur.tcs, idx, tag_filename, path_buf, sizeof(path_buf)) && path_buf[0] != '\0') {
                return path_buf;
            }
            continue;
        }
        if(!walk_next(name_buf, sizeof(name_buf))) {
            return NULL;
        }
        if(cur.next_idx <= d->skip) {
            continue;
        }
        if(tagcache_retrieve(&cur.tcs, cur.tcs.idx_id, tag_filename, path_buf, sizeof(path_buf)) && path_buf[0] != '\0') {
            d->i += 1;
            return path_buf;
        }
    }
    return NULL;
}

/* A list of the database's songs queued and played: an album's in its
 * order, the selection's as it lists them from the start, all of the songs
 * from the one chosen, as many as DB_LIST_MAX_ALL */
static bool play_db_list(const struct IAPDBSelection* sel, uint32_t start_idx) {
    struct db_add d = {.n = -1, .i = 0, .skip = 0, .max = DB_LIST_MAX, .sel = sel};
    uint32_t      start;
    bool          ok = false;
    if(sel->album_seek >= 0 && album_songs(sel, &d.n) == DB_OK) {
        start = start_idx;
    } else {
        d.n                 = -1;
        const bool filtered = has_active_tag_filters(sel);
        if(tagcache_search_would_wait() || !walk_open(sel, tag_title, sel->kind)) {
            cursor_close();
            return false;
        }
        d.skip = filtered ? 0 : start_idx;
        d.max  = filtered ? DB_LIST_MAX : DB_LIST_MAX_ALL;
        start  = filtered ? start_idx : 0;
    }
    ok = queue_new(db_add_next, db_add_rewind, cursor_close, &d, start);
    return ok;
}
#endif /* HAVE_TAGCACHE */

struct pl_add {
    char dir[MAX_PATH];
};

static bool pl_add_rewind(void* data) {
    (void)data;
    plcur.next_song = 0;
#ifdef HAVE_TAGCACHE
    if(plcur.ahead) {
        return plcur.ah.fd >= 0;
    }
#endif
    return lseek(plcur.fd, 0, SEEK_SET) == 0;
}

static const char* pl_add_next(void* data) {
    struct pl_add* d = data;
#ifdef HAVE_TAGCACHE
    if(plcur.ahead) {
        /* a song deleted since passed over (ahead_place()) */
        while(plcur.next_song < plcur.ah.count) {
            if(lp_ahead_path(&plcur.ah, plcur.next_song++, resolved_buf, sizeof(resolved_buf))) {
                return resolved_buf;
            }
        }
        return NULL;
    }
#endif
    char* line;
    while((line = plcur_next_line()) != NULL) {
        if(playlist_resolve_path(resolved_buf, sizeof(resolved_buf), line, d->dir) >= 0) {
            return resolved_buf;
        }
    }
    return NULL;
}

#ifdef HAVE_TAGCACHE
/* the queue's place of the open index's song start, as the songs deleted
 * since that come before it aren't queued */
static uint32_t ahead_place(uint32_t start) {
    uint32_t place = start;
    for(uint32_t i = 0; i < start && i < plcur.ah.count; i++) {
        if(!lp_ahead_path(&plcur.ah, i, resolved_buf, sizeof(resolved_buf))) {
            place -= 1;
        }
    }
    return place;
}
#endif

/* the catalogue's playlist pl_idx queued from its file and played from its
 * song start, the file's own order: not the file played itself, whose load
 * shows a splash on a long one and takes memory from playback. From its
 * index, in the order its file will have, if that is ahead of it
 * (plcur_open()). */
static bool play_playlist_file(struct Platform* plt, uint32_t pl_idx, uint32_t start) {
    static struct pl_add d;
    plcur_close();
    if(!catalog_path(pl_idx, path_buf, sizeof(path_buf), d.dir, sizeof(d.dir)) || !plcur_open(pl_idx, path_buf)) {
        return false;
    }
#ifdef HAVE_TAGCACHE
    if(plcur.ahead) {
        start = ahead_place(start);
    }
#endif
    const bool ok = queue_new(pl_add_next, pl_add_rewind, plcur_close, &d, start);
    if(ok) {
        plt->last_playlist_idx = pl_idx;
    }
    return ok;
}

static bool play_selection(struct Platform* plt, const struct IAPDBSelection* sel, uint32_t track_index) {
    if(sel->has_playlist && catalog_count() > 0) {
        return play_playlist_file(plt, sel->playlist_idx, track_index == 0xFFFFFFFFu ? 0 : track_index);
    }
#ifdef HAVE_TAGCACHE
    if(tagcache_is_usable() && (has_active_tag_filters(sel) || track_index != 0xFFFFFFFFu || sel->has_track || playlist_amount() == 0)) {
        uint32_t start_idx = track_index;
        if((start_idx == 0xFFFFFFFFu || start_idx == 0) && sel->has_track) {
            start_idx = sel->track_idx;
        }
        if(start_idx == 0xFFFFFFFFu) {
            start_idx = 0;
        }
        const bool ok = play_db_list(sel, start_idx);
        acclog_note("iap: play selection track=%ld start=%lu ok=%d", (long)(int32_t)track_index, (unsigned long)start_idx, ok);
        return ok;
    }
#endif
    /* the queue as it is */
    const int amount = playlist_amount();
    if(amount <= 0 || !job_live()) {
        return false;
    }
    if(iap_index_in_queue(track_index, amount)) {
        playlist_start(((int)track_index + playlist_get_first_index(NULL)) % amount, 0, 0);
    } else if(audio_status() == 0) {
        playlist_start(0, 0, 0);
    }
    return true;
}

static bool set_track(uint32_t index) {
    const int amount = playlist_amount();
    if(!iap_index_in_queue(index, amount) || !job_live()) {
        return false;
    }
    if(audio_status() == 0) {
        playlist_start(((int)index + playlist_get_first_index(NULL)) % amount, 0, 0);
        return true;
    }
    int cur_disp = playlist_get_display_index() - 1;
    if(cur_disp < 0) {
        cur_disp = 0;
    }
    audio_skip((int)index - cur_disp);
    return true;
}

#ifdef HAVE_TAGCACHE
/* the album after or before cur_album among Music's albums, by name, played
 * in its order */
static bool skip_album_via_tagcache(const char* cur_album, int dir) {
    const struct IAPDBSelection all = {
        .artist_seek = -1, .album_seek = -1, .genre_seek = -1, .composer_seek = -1, .kind = -1,
    };
    int32_t first_seek = -1;
    int32_t last_seek  = -1;
    int32_t prev_seek  = -1;
    int32_t pick_seek  = -1;
    bool    take_next  = false;

    if(!tagcache_is_usable() || tagcache_search_would_wait() || !walk_open(&all, tag_album, -1)) {
        cursor_close();
        return false;
    }
    while(walk_next(name_buf, sizeof(name_buf))) {
        if(first_seek < 0) {
            first_seek = cur.tcs.result_seek;
        }
        if(take_next) {
            pick_seek = cur.tcs.result_seek;
            break;
        }
        if(cur_album[0] != '\0' && strcasecmp(name_buf, cur_album) == 0) {
            if(dir > 0) {
                take_next = true;
            } else if(prev_seek >= 0) {
                pick_seek = prev_seek;
                break;
            } else {
                take_next = true; /* the first: the last one is taken */
            }
        }
        prev_seek = cur.tcs.result_seek;
        last_seek = cur.tcs.result_seek;
    }
    cursor_close();

    if(pick_seek < 0) {
        pick_seek = (dir > 0) ? first_seek : last_seek;
    }
    if(pick_seek < 0) {
        return false;
    }
    struct IAPDBSelection album = all;
    album.album_seek            = pick_seek;
    return play_db_list(&album, 0);
}
#endif

static bool skip_album(int dir) {
    const int amount = playlist_amount();
    char      cur_album[128];
    cur_album[0] = '\0';

    if(amount > 0) {
        int cur_disp = (audio_status() != 0) ? (playlist_get_display_index() - 1) : 0;
        if(cur_disp < 0 || cur_disp >= amount) {
            cur_disp = 0;
        }
        get_trackinfo_ex((unsigned int)cur_disp, &shared_id3, cur_album, sizeof(cur_album));

        int  step    = dir;
        int  visited = 0;
        char cand_album[128];
        while(visited < amount && playlist_check(step)) {
            int cand_disp = ((cur_disp + step) % amount + amount) % amount;
            get_trackinfo_ex((unsigned int)cand_disp, &shared_id3, cand_album, sizeof(cand_album));
            if(cand_album[0] != '\0' && strcasecmp(cand_album, cur_album) != 0) {
                if(dir < 0) {
                    char prev_album[128];
                    while((visited + 1) < amount && playlist_check(step - 1)) {
                        int prev_disp = ((cur_disp + step - 1) % amount + amount) % amount;
                        if(prev_disp == cur_disp) {
                            break;
                        }
                        get_trackinfo_ex((unsigned int)prev_disp, &shared_id3, prev_album, sizeof(prev_album));
                        if(strcasecmp(prev_album, cand_album) != 0) {
                            break;
                        }
                        step -= 1;
                        visited += 1;
                    }
                }
                if(!job_live()) {
                    return false;
                }
                if(audio_status() != 0) {
                    audio_skip(step);
                } else {
                    int target_disp = ((cur_disp + step) % amount + amount) % amount;
                    playlist_start((target_disp + playlist_get_first_index(NULL)) % amount, 0, 0);
                }
                return true;
            }
            step += dir;
            visited += 1;
        }
    }

#ifdef HAVE_TAGCACHE
    if(skip_album_via_tagcache(cur_album, dir)) {
        return true;
    }
#endif
    if(playlist_allow_dirplay(NULL) && job_live()) {
        if(dir > 0) {
            audio_next_dir();
        } else {
            audio_prev_dir();
        }
        return true;
    }
    return false;
}

static bool skip_playlist_catalog(struct Platform* plt, int dir) {
    const uint32_t total = catalog_count();
    if(total == 0) {
        return false;
    }

    /* the playlist started from here last, else one the queue is of */
    int32_t cur_idx = plt->last_playlist_idx;
    if(cur_idx < 0 || (uint32_t)cur_idx >= total) {
        cur_idx                       = -1;
        struct playlist_info* cur_pl  = playlist_get_current();
        if(cur_pl != NULL && cur_pl->filename[0] != '\0') {
            for(uint32_t i = 0; i < total; i++) {
                if(catalog_path(i, path_buf, sizeof(path_buf), NULL, 0) && strcasecmp(cur_pl->filename, path_buf) == 0) {
                    cur_idx = (int32_t)i;
                    break;
                }
            }
        }
    }

    uint32_t next_idx;
    if(cur_idx < 0) {
        next_idx = (dir > 0) ? 0 : (total - 1);
    } else {
        next_idx = (uint32_t)(((cur_idx + dir) % (int32_t)total + (int32_t)total) % (int32_t)total);
    }
    return play_playlist_file(plt, next_idx, 0);
}

void iap_platform_run_job(void) {
    for(int n = 0; n < job_count; n++) {
        const struct job j  = jobs[n];
        bool             ok = true;
        job_gen             = j.gen;
        if(j.kind != JOB_REORDER && j.kind != JOB_NONE && start_held_off()) {
            job_answer(&j, false);
            continue;
        }
        switch(j.kind) {
        case JOB_PLAY:
            ok = play_selection(job_plt, &j.sel, j.track);
            break;
        case JOB_SET_TRACK:
            ok = set_track(j.track);
            break;
        case JOB_SKIP_ALBUM:
            ok = skip_album(j.arg);
            break;
        case JOB_SKIP_PLAYLIST:
            ok = skip_playlist_catalog(job_plt, j.arg);
            break;
        case JOB_REORDER:
            /* not a list in that order already, Except Albums restored on
             * one it shuffled by songs, say, nor a show's or a book's own
             * but to sort it, as the iPod's own Shuffle row */
            playlist_reorder_asked(j.arg, false);
            break;
        case JOB_NONE:
            break;
        }
        job_answer(&j, ok);
    }
    job_count = 0;
}

/* ---- playback control ---------------------------------------------- */

void iap_platform_control(struct IAPContext* iap_ctx, enum IAPPlatformControl control, struct IAPPlatformPendingControl pending) {
    struct Platform* plt    = iap_ctx->platform;
    long             button = BUTTON_NONE;
    IAPBool          ret    = iap_true;
    struct job       j      = {.answer = true, .pending = pending};

    switch(control) {
    case IAPPlatformControl_TogglePlayPause:
    case IAPPlatformControl_Play:
    case IAPPlatformControl_Pause: {
        /* never the selection the accessory browsed: Play and Pause go on
         * with the queue as it is, as on an iPod */
        const int  st      = audio_status();
        const bool playing = (st & AUDIO_STATUS_PLAY) && !(st & AUDIO_STATUS_PAUSE);
        if(control == IAPPlatformControl_Pause) {
            if(playing) {
                button = BUTTON_MULTIMEDIA_PLAYPAUSE;
            }
        } else if(playing) {
            if(control == IAPPlatformControl_TogglePlayPause) {
                button = BUTTON_MULTIMEDIA_PLAYPAUSE;
            }
        } else if(st & AUDIO_STATUS_PLAY) {
            button = BUTTON_MULTIMEDIA_PLAYPAUSE; /* paused: on */
        } else {
            /* stopped: the list to resume loaded on the UI thread, and the
             * answer as the music starts (sink_play()) */
            plt->db_selection_pending = false;
            resume_request(plt, &pending);
            return;
        }
        if(control != IAPPlatformControl_Pause) {
            plt->db_selection_pending = false;
        }
    } break;
    case IAPPlatformControl_Stop:
        button = BUTTON_MULTIMEDIA_STOP;
        break;
    case IAPPlatformControl_Next:
        button = BUTTON_MULTIMEDIA_NEXT;
        break;
    case IAPPlatformControl_Prev:
        button = BUTTON_MULTIMEDIA_PREV;
        break;
    case IAPPlatformControl_NextAlbum:
    case IAPPlatformControl_PrevAlbum:
        j.kind = JOB_SKIP_ALBUM;
        j.arg  = control == IAPPlatformControl_NextAlbum ? 1 : -1;
        job_add(plt, &j);
        return;
    case IAPPlatformControl_NextPlaylist:
    case IAPPlatformControl_PrevPlaylist:
        j.kind = JOB_SKIP_PLAYLIST;
        j.arg  = control == IAPPlatformControl_NextPlaylist ? 1 : -1;
        job_add(plt, &j);
        return;
    case IAPPlatformControl_VolumeUp:
        adjust_volume(1);
        break;
    case IAPPlatformControl_VolumeDown:
        adjust_volume(-1);
        break;
    case IAPPlatformControl_ToggleMute:
        /* rockbox has no mute/unmute */
        break;
    }
    logf("control=%d button=0x%04lX", control, button);

    if(button != BUTTON_NONE) {
        /* on the UI thread, as the iPod's own buttons */
        check_act(button_queue_try_post(button, 0), ret = iap_false);
    }
    check_act(iap_control_response(iap_ctx, pending, ret), );
}

static uint8_t normalize_8(int val, int min, int max) {
    return 0xFF * (val - min) / (max - min);
}

IAPBool iap_platform_get_volume(struct IAPContext* iap_ctx, struct IAPPlatformVolumeStatus* status) {
    (void)iap_ctx;

    status->volume = _iap_convert_volume(global_status.volume);
    status->muted  = iap_false;
    return iap_true;
}

IAPBool iap_platform_get_power_status(struct IAPContext* iap_ctx, struct IAPPlatformPowerStatus* status) {
    (void)iap_ctx;
    status->battery_level = _iap_convert_battery_level(battery_level());
    status->state         = _iap_convert_charge_status(charge_state);
    return iap_true;
}

IAPBool iap_platform_get_shuffle_setting(struct IAPContext* iap_ctx, uint8_t* status) {
    (void)iap_ctx;
    *status = _iap_convert_shuffle_state(global_settings.playlist_shuffle);
    return iap_true;
}

static void apply_shuffle(struct Platform* plt, int mode, bool save) {
    global_settings.playlist_shuffle = mode;
    if(save) {
        settings_save();
    }
    if(audio_status() & AUDIO_STATUS_PLAY) {
        const struct job j = {.kind = JOB_REORDER, .arg = mode};
        job_add(plt, &j);
    }
}

IAPBool iap_platform_set_shuffle_setting(struct IAPContext* iap_ctx, uint8_t status, IAPBool restore_on_exit) {
    struct Platform* plt = iap_ctx->platform;

    const int mode = status == IAPIPodStateShuffleSettingState_Albums   ? SHUFFLE_ALBUMS
                     : status == IAPIPodStateShuffleSettingState_Tracks ? SHUFFLE_SONGS
                                                                        : SHUFFLE_OFF;
    /* as repeat's, a mode set already as the accessory knows it: Tracks
     * with Except Albums set, which it is told is Tracks, keeps that */
    if(status <= IAPIPodStateShuffleSettingState_Albums
       && status != _iap_convert_shuffle_state(global_settings.playlist_shuffle)) {
        if(!restore_on_exit) {
            plt->saved_shuffle = -1; /* a lasting change replaces the user's */
        } else {
            /* the user's: one chosen on the iPod since the last such
             * change is the one to put back */
            if(plt->saved_shuffle < 0 || global_settings.playlist_shuffle != plt->acc_shuffle) {
                plt->saved_shuffle = global_settings.playlist_shuffle;
            }
            plt->acc_shuffle = mode;
        }
        apply_shuffle(plt, mode, !restore_on_exit);
    }
    return iap_true;
}

/* the next mode, shuffle_advance_mode()'s, set as an accessory sets it: each
 * step changes the mode it is told, Except Albums, told as Tracks, going to
 * Off */
IAPBool iap_platform_advance_shuffle_setting(struct IAPContext* iap_ctx) {
    const int mode = shuffle_advance_mode(global_settings.playlist_shuffle);
    return iap_platform_set_shuffle_setting(iap_ctx, _iap_convert_shuffle_state(mode), iap_false);
}

IAPBool iap_platform_get_repeat_setting(struct IAPContext* iap_ctx, uint8_t* status) {
    (void)iap_ctx;
    *status = _iap_convert_repeat_state(global_settings.repeat_mode);
    return iap_true;
}

static void apply_repeat(int mode, bool save) {
    global_settings.repeat_mode = mode;
    if(save) {
        settings_save();
    }
    if(audio_status() & AUDIO_STATUS_PLAY) {
        audio_flush_and_reload_tracks(); /* posted to the audio thread */
    }
}

IAPBool iap_platform_set_repeat_setting(struct IAPContext* iap_ctx, uint8_t status, IAPBool restore_on_exit) {
    struct Platform* plt = iap_ctx->platform;

    /* there are more repeat options in Rockbox rather than iAP.
     * e.g. RB Repeat One and AB are both mapped to iAP Repeat One.
     * so we should not accept iAP Repeat One as RB Repeat One, if we have
     * RB Repeat AB set. */
    if(_iap_convert_repeat_state(global_settings.repeat_mode) == status) {
        /* already the same (or equievalent) mode set */
        return iap_true;
    }

    static const uint8_t table[] = {
        [IAPIPodStateRepeatSettingState_Off] = REPEAT_OFF,
        [IAPIPodStateRepeatSettingState_One] = REPEAT_ONE,
        [IAPIPodStateRepeatSettingState_All] = REPEAT_ALL,
    };
    check_act(status < ARRAY_SIZE(table), return iap_false);
    /* e.g. a Volvo XC40 sets repeat all, to be restored on exit, whenever it
     * starts playback: keep that to the session instead of saving it */
    if(!restore_on_exit) {
        plt->saved_repeat_mode = -1; /* a lasting change replaces the user's */
    } else {
        if(plt->saved_repeat_mode < 0 || global_settings.repeat_mode != plt->acc_repeat_mode) {
            plt->saved_repeat_mode = global_settings.repeat_mode;
        }
        plt->acc_repeat_mode = table[status];
    }
    apply_repeat(table[status], !restore_on_exit);
    return iap_true;
}

/* The settings the accessory changed for its session only put back as it
 * detaches, each only if it is still the accessory's: one the user chose
 * on the iPod meanwhile stays */
static void restore_on_exit(struct Platform* plt) {
    bool restored = false;
    if(plt->saved_repeat_mode >= 0) {
        if(global_settings.repeat_mode == plt->acc_repeat_mode && plt->acc_repeat_mode != plt->saved_repeat_mode) {
            apply_repeat(plt->saved_repeat_mode, false);
            restored = true;
        }
        plt->saved_repeat_mode = -1;
    }
    if(plt->saved_shuffle >= 0) {
        if(global_settings.playlist_shuffle == plt->acc_shuffle && plt->acc_shuffle != plt->saved_shuffle) {
            apply_shuffle(plt, plt->saved_shuffle, false);
            restored = true;
        }
        plt->saved_shuffle = -1;
    }
    /* anything else saved meanwhile may have stored the session's values */
    if(restored) {
        settings_save();
        acclog_note("iap: shuffle and repeat put back");
    }
}

IAPBool iap_platform_get_date_time(struct IAPContext* iap_ctx, struct IAPDateTime* time) {
    (void)iap_ctx;
    _iap_convert_datetime(get_time(), time);
    return iap_true;
}

IAPBool iap_platform_get_backlight_level(struct IAPContext* iap_ctx, uint8_t* level) {
    (void)iap_ctx;

#ifdef HAVE_BACKLIGHT_BRIGHTNESS
    *level = normalize_8(global_settings.brightness, MIN_BRIGHTNESS_SETTING, MAX_BRIGHTNESS_SETTING);
#else
    *level = 0xFF;
#endif
    return iap_true;
}

IAPBool iap_platform_get_hold_switch_state(struct IAPContext* iap_ctx, IAPBool* state) {
    (void)iap_ctx;

#ifdef HAS_BUTTON_HOLD
    *state = button_hold();
#else
    *state = iap_false;
#endif
    return iap_true;
}

/* a tag of the track's with its NUL; one the file hasn't, NULL, as "" */
static IAPBool append_tag(struct IAPSpan* span, const char* tag) {
    if(tag == NULL) {
        tag = "";
    }
    return iap_span_append(span, tag, strlen(tag) + 1);
}

IAPBool iap_platform_get_indexed_track_info(struct IAPContext* iap_ctx, uint32_t index, struct IAPPlatformTrackInfo* info) {
    struct Platform* plt    = iap_ctx->platform;
    const int        amount = playlist_amount();
    check_act(iap_index_in_queue(index, amount), return iap_false);

    get_trackinfo(index, &shared_id3);

    if(info->total_ms != NULL) {
        *info->total_ms = shared_id3.length;
    }
    if(info->caps != NULL) {
        *info->caps = shared_id3.year > 0 ? IAPIPodStateTrackCapBits_HasReleaseDate : 0;
        if(audio_status() != 0 && iap_index_is(index, playlist_get_display_index() - 1) && plt->aa_slot >= 0 &&
           playback_current_aa_hid(plt->aa_slot) >= 0) {
            *info->caps |= IAPIPodStateTrackCapBits_HasAlbumArts;
        }
    }
    if(info->release_date != NULL) {
        info->release_date->year    = shared_id3.year;
        info->release_date->month   = 0;
        info->release_date->day     = 0;
        info->release_date->hour    = 0;
        info->release_date->minute  = 0;
        info->release_date->seconds = 0;
    }
    if(info->artist != NULL) {
        check_act(append_tag(info->artist, shared_id3.artist), return iap_false);
    }
    if(info->composer != NULL) {
        check_act(append_tag(info->composer, shared_id3.composer), return iap_false);
    }
    if(info->album != NULL) {
        check_act(append_tag(info->album, shared_id3.album), return iap_false);
    }
    if(info->title != NULL) {
        check_act(append_tag(info->title, shared_id3.title), return iap_false);
    }
    return iap_true;
}

IAPBool iap_platform_set_playing_track(struct IAPContext* iap_ctx, uint32_t index) {
    struct Platform* plt    = iap_ctx->platform;
    const int        amount = playlist_amount();
    iap_trace_logf("set_playing_track: idx=%lu amount=%d", (unsigned long)index, amount);
    if(!iap_index_in_queue(index, amount)) {
        return iap_false;
    }
    const struct job j = {.kind = JOB_SET_TRACK, .track = index};
    job_add(plt, &j);
    return iap_true;
}

IAPBool iap_platform_open_artwork(struct IAPContext* iap_ctx, uint32_t index, struct IAPPlatformArtwork* artwork) {
    struct Platform* plt = iap_ctx->platform;
    /* only aa for currently playing track is available */
    check_act(iap_index_is(index, playlist_get_display_index() - 1), return iap_false);
    const int hid = playback_current_aa_hid(plt->aa_slot);
    check_act(hid >= 0, return iap_false, "%d %d", plt->aa_slot, hid);
    struct bitmap* bmp;
    check_act(bufgetdata(hid, 0, (void*)&bmp) > 0, return iap_false);
    artwork->color  = iap_true;
    artwork->width  = bmp->width;
    artwork->height = bmp->height;
    artwork->opaque = hid;
    return iap_true;
}

IAPBool iap_platform_get_artwork_ptr(struct IAPContext* iap_ctx, struct IAPPlatformArtwork* artwork, struct IAPSpan* span) {
    struct Platform* plt = iap_ctx->platform;

    /* check the albumart has not reloaded */
    /* FIXME: not a correct check due to possibility of hid confliction */
    const int hid = playback_current_aa_hid(plt->aa_slot);
    check_act(hid == (int)artwork->opaque, return iap_false);

    struct bitmap* bmp;
    /* more checks */
    check_act(bufgetdata(hid, 0, (void*)&bmp) > 0, return iap_false);
    check_act(bmp->width == artwork->width && bmp->height == artwork->height, return iap_false);

    span->ptr  = bmp->data;
    span->size = bmp->width * bmp->height * 2;
    return iap_true;
}

IAPBool iap_platform_close_artwork(struct IAPContext* iap_ctx, struct IAPPlatformArtwork* artwork) {
    (void)iap_ctx;
    (void)artwork;
    return iap_true;
}

void iap_platform_dump_hex(const void* ptr, size_t size) {
    if(ptr == NULL) {
        logf("(null)");
        return;
    }

#if DEBUG_HEXDUMP_NOLIMIT != 1
    size = MIN(size, 32);
#endif

    static const char chars[] = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'A', 'B', 'C', 'D', 'E', 'F'};

    char line[4 * (8 + 1) + 1];
    for(size_t l = 0; l * 16 < size; l += 1) {
        char* c = line;
        for(size_t b = 0; b < 4; b += 1) {
            for(size_t i = 0; i < 4; i += 1) {
                size_t index = l * 16 + b * 4 + i;
                if(index >= size) {
                    break;
                }
                *c++ = chars[((uint8_t*)ptr)[index] >> 4];
                *c++ = chars[((uint8_t*)ptr)[index] & 0xF];
            }
            *c++ = ' ';
        }
        *c++ = '\0';
        logf("%04X: %s", l * 16, line);
    }
}

IAPBool iap_platform_on_acc_samprs_received(struct IAPContext* iap_ctx, struct IAPSpan* samprs) {
    (void)iap_ctx;
    uint8_t mask = 0;

    while(samprs->size > 0) {
        uint32_t sample_rate;
        check_act(iap_span_read_32(samprs, &sample_rate), return iap_false);
        if(sample_rate == SAMPR_48) {
            mask |= IAP_SAMPR_BIT_48;
        } else if(sample_rate == SAMPR_44) {
            mask |= IAP_SAMPR_BIT_44;
        } else if(sample_rate == SAMPR_32) {
            mask |= IAP_SAMPR_BIT_32;
        }
    }
    check_act(mask != 0, return iap_false, "accessory reported no supported sample rates");
    acclog_note("iap: accessory rates%s%s%s", (mask & IAP_SAMPR_BIT_32) ? " 32k" : "", (mask & IAP_SAMPR_BIT_44) ? " 44.1k" : "",
                (mask & IAP_SAMPR_BIT_48) ? " 48k" : "");
    iap_audio_configure_samprs(mask);
    check_act(mixer_switch_sink(PCM_SINK_IAP), return false);
    return iap_true;
}

/* ---- the extended interface's database ----------------------------- */

static void db_selection_reset(struct Platform* plt) {
    plt->sel = (struct IAPDBSelection){
        .artist_seek   = -1,
        .album_seek    = -1,
        .genre_seek    = -1,
        .composer_seek = -1,
        .kind          = -1,
    };
    plt->db_browsed_mask      = 0;
    plt->db_listed_mask       = 0;
    plt->db_selection_pending = false;
}

static bool has_active_tag_filters(const struct IAPDBSelection* sel) {
    return sel->artist_seek >= 0 || sel->album_seek >= 0 || sel->genre_seek >= 0 || sel->composer_seek >= 0 || sel->kind >= 0;
}

/* Head units (e.g. Volvo) probe the database right after connecting with an
 * unfiltered SelectDBRecord(Track, 0) without ever listing tracks. Only treat
 * a leaf selection as "user picked this item, play it" when the accessory has
 * actually retrieved records of that type (a count is not enough: the select
 * path itself counts) since the last reset, or narrowed the
 * selection with category filters; otherwise just remember it for a later
 * PlayCurrentSelection, like a real iPod. */
static bool leaf_select_is_user_pick(const struct Platform* plt, uint8_t type) {
    return (type < 16 && (plt->db_listed_mask & (1u << type))) || has_active_tag_filters(&plt->sel);
}

/* a song the accessory picked: played, but just after it identified, when
 * it is a car's selection at connect, the music resumed where it was */
static void play_pick(struct Platform* plt, uint32_t index) {
    if(in_play_guard(plt)) {
        acclog_note("iap: play guard: selection kept, music resumed");
        if(!(audio_status() & AUDIO_STATUS_PLAY)) {
            resume_request(plt, NULL);
        }
        plt->db_selection_pending = true;
        return;
    }
    plt->db_selection_pending = false;
    const struct job j        = {.kind = JOB_PLAY, .sel = plt->sel, .track = index};
    job_add(plt, &j);
}

#ifdef HAVE_TAGCACHE
static bool db_tag_for_type(uint8_t type, int* out_tag, int* out_kind) {
    *out_kind = -1;
    switch(type) {
    case IAPDatabaseType_Artist:
        *out_tag = tag_artist;
        return true;
    case IAPDatabaseType_Album:
        *out_tag = tag_album;
        return true;
    case IAPDatabaseType_Genre:
        *out_tag = tag_genre;
        return true;
    case IAPDatabaseType_Composer:
        *out_tag = tag_composer;
        return true;
    case IAPDatabaseType_Audiobook:
        *out_tag  = tag_title;
        *out_kind = 2;
        return true;
    case IAPDatabaseType_Podcast:
        *out_tag  = tag_album;
        *out_kind = 1;
        return true;
    default:
        return false;
    }
}

/* a category's list: the type's own kind, or the selection's */
static int db_category(struct Platform* plt, uint8_t type, int32_t target, uint32_t* out_count, char* out_name, size_t size, int32_t* out_seek,
                       bool stream) {
    int tag  = 0;
    int kind = -1;
    db_tag_for_type(type, &tag, &kind);
    return db_query(&plt->sel, tag, kind >= 0 ? kind : plt->sel.kind, target, out_count, out_name, size, out_seek, stream);
}
#endif

IAPBool iap_platform_db_reset(struct IAPContext* iap_ctx, uint8_t selection_hierarchy) {
    struct Platform* plt = iap_ctx->platform;
    if(selection_hierarchy != 0 && selection_hierarchy != IAPResetDBSelectionHierarchySelection_Audio &&
       selection_hierarchy != IAPResetDBSelectionHierarchySelection_Video) {
        return iap_false;
    }
    plt->db_hierarchy = selection_hierarchy;
    db_selection_reset(plt);
#ifdef HAVE_TAGCACHE
    cursor_close();
    lists_forget();
#endif
    plcur_close();
    catalog_forget();
    return iap_true;
}

IAPBool iap_platform_db_get_count(struct IAPContext* iap_ctx, uint8_t type, uint32_t* count) {
    struct Platform* plt = iap_ctx->platform;
    *count               = 0;

    if(plt->db_hierarchy == IAPResetDBSelectionHierarchySelection_Video) {
        return iap_true;
    }
    if(type < 16) {
        plt->db_browsed_mask |= (uint16_t)(1u << type);
    }

    switch(type) {
    case IAPDatabaseType_Playlist:
    case IAPDatabaseType_NestedPlaylist: {
        const uint32_t real = catalog_count();
        if(real > 0) {
            *count = real;
        } else if(playlist_amount() > 0
#ifdef HAVE_TAGCACHE
                  || tagcache_is_usable()
#endif
        ) {
            *count = 1; /* virtual "All Tracks" fallback */
        }
        return iap_true;
    }
    case IAPDatabaseType_Artist:
    case IAPDatabaseType_Album:
    case IAPDatabaseType_Genre:
    case IAPDatabaseType_Composer:
    case IAPDatabaseType_Audiobook:
    case IAPDatabaseType_Podcast:
#ifdef HAVE_TAGCACHE
        return db_category(plt, type, -1, count, NULL, 0, NULL, false) != DB_BUSY;
#else
        return iap_true;
#endif
    case IAPDatabaseType_Track: {
        if(plt->sel.has_playlist && catalog_count() > 0) {
            return playlist_songs(plt->sel.playlist_idx, -1, count, NULL, 0, false);
        }
#ifdef HAVE_TAGCACHE
        /* Music's songs, as Music > Songs has them, or the selection's: the
         * list PlayCurrentSelection queues */
        if(tagcache_is_usable() || has_active_tag_filters(&plt->sel)) {
            return db_songs(&plt->sel, -1, count, NULL, 0, false) != DB_BUSY;
        }
#endif
        const int amount = playlist_amount();
        *count           = amount > 0 ? (uint32_t)amount : 0;
        return iap_true;
    }
    case IAPDatabaseType_TopLevel:
    case IAPDatabaseType_GeniusMixes:
    case IAPDatabaseType_ITunesU:
        return iap_true;
    default:
        return iap_false;
    }
}

IAPBool iap_platform_db_select(struct IAPContext* iap_ctx, uint8_t type, uint32_t index) {
    struct Platform*       plt = iap_ctx->platform;
    struct IAPDBSelection* sel = &plt->sel;

    if(plt->db_hierarchy == IAPResetDBSelectionHierarchySelection_Video) {
        return iap_false;
    }

    iap_trace_logf("db_select: type=0x%02X idx=%ld mask=0x%04X", type, (long)(int32_t)index, plt->db_browsed_mask);

    switch(type) {
    case IAPDatabaseType_TopLevel:
        iap_platform_db_reset(iap_ctx, plt->db_hierarchy);
        return iap_true;
    case IAPDatabaseType_Playlist:
    case IAPDatabaseType_NestedPlaylist: {
        if(index == 0xFFFFFFFFu) {
            sel->has_playlist    = false;
            sel->has_track       = false;
            plt->db_browsed_mask = 0;
            plt->db_listed_mask  = 0;
            return iap_true;
        }
        uint32_t total = 0;
        check_act(iap_platform_db_get_count(iap_ctx, IAPDatabaseType_Playlist, &total), return iap_false);
        if(index >= total) {
            return iap_false;
        }
        db_selection_reset(plt);
        sel->has_playlist         = true;
        sel->playlist_idx         = index;
        plt->db_selection_pending = true;
        return iap_true;
    }
    case IAPDatabaseType_Genre:
    case IAPDatabaseType_Artist:
    case IAPDatabaseType_Album:
    case IAPDatabaseType_Composer:
    case IAPDatabaseType_Podcast:
    case IAPDatabaseType_Audiobook: {
#ifdef HAVE_TAGCACHE
        if(index == 0xFFFFFFFFu) {
            sel->has_playlist    = false;
            sel->has_track       = false;
            plt->db_browsed_mask = 0;
            plt->db_listed_mask  = 0;
            if(type == IAPDatabaseType_Genre) {
                sel->genre_seek    = -1;
                sel->artist_seek   = -1;
                sel->album_seek    = -1;
                sel->composer_seek = -1;
                sel->kind          = -1;
            } else if(type == IAPDatabaseType_Artist) {
                sel->artist_seek = -1;
                sel->album_seek  = -1;
                sel->kind        = -1;
            } else if(type == IAPDatabaseType_Album) {
                sel->album_seek = -1;
                sel->kind       = -1;
            } else if(type == IAPDatabaseType_Composer) {
                sel->composer_seek = -1;
                sel->album_seek    = -1;
                sel->kind          = -1;
            } else {
                sel->kind       = -1;
                sel->album_seek = -1;
            }
            return iap_true;
        }
        int32_t target;
        if(!iap_record_target(index, &target)) {
            return iap_false;
        }
        if(type < 16 && !(plt->db_browsed_mask & (1u << type))) {
            if(type == IAPDatabaseType_Artist) {
                sel->genre_seek = -1;
                sel->kind       = -1;
            } else if(type == IAPDatabaseType_Album) {
                sel->artist_seek   = -1;
                sel->genre_seek    = -1;
                sel->composer_seek = -1;
                sel->kind          = -1;
            } else if(type == IAPDatabaseType_Composer) {
                sel->genre_seek  = -1;
                sel->artist_seek = -1;
                sel->kind        = -1;
            }
        }
        int32_t seek = -1;
        int     r    = db_category(plt, type, target, NULL, NULL, 0, &seek, false);
        if(r == DB_NONE && has_active_tag_filters(sel)) {
            sel->artist_seek   = -1;
            sel->album_seek    = -1;
            sel->genre_seek    = -1;
            sel->composer_seek = -1;
            sel->kind          = -1;
            r                  = db_category(plt, type, target, NULL, NULL, 0, &seek, false);
        }
        if(r != DB_OK) {
            return iap_false;
        }
        sel->has_playlist = false;
        sel->has_track    = false;
        if(type == IAPDatabaseType_Genre) {
            sel->genre_seek    = seek;
            sel->artist_seek   = -1;
            sel->album_seek    = -1;
            sel->composer_seek = -1;
            sel->kind          = -1;
        } else if(type == IAPDatabaseType_Artist) {
            sel->artist_seek = seek;
            sel->album_seek  = -1;
            sel->kind        = -1;
        } else if(type == IAPDatabaseType_Album) {
            sel->album_seek = seek;
            sel->kind       = -1;
        } else if(type == IAPDatabaseType_Composer) {
            sel->composer_seek = seek;
            sel->album_seek    = -1;
            sel->kind          = -1;
        } else if(type == IAPDatabaseType_Podcast) {
            sel->kind          = 1;
            sel->album_seek    = seek;
            sel->artist_seek   = -1;
            sel->genre_seek    = -1;
            sel->composer_seek = -1;
        } else {
            const bool user_pick = leaf_select_is_user_pick(plt, IAPDatabaseType_Audiobook);
            sel->kind            = 2;
            sel->has_track       = true;
            sel->track_idx       = index;
            sel->artist_seek     = -1;
            sel->album_seek      = -1;
            sel->genre_seek      = -1;
            sel->composer_seek   = -1;
            plt->db_browsed_mask = 0;
            plt->db_listed_mask  = 0;
            if(user_pick) {
                play_pick(plt, index);
                return iap_true;
            }
            plt->db_selection_pending = true;
            return iap_true;
        }
        plt->db_browsed_mask      = 0;
        plt->db_listed_mask       = 0;
        plt->db_selection_pending = true;
        return iap_true;
#else
        return iap_false;
#endif
    }
    case IAPDatabaseType_Track: {
        if(index == 0xFFFFFFFFu) {
            sel->has_track = false;
            return iap_true;
        }
        uint32_t total = 0;
        check_act(iap_platform_db_get_count(iap_ctx, IAPDatabaseType_Track, &total), return iap_false);
        if(index >= total) {
            return iap_false;
        }
        sel->has_track = true;
        sel->track_idx = index;
        if(leaf_select_is_user_pick(plt, IAPDatabaseType_Track)) {
            play_pick(plt, index);
            return iap_true;
        }
        iap_trace_logf("db_select: track %lu kept pending (probe)", (unsigned long)index);
        plt->db_selection_pending = true;
        return iap_true;
    }
    default:
        return iap_false;
    }
}

IAPBool iap_platform_db_get_record(struct IAPContext* iap_ctx, uint8_t type, uint32_t index, char* buf, size_t buf_size) {
    struct Platform* plt = iap_ctx->platform;

    if(buf == NULL || buf_size == 0 || plt->db_hierarchy == IAPResetDBSelectionHierarchySelection_Video) {
        return iap_false;
    }
    buf[0] = '\0';
    int32_t target;
    if(!iap_record_target(index, &target)) {
        return iap_false;
    }
    if(type < 16) {
        plt->db_browsed_mask |= (uint16_t)(1u << type);
        plt->db_listed_mask |= (uint16_t)(1u << type);
    }

    switch(type) {
    case IAPDatabaseType_Playlist:
    case IAPDatabaseType_NestedPlaylist: {
        if(catalog_count() > 0) {
            return catalog_name(index, buf, buf_size) ? iap_true : iap_false;
        }
        if(index == 0) {
            strlcpy(buf, "All Tracks", buf_size);
            return iap_true;
        }
        return iap_false;
    }
    case IAPDatabaseType_Artist:
    case IAPDatabaseType_Album:
    case IAPDatabaseType_Genre:
    case IAPDatabaseType_Composer:
    case IAPDatabaseType_Audiobook:
    case IAPDatabaseType_Podcast:
#ifdef HAVE_TAGCACHE
        return db_category(plt, type, target, NULL, buf, buf_size, NULL, true) == DB_OK ? iap_true : iap_false;
#else
        return iap_false;
#endif
    case IAPDatabaseType_Track: {
        if(plt->sel.has_playlist && catalog_count() > 0) {
            return playlist_songs(plt->sel.playlist_idx, target, NULL, buf, buf_size, true) ? iap_true : iap_false;
        }
#ifdef HAVE_TAGCACHE
        if(tagcache_is_usable() || has_active_tag_filters(&plt->sel)) {
            return db_songs(&plt->sel, target, NULL, buf, buf_size, true) == DB_OK ? iap_true : iap_false;
        }
#endif
        /* without the database, the queue's */
        const int amount = playlist_amount();
        if(iap_index_in_queue(index, amount)) {
            get_trackinfo(index, &shared_id3);
            if(shared_id3.title != NULL && shared_id3.title[0] != '\0') {
                strlcpy(buf, shared_id3.title, buf_size);
            } else {
                struct playlist_track_info info;
                const int                  raw = ((int)index + playlist_get_first_index(NULL)) % amount;
                if(playlist_get_track_info(NULL, raw, &info) == 0) {
                    title_from_path(info.filename, buf, buf_size);
                }
            }
            return iap_true;
        }
        return iap_false;
    }
    default:
        return iap_false;
    }
}

void iap_platform_db_play_selection(struct IAPContext* iap_ctx, uint32_t track_index, struct IAPPlatformPendingControl pending) {
    struct Platform* plt = iap_ctx->platform;
    if(plt->db_hierarchy == IAPResetDBSelectionHierarchySelection_Video) {
        check_act(iap_control_response(iap_ctx, pending, iap_false), );
        return;
    }
    if(in_play_guard(plt)) {
        /* a car's PlayCurrentSelection as it connects: the music resumed
         * where it was, its queue kept */
        acclog_note("iap: play guard: PlayCurrentSelection resumes");
        if(!(audio_status() & AUDIO_STATUS_PLAY)) {
            resume_request(plt, &pending);
            return;
        }
        if(audio_status() & AUDIO_STATUS_PAUSE) {
            button_queue_try_post(BUTTON_MULTIMEDIA_PLAYPAUSE, 0);
        }
        check_act(iap_control_response(iap_ctx, pending, iap_true), );
        return;
    }
    if(!plt->db_selection_pending && plt->sel.has_track &&
       (track_index == 0xFFFFFFFFu || track_index == 0 || track_index == plt->sel.track_idx) && (audio_status() & AUDIO_STATUS_PLAY)) {
        /* that song plays already */
        check_act(iap_control_response(iap_ctx, pending, iap_true), );
        return;
    }
    plt->db_selection_pending = false;
    const struct job j        = {.kind = JOB_PLAY, .answer = true, .pending = pending, .sel = plt->sel, .track = track_index};
    job_add(plt, &j);
}

/* ---- resuming, on the UI thread ------------------------------------ */

/* The list to resume is the UI's to load (playlist_preload(), and the
 * dircache it waits for), so the worker asks the UI thread for it with
 * SYS_IAP_USB_RESUME, which is handled as the screens pass system events
 * on; one a plugin keeps is given up after PENDING_TIMEOUT. Only these
 * flags are shared, each written by one side. */
static volatile bool         resume_wanted;  /* by the worker, taken by the UI */
static volatile unsigned int resume_gen;     /* by the worker: the session asking */
static volatile bool         resume_running; /* by the UI, as it loads the list */
static volatile signed char  resume_result;  /* by the UI: 1 resumed, -1 not */

static void resume_request(struct Platform* plt, const struct IAPPlatformPendingControl* pending) {
    if(pending != NULL) {
        if(plt->control_pending) {
            /* the one before it, answered */
            check_act(iap_control_response(_iap_acquire_ctx(false), plt->pending_control, iap_false), );
        }
        plt->control_pending      = true;
        plt->pending_control      = *pending;
        plt->control_pending_tick = current_tick;
    }
    if(!resume_wanted) {
        resume_result = 0;
        resume_gen    = iap_worker_session();
        resume_wanted = true;
        if(!button_queue_try_post(SYS_IAP_USB_RESUME, 0)) {
            resume_wanted = false;
            resume_result = -1;
        }
    }
}

/* iAP2's: the same resume, with no libiap command to answer */
void iap_usb_resume_request(void) {
    resume_request(NULL, NULL);
}

/* Resume Playback's steps, as root_menu.c takes them, without its screen:
 * the list it would load, its songs gone since checked
 * (playlist_check_resume()), and the song to resume found again by its name's
 * CRC (playlist_resume_track()). Loaded quietly only, as the boot and
 * Updating Library preload it, with nothing drawn and no keys read: a list
 * too long for that load's 5 s isn't resumed from the car (noted in the
 * accessory log). The car gone meanwhile, nothing starts. */
void iap_usb_resume_ui(void) {
    if(!resume_wanted || resume_running) {
        return; /* given up, done, or this one's own, nested */
    }
    resume_wanted      = false;
    resume_running     = true;
    const unsigned gen = resume_gen;
    bool           ok  = true;
    const int      st  = audio_status();
    if(start_held_off()) {
        ok = false;
    } else if(!(st & AUDIO_STATUS_PLAY)) {
        const bool loaded = playlist_resumed() || playlist_preload();
        if(loaded) {
            playlist_check_resume();
        } else if(file_exists(PLAYLIST_CONTROL_FILE)) {
            acclog_note("iap: the list to resume not loaded quietly (over 5 s, or unreadable): not resumed");
        }
        ok = loaded && playlist_amount() > 0 && iap_session_live(gen);
        if(ok) {
            if(global_status.resume_index != -1) {
                playlist_resume_track(global_status.resume_index, global_status.resume_crc32, global_status.resume_elapsed,
                                      global_status.resume_offset);
            } else {
                playlist_start(0, 0, 0); /* played to its end: from the top */
            }
        }
    } else if((st & AUDIO_STATUS_PAUSE) && iap_session_live(gen)) {
        audio_resume();
    }
    resume_running = false;
    resume_wanted  = false; /* a request made meanwhile is answered by this one */
    resume_result  = ok ? 1 : -1;
    iap_worker_wake();
}

/* ---- the session ----------------------------------------------------- */

/* those notifications need polling */
static enum charge_state_type last_charge_state;
static uint8_t                last_battery_level;
static int8_t                 last_minute;
static int8_t                 last_hold_switch_state;

static bool in_play_guard(const struct Platform* plt) {
    return plt->guard_until != 0 && TIME_BEFORE(current_tick, plt->guard_until);
}

void iap_platform_session_open(struct Platform* plt) {
    plt->control_pending   = false;
    plt->last_phase        = IAPPhase_Connected;
    plt->guard_until       = 0;
    plt->db_hierarchy      = 0;
    plt->last_playlist_idx = -1;
    plt->saved_repeat_mode = -1;
    plt->saved_shuffle     = -1;
    db_selection_reset(plt);
#ifdef HAVE_TAGCACHE
    cursor_close();
    lists_forget();
#endif
    plcur_close();
    catalog_forget();
    job_count              = 0;
    resume_wanted          = false;
    resume_result          = 0;
    last_charge_state      = -1;
    last_minute            = -1;
    last_hold_switch_state = -1;
}

void iap_platform_session_close(struct Platform* plt) {
#ifdef HAVE_TAGCACHE
    cursor_close();
    lists_forget();
#endif
    plcur_close();
    catalog_forget();
    job_count            = 0; /* their answers have nowhere to go */
    resume_wanted        = false;
    resume_result        = 0;
    plt->control_pending = false;
    restore_on_exit(plt);
    iap_platform_run_job(); /* a shuffle put back while playing */
}

static void pending_answer(struct IAPContext* iap_ctx, bool ok) {
    struct Platform* plt = iap_ctx->platform;
    if(plt->control_pending) {
        plt->control_pending = false;
        check_act(iap_control_response(iap_ctx, plt->pending_control, ok), );
    }
}

void iap_platform_after_event(struct IAPContext* iap_ctx) {
    struct Platform* plt = iap_ctx->platform;

    /* no stream of records being read: no search held */
    if(iap_ctx->db_retrieve_remaining == 0) {
#ifdef HAVE_TAGCACHE
        cursor_close();
#endif
        plcur_close();
    }

    /* identified: its play commands resume the music for a while */
    if(iap_ctx->phase >= IAPPhase_Auth && plt->last_phase < IAPPhase_Auth) {
        plt->guard_until = current_tick + PLAY_GUARD;
        if(plt->guard_until == 0) {
            plt->guard_until = 1;
        }
        acclog_note("iap: identified, transaction IDs %s", iap_ctx->trans_id_support == 1 ? "on" : "off");
        iap_worker_identified();
    }
    plt->last_phase = iap_ctx->phase;

    /* the UI thread's resume */
    const signed char r = resume_result;
    if(r != 0) {
        resume_result = 0;
        if(r < 0) {
            acclog_note("iap: resume failed");
            pending_answer(iap_ctx, false);
        }
        /* else answered as the music starts, by sink_play() */
    }
    /* not while the UI thread loads the list: its 5 s, and the dircache's
     * wait at boot */
    if(plt->control_pending && !resume_running && TIME_AFTER(current_tick, plt->control_pending_tick + PENDING_TIMEOUT)) {
        resume_wanted = false;
        pending_answer(iap_ctx, (audio_status() & AUDIO_STATUS_PLAY) != 0);
    }
}

void iap_platform_tick(struct IAPContext* iap_ctx) {
    struct Platform* plt = iap_ctx->platform;

#ifdef HAVE_TAGCACHE
    if(cur.open && TIME_AFTER(current_tick, cur.used_tick + CURSOR_IDLE)) {
        cursor_close(); /* the accessory stopped reading its stream */
    }
#endif
    if(plcur_is_open() && TIME_AFTER(current_tick, plcur.used_tick + CURSOR_IDLE)) {
        plcur_close();
    }
    iap_platform_after_event(iap_ctx);

    if(plt->control_pending) {
        /* waiting for playback begins */
        return;
    }

    if(last_charge_state < 0 || last_charge_state != charge_state || last_battery_level != battery_level()) {
        last_charge_state  = charge_state;
        last_battery_level = battery_level();
        iap_notify_power_state(iap_ctx, _iap_convert_charge_status(last_charge_state), _iap_convert_battery_level(last_battery_level));
    }

    struct tm* tm = get_time();
    if(last_minute == -1 || last_minute != tm->tm_min) {
        last_minute = tm->tm_min;
        struct IAPDateTime time;
        _iap_convert_datetime(get_time(), &time);
        iap_notify_time_setting(iap_ctx, &time);
    }

#ifdef HAS_BUTTON_HOLD
    int8_t hold = button_hold() ? 1 : 0;
    if(hold != last_hold_switch_state) {
        last_hold_switch_state = hold;
        iap_notify_hold_switch_state(iap_ctx, last_hold_switch_state);
    }
#endif

    check_act(iap_periodic_tick(iap_ctx), );

    /* Real iPods resume playback once a head unit has finished setting up
     * the session (it registers play-status notifications right after
     * authentication). Many cars (e.g. Volvo) never send Play themselves.
     * Once per connection: at a bus reset's new session, such as at engine
     * start, only if the reset's end of the session paused the music, not
     * if the driver did. */
    if(iap_ctx->enabled_notifications_4 != 0 && iap_worker_autoplay_due()) {
        const int st = audio_status();
        if(!(st & AUDIO_STATUS_PLAY)) {
            acclog_note("iap: resumed as the accessory's session began");
            resume_request(plt, NULL);
        } else if(st & AUDIO_STATUS_PAUSE) {
            acclog_note("iap: unpaused as the accessory's session began");
            button_queue_try_post(BUTTON_MULTIMEDIA_PLAYPAUSE, 0);
        }
    }
}

/* ---- conversions ----------------------------------------------------- */

uint8_t _iap_convert_play_status(int rb_audio_status) {
    if(rb_audio_status & AUDIO_STATUS_PAUSE) {
        return IAPIPodStatePlayStatus_PlaybackPaused;
    } else if(rb_audio_status & AUDIO_STATUS_PLAY) {
        return IAPIPodStatePlayStatus_Playing;
    } else {
        return IAPIPodStatePlayStatus_PlaybackStopped;
    }
}

uint8_t _iap_convert_volume(int rb_volume) {
    return normalize_8(rb_volume, sound_min(SOUND_VOLUME), sound_max(SOUND_VOLUME));
}

/* Except Albums, which shuffles, as Tracks */
uint8_t _iap_convert_shuffle_state(int rb_state) {
    return rb_state == SHUFFLE_ALBUMS ? IAPIPodStateShuffleSettingState_Albums
           : rb_state ? IAPIPodStateShuffleSettingState_Tracks
           : IAPIPodStateShuffleSettingState_Off;
}

uint8_t _iap_convert_repeat_state(int rb_state) {
    static const uint8_t table[] = {
        [REPEAT_OFF]     = IAPIPodStateRepeatSettingState_Off,
        [REPEAT_ALL]     = IAPIPodStateRepeatSettingState_All,
        [REPEAT_ONE]     = IAPIPodStateRepeatSettingState_One,
        [REPEAT_SHUFFLE] = IAPIPodStateRepeatSettingState_All,
#ifdef AB_REPEAT_ENABLE
        [REPEAT_AB] = IAPIPodStateRepeatSettingState_One,
#endif
    };

    if(rb_state == REPEAT_OFF && global_settings.next_folder) {
        /* when repeat is off and next folder is enabled, report repeat all.
         * without this hack, the accessory will likely set repeat to all,
         * resulting in trapping us in the current directory. */
        return IAPIPodStateRepeatSettingState_All;
    } else {
        check_act(rb_state < ARRAY_SIZE(table), return iap_false);
        return table[rb_state];
    }
}

uint8_t _iap_convert_battery_level(int rb_battery_level) {
    return 0xFF * rb_battery_level / 100;
}

uint8_t _iap_convert_charge_status(enum charge_state_type rb_charge_state) {
    switch(rb_charge_state) {
    case CHARGING:
        return IAPIPodStatePowerState_ExternalCharging;
    case TOPOFF:
    case TRICKLE:
        return IAPIPodStatePowerState_ExternalCharged;
        break;
    default:
        return IAPIPodStatePowerState_Internal;
    }
}

void _iap_convert_datetime(struct tm* rb_time, struct IAPDateTime* time) {
    time->year    = rb_time->tm_year + 1900;
    time->month   = rb_time->tm_mon + 1;
    time->day     = rb_time->tm_mday;
    time->hour    = rb_time->tm_hour;
    time->minute  = rb_time->tm_min;
    time->seconds = rb_time->tm_sec;
}
