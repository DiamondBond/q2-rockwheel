/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2005 Miika Pekkarinen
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

#ifndef _PLAYBACK_H
#define _PLAYBACK_H

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include "config.h"

/* Including the code for fast previews is entirely optional since it
   does add two more mp3entry's - for certain targets it may be less
   beneficial such as flash-only storage */
#if MEMORYSIZE > 2
#define AUDIO_FAST_SKIP_PREVIEW
#endif

#ifdef HAVE_ALBUMART

#include "bmp.h"
#include "metadata.h"
/*
 * Returns the handle id of the buffered albumart for the given slot id; if
 * none, ERR_UNSUPPORTED_TYPE once the track is known to have none for it
 **/
int playback_current_aa_hid(int slot);
bool playback_current_has_art(void);
struct bitmap *playback_current_largest_art(void);
/* the same, with the database entry of the track it's of (its id3's
   tagcache_idx, 0 for none), taken together: whose cover it is, as of a
   thread other than the UI's, which audio_current_track() isn't for */
struct bitmap *playback_current_largest_art_of(long *tagcache_idx);
#ifdef USB_ENABLE_IAP
/* The largest picture the buffer holds of the user's track at an offset, 0
   the current or 1 the next, if that track's file is path; NULL for none, or
   while a skip is under way. Into the buffer: good until the caller yields.
   For an iPhone Mode car's cover (firmware/usbstack/iap2/artwork.c), from
   any thread of the CPU. */
struct bitmap *playback_largest_art_at(int offset, const char *path);
#endif
uint32_t playback_current_cover_colour(void);
/* Why the user's current track has no cover, its picture being in a format
   that isn't shown (enum itunesdb_cover_reason); 0 for a cover, or none */
int playback_current_cover_reason(void);
#ifdef AUDIO_FAST_SKIP_PREVIEW
struct itunesdb_art;
bool playback_skip_art(struct itunesdb_art *art);
#endif

/*
 * Hands out an albumart slot for buffering albumart using the size
 * int the passed dim struct, it copies the data of dim in order to
 * be safe to be reused for other code
 *
 * The slot may be reused if other code calls this with the same dimensions
 * in dim, so if you change dim release and claim a new slot
 *
 * pane: the claim is the main menu's pane's (the statusbar skin's %Cl), which
 * makes the song's cover itself when it shows (menu_cover_ready()): a slot
 * only the pane claims isn't buffered
 *
 * Save to call from other threads */
int playback_claim_aa_slot(struct dim *dim, bool pane);

/*
 * Releases the albumart slot with given id, claimed with the same pane
 *
 * Save to call from other threads */
void playback_release_aa_slot(int slot, bool pane);

/*
 * Tells playback to sync buffered album art dimensions
 *
 * Save to call from other threads */
void playback_update_aa_dims(void);
void playback_hold_aa_slots(bool hold);

struct itunesdb_art;

struct bufopen_bitmap_data {
    struct dim *dim;
    /* a cover Finder made, or Updating Library: playback has no other; NULL
       for an image file, as the radio's */
    const struct itunesdb_art *ipod_art;
};

#endif /* HAVE_ALBUMART */

/* Functions */
unsigned int audio_track_count(void);
long audio_filebufused(void);
void audio_pre_ff_rewind(void);
/* how many seeks audio_ff_rewind() has asked for, and how many of them the
   audio thread has taken up (the position then being the seek's target) or a
   later seek has superseded */
unsigned int audio_seeks_posted(void);
unsigned int audio_seeks_taken(void);
void audio_pre_ff_rewind_wait(void);
void audio_skip(int direction);
/* a skip asked for and not yet taken up: audio_current_track() is then the
   track it would go to, previewed */
bool audio_pcmbuf_skip_pending(void);

void audio_set_cuesheet(bool enable);
#ifdef HAVE_CROSSFADE
void audio_set_crossfade(int enable);
#endif
#ifdef HAVE_PLAY_FREQ
void audio_set_playback_frequency(unsigned int sample_rate_hz);
#endif
#ifdef HAVE_ALBUMART
void set_albumart_mode(int setting);
#endif
#ifdef HAVE_PITCHCONTROL
/* A podcast's (kind 1) or an audiobook's (kind 2) speed setting has changed,
   or music's (kind 0) Pitch: heard at once in a track of that kind */
void audio_rate_changed(int kind);
/* 0 for music, 1 for a podcast, 2 for an audiobook: a track's kind as
   playback plays it, the screen's too; the track heard's worked out once */
int audio_track_kind(const struct mp3entry *id3);
#endif

size_t audio_get_filebuflen(void);
size_t audio_get_filebuflen_most(void);

unsigned int playback_status(void);

struct mp3entry* get_temp_mp3entry(struct mp3entry *free);

/* started paused (audio_play_paused()), and nothing has sounded since, nor
   before a reload that started it so: the track that finishes was not played */
bool audio_paused_unheard(void);
/* around a reload of what takes memory only with no music playing: the music
   stops at the first, and goes on from its place at the second, playing or
   paused, as the same play */
void audio_reload_begin(void);
void audio_reload_end(void);
/* the music stopped by a reload, or by the audio buffer giving way, to go on
   after it: a resume asked for meanwhile is what it goes on as */
bool audio_reload_held(void);
void audio_stop_for_other_music(void);
#ifdef HAVE_TAGCACHE
/* The database's entries numbered anew by a commit (tagcache.c): each id3
   the playback holds, its tracks' in the buffer too, takes its track's new
   number, renumber() of its old one, -1 for an entry left out. Nothing
   yields: no thread sees them half done. */
void audio_entries_renumber(long (*renumber)(long idx_id));
#endif
void allocate_playback_log(void);
void add_playbacklog(struct mp3entry *id3);

#endif /* _PLAYBACK_H */
