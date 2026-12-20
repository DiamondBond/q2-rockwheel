/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 by Daniel Stenberg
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
#ifndef MISC_H
#define MISC_H

#include <stdbool.h>
#include <stdint.h>
#include <inttypes.h>
#include "config.h"
#include "screen_access.h"

extern const unsigned char * const byte_units[];
extern const unsigned char * const * const kibyte_units;
/* a value's unit (UNIT_SEC...) as shown beside it, in the menu's language
   where misc.c has a phrase for it (per sec, MB, kb/s, units/10ms and % are
   the same in every language): "" for UNIT_INT, NULL for one without a word
   (UNIT_SIGNED) */
const char *unit_string(int unit);
/* Format a large-range value for output, using the appropriate unit so that
 * the displayed value is in the range 1 <= display < 1000 (1024 for "binary"
 * units) if possible, and 3 significant digits are shown. If a buffer is
 * given, the result is snprintf()'d into that buffer, otherwise the result is
 * voiced.*/
char *output_dyn_value(char *buf,
                       int buf_size,
                       int64_t value,
                       const unsigned char * const *units,
                       unsigned int unit_count,
                       bool binary_scale);


/* format_time_auto */
enum e_fmt_time_auto_idx
{
    UNIT_IDX_HR = 0,
    UNIT_IDX_MIN,
    UNIT_IDX_SEC,
    UNIT_IDX_MS,
    UNIT_IDX_TIME_COUNT,
};
#define UNIT_IDX_MASK       0x01FFU /*Return only Unit_IDX*/
#define UNIT_TRIM_ZERO      0x0200U /*Don't show leading zero on max_idx*/
#define UNIT_LOCK_HR        0x0400U /*Don't Auto Range below this field*/
#define UNIT_LOCK_MIN       0x0800U /*Don't Auto Range below this field*/
#define UNIT_LOCK_SEC       0x1000U /*Don't Auto Range below this field*/

/*  time_split_units()
    split time values depending on base unit
    unit_idx: UNIT_HOUR, UNIT_MIN, UNIT_SEC, UNIT_MS
    abs_value: absolute time value
    units_in: array of unsigned ints with IDX_TIME_COUNT fields
*/
unsigned int time_split_units(int unit_idx, unsigned long abs_val,
                        unsigned long (*units_in)[UNIT_IDX_TIME_COUNT]);

/* format_time_auto - return an auto ranged time string;
   buffer:  needs to be at least 25 characters for full range

   unit_idx: specifies lowest or base index of the value
   add | UNIT_LOCK_ to keep place holder of units that would normally be
   discarded.. For instance, UNIT_LOCK_HR would keep the hours place, ex: string
   00:10:10 (0 HRS 10 MINS 10 SECONDS) normally it would return as 10:10
   add | UNIT_TRIM_ZERO to supress leading zero on the largest unit

   value: should be passed in the same form as unit_idx

   supress_unit: may be set to true and in this case the
   hr, min, sec, ms identifiers will be left off the resulting string
*/
const char *format_time_auto(char *buffer, int buf_len, long value,
                                  int unit_idx, bool supress_unit);

/* Format time into buf.
 *
 * buf      - buffer to format to.
 * buf_size - size of buffer.
 * t        - time to format, in milliseconds.
 */
void format_time(char* buf, int buf_size, long t);

/* The forms of a date format_date_text() writes, each a phrase of the
   language's: the day and the month (9 Nov), the year too (9 Nov 2026), or
   a month and its year (Nov 2026) */
enum date_form
{
    DATE_DAY_MONTH,
    DATE_DAY_MONTH_YEAR,
    DATE_MONTH_YEAR,
};

/* A date in the language's order and words, its month 1-12: the length
   written, cut between characters where buf is too small */
size_t format_date_text(char *buf, size_t size, enum date_form form,
                        int year, int month, int day);

const char* format_sleeptimer(char* buffer, size_t buffer_size,
                              int value, const char* unit);

/* A string representation of either whether a sleep timer will be started or
   canceled, and how long it will be or how long is remaining in brackets */
char* string_sleeptimer(char *buffer, size_t buffer_len);
int toggle_sleeptimer(void);
void talk_sleeptimer(int custom_duration);

#if CONFIG_RTC
void talk_timedate(void);
#endif

/* Ask the user if they really want to erase the current dynamic playlist
 * returns true if the playlist should be replaced */
bool warn_on_pl_erase(void);
/* The listener's own choice of a track sold with a lock on it, which nothing
   here can play: says so, and true. Looked at before the music is changed, in
   the headers of the file's atoms on the way to its sound's description,
   wherever in the file they are; only an .m4a, .m4b or .mp4 is opened. */
bool track_protected_splash(const char *path);

bool show_search_progress(bool init, int count, int current, int total);

/* Read (up to) a line of text from fd into buffer and return number of bytes
 * read (which may be larger than the number of bytes stored in buffer). If
 * an error occurs, -1 is returned (and buffer contains whatever could be
 * read). A line is terminated by a LF char. Neither LF nor CR chars are
 * stored in buffer.
 */
int read_line(int fd, char* buffer, int buffer_size);
int fast_readline(int fd, char *buf, int buf_size, void *parameters,
                  int (*callback)(int n, char *buf, void *parameters));

bool settings_parseline(char* line, char** name, char** value);
long default_event_handler_ex(long event, void (*callback)(void *), void *parameter);
long default_event_handler(long event);
/* true for an event that action_userabort_busy() leaves queued, to be acted
   on when the operation ends: one whose answer by default_event_handler() is
   work of its own, as a USB session, or waits for the audio thread, as the
   headphones' unplug */
bool event_waits_for_operation(long event);
/* the work after a USB session, if it's still owed and its event
   (SYS_USB_AFTER) is no longer queued: for the main menu's loop */
void usb_after_session_work(void);
/* get_action()'s, as a screen waits for its keys: that event posted again,
   a few times at most, if it was lost before a screen read it, the work
   owed still; and one read */
void usb_after_poll(void);
void usb_after_read(void);
/* USB sessions begun so far */
unsigned int usb_session_count(void);
/* A session's screen ran inside a screen's get_action(), on the Control
   Center's page 2 (control_center.c), which gives that screen
   SYS_USB_CONNECTED: its default_event_handler() then calls back as after
   a session of its own and returns SYS_USB_CONNECTED, so that it leaves as
   it would, with no USB screen again. Until its next get_action() only
   (usb_session_inside_done()) */
void usb_session_handled_inside(void);
void usb_session_inside_done(void);
bool list_stop_handler(void);
void car_adapter_mode_init(void) INIT_ATTR;
void validate_start_directory_init(void) INIT_ATTR;
/* Unicode byte order mark sequences and lengths */
#define BOM_UTF_8 "\xef\xbb\xbf"
#define BOM_UTF_8_SIZE 3
#define BOM_UTF_16_LE "\xff\xfe"
#define BOM_UTF_16_BE "\xfe\xff"
#define BOM_UTF_16_SIZE 2

int split_string(char *str, const char needle, char *vector[], int vector_length);
#ifndef O_PATH
#define O_PATH 0x2000
#endif

void fix_path_part(char* path, int offset, int count);
int open_pathfmt(char *buf, size_t size, int oflag, const char *pathfmt, ...);
int open_utf8(const char* pathname, int flags);
/* Nothing to spin up: flash, as an iFlash is, no hard disk, or the
   simulator */
bool disk_is_flash(void);
/* Whether a read now leaves a hard disk as it is, neither waking it nor
   meeting its spin-down: always from flash; from a disk that spins, if its
   spin-down is more than margin ticks away or none is set. DISK_SPINNING
   asks only that it spins. */
#define DISK_SPINNING (-1)
bool disk_free_for_ui(long margin);
/* our own files, whole or not at all, by FW_CACHE (file_write.h): opened to
   write, closed with whether each write went well, which then puts it in
   place */
int whole_file_open(const char *path);
bool whole_file_close(int fd, const char *path, bool ok);
bool whole_file_write(const char *path, const void *data, size_t size);
/* KB the library's files leave free, for Play Counts, settings and the like */
#define LIBRARY_RESERVE_KB (4 * 1024)
/* a whole-file or writer write failed for want of room (by errno), or a
   check found too little: Updating Library says so; cleared after USB */
void library_write_failed(void);
void library_no_room(void);
bool library_take_no_room(void);
int string_option(const char *option, const char *const oplist[], bool ignore_case);

/* Starts file by ROLO, which skips the shutdown; quiet: USB's screen kept
   for the new firmware (rolo_load_quiet()), its panel woken first. With
   HAVE_BATTERY_LEVEL_HOLD the battery level shown, kept for the boot it
   begins, is written with the status before that. Returns if the file can't
   be started; the next status save keeps no level. The caller has stopped
   the audio (audio_hard_stop()). */
void rolo_load_saving(const char *file, bool quiet);

#ifdef BOOTFILE
#if !defined(USB_NONE) && !defined(USB_HANDLED_BY_OF) \
        || defined(HAVE_HOTSWAP_STORAGE_AS_MAIN)
void check_bootfile(bool do_rolo);
/* another BOOTFILE on the disk than check_bootfile() last found, which
   check_bootfile(true) would start now */
bool bootfile_changed(void);
#endif
#endif

enum volume_adjust_mode
{
    VOLUME_ADJUST_DIRECT,       /* adjust in units of the volume step size */
    VOLUME_ADJUST_PERCEPTUAL,   /* adjust using perceptual steps */
};

/* min/max values for global_settings.volume_adjust_norm_steps */
#define MIN_NORM_VOLUME_STEPS 10
#define MAX_NORM_VOLUME_STEPS 100

/* check range, set volume and save settings */
void setvol(void);
/* qsort for a thread behind the UI: once a tick it lets the UI go, as a sort of
   13000 entries kept it waiting 190 ms. Only for an array pinned or static,
   which no other thread reads meanwhile: the comparisons go on after. One at a
   time: another thread's meanwhile sorts without letting go. */
void qsort_yielding(void *base, size_t count, size_t size,
                    int (*compare)(const void *, const void *));

/* Items sorted by a key, more than a room holds, taken in windows of whole
   keys, one pass over them each: a pass adds every item (key_runs_add()),
   those of its window kept; when the room is full the window's upper keys
   are let go, for the next pass. After a pass the room holds every item of
   keys from..below-1, sorted (key_runs_sort()); with cut, the next pass
   begins at below. An item's key is the uint32_t at its start, and cmp
   orders by it first. One key of more items than most: stuck. An add may
   sort the room with qsort_yielding(), so not from a pass that mustn't
   yield (tagcache_for_each_track()'s). */
struct key_runs {
    void *items;
    size_t size;
    int most, n;
    uint32_t from, below;
    bool cut, stuck;
    int (*cmp)(const void *, const void *);
};
void key_runs_begin(struct key_runs *r, uint32_t from);
/* false once stuck; the item copied in if it's of the window */
bool key_runs_add(struct key_runs *r, const void *item);
void key_runs_sort(struct key_runs *r);

void set_normalized_volume(int vol);
int get_normalized_volume(void);
#ifdef HAVE_PERCEPTUAL_VOLUME
/* the volume's step of the bar's even ones, and their count */
int volume_get_step(int *count);
#endif
void adjust_volume(int steps);
void adjust_volume_ex(int steps, enum volume_adjust_mode mode);

#ifdef HAVE_LCD_COLOR
int hex_to_rgb(const char* hex, int* color);
#endif

/* Note: Don't rely on title being visible. It is not
         displayed on Android, or if SBS has no title. */
int confirm_delete_yesno(const char *name, const char *title);

char* strrsplt(char* str, int c);
char* skip_whitespace(char* const str);

/*
 * removes the extension of filename (if it doesn't start with a .)
 * puts the result in buffer
 */
char *strip_extension(char* buffer, int buffer_size, const char *filename);

bool parse_color(enum screen_type screen, char *text, int *value);

/* only used in USB HID and set_time screen */
#if defined(USB_ENABLE_HID) || (CONFIG_RTC != 0)
int clamp_value_wrap(int value, int max, int min);
#endif

enum current_activity {
    ACTIVITY_UNKNOWN = 0,
    ACTIVITY_MAINMENU,
    ACTIVITY_WPS,
    ACTIVITY_RECORDING,
    ACTIVITY_FM,
    ACTIVITY_PLAYLISTVIEWER,
    ACTIVITY_SETTINGS,
    ACTIVITY_FILEBROWSER,
    ACTIVITY_DATABASEBROWSER,
    ACTIVITY_PLUGINBROWSER,
    ACTIVITY_QUICKSCREEN,
    ACTIVITY_PITCHSCREEN,
    ACTIVITY_OPTIONSELECT,
    ACTIVITY_PLAYLISTBROWSER,
    ACTIVITY_PLUGIN,
    ACTIVITY_CONTEXTMENU,
    ACTIVITY_SYSTEMSCREEN,
    ACTIVITY_TIMEDATESCREEN,
    ACTIVITY_BOOKMARKSLIST,
    ACTIVITY_SHORTCUTSMENU,
    ACTIVITY_ID3SCREEN,
    ACTIVITY_USBSCREEN
};

/* custom string representation of activity */
#define MAKE_ACT_STR(act) ((char[3]){'>', 'A'+ (act), 0x0})

void beep_play(unsigned int frequency, unsigned int duration,
               unsigned int amplitude);

enum system_sound
{
    SOUND_KEYCLICK = 0,
    SOUND_TRACK_SKIP,
    SOUND_TRACK_NO_MORE,
    SOUND_LIST_EDGE_BEEP_WRAP,
    SOUND_LIST_EDGE_BEEP_NOWRAP,
};

/* Play a standard sound */
void system_sound_play(enum system_sound sound);

typedef bool (*keyclick_callback)(int action, void* data);
void keyclick_set_callback(keyclick_callback cb, void* data);
/* Produce keyclick based upon button and global settings */
void keyclick_click(bool rawbutton, int action);

/* Return current ReplayGain mode a file should have (REPLAYGAIN_TRACK or
 * REPLAYGAIN_ALBUM) if ReplayGain processing is enabled, or -1 if no
 * information present.
 */
struct mp3entry;
int id3_get_replaygain_mode(const struct mp3entry *id3);
void replaygain_update(void);
/* the phrase of a value of Sound Check (replaygain_settings.type) */
int sound_check_lang(int type);

/* Makes a change to what the DSP does heard at once: it goes on as music is
   decoded, ahead of the seconds of it in the PCM buffer, so those are decoded
   again from what is playing now, as a seek does. change(), if any, is made after
   the music has stopped, so that a volume that goes with it isn't heard on the
   old music. */
void dsp_change_heard_now(void (*change)(void));

/* Settings > Playback, after Pause in Cover Flow (coverflow_effects_rest):
   on, Analog Effect and the EQ's bands rest while Cover Flow is open
   (dsp_effects_rest()), so that their CPU goes to the covers. Cover Flow
   calls it with open true as it opens, or, where Pause in Cover Flow paused
   the music, once that plays in it again; with false while its screen is
   dark, where no cover is drawn, and true as it's lit again, but not while
   the music it paused waits for Play; with false as it quits, and
   plugin_load() too after any plugin, however it left. Closed, they're as
   set, whatever the setting is now, which a .cfg or a reset may have
   changed meanwhile. What's decoded from then on changes; the seconds
   already in the PCM buffer play as they were. Static state alone: nothing
   allocated as music plays. */
void effects_follow_cover_flow(bool open);

#ifdef HAVE_CAR_SETTING
/* Effects in Car (car_effects): Off, a car's USB audio gets the music
   without the effects for headphones and their precuts
   (dsp_effects_bypass()), Sound Check kept; On, as the headphones. The
   analog output, a dock's line out or the jack, keeps them either way: the
   iPod can't tell what is on it. Followed as the sink switches
   (car_effects_init()), as the setting changes and as settings are
   applied, the buffered music decoded again then if the change is heard.
   Static state alone: nothing allocated as music plays. */
void car_effects_follow(void);
/* at boot: the sink's switches followed from then on */
void car_effects_init(void);
#endif

#ifdef HAVE_PITCHCONTROL
/* How fast a podcast (kind 1) or an audiobook (kind 2) plays: its setting, NULL
   for music; how many values that has; one of them in per cent; and a speed's
   phrase, "1.25×", the normal one's "1×" if as_number, as in a row of them */
int *speech_speed_setting(int kind);
int speech_speed_count(int kind);
int speech_speed_percent(int kind, int value);
const char *speech_speed_name(int percent, bool as_number);
/* Music's Pitch, speed and pitch together, in per cent from MUSIC_PITCH_MIN
   to MUSIC_PITCH_MAX (music_pitch); and a value's name: "Normal" for 100,
   else "85%", in buf */
#define MUSIC_PITCH_MIN 50
#define MUSIC_PITCH_MAX 200
int music_pitch_percent(void);
const char *music_pitch_name(int percent, char *buf, size_t size);
#endif

void push_current_activity(enum current_activity screen);
/* Wake Screen's way, for the context a screen waits for a press in (from
   get_action); Search's letters set typing, where ⏮/⏭ type */
void wake_screen_context(int context);
void wake_screen_set_typing(bool typing);
bool wake_screen_is_typing(void);
void push_activity_without_refresh(enum current_activity screen);
void pop_current_activity(void);
void pop_current_activity_without_refresh(void);
enum current_activity get_current_activity(void);
/* the screen the work after a USB session is for: the one the session
   returned to, also under the charging screen after an eject */
enum current_activity usb_work_activity(void);

/* Format a sound value like: "-1.05 dB"    (negative values)
 *                            " 1.05 dB"    (positive values include leading space)
 */
void format_sound_value(char *buf, size_t buf_sz, int snd, int val);

/* The volume by the share of the volume bar: Off (the top), then 95% to 5% in
   steps of 5 (settings_list.c). Night Mode's volume goes by it; the bar's own
   steps at multiples of 5 have its volumes (volume_of_step()), and it reads a
   limit of a config.cfg's dB alone and the %nv token's percentage of a volume
   set elsewhere */
#define VOLUME_STEPS 20
extern const int volume_steps[VOLUME_STEPS];
/* the step nearest vol, in dB */
int volume_step_nearest(int vol);
/* "80%", or Off for the top */
const char *format_volume_step(char *buf, size_t buf_sz, int vol);

/* Volume Limit by the volume bar's own steps, a percent each: 1 to 99, and
   none at VOLUME_LIMIT_NONE, the right end (global_settings.volume_limit_step,
   its volume in volume_limit). Night Mode's volume keeps the table above */
#define VOLUME_LIMIT_NONE 100
/* a step's volume, in dB: the bar's at it, as the limit caps it */
int volume_limit_volume(int step);
/* the limit's step: the one chosen while the limit is its volume; else, as
   Night Mode's or a config.cfg's dB alone, the table's step nearest it */
int volume_limit_step(void);
/* the limit at a step, and its volume */
void volume_limit_set(int step);
/* "73%", or Off */
const char *format_volume_limit(char *buf, size_t buf_sz);
/* the volume as Now Playing's %nv says it: the share of the bar it fills,
   rounded, or a step of the table's (volume_steps) as its percentage */
int volume_percent(void);
/* the same for a step not set yet, as Volume Limit's triangle's */
const char *format_volume_limit_step(char *buf, size_t buf_sz, int step);
/* the volume up at its limit, at the limit's step of the bar: Now Playing's
   lock */
bool volume_at_limit(void);

/* Set skin_token parameter to true to format a sound value for
 * display in themes, like:   "-1.05"       (negative values)
 *                            "1.05"        (positive values without leading space)
 *
 * (The new formatting includes a unit based on the AUDIOHW_SETTING
 * definition -- on all targets, it's defined to be "dB". But the
 * old formatting was just an integer value, and many themes append
 * "dB" manually. So we need to strip the unit to unbreak all those
 * existing themes.)
 */
void format_sound_value_ex(char *buf, size_t buf_sz, int snd, int val, bool skin_token);

/* the phrase of one, few or many for n, in the forms the language has */
const char *plural_str(long n, int one, int few, int many);
/* n as the language writes a count, by LANG_DIGIT_GROUP: its digits in
   threes, from 1000 or from 10000 up, as "5,677" or "5677" and "12 345" */
void format_count_grouped(char *buf, size_t size, unsigned long n);

#ifndef PLUGIN
enum core_load_bmp_error
{
    CLB_ALOC_ERR = 0,
    CLB_READ_ERR = -1,
};
struct buflib_callbacks;
int core_load_bmp(const char *filename, struct bitmap *bm, const int bmformat,
                  ssize_t *buf_reqd, struct buflib_callbacks *ops);
#endif

/* Convert a volume (in tenth dB) in the range [min_vol, max_vol]
 * to a normalized linear value in the range [0, max_norm]. */
long to_normalized_volume(long vol, long min_vol, long max_vol, long max_norm);

/* Inverse of to_normalized_volume(), returns the volume in tenth dB
 * for the given normalized volume. */
long from_normalized_volume(long norm, long min_vol, long max_vol, long max_norm);

/* clear the lcd output buffer, if update is true the cleared buffer
 * will be written to the lcd */
void clear_screen_buffer(bool update);

#endif /* MISC_H */
