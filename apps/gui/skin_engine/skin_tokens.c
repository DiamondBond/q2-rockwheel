/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002-2007 Björn Stenberg
 * Copyright (C) 2007-2008 Nicolas Pennequin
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
#include "disk.h"
#include "itunesdb.h"
#include "menu.h"
#include "font.h"
#include <stdio.h>
#include "string-extra.h"
#include <stdlib.h>
#include "action.h"
#include "system.h"
#include "settings.h"
#include "settings_list.h"
#include "rbunicode.h"
#include "timefuncs.h"
#include "status.h"
#include "power.h"
#include "powermgmt.h"
#include "sound.h"
#include "debug.h"
#include "cuesheet.h"
#include "rating_lamp.h"
#include "chapters.h"
#include "replaygain.h"
#include "core_alloc.h"
#include "abrepeat.h"
#include "lang.h"
#include "misc.h"
#include "photos_panel.h"
#include "led.h"
#include "peakmeter.h"
#include "splash.h"
/* Image stuff */
#include "albumart.h"
#include "playlist.h"
#include "playback.h"
#include "metadata.h"
#include "crc32.h"
#include "file.h"
#include "core_alloc.h"
#include "tdspeed.h"
#include "viewport.h"
#include "tagcache.h"
#include "tagtree.h"

#include "wps_internals.h"
#include "skin_display.h"
#include "skin_engine.h"
#include "skin_ratio.h"
#include "statusbar-skinned.h"
#include "root_menu.h"
#ifdef HAVE_RECORDING
#include "recording.h"
#include "pcm_record.h"
#endif
#include "language.h"
#include "usb.h"
#if CONFIG_TUNER
#include "radio.h"
#include "tuner.h"
#include "fixedpoint.h"
#endif
#include "list.h"
#include "option_select.h"
#include "wps.h"
#include "title_time.h"
#include "menu_slideshow.h"

#if (CONFIG_STORAGE & STORAGE_ATA)
#include "ata.h" /* ata_disk_isssd() */
#endif

#define NOINLINE __attribute__ ((noinline))

static const char* get_codectype(const struct mp3entry* id3)
{
    if (id3 && id3->codectype < AFMT_NUM_CODECS) {
        return get_codec_string(id3->codectype);
    } else {
        return NULL;
    }
}

/* Extract a part from a path.
 *
 * buf      - buffer extract part to.
 * buf_size - size of buffer.
 * path     - path to extract from.
 * level    - what to extract. 0 is file name, 1 is parent of file, 2 is
 *            parent of parent, etc.
 *
 * path does not need to be absolute, ignores multiple slashes
 * Returns buf if the desired level was found, NULL otherwise.
 */
char* get_dir(char* buf, int buf_size, const char* path, int level)
{
    const char* sep;
    const char* last_sep;
    int len;
    buf[0] = '\0';
    sep = path + strlen(path);
    last_sep = sep;

    while (sep > path)
    {
        if ('/' == *(--sep))
        {
            if (!level)
                break;

            last_sep = sep - 1;
            if (last_sep < path || *last_sep != '/') /* ignore multiple separators */
                level--;
        }
    }

    if (level || (last_sep <= sep)) /* level was not found */
        return NULL;

    if (sep == path && *sep != '/') /* for paths without leading separator */
        sep = path - 1;

    len = MIN((last_sep - sep), buf_size - 1);
    strmemccpy(buf, sep + 1, len + 1);
    return buf;
}

#if defined (HAVE_PITCHCONTROL)
/* A helper to determine the enum value for pitch/speed.

   When there are two choices (i.e. boolean), return 1 if the value is
   different from normal value and 2 if the value is the same as the
   normal value.  E.g. "%?Sp<%Sp>" would show the pitch only when
   playing at a modified pitch.

   When there are more than two choices (i.e. enum), the left half of
   the choices are to show 0..normal range, and the right half of the
   choices are to show values over that.  The last entry is used when
   it is set to the normal setting, following the rockbox convention
   to use the last entry for special values.

   E.g.

   2 items: %?Sp<0..99 or 101..infinity|100>
   3 items: %?Sp<0..99|101..infinity|100>
   4 items: %?Sp<0..49|50..99|101..infinity|100>
   5 items: %?Sp<0..49|50..99|101..149|150..infinity|100>
   6 items: %?Sp<0..33|34..66|67..99|101..133|134..infinity|100>
   7 items: %?Sp<0..33|34..66|67..99|101..133|134..167|167..infinity|100>
*/
static int pitch_speed_enum(int range, int32_t val, int32_t normval)
{
    int center;
    int n;

    if (range < 3)
        return (val == normval) + 1;
    if (val == normval)
        return range;
    center = range / 2;
    n = (center * val) / normval + 1;
    return (range <= n) ? (range - 1) : n;
}
#endif

const char *get_cuesheetid3_token(struct wps_token *token, struct mp3entry *id3,
                                  int offset_tracks, char *buf, int buf_size)
{
    struct cuesheet *cue = id3?id3->cuesheet:NULL;
    if (!cue || !cue->curr_track)
        return NULL;

    struct cue_track_info *track = cue->curr_track;
    if (offset_tracks)
    {
        if (cue->curr_track_idx+offset_tracks < cue->track_count)
            track+=offset_tracks;
        else
            return NULL;
    }
    switch (token->type)
    {
        case SKIN_TOKEN_METADATA_ARTIST:
            return *track->performer ? track->performer : NULL;
        case SKIN_TOKEN_METADATA_COMPOSER:
            return *track->songwriter ? track->songwriter : NULL;
        case SKIN_TOKEN_METADATA_ALBUM:
            return *cue->title ? cue->title : NULL;
        case SKIN_TOKEN_METADATA_ALBUM_ARTIST:
            return *cue->performer ? cue->performer : NULL;
        case SKIN_TOKEN_METADATA_TRACK_TITLE:
            return *track->title ? track->title : NULL;
        case SKIN_TOKEN_METADATA_TRACK_NUMBER:
            snprintf(buf, buf_size, "%d/%d",
                     cue->curr_track_idx+offset_tracks+1, cue->track_count);
            return buf;
        default:
            return NULL;
    }
    return NULL;
}

/* Whole-playlist progress by time (%pX). if track count exceeds MAX_TRACKS
 * the tag falls back to position-based progress.
 * The cache is keyed on the track count and a crc of the
 * first, middle and last filenames, so a playlist change, same-length swap,
 * or reshuffle causes a reload of the length data. */
#define PLPCT_MAX_TRACKS 500

static struct {
    uint32_t sig;           /* signature of the playlist to detect changed playlist or reshuffle*/
    int amount;
    bool nomem;             /* allocation failed -> position fallback */
    bool enabled;           /* tag was parsed */
    uint16_t track_mins[PLPCT_MAX_TRACKS];
    unsigned long total_min;
} plpct = { .amount = -1, .enabled = false };

static uint32_t plpct_sig(void)
{
    struct playlist_info *pl = playlist_get_current();
    /* changes on any playlist swap or reshuffle */
    return pl->seed ^ pl->first_index ^ pl->amount ^ pl->last_insert_pos ^ pl->dirlen
           ^ pl->created_tick ^ pl->max_playlist_size ^ pl->last_shuffled_start;
}

/* Equal-weight estimate (every track the same length)
     scaled by 1000 as %pX is percent-only. */
static void plpct_estimate(const struct mp3entry *id3, unsigned long elapsed_ms,
                           int index, int amount,
                           unsigned long *elapsed_s, unsigned long *total_s)
{
    unsigned long frac = 0;  /* 0..1000 through the current track */
    if (id3->length)
        frac = MIN(1000UL, skin_part_of(1000, elapsed_ms, id3->length));
    *elapsed_s = (unsigned long)(index - 1) * 1000 + frac;
    *total_s   = (unsigned long)amount * 1000;
}

void wps_playlist_percent_enable(void)
{
    plpct.enabled = true;
}

void wps_playlist_percent_prepare(void)
{
    if (!plpct.enabled)
        return;

    plpct.nomem = true;

    int amount = playlist_amount();
    plpct.sig = plpct_sig();
    plpct.amount = amount;
    if (amount <= 0 || amount > PLPCT_MAX_TRACKS) /* too many tracks abort */
    {
        return;
    }

    struct playlist_track_info info;

    struct mp3entry *tmp = get_temp_mp3entry(NULL); /* shared scratch */

    if (!tmp)
        return;
#if (CONFIG_STORAGE & STORAGE_ATA) /* Harddrive estimate length based on filesize */
    unsigned int last_afmt = AFMT_UNKNOWN;
    uint32_t last_bps = 0;
#endif
    for (int n = 0; n < amount; n++)
    {
        unsigned long secs = 0;
        uint16_t mins = 0;
        if (playlist_get_track_info(NULL, n, &info) < 0) /* couldn't get track filename abort */
            goto abort;

        int slot = info.display_index - 1;
        if (slot < 0 || slot >= amount)
            goto abort;

#if (CONFIG_STORAGE & STORAGE_ATA) /* Harddrive */
        int fd = open(info.filename, O_RDONLY);
        if (fd >= 0)
        {
            unsigned int afmt = probe_file_format(info.filename);
            off_t size = ffilesize(fd);

            if (size > 0)
            {
                if (afmt != last_afmt || last_bps == 0
                    || amount <= 50 || (amount <= 250 && ata_disk_isssd())) // TODO tune this for harddisk devices
                {
                    /* a song under a second (a TTA's length is counted in
                       whole seconds) or a damaged header has a length of 0,
                       which the rate below divides by */
                    if (get_metadata_afmt(tmp, fd, info.filename, afmt,
                        METADATA_EXCLUDE_ID3_PATH | METADATA_EXCLUDE_NORMALIZE)
                        && tmp->length > 0)
                    {
                        secs = tmp->length / 1000;
                        last_bps = (uint32_t)((uint64_t)size * 1000 / tmp->length);
                        last_afmt = afmt;
                    }
                }
                else /* file size only -- no per-track metadata parse */
                {
                    secs = (unsigned long)((uint64_t)size / last_bps);
                }
                mins = MIN(MAX(1, (secs + 30) / 60), 65535ul);/* minutes, rounded to nearest */
            }
            close(fd);
        }
#else
        if (get_metadata_ex(tmp, -1, info.filename,
                            METADATA_EXCLUDE_ID3_PATH | METADATA_EXCLUDE_NORMALIZE))
        {
            secs = tmp->length / 1000;
            mins = MIN(MAX(1, (secs + 30) / 60), 65535ul);/* minutes, rounded to nearest */
        }
#endif
        /* unreadable tracks count as zero length */
        plpct.track_mins[slot] = mins;
    }

    plpct.total_min = 0;
    for (int t = 0; t < plpct.amount; t++)
        plpct.total_min += plpct.track_mins[t];
    plpct.nomem = false;
abort:
    get_temp_mp3entry(tmp); /* release scratch */
}

bool wps_get_playlist_percent(struct mp3entry *id3, unsigned long elapsed_ms,
                              unsigned long *elapsed_s, unsigned long *total_s)
{
    int amount = playlist_amount();
    int index = playlist_get_display_index();  /* 1-based */

    if (!id3 || amount <= 0 || index < 1 || index > amount)
        return false;

    uint32_t sig = plpct_sig();
    if (amount != plpct.amount || sig != plpct.sig)
    {
        splashf(0, ID2P(LANG_WAIT));
        wps_playlist_percent_enable();
        wps_playlist_percent_prepare();
    }
    /* error parsing playlist or more than MAX_TRACKS fall back to
       position-based progress rather than blank */
    if (plpct.nomem)
    {
        plpct_estimate(id3, elapsed_ms, index, amount, elapsed_s, total_s);
        return true;
    }

    unsigned long before_min = 0;
    for (int t = 0; t < index - 1; t++)
        before_min += plpct.track_mins[t];

    *elapsed_s = before_min * 60 + elapsed_ms / 1000;
    *total_s = plpct.total_min * 60;
    if (*elapsed_s > *total_s)
        *elapsed_s = *total_s;
    return true;
}

static const char* get_filename_token(struct wps_token *token, char* filename,
                               char *buf, int buf_size)
{
    if (filename)
    {
        switch (token->type)
        {
            case SKIN_TOKEN_FILE_PATH:
                return filename;
            case SKIN_TOKEN_FILE_NAME:
                if (get_dir(buf, buf_size, filename, 0)) {
                    /* Remove extension */
                    char* sep = strrchr(buf, '.');
                    if (NULL != sep) {
                        *sep = 0;
                    }
                    return buf;
                }
                return NULL;
            case SKIN_TOKEN_FILE_NAME_WITH_EXTENSION:
                return get_dir(buf, buf_size, filename, 0);
            case SKIN_TOKEN_FILE_DIRECTORY:
                return get_dir(buf, buf_size, filename, token->value.i);
            default:
                return NULL;
        }
    }
    return NULL;
}

/* All tokens which only need the info to return a value go in here */
const char *get_id3_token(struct wps_token *token, struct mp3entry *id3,
                          char *filename, char *buf, int buf_size, int limit, int *intval)
{
    struct wps_state *state = get_wps_state();
    if (id3)
    {
        unsigned long length = id3->length;
        unsigned long elapsed = id3->elapsed + state->ff_rewind_count;
        switch (token->type)
        {
            case SKIN_TOKEN_METADATA_ARTIST:
                return id3->artist;
            case SKIN_TOKEN_METADATA_COMPOSER:
                return id3->composer;
            case SKIN_TOKEN_METADATA_ALBUM:
                return id3->album;
            case SKIN_TOKEN_METADATA_ALBUM_ARTIST:
                return id3->albumartist;
            case SKIN_TOKEN_METADATA_GROUPING:
                return id3->grouping;
            case SKIN_TOKEN_METADATA_GENRE:
                return id3->genre_string;
            case SKIN_TOKEN_METADATA_DISC_NUMBER:
                if (id3->disc_string)
                    return id3->disc_string;
                if (id3->discnum) {
                    itoa_buf(buf, buf_size, id3->discnum);
                    return buf;
                }
                return NULL;
            case SKIN_TOKEN_METADATA_TRACK_NUMBER:
                if (id3->track_string)
                    return id3->track_string;
                if (id3->tracknum >= 0) {
                    itoa_buf(buf, buf_size, id3->tracknum);
                    return buf;
                }
                return NULL;
            case SKIN_TOKEN_METADATA_TRACK_TITLE:
                return id3->title;
            case SKIN_TOKEN_METADATA_VERSION:
                switch (id3->id3version)
                {
                    case ID3_VER_1_0:
                        return "1";
                    case ID3_VER_1_1:
                        return "1.1";
                    case ID3_VER_2_2:
                        return "2.2";
                    case ID3_VER_2_3:
                        return "2.3";
                    case ID3_VER_2_4:
                        return "2.4";
                    default:
                        break;
                }
                return NULL;
            case SKIN_TOKEN_METADATA_YEAR:
                if( id3->year_string )
                    return id3->year_string;
                if (id3->year) {
                    itoa_buf(buf, buf_size, id3->year);
                    return buf;
                }
                return NULL;
            case SKIN_TOKEN_METADATA_COMMENT:
                return id3->comment;
            case SKIN_TOKEN_METADATA_EXPLICIT:
                /* the badge where it's in a line (skin_render_line()) */
                return tagcache_id3_explicit(id3) ? "E" : NULL;
            case SKIN_TOKEN_FILE_BITRATE:
                if(id3->bitrate)
                    itoa_buf(buf, buf_size, id3->bitrate);
                else
                    return "?";
                return buf;
            case SKIN_TOKEN_TRACK_TIME_ELAPSED:
                if (intval && limit == TOKEN_VALUE_ONLY)
                    *intval = elapsed/1000;
                format_time(buf, buf_size, elapsed);
                return buf;

            case SKIN_TOKEN_TRACK_TIME_REMAINING:
                if (intval && limit == TOKEN_VALUE_ONLY)
                    *intval = (length - elapsed)/1000;
                format_time(buf, buf_size, length - elapsed);
                return buf;

            case SKIN_TOKEN_TRACK_LENGTH:
                if (intval && limit == TOKEN_VALUE_ONLY)
                    *intval = length/1000;
                format_time(buf, buf_size, length);
                return buf;

            case SKIN_TOKEN_TRACK_ELAPSED_PERCENT:
                if (length <= 0)
                    return NULL;

                if (intval)
                {
                    if (limit == TOKEN_VALUE_ONLY)
                        limit = 100; /* make it a percentage */
                    *intval = skin_part_of(limit, elapsed, length) + 1;
                }
                snprintf(buf, buf_size, "%lu", skin_part_of(100, elapsed, length));
                return buf;

            case SKIN_TOKEN_PLAYLIST_ELAPSED_PERCENT:
            {
                unsigned long pl_elapsed, pl_total;
                if (!wps_get_playlist_percent(id3, elapsed,
                                              &pl_elapsed, &pl_total)
                    || pl_total == 0)
                    return NULL;

                /* %pX always yields a value for a valid playlist now (the
                   equal-weight estimate until the scan finishes, then the exact
                   time-weighted figure), so it behaves like any percent tag;
                   %?pX<...> is true whenever the tag applies (a sized playlist). */
                if (intval && limit == TOKEN_VALUE_ONLY)
                    *intval = 100 * pl_elapsed / pl_total;
                snprintf(buf, buf_size, "%lu", 100 * pl_elapsed / pl_total);
                return buf;
            }

            case SKIN_TOKEN_TRACK_STARTING:
                {
                    unsigned long time = token->value.i * (HZ/TIMEOUT_UNIT);
                    if (elapsed < time)
                        return "starting";
                }
                return NULL;
            case SKIN_TOKEN_TRACK_ENDING:
                {
                    unsigned long time = token->value.i * (HZ/TIMEOUT_UNIT);
                    if (length - elapsed < time)
                        return "ending";
                }
                return NULL;

            case SKIN_TOKEN_FILE_CODEC:
                if (intval)
                {
                    if(id3->codectype == AFMT_UNKNOWN)
                        *intval = AFMT_NUM_CODECS;
                    else
                        *intval = id3->codectype;
                }
                return get_codectype(id3);

            case SKIN_TOKEN_FILE_FREQUENCY:
                itoa_buf(buf, buf_size, id3->frequency);
                return buf;
            case SKIN_TOKEN_FILE_FREQUENCY_KHZ:
                /* ignore remainders < 100, so 22050 Hz becomes just 22k */
                if ((id3->frequency % 1000) < 100)
                    itoa_buf(buf, buf_size, id3->frequency / 1000);
                else
                    snprintf(buf, buf_size, "%ld.%lu",
                            id3->frequency / 1000,
                            (id3->frequency % 1000) / 100);
                return buf;
            case SKIN_TOKEN_FILE_VBR:
                return (id3->vbr) ? "(avg)" : NULL;
            case SKIN_TOKEN_FILE_SIZE:
                itoa_buf(buf, buf_size, id3->filesize / 1024);
                return buf;

#ifdef HAVE_TAGCACHE
        case SKIN_TOKEN_DATABASE_PLAYCOUNT:
        {
            const long plays = tagcache_track_playcount(id3);
            if (intval)
                *intval = plays + 1;
            itoa_buf(buf, buf_size, plays);
            return buf;
        }
        case SKIN_TOKEN_DATABASE_RATING:
        {
            const long rating = tagcache_track_rating(id3);
            if (intval)
                *intval = rating + 1;
            itoa_buf(buf, buf_size, rating);
            return buf;
        }
        /* Dieter's half lamp as it flickers: lit, dim or out */
        case SKIN_TOKEN_DATABASE_RATING_LAMP:
        {
            const int state = rating_lamp_state();
            if (intval)
                *intval = state + 1;
            itoa_buf(buf, buf_size, state);
            return buf;
        }
        case SKIN_TOKEN_DATABASE_AUTOSCORE:
            if (intval)
                *intval = id3->score + 1;
            itoa_buf(buf, buf_size, id3->score);
            return buf;
        /* From the database's memory. The kind by the track's file until
           it has its entry there, once it's buffered: or a book's part had a
           song's lines after each track change. No date before that. */
        case SKIN_TOKEN_TRACK_KIND:
        {
            const int kind = tagcache_id3_kind(id3);
            if (intval)
                *intval = kind + 1;
            itoa_buf(buf, buf_size, kind);
            return buf;
        }
        case SKIN_TOKEN_TRACK_DATE:
            return id3->tagcache_idx > 0 ?
                   tagtree_track_date(id3->tagcache_idx - 1, false, buf,
                                      buf_size) : NULL;
        case SKIN_TOKEN_TRACK_TIME_LEFT:
            return tagtree_time_left(elapsed, length, buf, buf_size);
        case SKIN_TOKEN_TRACK_SPEED:
        {
#ifdef HAVE_PITCHCONTROL
            const int kind = tagcache_id3_kind(id3);
            const int *speed = speech_speed_setting(kind);
            const int percent = speech_speed_percent(kind, speed ? *speed : 0);
            if (percent != 100 && dsp_timestretch_available())
                return speech_speed_name(percent, true);
#endif
            return NULL;
        }
        case SKIN_TOKEN_TRACK_PITCH:
        {
#ifdef HAVE_PITCHCONTROL
            /* the kind as playback has it, as Pitch's view's */
            const int percent = music_pitch_percent();
            if (percent != 100 && !audio_track_kind(id3)
                && get_wps_state()->display_mode != WPS_MODE_SPEED)
                return music_pitch_name(percent, buf, buf_size);
#endif
            return NULL;
        }
#endif
        /* Nothing for a track without chapters, as any but the one playing.
           Texts: a number in *intval would pick a conditional's branch. */
        case SKIN_TOKEN_CHAPTER_NAME:
            return chapters_name(id3, chapters_at(id3, elapsed), buf, buf_size);
        case SKIN_TOKEN_CHAPTER_NUMBER:
        {
            const int chapter = chapters_at(id3, elapsed);
            if (chapter < 0)
                return NULL;
            snprintf(buf, buf_size, str(LANG_CHAPTER_NUMBER), chapter + 1);
            return buf;
        }
        case SKIN_TOKEN_CHAPTER_COUNT:
        {
            const int count = chapters_count(id3);
            if (!count)
                return NULL;
            itoa_buf(buf, buf_size, count);
            return buf;
        }

            default:
                return get_filename_token(token, id3->path, buf, buf_size);
        }
    }
    else /* id3 == NULL, handle the error based on the expected return type */
    {
        switch (token->type)
        {
            /* Most tokens expect NULL on error so leave that for the default case,
             * The ones that expect "0" need to be handled */
            case SKIN_TOKEN_FILE_FREQUENCY:
            case SKIN_TOKEN_FILE_FREQUENCY_KHZ:
            case SKIN_TOKEN_FILE_SIZE:
#ifdef HAVE_TAGCACHE
            case SKIN_TOKEN_DATABASE_PLAYCOUNT:
            case SKIN_TOKEN_DATABASE_RATING:
            case SKIN_TOKEN_DATABASE_AUTOSCORE:
#endif
                if (intval)
                    *intval = 0;
                return "0";
            default:
                return get_filename_token(token, filename, buf, buf_size);
        }
    }
    return buf;
}

#if CONFIG_TUNER

/* Formats the frequency (specified in Hz) in MHz,   */
/* with one or two digits after the decimal point -- */
/* depending on the frequency changing step.         */
/* Returns buf                                       */
static char *format_freq_MHz(int freq, int freq_step, char *buf, int buf_size)
{
    int decimals = (freq_step < 100000) + 1;
    int scale = ipow(10, 6 - decimals);
    int div = 1000000 / scale;
    freq = freq / scale;
    snprintf(buf, buf_size, "%d.%.*d", freq/div, decimals, freq%div);
    return buf;
}


/* Tokens which are really only used by the radio screen go in here */
const char *get_radio_token(struct wps_token *token, int preset_offset,
                            char *buf, int buf_size, int limit, int *intval)
{
    const struct fm_region_data *region_data =
            &(fm_region_data[global_settings.fm_region]);
    (void)limit;
    switch (token->type)
    {
        /* Radio/tuner tokens */
        case SKIN_TOKEN_TUNER_TUNED:
            if (tuner_get(RADIO_TUNED))
                return "t";
            return NULL;
        case SKIN_TOKEN_TUNER_SCANMODE: /* no modes: the favourites and the
                                           search are each a button's */
            return NULL;
        case SKIN_TOKEN_TUNER_VIEW:
            if (intval)
                *intval = radio_get_view();
            itoa_buf(buf, buf_size, radio_get_view());
            return buf;
        case SKIN_TOKEN_TUNER_TUNING:
            return radio_tuned_within(token->value.i) ? "t" : NULL;
        case SKIN_TOKEN_TUNER_STEREO:
            if (radio_is_stereo())
                return "s";
            return NULL;
        case SKIN_TOKEN_TUNER_MINFREQ: /* changes based on "region" */
            return format_freq_MHz(region_data->freq_min,
                            region_data->freq_step, buf, buf_size);
        case SKIN_TOKEN_TUNER_MAXFREQ: /* changes based on "region" */
            return format_freq_MHz(region_data->freq_max,
                            region_data->freq_step, buf, buf_size);
        case SKIN_TOKEN_TUNER_CURFREQ:
            return format_freq_MHz(radio_get_current_frequency(),
                            region_data->freq_step, buf, buf_size);
#ifdef HAVE_RADIO_RSSI
        case SKIN_TOKEN_TUNER_RSSI:
            itoa_buf(buf, buf_size,tuner_get(RADIO_RSSI));
            if (intval)
            {
                int val = tuner_get(RADIO_RSSI);
                int min = tuner_get(RADIO_RSSI_MIN);
                int max = tuner_get(RADIO_RSSI_MAX);
                if (limit == TOKEN_VALUE_ONLY)
                {
                    *intval = val;
                }
                else
                {
                    *intval = 1+(limit-1)*(val-min)/(max-1-min);
                }
            }
            return buf;
        case SKIN_TOKEN_TUNER_RSSI_MIN:
            itoa_buf(buf, buf_size,tuner_get(RADIO_RSSI_MIN));
            return buf;
        case SKIN_TOKEN_TUNER_RSSI_MAX:
            itoa_buf(buf, buf_size,tuner_get(RADIO_RSSI_MAX));
            return buf;
#endif
        case SKIN_TOKEN_PRESET_NAME:
        case SKIN_TOKEN_PRESET_FREQ:
        case SKIN_TOKEN_PRESET_ID:
        {
            int preset_count = radio_preset_count();
            int cur_preset = radio_current_preset();
            if (preset_count == 0 || cur_preset < 0)
                return NULL;
            int preset = cur_preset + preset_offset;
            /* make sure it's in the valid range */
            preset %= preset_count;
            if (preset < 0)
                preset += preset_count;
            /* a favourite has a name only from a file of Rockbox's */
            if (token->type == SKIN_TOKEN_PRESET_NAME)
            {
                if (!radio_get_preset_name(preset, buf, buf_size) || !buf[0])
                    return NULL;
            }
            else if (token->type == SKIN_TOKEN_PRESET_FREQ)
                format_freq_MHz(radio_get_preset_freq(preset),
                                region_data->freq_step, buf, buf_size);
            else
                itoa_buf(buf, buf_size, preset + 1);
            return buf;
        }
        case SKIN_TOKEN_PRESET_COUNT:
            itoa_buf(buf, buf_size, radio_preset_count());
            if (intval)
                *intval = radio_preset_count();
            return buf;
        case SKIN_TOKEN_HAVE_RDS:
#ifdef HAVE_RDS_CAP
            return "rds";
        case SKIN_TOKEN_RDS_NAME:
            tuner_get_rds_info(RADIO_RDS_NAME, buf, buf_size);
            return buf;
        case SKIN_TOKEN_RDS_TEXT:
            tuner_get_rds_info(RADIO_RDS_TEXT, buf, buf_size);
            return buf;
#else
            return NULL; /* end of the SKIN_TOKEN_HAVE_RDS case */
#endif /* HAVE_RDS_CAP */
        default:
            return NULL;
    }
    return NULL;
}
#endif

static struct mp3entry* get_mp3entry_from_offset(int offset,
                                   struct mp3entry **freeid3, char **filename)
{
    struct mp3entry* pid3 = NULL;
    struct wps_state *state = get_wps_state();
    struct cuesheet *cue = state->id3 ? state->id3->cuesheet : NULL;
    const char *fname = NULL;

    if (cue && cue->curr_track_idx + offset < cue->track_count)
        pid3 = state->id3;
    else if (offset == 0)
        pid3 = state->id3;
    else if (offset == 1)
        pid3 = state->nid3;
    else if (audio_status() & AUDIO_STATUS_PLAY)
    {
        /* we had to get a temp id3 entry, fill freeid3 to free later */
        struct mp3entry *bufid3 = get_temp_mp3entry(NULL);
        *freeid3 = bufid3;
        fname = playlist_peek(offset, bufid3->path, sizeof(bufid3->path));
        *filename = (char*)fname;

        if (
#if defined(HAVE_TC_RAMCACHE) && defined(HAVE_DIRCACHE)
            tagcache_fill_tags(bufid3, NULL) ||
#endif
            audio_peek_track(bufid3, offset)
        )
        {
            pid3 = bufid3;
        }
        else /* failed */
        {
            /* ensure *filename gets the path, audio_peek_track() cleared it */
            fname = playlist_peek(offset, bufid3->path, sizeof(bufid3->path));
            *filename = (char*)fname;
        }
    }

    return pid3;
}

/* Tokens which use current id3 go here */
static const char *try_id3_token(struct wps_token *token, int offset,
                                              char *buf, int buf_size,
                                              int limit, int *intval)
{
    const char *out_text = NULL;
    char *filename = NULL;
    struct mp3entry *id3, *freeid3 = NULL;

    /* if freeid3 is filled on return we need to free the id3 when finished */
    id3 = get_mp3entry_from_offset(token->next? 1: offset, &freeid3, &filename);

    if (token->type == SKIN_TOKEN_REPLAYGAIN)
    {
        int numeric_ret = -1;
        const char *numeric_buf = buf;
        int globtype = global_settings.replaygain_settings.type;
        int val;

        if (globtype == REPLAYGAIN_OFF)
            val = 1; /* off */
        else
        {
            /* in the manual's order, %?rg<Off|Track|Album|TrackShuffle|
               AlbumShuffle|No tag>, not the enum's: the kind of gain heard,
               in its shuffle form under Sound Check's Albums
               (REPLAYGAIN_SHUFFLE); a song without a gain tag, No tag, as
               is one with only an album gain under On (REPLAYGAIN_TRACK),
               though the DSP plays that album gain */
            int type = id3_get_replaygain_mode(id3);

            if (type == REPLAYGAIN_TRACK)
                val = 2;
            else if (type == REPLAYGAIN_ALBUM)
                val = 3;
            else
                val = 6;    /* no tag */

            if (val != 6 && globtype == REPLAYGAIN_SHUFFLE)
                val += 2;
        }

        numeric_ret = val;
        switch (val)
        {
            case 1:
            case 6:
                numeric_buf = "+0.00 dB";;
                break;
            /* due to above, coming here with !id3 shouldn't be possible */
            case 2:
            case 4:
                replaygain_itoa(buf, buf_size, id3->track_level);
                break;
            case 3:
            case 5:
                replaygain_itoa(buf, buf_size, id3->album_level);
                break;
        }

        if (intval)
        {
            *intval = numeric_ret;
        }
        out_text = numeric_buf;
        goto free_id3_outtext;
    }

    struct wps_state *state = get_wps_state();
    if (id3 && id3 == state->id3 && id3->cuesheet)
    {
        out_text = get_cuesheetid3_token(token, id3,
                                         token->next?1:offset, buf, buf_size);
        if (out_text)
            goto free_id3_outtext;
    }

    out_text = get_id3_token(token, id3, filename, buf, buf_size, limit, intval);

    if (out_text)
        goto free_id3_outtext;

    if (freeid3)
        get_temp_mp3entry(freeid3);
#if CONFIG_TUNER
    return get_radio_token(token, offset, buf, buf_size, limit, intval);
#else
    return NULL;
#endif
free_id3_outtext:
    if (freeid3)
        get_temp_mp3entry(freeid3);
    return out_text;
}

/* Don't inline this; it was broken out of get_token_value to reduce stack
 * usage.
 */
static const char* NOINLINE get_lif_token_value(struct gui_wps *gwps,
                                                struct logical_if *lif,
                                                int offset, char *buf,
                                                int buf_size)
{
    int a = lif->num_options;
    int b;
    bool number_set = true;
    struct wps_token *liftoken = SKINOFFSETTOPTR(get_skin_buffer(gwps->data), lif->token);
    const char* out_text = get_token_value(gwps, liftoken, offset, buf, buf_size, &a);
    if (a == -1 && liftoken->type != SKIN_TOKEN_VOLUME)
    {
        a = (out_text && *out_text) ? 1 : 0;
        number_set = false;
    }
    switch (lif->operand.type)
    {
        case STRING:
        {
            char *cmp = SKINOFFSETTOPTR(get_skin_buffer(gwps->data), lif->operand.data.text);
            if (out_text == NULL)
                return NULL;
            a = strcmp(out_text, cmp);
            b = 0;
            break;
        }
        case INTEGER:
            if (!number_set && out_text && ((*out_text >= '0' && *out_text <= '9') || (*out_text == '-' && out_text[1] >= '0' && out_text[1] <= '9')))
                a = atoi(out_text);
            /* fall through */
        case PERCENT:
        case DECIMAL:
            b = lif->operand.data.number;
            break;
        case CODE:
        {
            char temp_buf[MAX_PATH];
            const char *outb;
            struct skin_element *element = SKINOFFSETTOPTR(get_skin_buffer(gwps->data), lif->operand.data.code);
            if (!element) return NULL;
            struct wps_token *token = SKINOFFSETTOPTR(get_skin_buffer(gwps->data), element->data);
            b = lif->num_options;

            outb = get_token_value(gwps, token, offset, temp_buf,
                                   sizeof(temp_buf), &b);

            if (b == -1 && liftoken->type != SKIN_TOKEN_VOLUME)
            {
                if (!out_text || !outb)
                    return (lif->op == IF_EQUALS) ? NULL : "neq";
                bool equal = strcmp(out_text, outb) == 0;
                if (lif->op == IF_EQUALS)
                    return equal ? "eq" : NULL;
                else if (lif->op == IF_NOTEQUALS)
                    return !equal ? "neq" : NULL;
                else
                    b = (outb && *outb) ? 1 : 0;
            }
        }
        break;
        case DEFAULT:
            b = -1;
            break;
    }

    switch (lif->op)
    {
        case IF_EQUALS:
            return a == b ? "eq" : NULL;
        case IF_NOTEQUALS:
            return a != b ? "neq" : NULL;
        case IF_LESSTHAN:
            return a < b ? "lt" : NULL;
        case IF_LESSTHAN_EQ:
            return a <= b ? "lte" : NULL;
        case IF_GREATERTHAN:
            return a > b ? "gt" : NULL;
        case IF_GREATERTHAN_EQ:
            return a >= b ? "gte" : NULL;
    }
    return NULL;
}

/* RTC tokens go here */
static const char* get_rtc_token_value(struct wps_token *token,
                                                char *buf, int buf_size,
                                                int *intval)
{
#if CONFIG_RTC
    int numeric_ret = -1;
    const char *numeric_buf = buf;
    struct tm* tm = get_time();

    if (!valid_time(tm))
        return NULL;

    switch (token->type)
    {
        default:
            return "?";


        case SKIN_TOKEN_RTC_12HOUR_CFG:
            itoa_buf(buf, buf_size, global_settings.timeformat);
            numeric_ret = global_settings.timeformat + 1;
            break;
        case SKIN_TOKEN_RTC_DAY_OF_MONTH:
            /* d: day of month (01..31) */
            snprintf(buf, buf_size, "%02d", tm->tm_mday);
            numeric_ret = tm->tm_mday - 1;
            break;

        case SKIN_TOKEN_RTC_DAY_OF_MONTH_BLANK_PADDED:
            /* e: day of month, blank padded ( 1..31) */
            snprintf(buf, buf_size, "%2d", tm->tm_mday);
            numeric_ret = tm->tm_mday - 1;
            break;

        case SKIN_TOKEN_RTC_HOUR_24_ZERO_PADDED:
            /* H: hour (00..23) */
            numeric_ret = tm->tm_hour;
            snprintf(buf, buf_size, "%02d", numeric_ret);
            break;

        case SKIN_TOKEN_RTC_HOUR_24:
            /* k: hour ( 0..23) */
            numeric_ret = tm->tm_hour;
            snprintf(buf, buf_size, "%2d", numeric_ret);
            break;

        case SKIN_TOKEN_RTC_HOUR_12_ZERO_PADDED:
            /* I: hour (01..12) */
            numeric_ret = (tm->tm_hour % 12 == 0) ? 12 : tm->tm_hour % 12;
            snprintf(buf, buf_size, "%02d", numeric_ret);
            break;

        case SKIN_TOKEN_RTC_HOUR_12:
            /* l: hour ( 1..12) */
            numeric_ret = (tm->tm_hour % 12 == 0) ? 12 : tm->tm_hour % 12;
            snprintf(buf, buf_size, "%2d", numeric_ret);
            break;

        case SKIN_TOKEN_RTC_MONTH:
            /* m: month (01..12) */
            numeric_ret = tm->tm_mon + 1;
            snprintf(buf, buf_size, "%02d", numeric_ret);
            break;

        case SKIN_TOKEN_RTC_MINUTE:
            /* M: minute (00..59) */
            numeric_ret = tm->tm_min;
            snprintf(buf, buf_size, "%02d", numeric_ret);
            break;

        case SKIN_TOKEN_RTC_SECOND:
            /* S: second (00..59) */
            numeric_ret = tm->tm_sec;
            snprintf(buf, buf_size, "%02d", numeric_ret);
            break;

        case SKIN_TOKEN_RTC_YEAR_2_DIGITS:
            /* y: last two digits of year (00..99) */
            numeric_ret = tm->tm_year % 100;
            snprintf(buf, buf_size, "%02d", numeric_ret);
            break;

        case SKIN_TOKEN_RTC_YEAR_4_DIGITS:
            /* Y: year (1970...) */
            numeric_ret = tm->tm_year + 1900;
            snprintf(buf, buf_size, "%04d", numeric_ret);
            break;

        case SKIN_TOKEN_RTC_AM_PM_UPPER:
            /* p: upper case AM or PM indicator */
            numeric_ret = tm->tm_hour/12 == 0 ? 0 : 1;
            numeric_buf = numeric_ret == 0 ? "AM" : "PM";
            break;

        case SKIN_TOKEN_RTC_AM_PM_LOWER:
            /* P: lower case am or pm indicator */
            numeric_ret= tm->tm_hour/12 == 0 ? 0 : 1;
            numeric_buf = numeric_ret == 0 ? "am" : "pm";
            break;

        case SKIN_TOKEN_RTC_WEEKDAY_NAME:
            /* a: abbreviated weekday name (Sun..Sat) */
            return str(LANG_WEEKDAY_SUNDAY + tm->tm_wday);

        case SKIN_TOKEN_RTC_MONTH_NAME:
            /* b: abbreviated month name (Jan..Dec) */
            return str(LANG_MONTH_JANUARY + tm->tm_mon);

        case SKIN_TOKEN_RTC_DAY_OF_WEEK_START_MON:
            /* u: day of week (1..7); 1 is Monday */
            snprintf(buf, buf_size, "%1d", tm->tm_wday + 1);
            numeric_ret = (tm->tm_wday == 0) ? 7 : tm->tm_wday;
            break;

        case SKIN_TOKEN_RTC_DAY_OF_WEEK_START_SUN:
            /* w: day of week (0..6); 0 is Sunday */
            snprintf(buf, buf_size, "%1d", tm->tm_wday);
            numeric_ret = tm->tm_wday + 1;
            break;
        } /* switch */

        if (intval)
        {
            *intval = numeric_ret;
        }
        return numeric_buf;
#else   /* !CONFIG_RTC */
    (void)buf;
    (void)buf_size;
    (void)intval;

    switch (token->type)
    {
        default:
            return "?";

        case SKIN_TOKEN_RTC_DAY_OF_MONTH:
        case SKIN_TOKEN_RTC_DAY_OF_MONTH_BLANK_PADDED:
        case SKIN_TOKEN_RTC_HOUR_24_ZERO_PADDED:
        case SKIN_TOKEN_RTC_HOUR_24:
        case SKIN_TOKEN_RTC_HOUR_12_ZERO_PADDED:
        case SKIN_TOKEN_RTC_HOUR_12:
        case SKIN_TOKEN_RTC_MONTH:
        case SKIN_TOKEN_RTC_MINUTE:
        case SKIN_TOKEN_RTC_SECOND:
        case SKIN_TOKEN_RTC_AM_PM_UPPER:
        case SKIN_TOKEN_RTC_AM_PM_LOWER:
        case SKIN_TOKEN_RTC_YEAR_2_DIGITS:
            return "--";
        case SKIN_TOKEN_RTC_YEAR_4_DIGITS:
            return "----";
        case SKIN_TOKEN_RTC_WEEKDAY_NAME:
        case SKIN_TOKEN_RTC_MONTH_NAME:
            return "---";
        case SKIN_TOKEN_RTC_DAY_OF_WEEK_START_MON:
        case SKIN_TOKEN_RTC_DAY_OF_WEEK_START_SUN:
            return "-";
    }
    return NULL;
#endif /* CONFIG_RTC */
}

#ifdef HAVE_QUICKSCREEN
static const char* get_qs_token_value(struct wps_token *token, char *buf, int buf_size)
{
    enum quickscreen_item item;
    bool data_token = true;

    switch(token->type)
    {
        case SKIN_TOKEN_TOP_QUICKSETTING_NAME:
            data_token = false;
            /*fall-through*/
        case SKIN_TOKEN_TOP_QUICKSETTING_VALUE:
            item = QUICKSCREEN_TOP;
            break;

        case SKIN_TOKEN_RIGHT_QUICKSETTING_NAME:
            data_token = false;
            /*fall-through*/
        case SKIN_TOKEN_RIGHT_QUICKSETTING_VALUE:
            item = QUICKSCREEN_RIGHT;
            break;

        case SKIN_TOKEN_BOTTOM_QUICKSETTING_NAME:
            data_token = false;
            /*fall-through*/
        case SKIN_TOKEN_BOTTOM_QUICKSETTING_VALUE:
            item = QUICKSCREEN_BOTTOM;
            break;

        case SKIN_TOKEN_LEFT_QUICKSETTING_NAME:
            data_token = false;
            /*fall-through*/
        case SKIN_TOKEN_LEFT_QUICKSETTING_VALUE:
            item = QUICKSCREEN_LEFT;
            break;

        default:
            return NULL;
    }
    const struct settings_list *qs_setting = global_settings.qs_items[item];

    if (qs_setting == NULL)
        return "ERR";

    if (data_token)
        return option_get_valuestring(qs_setting, buf, buf_size,
                                      option_value_as_int(qs_setting));

    return P2STR(ID2P(qs_setting->lang_id));
}
#endif /*def HAVE_QUICKSCREEN */

/* Return the tags value as text. buf should be used as temp storage if needed.

   intval is used with conditionals/enums: when this function is called,
   intval should contain the number of options in the conditional/enum.
   When this function returns, intval is -1 if the tag is non numeric or,
   if the tag is numeric, *intval is the enum case we want to go to (between 1
   and the original value of *intval, inclusive).
   When not treating a conditional/enum, intval should be NULL.
*/
/* text of len bytes in buf of size bytes: letters off its end, and the spaces
   before them, until it fits width in font with an ellipsis after it */
void skin_fit_with_ellipsis(char *buf, size_t len, size_t size, int font, int width)
{
    static const char ellipsis[] = "\xe2\x80\xa6";
    if (size <= sizeof(ellipsis))
        return;
    len = MIN(len, size - sizeof(ellipsis));
    if (len == 0)
        return;
    /* the last letter off at least */
    do
        len--;
    while (len > 0 && ((unsigned char)buf[len] & 0xc0) == 0x80);
    if (len > 0)
        len = font_fitstring(buf, len, width,
                             font_getstringsize(ellipsis, NULL, NULL, font), font);
    while (len > 0 && buf[len - 1] == ' ')
        len--;
    strcpy(buf + len, ellipsis);
}

/* The title on two lines (%nw, %nW): the lines as last worked out, kept for
   as long as the title, the font, the width and the explicit badge's room
   are the same, so a refresh measures nothing again. Nothing is allocated */
#define TITLE_LINE_SIZE 128
static struct
{
    uint32_t crc;
    int font, width, room;
    bool made;
    char line[2][TITLE_LINE_SIZE];
} title_wrap;

static int text_width(const char *text, int font)
{
    int w;
    font_getstringsize(text, &w, NULL, font);
    return w;
}

/* as many whole letters of text as size has room for, into line */
static size_t copy_letters(char *line, const char *text, size_t size)
{
    size_t len = strlen(text);
    if (len >= size)
    {
        len = size - 1;
        while (len > 0 && ((unsigned char)text[len] & 0xc0) == 0x80)
            len--;
    }
    memcpy(line, text, len);
    line[len] = '\0';
    return len;
}

void skin_title_wrap_reset(void)
{
    title_wrap.made = false;
}

/* in vp, an explicit song's (badge) with the room of the badge after its
   last line, which the skin puts there (%iE): on one line if it fits with
   it, else the second line short of it */
static void title_wrap_make(const char *title, bool badge,
                            struct screen *display, const struct viewport *vp)
{
    /* the title is copied before anything is measured: a measure may read a
       glyph from the disk and yield, and the next track's title is in an
       entry that others take meanwhile */
    static char text[2 * TITLE_LINE_SIZE];
    const int font = vp->font, width = vp->width;
    const size_t whole = strlen(title);
    const uint32_t crc = crc_32(title, whole, 0xffffffff);
    size_t all = copy_letters(text, title, sizeof(text));
    const bool more = all < whole;
    /* without the spaces at its end, which MP4, Vorbis and APE tags keep:
       measured, they would cut or wrap a title that fits */
    while (all > 0 && text[all - 1] == ' ')
        text[--all] = '\0';
    const int room = badge ? line_badge_room(display, vp) : 0;
    if (title_wrap.made && crc == title_wrap.crc && font == title_wrap.font
        && width == title_wrap.width && room == title_wrap.room)
        return;
    title_wrap.crc = crc;
    title_wrap.font = font;
    title_wrap.width = width;
    title_wrap.room = room;
    title_wrap.made = true;
    char *first = title_wrap.line[0], *second = title_wrap.line[1];
    second[0] = '\0';
    if (!more && copy_letters(first, text, TITLE_LINE_SIZE) == all
        && text_width(first, font) <= width - room)
        return;
    /* the words that fit the first line: up to each space in turn */
    size_t fits = 0;
    for (size_t at = 0; at < all && at < TITLE_LINE_SIZE; at++)
    {
        if (text[at] != ' ' || (at > 0 && text[at - 1] == ' '))
            continue;
        memcpy(first, text, at);
        first[at] = '\0';
        if (text_width(first, font) > width)
            break;
        fits = at;
    }
    if (fits == 0)
    {
        /* a first word wider than the line: its letters that fit, in one
           pass; a letter at a time off its end, each start measured, where
           the title has an incomplete character */
        fits = copy_letters(first, text, TITLE_LINE_SIZE);
        const int found = fits > 0 ?
            font_fitcopy((const unsigned char *)text, fits, width, false, font) : -1;
        if (found >= 0)
            fits = found;
        while (found < 0 && fits > 0 && text_width(first, font) > width)
        {
            do
                fits--;
            while (fits > 0 && ((unsigned char)first[fits] & 0xc0) == 0x80);
            first[fits] = '\0';
        }
    }
    first[fits] = '\0';
    const char *rest = text + fits;
    while (*rest == ' ')
        rest++;
    /* a word that fits the line, but not with the badge: on it alone, cut
       short before the badge */
    if (!*rest)
    {
        skin_fit_with_ellipsis(first, fits, TITLE_LINE_SIZE, font, width - room);
        return;
    }
    const size_t len = copy_letters(second, rest, TITLE_LINE_SIZE);
    if (more || len < strlen(rest) || text_width(second, font) > width - room)
        skin_fit_with_ellipsis(second, len, TITLE_LINE_SIZE, font, width - room);
}

const char *get_token_value(struct gui_wps *gwps,
                           struct wps_token *token, int offset,
                           char *buf, int buf_size,
                           int *intval)
{
    int numeric_ret = -1;
    const char *numeric_buf = "?";

    if (!gwps)
        return NULL;
    if (!token)
        return NULL;

    struct wps_data *data = gwps->data;
    struct wps_state *state = get_wps_state();

    const char *out_text = NULL;

    if (!data || !state)
        return NULL;

    int limit = 1;
    if (intval)
    {
        limit = *intval;
        *intval = -1;
    }

    switch (token->type)
    {
        case SKIN_TOKEN_LOGICAL_IF:
        {
            struct logical_if *lif = SKINOFFSETTOPTR(get_skin_buffer(data), token->value.data);
            return get_lif_token_value(gwps, lif, offset, buf, buf_size);
        }
        break;
        case SKIN_TOKEN_LOGICAL_AND: /*fall-through*/
        case SKIN_TOKEN_LOGICAL_OR:
        {
            int i = 0, truecount = 0;
            char *skinbuffer = get_skin_buffer(data);
            struct skin_element *element =
                    SKINOFFSETTOPTR(skinbuffer, token->value.data);
            if (!element || !element->params) return NULL;
            struct skin_tag_parameter* params =
                    SKINOFFSETTOPTR(skinbuffer, element->params);
            struct skin_tag_parameter* thistag;
            for (i=0; i<element->params_count; i++)
            {
                thistag = &params[i];
                struct skin_element *tokenelement =
                        SKINOFFSETTOPTR(skinbuffer, thistag->data.code);
                if (!tokenelement) return NULL;
                out_text  =  get_token_value(gwps,
                        SKINOFFSETTOPTR(skinbuffer, tokenelement->data),
                        offset, buf, buf_size, intval);
                if (out_text && *out_text)
                    truecount++;
                else if (token->type == SKIN_TOKEN_LOGICAL_AND)
                    return NULL;
            }
            return truecount ? "true" : NULL;
        }
        break;

        case SKIN_TOKEN_SUBSTRING:
        {
            struct substring *ss = SKINOFFSETTOPTR(get_skin_buffer(data), token->value.data);
            if (!ss) return NULL;
            const char *token_val = get_token_value(gwps,
                            SKINOFFSETTOPTR(get_skin_buffer(data), ss->token), offset,
                                                    buf, buf_size, intval);
            if (token_val)
            {
                int start_byte, end_byte, byte_len;
                int utf8_len = utf8length(token_val);

                if (utf8_len < ss->start)
                    return NULL;

                if (ss->start < 0)
                    start_byte = utf8seek(token_val, ss->start + utf8_len);
                else
                    start_byte = utf8seek(token_val, ss->start);

                if (ss->length < 0 || (ss->start + ss->length) > utf8_len)
                    end_byte = strlen(token_val);
                else
                    end_byte = utf8seek(token_val, ss->start + ss->length);

                byte_len = end_byte - start_byte;

                if (token_val != buf)
                {
                    if (byte_len >= buf_size) /* the resulting string exceeds buf */
                        return &token_val[start_byte]; /* just return the string */
                    memcpy(buf, &token_val[start_byte], byte_len);
                }
                else
                    buf = &buf[start_byte];

                buf[byte_len] = '\0';
                if (ss->expect_number &&
                    intval && (buf[0] >= '0' && buf[0] <= '9'))
                {

                    numeric_ret = atoi(buf) + 1; /* so 0 is the first item */
                }
                numeric_buf = buf;
                goto gtv_ret_numeric_tag_info;
            }
            return NULL;
        }
        break;

        case SKIN_TOKEN_CHARACTER:
            if (token->value.c == '\n')
                return NULL;
            return &(token->value.c);

        case SKIN_TOKEN_STRING:
            return (char*)SKINOFFSETTOPTR(get_skin_buffer(data), token->value.data);

        case SKIN_TOKEN_TRANSLATEDSTRING:
            return token->value.i < LANG_LAST_INDEX_IN_ARRAY ?
                                   (char*)P2STR(ID2P(token->value.i)) : "<ERR>";

        case SKIN_TOKEN_PLAYLIST_ENTRIES:
            numeric_ret = playlist_amount();
            itoa_buf(buf, buf_size, numeric_ret);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        case SKIN_TOKEN_LIST_TITLE_TEXT:
            return sb_get_title(gwps->display->screen_type);
        case SKIN_TOKEN_LIST_TITLE_FITS:
        {
            /* one string's width a time the bar is drawn */
            const struct skin_viewport *svp = skin_find_item(
                SKINOFFSETTOPTR(get_skin_buffer(data), token->value.data),
                SKIN_FIND_VP, data);
            const char *title = sb_get_title(gwps->display->screen_type);
            int width = 0;
            if (svp && title)
                font_getstringsize(title, &width, NULL, svp->vp.font);
            return !svp || width <= svp->vp.width ? "f" : NULL;
        }
        case SKIN_TOKEN_LIST_TITLE_ICON:
            numeric_ret = sb_get_icon(gwps->display->screen_type);
            itoa_buf(buf, buf_size, numeric_ret);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        case SKIN_TOKEN_LIST_ITEM_TEXT:
        {
            struct listitem *li = (struct listitem *)SKINOFFSETTOPTR(get_skin_buffer(data), token->value.data);
            if (!li) return NULL;
            return skinlist_get_item_text(li->offset, li->wrap, buf, buf_size);
        }
        case SKIN_TOKEN_LIST_ITEM_ROW:
            numeric_ret = skinlist_get_item_row() + 1;
            itoa_buf(buf, buf_size, numeric_ret);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        case SKIN_TOKEN_LIST_ITEM_COLUMN:
            numeric_ret = skinlist_get_item_column() + 1;
            itoa_buf(buf, buf_size, numeric_ret);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        case SKIN_TOKEN_LIST_ITEM_NUMBER:
            numeric_ret = skinlist_get_item_number() + 1;
            itoa_buf(buf, buf_size, numeric_ret);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        case SKIN_TOKEN_LIST_ITEM_IS_SELECTED:
            return skinlist_is_selected_item()?"s":"";
        case SKIN_TOKEN_LIST_ITEM_ICON:
        {
            struct listitem *li = (struct listitem *)SKINOFFSETTOPTR(get_skin_buffer(data), token->value.data);
            if (!li) return NULL;
            int icon = skinlist_get_item_icon(li->offset, li->wrap);
            numeric_ret = icon;
            itoa_buf(buf, buf_size, numeric_ret);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        }
        case SKIN_TOKEN_LIST_NEEDS_SCROLLBAR:
            return skinlist_needs_scrollbar(gwps->display->screen_type) ? "s" : "";
        case SKIN_TOKEN_PLAYLIST_NAME:
            return playlist_name(NULL, buf, buf_size);

        case SKIN_TOKEN_PLAYLIST_POSITION:
            numeric_ret = playlist_get_display_index()+offset;
            itoa_buf(buf, buf_size, numeric_ret);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;

        case SKIN_TOKEN_PLAYLIST_PERCENT:
        {
            int playlist_amt = playlist_amount();
            if (playlist_amt <= 0)
                return NULL;
            int current_pos = playlist_get_display_index() + offset;
            int percentage = current_pos * 100 / playlist_amt;

            if (intval && limit != TOKEN_VALUE_ONLY)
            {
                numeric_ret = current_pos * limit / playlist_amt;
            }
            else
            {
                numeric_ret = percentage;
            }

            itoa_buf(buf, buf_size, percentage);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        }
        case SKIN_TOKEN_PLAYLIST_SHUFFLE:
            if (playlist_shuffle_shown() != SHUFFLE_OFF)
                return "s";
            else
                return NULL;
        case SKIN_TOKEN_PLAYLIST_SHUFFLE_ALBUMS:
            /* never: a stock iPod shows one shuffle sign for Songs and
               Albums alike (%ps). The tag stays parsed, so skins that still
               test it load and draw their plain sign */
            return NULL;

        case SKIN_TOKEN_VOLUME:
#if defined(SHANLING_Q2) && !defined(SIMULATOR)
            if (shanlingq2_device_volume())
            {
                /* the headset's own volume: its position, 0..100, as Q2 Pod shows it */
                int minvol = sound_min(SOUND_VOLUME);
                snprintf(buf, buf_size, "%d", (global_status.volume - minvol) * 100
                                              / (sound_max(SOUND_VOLUME) - minvol));
            }
            else
#endif
            format_sound_value_ex(buf, buf_size, SOUND_VOLUME,
                                  global_status.volume, true);

            if (intval)
            {
                int minvol = sound_min(SOUND_VOLUME);
                if (limit == TOKEN_VALUE_ONLY)
                {
                    numeric_ret = global_status.volume;
                }
                else if (global_status.volume == minvol)
                {
                    numeric_ret = 1;
                }
                else if (global_status.volume == 0)
                {
                    numeric_ret = limit - 1;
                }
                else if (global_status.volume > 0)
                {
                    numeric_ret = limit;
                }
                else
                {
                    numeric_ret = (limit-3) * (global_status.volume - minvol - 1)
                                / (-1 - minvol) + 2;
                }
            }
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
#ifdef HAVE_ALBUMART
        case SKIN_TOKEN_ALBUMART_FOUND:
            if (SKINOFFSETTOPTR(get_skin_buffer(data), data->albumart))
            {
                int handle = -1;
                handle = playback_current_aa_hid(data->playback_aa_slot);
#if CONFIG_TUNER
                if (in_radio_screen() || (get_radio_status() != FMRADIO_OFF))
                {
                    struct skin_albumart *aa = SKINOFFSETTOPTR(get_skin_buffer(data), data->albumart);
                    if (!aa) return NULL;
                    struct dim dim = {aa->width, aa->height};
                    handle = radio_get_art_hid(&dim);
                }
#endif
                if (skin_art_found(data, handle))
                    return "C";
            }
            return NULL;
#endif /* def HAVE_ALBUMART */

        case SKIN_TOKEN_BATTERY_PERCENT:
        {
            int l = battery_level();

            if (intval)
            {
                if (limit == TOKEN_VALUE_ONLY)
                {
                    numeric_ret = l;
                }
                else
                {
                    limit = MAX(limit, 3);
                    if (l > -1) {
                        /* First enum is used for "unknown level",
                         * last enum is used for 100%.
                         */
                        numeric_ret = (limit - 2) * l / 100 + 2;
                    } else {
                        numeric_ret = 1;
                    }
                }
            }

            if (l > -1) {
                itoa_buf(buf, buf_size, l);
                numeric_buf = buf;
                goto gtv_ret_numeric_tag_info;
            } else {
                numeric_buf = "?";
                goto gtv_ret_numeric_tag_info;
            }
        }

        case SKIN_TOKEN_BATTERY_VOLTS:
        {
            int v = battery_voltage();
            if (v >= 0) {
                snprintf(buf, buf_size, "%d.%02d", v / 1000, (v % 1000) / 10);
                return buf;
            } else {
                return "?";
            }
        }

        case SKIN_TOKEN_BATTERY_TIME:
        {
            int t = battery_time();
            if (t >= 0)
                snprintf(buf, buf_size, "%dh %dm", t / 60, t % 60);
            else
                return "?h ?m";
            return buf;
        }

#if CONFIG_CHARGING
        case SKIN_TOKEN_BATTERY_CHARGER_CONNECTED:
        {
            if(charger_input_state==CHARGER)
                return "p";
            else
                return NULL;
        }
#endif
#if CONFIG_CHARGING >= CHARGING_MONITOR
        case SKIN_TOKEN_BATTERY_CHARGING:
        {
            if (charge_state == CHARGING || charge_state == TOPOFF) {
                return "c";
            } else {
                return NULL;
            }
        }
#endif
        case SKIN_TOKEN_USB_INSERTED:
            if (usb_inserted())
                return "u";
            return NULL;
        case SKIN_TOKEN_BATTERY_SLEEPTIME:
        {
            if (get_sleep_timer() == 0)
                return NULL;
            else
            {
                format_time(buf, buf_size, get_sleep_timer() * 1000);
                return buf;
            }
        }

        case SKIN_TOKEN_PLAYBACK_STATUS:
        {
            int status = current_playmode();
            switch (status) {
            case STATUS_STOP:
                numeric_ret = 1;
                break;
            case STATUS_PLAY:
                numeric_ret = 2;
                break;
            default:
                numeric_ret = status + 1;
                break;
            }

            itoa_buf(buf, buf_size, numeric_ret-1);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        }

        case SKIN_TOKEN_REPEAT_MODE:
            itoa_buf(buf, buf_size, global_settings.repeat_mode);
            numeric_ret = global_settings.repeat_mode + 1;
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;

        case SKIN_TOKEN_RTC_PRESENT:
#if CONFIG_RTC
            return "c";
#else
            return NULL;
#endif
        /* peakmeter */
        case SKIN_TOKEN_PEAKMETER_LEFT:
        case SKIN_TOKEN_PEAKMETER_RIGHT:
        {
            int left, right, val;
            peak_meter_current_vals(&left, &right);
            val = token->type == SKIN_TOKEN_PEAKMETER_LEFT ?
                    left : right;
            val = peak_meter_scale_value(val, limit==1 ? MAX_PEAK : limit);
            numeric_ret = val;
            itoa_buf(buf, buf_size, numeric_ret);
            data->peak_meter_enabled = true;
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        }

        case SKIN_TOKEN_CROSSFADE:
#ifdef HAVE_CROSSFADE
            itoa_buf(buf, buf_size, global_settings.crossfade);
            numeric_ret = global_settings.crossfade + 1;
#else
            itoa_buf(buf, buf_size, 0);
#endif
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;

#if defined (HAVE_PITCHCONTROL)
        case SKIN_TOKEN_SOUND_PITCH:
        {
            int32_t pitch = sound_get_pitch();
            snprintf(buf, buf_size, "%ld.%ld",
                     pitch / PITCH_SPEED_PRECISION,
             (pitch  % PITCH_SPEED_PRECISION) / (PITCH_SPEED_PRECISION / 10));
            if (intval)
                numeric_ret = pitch_speed_enum(limit, pitch, PITCH_SPEED_PRECISION * 100);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        }
#endif

#if defined (HAVE_PITCHCONTROL)
    case SKIN_TOKEN_SOUND_SPEED:
    {
        int32_t pitch = sound_get_pitch();
        int32_t speed;
        if (dsp_timestretch_available())
            speed = GET_SPEED(pitch, dsp_get_timestretch());
        else
            speed = pitch;
        snprintf(buf, buf_size, "%ld.%ld",
                     speed / PITCH_SPEED_PRECISION,
             (speed  % PITCH_SPEED_PRECISION) / (PITCH_SPEED_PRECISION / 10));
        if (intval)
            numeric_ret = pitch_speed_enum(limit, speed, PITCH_SPEED_PRECISION * 100);
        numeric_buf = buf;
        goto gtv_ret_numeric_tag_info;
    }
#endif

        case SKIN_TOKEN_MAIN_HOLD:
#ifdef HAVE_TOUCHSCREEN
            if (data->touchscreen_locked)
                return "t";
#endif
#ifdef HAS_BUTTON_HOLD
            if (button_hold())
#else
            if (is_keys_locked())
#endif /*hold switch or softlock*/
                return "h";
            else
                return NULL;

#ifdef HAS_REMOTE_BUTTON_HOLD
        case SKIN_TOKEN_REMOTE_HOLD:
            if (remote_button_hold())
                return "r";
            else
                return NULL;
#endif

#if (CONFIG_LED == LED_VIRTUAL) || defined(HAVE_REMOTE_LCD)
        case SKIN_TOKEN_VLED_HDD:
            if(led_read(HZ/2))
                return "h";
            else
                return NULL;
#endif
        case SKIN_TOKEN_BUTTON_VOLUME:
            if (global_status.last_volume_change &&
                TIME_BEFORE(current_tick, global_status.last_volume_change +
                                          token->value.i))
                return "v";
            return NULL;
#ifdef HAVE_TAGCACHE
        case SKIN_TOKEN_DEVICE_NAME:
            return itunesdb_device_name();
        case SKIN_TOKEN_DEVICE_NAME_LENGTH:
            numeric_ret = utf8length(itunesdb_device_name());
            itoa_buf(buf, buf_size, numeric_ret);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        case SKIN_TOKEN_DEVICE_NAME_FIT:
        {
            /* whole letters as far as the viewport being drawn has room,
               then an ellipsis: a line that doesn't scroll is cut by the
               pixel, through its last letter */
            const char *name = itunesdb_device_name();
            const struct viewport *vp = *gwps->display->current_viewport;
            int width;
            font_getstringsize(name, &width, NULL, vp->font);
            if (width <= vp->width)
                return name;
            skin_fit_with_ellipsis(buf, strlcpy(buf, name, buf_size), buf_size,
                              vp->font, vp->width);
            return buf;
        }
#else
        case SKIN_TOKEN_DEVICE_NAME:
        case SKIN_TOKEN_DEVICE_NAME_LENGTH:
        case SKIN_TOKEN_DEVICE_NAME_FIT:
            return NULL;
#endif
        case SKIN_TOKEN_TITLE_LINE:
        case SKIN_TOKEN_TITLE_WRAPS:
        {
            /* an explicit song's, as %iE has it, with the room of its badge:
               asked before the title, as a song's after the next is in a
               passing entry, which a second look would take again */
            struct wps_token mark = { .type = SKIN_TOKEN_METADATA_EXPLICIT };
            char flag[2];
            const bool badge = try_id3_token(&mark, offset, flag, sizeof(flag),
                                             limit, NULL) != NULL;
            /* the title as %it gives it, or else the file's name as %fn */
            struct wps_token source = { .type = SKIN_TOKEN_METADATA_TRACK_TITLE };
            const char *title = try_id3_token(&source, offset, buf, buf_size,
                                              limit, NULL);
            if (!title || !*title)
            {
                source.type = SKIN_TOKEN_FILE_NAME;
                title = try_id3_token(&source, offset, buf, buf_size, limit, NULL);
            }
            if (!title || !*title)
                return NULL;
            const struct viewport *vp = *gwps->display->current_viewport;
            if (token->type == SKIN_TOKEN_TITLE_WRAPS)
            {
                const struct skin_viewport *svp = skin_find_item(
                    SKINOFFSETTOPTR(get_skin_buffer(data), token->value.data),
                    SKIN_FIND_VP, data);
                if (!svp)
                    return NULL;
                vp = &svp->vp;
            }
            title_wrap_make(title, badge, gwps->display, vp);
            if (token->type == SKIN_TOKEN_TITLE_WRAPS)
                return title_wrap.line[1][0] ? "w" : NULL;
            const char *line = title_wrap.line[token->value.i == 2];
            return *line ? line : NULL;
        }
        case SKIN_TOKEN_MENU_WIDE:
            return menu_theme_wide() ? "w" : NULL;
        case SKIN_TOKEN_VOLUME_PERCENT:
        {
            /* nothing with Volume Number off: the bar alone, as on a stock
               iPod, whatever the skin */
            if (!global_settings.volume_number)
                return NULL;
            /* as much of the bar as it fills (volume_percent()); then the
               limit, if one is set */
            const long percent = volume_percent();
            /* "Volume: 62%"; with %nv(1) the level alone, "62%", where the
               skin prints the name itself; with %nv(2) "Volume 62%", the
               level beside the name */
            const char *name = token->value.i == 1 ? "" : (const char *)str(LANG_VOLUME);
            const char *colon = token->value.i == 1 ? "" : token->value.i == 2 ? " " : ": ";
            if (volume_limit_step() < VOLUME_LIMIT_NONE)
            {
                char limit[16];
                snprintf(buf, buf_size, "%s%s%ld/%s", name, colon, percent,
                         format_volume_limit(limit, sizeof(limit)));
            }
            else
                snprintf(buf, buf_size, "%s%s%ld%%", name, colon, percent);
            return buf;
        }
        case SKIN_TOKEN_NIGHT_MODE:
            return global_settings.night_mode ? "n" : NULL;
        case SKIN_TOKEN_TITLE_TIME:
            /* not in a title bar drawn for a plugin, whose title stays */
            return title_time_shown() && !sb_skin_title_bar_drawing()
                   ? "t" : NULL;
        case SKIN_TOKEN_MENU_SLIDESHOW:
            return menu_slideshow_shows() == MENU_SLIDESHOW_SHOWN ? "p" : NULL;
        case SKIN_TOKEN_MENU_SETTINGS_SELECTED:
            if (intval)
                *intval = menu_selected_panel();
            return menu_selected_panel() != MENU_PANEL_NONE ? "s" : NULL;
        case SKIN_TOKEN_PHOTOS_CAPTION:
        {
            /* as a conditional, whether there are any */
            const int photos = photos_panel_shown_count();
            if (intval)
                *intval = photos > 0 ? 1 : 2;
            if (photos <= 0)
                return str(LANG_NO_PHOTOS);
            snprintf(buf, buf_size, plural_str(photos, LANG_PHOTO_COUNT_ONE,
                     LANG_PHOTO_COUNT_FEW, LANG_PHOTO_COUNT_MANY), photos);
            return buf;
        }
        case SKIN_TOKEN_DISK_FREE:
        {
            /* In units of 1000, as the Mac shows the same disk */
            sector_t size = 0, free = 0;
            volume_size(IF_MV(0,) &size, &free);
            const uint64_t bytes = (uint64_t)free * 1024;
            if (bytes >= 1000000000)
                snprintf(buf, buf_size, str(LANG_DISK_FREE_GB),
                         (int)(bytes / 1000000000));
            else
                snprintf(buf, buf_size, str(LANG_DISK_FREE_MB),
                         (int)(bytes / 1000000));
            return buf;
        }
        case SKIN_TOKEN_DISK_TOTAL:
        {
            sector_t size = 0, free = 0;
            volume_size(IF_MV(0,) &size, &free);
            snprintf(buf, buf_size, str(LANG_DISK_TOTAL_GB),
                     (int)((uint64_t)size * 1024 / 1000000000));
            return buf;
        }
        case SKIN_TOKEN_DISK_USED:
        {
            sector_t size = 0, free = 0;
            volume_size(IF_MV(0,) &size, &free);
            numeric_ret = size > 0 ? (int)((uint64_t)(size - free) * 100 / size) : 0;
            itoa_buf(buf, buf_size, numeric_ret);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        }
        case SKIN_TOKEN_DB_SONG_COUNT:
#ifdef HAVE_TAGCACHE
        {
            int songs = tagcache_get_song_count();
            if (songs < 0)
            {
                /* while the database loads or takes in a sync; nothing
                   when there is none to count */
                struct tagcache_stat *stat = tagcache_get_stat();
                int done, total;
                if (stat->initialized && stat->readyvalid && !stat->ready
                    && stat->commit_step == 0
                    && tagcache_get_import(&done, &total)
                       == TAGCACHE_IMPORT_NONE)
                    return NULL;
                return str(LANG_SONG_COUNT_UNKNOWN);
            }
            snprintf(buf, buf_size, plural_str(songs, LANG_SONG_COUNT_ONE,
                     LANG_SONG_COUNT_FEW, LANG_SONG_COUNT_MANY), songs);
            numeric_ret = songs;
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        }
#else
            return NULL;
#endif
        case SKIN_TOKEN_SPEED_VIEW_VALUE:
#ifdef HAVE_PITCHCONTROL
            return wps_speed_view_text(buf, buf_size);
#else
            return NULL;
#endif
        case SKIN_TOKEN_WPS_DISPLAY_MODE:
            /* Album Notes as the lyrics, whose view it is: every theme's
               %mw has a branch for each mode up to the speed's, and takes
               its last for a number past them */
            numeric_ret = get_wps_state()->display_mode == WPS_MODE_NOTES
                          ? WPS_MODE_LYRICS : get_wps_state()->display_mode;
            itoa_buf(buf, buf_size, numeric_ret);
            numeric_ret++;
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        case SKIN_TOKEN_LASTTOUCH:
            {
#ifdef HAVE_TOUCHSCREEN
            long last_touch = touchscreen_last_touch();
            char *skin_base = get_skin_buffer(data);
            struct touchregion_lastpress *data = SKINOFFSETTOPTR(skin_base, token->value.data);
            if (!data) return NULL;
            struct touchregion *region = SKINOFFSETTOPTR(skin_base, data->region);
            if (region)
                last_touch = region->last_press;

            if (last_touch != -1 &&
                TIME_BEFORE(current_tick, data->timeout + last_touch))
                return "t";
#endif
            }
            return NULL;
        case SKIN_TOKEN_HAVE_TOUCH:
#ifdef HAVE_TOUCHSCREEN
            if (touchscreen_get_mode() == TOUCHSCREEN_POINT)
                return "t";
#endif
            return NULL;

#ifdef HAVE_QUICKSCREEN
        case SKIN_TOKEN_TOP_QUICKSETTING_NAME:
        case SKIN_TOKEN_TOP_QUICKSETTING_VALUE:
        case SKIN_TOKEN_RIGHT_QUICKSETTING_NAME:
        case SKIN_TOKEN_RIGHT_QUICKSETTING_VALUE:
        case SKIN_TOKEN_BOTTOM_QUICKSETTING_NAME:
        case SKIN_TOKEN_BOTTOM_QUICKSETTING_VALUE:
        case SKIN_TOKEN_LEFT_QUICKSETTING_NAME:
        case SKIN_TOKEN_LEFT_QUICKSETTING_VALUE:
            return get_qs_token_value(token, buf, buf_size);
#endif

        case SKIN_TOKEN_SETTING:
        {
            const struct settings_list *s = token->value.xdata;
            if (intval)
            {
                /* Handle contionals */
                switch (s->flags&F_T_MASK)
                {
                    case F_T_INT:
                    case F_T_UINT:
                        if (s->flags&F_T_SOUND)
                        {
                            /* %?St|name|<min|min+1|...|max-1|max> */
                            int sound_setting = s->sound_setting->setting;
                            /* settings with decimals can't be used in conditionals */
                            if (sound_numdecimals(sound_setting) == 0)
                            {
                                numeric_ret = (*(int*)s->setting-sound_min(sound_setting))
                                      /sound_steps(sound_setting) + 1;
                            }
                            else
                                numeric_ret = -1;
                        }
                        else if (s->flags&F_RGB)
                            /* %?St|name|<#000000|#000001|...|#FFFFFF> */
                            /* shouldn't overflow since colors are stored
                             * on 16 bits ...
                             * but this is pretty useless anyway */
                            numeric_ret = *(int*)s->setting + 1;
                        else if (setting_get_cfgvals(s) == NULL)
                            /* %?St|name|<1st choice|2nd choice|...> */
                            numeric_ret = (*(int*)s->setting-s->int_setting->min)
                                      /s->int_setting->step + 1;
                        else
                            /* %?St|name|<1st choice|2nd choice|...> */
                            /* Not sure about this one. cfg_name/vals are
                             * indexed from 0 right? */
                            numeric_ret = *(int*)s->setting + 1;
                        break;
                    case F_T_BOOL:
                        /* %?St|name|<if true|if false> */
                        numeric_ret = *(bool*)s->setting?1:2;
                        break;
                    case F_T_CHARPTR:
                    case F_T_UCHARPTR:
                        /* %?St|name|<if non empty string|if empty>
                         * The string's emptyness discards the setting's
                         * prefix and suffix */
                        numeric_ret = ((char*)s->setting)[0]?1:2;
                        /* if there is a prefix we should ignore it here */
                        if (s->filename_setting->prefix)
                        {
                            numeric_buf = (char*)s->setting;
                            goto gtv_ret_numeric_tag_info;
                        }
                        break;
                    default:
                        /* This shouldn't happen ... but you never know */
                        numeric_ret = -1;
                        break;
                }
            }

            /* Special handlng for filenames because we dont want to show the prefix */
            if ((s->flags&F_T_MASK) == F_T_CHARPTR ||
                (s->flags&F_T_MASK) == F_T_UCHARPTR)
            {
                if (s->filename_setting->prefix)
                {
                    numeric_buf = (char*)s->setting;
                    goto gtv_ret_numeric_tag_info;
                }
            }
            cfg_to_string(s, buf, buf_size);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        }
        case SKIN_TOKEN_HAVE_TUNER:
#if CONFIG_TUNER
            if (radio_hardware_present())
                return "r";
#endif
            return NULL;
        /* Recording tokens */
        case SKIN_TOKEN_HAVE_RECORDING:
#ifdef HAVE_RECORDING
            return "r";
#else
            return NULL;
#endif

#ifdef HAVE_RECORDING
        case SKIN_TOKEN_IS_RECORDING:
            if (audio_status() == AUDIO_STATUS_RECORD)
                return "r";
            return NULL;
        case SKIN_TOKEN_REC_FREQ: /* order from REC_FREQ_CFG_VAL_LIST */
        {
            unsigned long samprk;
            int rec_freq = global_settings.rec_frequency;

#ifdef SIMULATOR
            samprk = 44100;
#else
#if defined(HAVE_SPDIF_REC)
            if (global_settings.rec_source == AUDIO_SRC_SPDIF)
            {
                /* Use rate in use, not current measured rate if it changed */
                samprk = pcm_rec_sample_rate();
                rec_freq = 0;
                while (rec_freq < SAMPR_NUM_FREQ &&
                       audio_master_sampr_list[rec_freq] != samprk)
                {
                    rec_freq++;
                }
            }
            else
#endif
                samprk = rec_freq_sampr[rec_freq];
#endif /* SIMULATOR */
            switch (rec_freq)
            {
                REC_HAVE_96_(case REC_FREQ_96:
                    numeric_ret = 1;
                    break;)
                REC_HAVE_88_(case REC_FREQ_88:
                    numeric_ret = 2;
                    break;)
                REC_HAVE_64_(case REC_FREQ_64:
                    numeric_ret = 3;
                    break;)
                REC_HAVE_48_(case REC_FREQ_48:
                    numeric_ret = 4;
                    break;)
                REC_HAVE_44_(case REC_FREQ_44:
                    numeric_ret = 5;
                    break;)
                REC_HAVE_32_(case REC_FREQ_32:
                    numeric_ret = 6;
                    break;)
                REC_HAVE_24_(case REC_FREQ_24:
                    numeric_ret = 7;
                    break;)
                REC_HAVE_22_(case REC_FREQ_22:
                    numeric_ret = 8;
                    break;)
                REC_HAVE_16_(case REC_FREQ_16:
                    numeric_ret = 9;
                    break;)
                REC_HAVE_12_(case REC_FREQ_12:
                    numeric_ret = 10;
                    break;)
                REC_HAVE_11_(case REC_FREQ_11:
                    numeric_ret = 11;
                    break;)
                REC_HAVE_8_(case REC_FREQ_8:
                    numeric_ret = 12;
                    break;)
            }
            /* in kHz, without trailing zeros: 44.1, 22.05, 48 */
            snprintf(buf, buf_size, "%lu.%03lu", samprk / 1000, samprk % 1000);
            {
                char *end = buf + strlen(buf) - 1;
                while (*end == '0')
                    *end-- = '\0';
                if (*end == '.')
                    *end = '\0';
            }
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        }
        case SKIN_TOKEN_REC_ENCODER:
        {
            /* as a conditional 1 to 4: WAV, AIFF, WV, MPEG */
            if (intval)
                *intval = global_settings.rec_format + 1;
            switch (global_settings.rec_format)
            {
                case REC_FORMAT_PCM_WAV:
                    return "wav";
                case REC_FORMAT_AIFF:
                    return "aiff";
                case REC_FORMAT_WAVPACK:
                    return "wv";
                case REC_FORMAT_MPA_L3:
                    return "mp3";
                default:
                    return NULL;
            }
            break;
        }
        case SKIN_TOKEN_REC_BITRATE:
            /* MP3 only: the bitrate in kbps; as a conditional, the index of
             * the setting, 1 for 8 kbps up to 18 for 320 kbps */
            if (global_settings.rec_format == REC_FORMAT_MPA_L3 &&
                global_settings.mp3_enc_config.bitrate < MP3_ENC_NUM_BITR)
            {
                unsigned long index = global_settings.mp3_enc_config.bitrate;
                numeric_ret = index + 1;
                snprintf(buf, buf_size, "%lu", mp3_enc_bitr[index]);
                numeric_buf = buf;
                goto gtv_ret_numeric_tag_info;
            }
            return NULL;

        case SKIN_TOKEN_REC_MONO:
            if (global_settings.rec_channels) /* 0 stereo, 1 mono */
                return "m";
            return NULL;

        case SKIN_TOKEN_REC_SECONDS:
        {
            int time = (audio_recorded_time() / HZ) % 60;
            numeric_ret = time;
            snprintf(buf, buf_size, "%02d", numeric_ret);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        }
        case SKIN_TOKEN_REC_MINUTES:
        {
            int time = (audio_recorded_time() / HZ) / 60 % 60;
            numeric_ret = time;
            snprintf(buf, buf_size, "%02d", numeric_ret);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        }
        case SKIN_TOKEN_REC_HOURS:
        {
            int time = (audio_recorded_time() / HZ) / 3600;
            numeric_ret = time;
            snprintf(buf, buf_size, "%02d", numeric_ret);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        }

        /* bytes recorded to the current file, as "1.5MB" */
        case SKIN_TOKEN_REC_SIZE:
            return output_dyn_value(buf, buf_size, audio_num_recorded_bytes(),
                                    byte_units, 4, true);

        /* seconds in the pre-record buffer; nothing unless pre-recording */
        case SKIN_TOKEN_REC_PRERECORD:
            if (!(audio_status() & AUDIO_STATUS_PRERECORD))
                return NULL;
            numeric_ret = audio_prerecorded_time() / HZ;
            itoa_buf(buf, buf_size, numeric_ret);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;

        case SKIN_TOKEN_REC_CLIPCOUNT:
            numeric_ret = pm_get_clipcount();
            itoa_buf(buf, buf_size, numeric_ret);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;

        /* trigger state; as a conditional: off, ready, steady, go,
         * post-record, retrigger, continue */
        case SKIN_TOKEN_REC_TRIGGER:
        {
            static const char * const trig_name[] =
                { "off", "ready", "steady", "go", "postrec", "retrig",
                  "continue" };
            int trig = peak_meter_trigger_status();

            if (trig < 0 || trig >= (int)ARRAYLEN(trig_name))
                return NULL;
            numeric_ret = trig + 1;
            numeric_buf = (char *)trig_name[trig];
            goto gtv_ret_numeric_tag_info;
        }

        /* recording warnings, in hex; nothing while there are none */
        case SKIN_TOKEN_REC_WARNING:
            if (!(audio_status() & AUDIO_STATUS_WARNING))
                return NULL;
            snprintf(buf, buf_size, "%08lX",
                     (unsigned long)pcm_rec_get_warnings());
            return buf;

        /* input source; as a conditional, the same on every target: mic,
         * line in, digital, FM radio */
        case SKIN_TOKEN_REC_SOURCE:
            switch (global_settings.rec_source)
            {
#ifdef HAVE_MIC_REC
                case AUDIO_SRC_MIC:
                    numeric_ret = 1;
                    numeric_buf = (char *)str(LANG_RECORDING_SRC_MIC);
                    break;
#endif
#ifdef HAVE_LINE_REC
                case AUDIO_SRC_LINEIN:
                    numeric_ret = 2;
                    numeric_buf = (char *)str(LANG_LINE_IN);
                    break;
#endif
#ifdef HAVE_SPDIF_REC
                case AUDIO_SRC_SPDIF:
                    numeric_ret = 3;
                    numeric_buf = (char *)str(LANG_RECORDING_SRC_DIGITAL);
                    break;
#endif
#ifdef HAVE_FMRADIO_REC
                case AUDIO_SRC_FMRADIO:
                    numeric_ret = 4;
                    numeric_buf = (char *)str(LANG_FM_RADIO);
                    break;
#endif
                default:
                    return NULL;
            }
            goto gtv_ret_numeric_tag_info;

        /* gain of the current source in dB - the left channel's for line
         * in and FM radio; nothing for a source without one */
        case SKIN_TOKEN_REC_GAIN:
            switch (global_settings.rec_source)
            {
#ifdef HAVE_MIC_REC
                case AUDIO_SRC_MIC:
                    format_sound_value_ex(buf, buf_size, SOUND_MIC_GAIN,
                                          global_settings.rec_mic_gain, true);
                    return buf;
#endif
#if defined(HAVE_LINE_REC) || defined(HAVE_FMRADIO_REC)
                HAVE_LINE_REC_(case AUDIO_SRC_LINEIN:)
                HAVE_FMRADIO_REC_(case AUDIO_SRC_FMRADIO:)
                    format_sound_value_ex(buf, buf_size, SOUND_LEFT_GAIN,
                                          global_settings.rec_left_gain, true);
                    return buf;
#endif
                default:
                    return NULL;
            }

#endif /* HAVE_RECORDING */

        case SKIN_TOKEN_CURRENT_SCREEN:
        {
            int curr_screen = get_current_activity();
            numeric_ret = curr_screen;
            itoa_buf(buf, buf_size, numeric_ret);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        }

        case SKIN_TOKEN_LANG_IS_RTL:
            return lang_is_rtl() ? "r" : NULL;

#ifdef HAVE_SKIN_VARIABLES
        case SKIN_TOKEN_VAR_GETVAL:
        {
            char *skin_base = get_skin_buffer(data);
            struct skin_var* var = SKINOFFSETTOPTR(skin_base, token->value.data);
            numeric_ret = var->value;
            itoa_buf(buf, buf_size, numeric_ret);
            numeric_buf = buf;
            goto gtv_ret_numeric_tag_info;
        }
        break;
        case SKIN_TOKEN_VAR_TIMEOUT:
            {
            char *skin_base = get_skin_buffer(data);
            struct skin_var_lastchange *data = SKINOFFSETTOPTR(skin_base, token->value.data);
            struct skin_var* var = SKINOFFSETTOPTR(skin_base, data->var);
            unsigned int last_change = var->last_changed;

            if (last_change != 0xffff &&
                TIME_BEFORE(current_tick, data->timeout + last_change))
                return "t";
            }
            return NULL;
#endif
        default:
        {
            /* if the token is an RTC one, update the time
               and do the necessary checks */
            if (token->type >= SKIN_TOKENS_RTC_BEGIN
                && token->type <= SKIN_TOKENS_RTC_END)
            {
                return get_rtc_token_value(token, buf, buf_size, intval);
            }
            /* Anything left must use the current id3 if not found returns NULL */
            return try_id3_token(token, offset, buf, buf_size, limit, intval);
        }
    } /* switch */

gtv_ret_numeric_tag_info:
    if (intval)
    {
        *intval = numeric_ret;
    }
    return numeric_buf;
}
