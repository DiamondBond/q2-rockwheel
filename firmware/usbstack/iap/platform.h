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
#pragma once
#include <stdint.h>

#include "libiap/datetime.h"
#include "libiap/platform.h"
#include "powermgmt.h"
#include "time.h"

#include "buffer.h"

/* usb_iap.c */
struct IAPContext* _iap_acquire_ctx(bool lock);
void               _iap_release_ctx(void);
/* the worker woken to look at its flags again, from any thread */
void iap_worker_wake(void);
/* and to tick at once, from any thread or a timeout */
void iap_worker_tick(void);
/* the open session's accessory has identified (iap_usb_state()) */
void iap_worker_identified(void);
/* the music was paused as the connection's last session ended: told once */
bool iap_worker_take_detach_pause(void);
/* the music due to resume as a session begins: the connection's first, or
 * after such a pause; told once (usb_iap.c) */
bool iap_worker_autoplay_due(void);
/* the queue resumed in place on the UI thread, quietly, as for a car's
 * Play (platform.c), for iAP2, which has no command to answer */
void iap_usb_resume_request(void);
/* the session open on the worker, 0 for none; and whether a session is
 * still the live one, from any thread: what a car asked of playback is
 * dropped once it has gone */
unsigned int iap_worker_session(void);
bool         iap_session_live(unsigned int gen);

enum {
    IAP_SAMPR_BIT_32 = 1u << 0,
    IAP_SAMPR_BIT_44 = 1u << 1,
    IAP_SAMPR_BIT_48 = 1u << 2,
};

/* the extended interface's database selection */
struct IAPDBSelection {
    bool     has_playlist;
    uint32_t playlist_idx;
    int32_t  artist_seek;
    int32_t  album_seek;
    int32_t  genre_seek;
    int32_t  composer_seek;
    int32_t  kind; /* -1 music, 1 podcasts, 2 audiobooks */
    bool     has_track;
    uint32_t track_idx;
};

struct Platform {
    /* a PlayControl that waits for the music to start: acknowledged by
     * sink_play() as it starts, or failed (usb_iap.c) */
    struct IAPPlatformPendingControl pending_control;
    bool                             control_pending;
    long                             control_pending_tick;

    bool    autoplay_done; /* resumed once per connection (usb_iap_init()) */
    uint8_t last_phase;    /* libiap's phase after the last event */
    long    guard_until;   /* the connect play guard's end: platform.c */

    int aa_slot;

    struct IAPDBSelection sel;
    uint8_t               db_hierarchy;
    uint16_t              db_browsed_mask;
    uint16_t              db_listed_mask; /* types whose records were retrieved (not just counted) */
    bool                  db_selection_pending;
    int32_t               last_playlist_idx; /* the catalogue's playlist last started here, or -1 */

    /* user settings to put back when the accessory detaches, for changes it
     * asked to be restored on exit (-1: nothing to restore), and the values
     * it set: put back only while they are still in effect */
    int8_t saved_repeat_mode;
    int8_t acc_repeat_mode;
    int8_t saved_shuffle;
    int8_t acc_shuffle;
};

void iap_audio_configure_samprs(uint8_t sampr_mask);

/* The worker thread's calls (usb_iap.c). A session begins at SET_CONFIG(2)
 * and ends at its disconnect; between events the worker holds no search. */
void iap_platform_session_open(struct Platform* plt);
/* the session's end, the iAP context gone: what it changed put back */
void iap_platform_session_close(struct Platform* plt);
/* after each event handled under the context's lock: a search a finished
 * stream held let go, the identification noted, the UI thread's resume
 * answered */
void iap_platform_after_event(struct IAPContext* iap_ctx);
/* the work an event left that waits for the playback threads, which take
 * the context's lock themselves (sink_play()): run without the lock, which
 * it takes again to answer the accessory */
void iap_platform_run_job(void);
/* the 100 ms tick, under the lock: notifications polled, the accessory's
 * session started */
void iap_platform_tick(struct IAPContext* iap_ctx);

/* helper functions */
uint8_t _iap_convert_play_status(int rb_audio_status);
uint8_t _iap_convert_volume(int rb_volume);
uint8_t _iap_convert_shuffle_state(int rb_state);
uint8_t _iap_convert_repeat_state(int rb_state);
uint8_t _iap_convert_battery_level(int rb_battery_level);
uint8_t _iap_convert_charge_status(enum charge_state_type rb_charge_state);
void    _iap_convert_datetime(struct tm* rb_time, struct IAPDateTime* time);
