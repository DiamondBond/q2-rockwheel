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

#include "config.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "rbpaths.h"
#include "timefuncs.h"
#include "version.h"
#include "cpu_time.h"
#include "power.h"
#include "powermgmt.h"
#include "sleep32.h"
#include "button.h"
#include "health_log.h"
#include "restart_mark.h"

#if (CONFIG_STORAGE & STORAGE_ATA) && (CONFIG_PLATFORM & PLATFORM_NATIVE)
#include "ata.h"
/* firmware/drivers/ata.c is built, or the classic's storage_ata-6g.c */
#define HAVE_ATA_COUNTERS
#endif

#if CONFIG_PLATFORM & PLATFORM_NATIVE
#include "fat.h"
#include "mv.h"
#define HAVE_FAT_LINES /* firmware/common/fat.c is built */
#endif

#if (CONFIG_PLATFORM & PLATFORM_NATIVE) || defined(SIMULATOR)
#include "font.h"
#include "core_alloc.h"
#include "playback.h"
#ifdef HAVE_DIRCACHE
#include "dircache.h"
#endif
#define HAVE_FILE_LINES /* file_get_counters(), font_get_failures() */
#endif

#if defined(HAVE_USBSTACK) && (CONFIG_USBOTG == USBOTG_ARC \
    || CONFIG_USBOTG == USBOTG_DESIGNWARE) \
    && (CONFIG_PLATFORM & PLATFORM_NATIVE)
#include "usb_drv.h"
#include "usb.h"
#include "usb_core.h"
/* firmware/target/arm/usb-drv-arc.c or drivers/usb-designware.c is built */
#define HAVE_USB_COUNTERS
#endif

#if defined(HAVE_FAT_LINES) && defined(HAVE_USBSTACK) \
    && defined(USB_ENABLE_STORAGE) && defined(USB_IPOD_IDENTITY)
#include "usb.h"
#define HAVE_USB_SESSION_LINE /* usb_storage_session_ended(), in usb.c */
#endif

#ifdef HAVE_LCD_PANEL_INFO
/* lcd_get_panel_info(), in lcd-color_nano.c or the simulator's lcd-common.c */
#include "lcd.h"
#endif

#ifdef HAVE_LCD_TE_SYNC
/* lcd_get_te_counters(), in lcd-s5l8702.c */
#include "lcd.h"
#endif

#define HEALTH_FILE     ROCKBOX_DIR "/health.log"
#define HEALTH_OLD_FILE ROCKBOX_DIR "/health.old.log"
#define HEALTH_FILE_MAX (64 * 1024) /* set aside as the old one from this size */
#define NOTE_MAX        256
#define FAT_LINE_MAX    304 /* fat_line()'s two parts, each number its widest */

static char notes[4096];
static int notes_len;
static int notes_lost; /* lines that found it full */

/* No lock: threads of the CPU take turns only where one yields, and neither
   adding a line here nor taking the written ones out in the flush does. */
void health_note(const char *fmt, ...)
{
    char line[NOTE_MAX];
    va_list ap;
    int len = snprintf(line, sizeof(line), "%ld ", current_tick / HZ);
    va_start(ap, fmt);
    vsnprintf(line + len, sizeof(line) - len, fmt, ap);
    va_end(ap);
    len = strlen(line);
    line[len++] = '\n'; /* over the terminator */

    if (notes_len + len <= (int)sizeof(notes))
    {
        memcpy(notes + notes_len, line, len);
        notes_len += len;
    }
    else
        notes_lost++;
}

/* The songs named since the last flush (health_note_song()), their lines'
   bytes, of the notes' 4 KB, and their paths' hashes: the rest of what a
   session notes keeps its room, and a song that fails again isn't named
   again. Those past either limit, or whose line the notes have no room left
   for, are counted, each time, since no hash of theirs is kept; the flush
   says how many failed plays on a line of its own, which takes no room
   among the notes. A path's last SONG_PATH_SHOWN bytes at most, so that
   its file's name shows. */
#define SONGS_NAMED_MAX   8
#define SONGS_NAMED_BYTES 640
#define SONG_PATH_SHOWN   96
static int songs_named, songs_named_bytes;
static unsigned int songs_unnamed;
static uint32_t songs_hash[SONGS_NAMED_MAX]; /* songs_named of them */

/* FNV-1a, to tell a path named before */
static uint32_t song_hash(const char *path)
{
    uint32_t h = 2166136261u;
    while (*path)
        h = (h ^ (unsigned char)*path++) * 16777619u;
    return h;
}

bool health_note_song(const char *path, const char *fmt, ...)
{
    /* a song named already: true, as for one named now; 0, for no path,
       is never compared */
    const uint32_t hash = path && path[0] ? song_hash(path) : 0;
    for (int i = 0; hash && i < songs_named; i++)
    {
        if (songs_hash[i] == hash)
            return true;
    }

    /* not on the stack, which the audio thread has little of: nothing in
       here yields, so no other thread of the CPU comes in meanwhile */
    static char line[NOTE_MAX];
    va_list ap;
    snprintf(line, sizeof(line), "%ld ", current_tick / HZ);
    int len = strlen(line);
    va_start(ap, fmt);
    vsnprintf(line + len, sizeof(line) - len, fmt, ap);
    va_end(ap);
    len = strlen(line);

    const char *shown = path && path[0] ? path : "?";
    const char *cut = "";
    const size_t plen = strlen(shown);
    if (plen > SONG_PATH_SHOWN)
    {
        /* from a '/' among its last bytes, or from a character's first */
        shown += plen - SONG_PATH_SHOWN;
        const char *slash = strchr(shown, '/');
        if (slash)
            shown = slash;
        else
            while ((*shown & 0xc0) == 0x80)
                shown++;
        cut = "...";
    }
    snprintf(line + len, sizeof(line) - len, ": %s%s", cut, shown);
    len = strlen(line);
    line[len++] = '\n'; /* over the terminator, as health_note() does */

    if (songs_named >= SONGS_NAMED_MAX
        || songs_named_bytes + len > SONGS_NAMED_BYTES
        || notes_len + len > (int)sizeof(notes))
    {
        songs_unnamed++;
        return false;
    }
    memcpy(notes + notes_len, line, len);
    notes_len += len;
    songs_hash[songs_named++] = hash;
    songs_named_bytes += len;
    return true;
}

#ifdef HAVE_ATA_COUNTERS
/* " -5:2 -7:9" for the codes from -first on that were counted */
static void by_code(char *buf, size_t size, const unsigned int *count,
                    int codes, int first, unsigned int *sum)
{
    size_t len = 0;
    buf[0] = '\0';
    for (int i = 0; i < codes; i++)
    {
        if (!count[i])
            continue;
        *sum += count[i];
        if (len < size)
            len += snprintf(buf + len, size - len, " -%d:%u", first + i,
                            count[i]);
    }
}

/* The drive's counters on a line with the flush's second, not an event's,
   when one has grown since the last line written; a longest transfer alone
   only from a second on, and when longer still. Its length, 0 for none. */
static struct
{
    unsigned int events;
    long longest[2];
} ata_noted, ata_seen;

static int ata_line(char *line, size_t size)
{
    const struct ata_counters *c = ata_get_counters();
    char failed[112], retried[64]; /* 14 a code at the most */
    unsigned int failures = 0, retries = 0;

    by_code(failed, sizeof(failed), c->failed, ARRAYLEN(c->failed), 1,
            &failures);
    by_code(retried, sizeof(retried), c->retried, ARRAYLEN(c->retried), 4,
            &retries);
    const long rd = c->longest[0], wr = c->longest[1];
    ata_seen.events = failures + retries + c->bsy_timeouts + c->rdy_timeouts
                      + c->drq_waits;
    ata_seen.longest[0] = rd;
    ata_seen.longest[1] = wr;
    if (ata_seen.events == ata_noted.events
        && (rd < HZ || rd <= ata_noted.longest[0])
        && (wr < HZ || wr <= ata_noted.longest[1]))
        return 0;
    char waited[32] = ""; /* said only when it happened */
    if (c->drq_waits)
        snprintf(waited, sizeof(waited), "; waited for DRQ %u", c->drq_waits);
    int len = snprintf(line, size, "%ld ata: failed %u%s; errors"
                " retried %u%s;"
                " timeouts intrq %u bsy %u rdy %u; longest read %ld.%02ld s,"
                " write %ld.%02ld s%s\n", current_tick / HZ, failures, failed,
                retries, retried, c->retried[3],
                c->bsy_timeouts, c->rdy_timeouts, rd / HZ,
                rd % HZ * 100 / HZ, wr / HZ, wr % HZ * 100 / HZ, waited);
    if (len >= (int)size) /* cut: it still ends its line */
    {
        len = size - 1;
        line[len - 1] = '\n';
    }
    return len;
}

static inline void ata_line_written(void)
{
    ata_noted = ata_seen;
}
#else
static inline int ata_line(char *line, size_t size)
{
    (void)line;
    (void)size;
    return 0;
}

static inline void ata_line_written(void)
{
}
#endif

#ifdef HAVE_USB_COUNTERS
/* The bus's counters on a line with the flush's second, when one has grown
   since the last line written: as the computer connects next, or at power
   off, never while it has the disk. Its length, 0 for none. */
static unsigned int usb_noted, usb_seen;

static int usb_line(char *line, size_t size)
{
    const struct usb_drv_counters *c = usb_drv_get_counters();
#ifdef USB_ENABLE_STORAGE
    /* connections that ended or were reset before the computer was told of
       a disk write that failed after its answer */
    const unsigned int untold = usb_storage_ends_untold();
    /* commands the computer gave up on with a Bulk-Only reset, as macOS
       did after babble and Linux does after a timeout, rather than with a
       bus reset (the resets in use) */
    const unsigned int bot_resets = usb_storage_bot_resets();
#else
    const unsigned int untold = 0;
    const unsigned int bot_resets = 0;
#endif
    /* shown, but no line for these alone: a computer clears a halt after
       each command the disk turned down with its data phase halted, as a
       matter of course */
    const unsigned int halts_cleared = usb_core_halts_cleared();
    /* bus resets, while no configuration is set, that came while a request
       waited for its answer (usb_core.c), shown only when there were some */
    const unsigned int with_request = usb_core_resets_with_request();

#if CONFIG_USBOTG == USBOTG_ARC
    usb_seen = c->resets + c->error_ints + c->halted + c->buffer_errors
               + c->xact_errors + c->prime_failed + untold + bot_resets
               + with_request + c->waits_given_up;
    if (usb_seen == usb_noted)
        return 0;
    int len = snprintf(line, size, "%ld usb: resets in use %u; error"
                " interrupts %u; transfers halted %u, buffer %u, no answer"
                " %u; not taken %u", current_tick / HZ, c->resets,
                c->error_ints, c->halted, c->buffer_errors, c->xact_errors,
                c->prime_failed);
#else
    usb_seen = c->resets + c->ahb_errors + c->timeouts + untold + bot_resets
               + with_request;
    if (usb_seen == usb_noted)
        return 0;
    int len = snprintf(line, size, "%ld usb: resets in use %u; AHB errors"
                " %u; control transfers timed out %u", current_tick / HZ,
                c->resets, c->ahb_errors, c->timeouts);
#endif
    if (len < (int)size)
        len += snprintf(line + len, size - len, "; Bulk-Only resets %u,"
                        " CLEAR_FEATURE(HALT) %u", bot_resets, halts_cleared);
    if (with_request && len < (int)size)
        len += snprintf(line + len, size - len, "; resets with a request"
                        " unanswered %u", with_request);
    if (untold && len < (int)size)
        len += snprintf(line + len, size - len, "; connections ended with"
                        " a disk write failure untold %u", untold);
#if CONFIG_USBOTG == USBOTG_ARC
    /* the controller's waits given up and the block reset's PHY wait (at
       boot and unplug); at the controller's, it was left off the bus until
       the next connection */
    if (c->waits_given_up && len < (int)size)
        len += snprintf(line + len, size - len, "; controller waits given"
                        " up %u", c->waits_given_up);
#endif
    if (len < (int)size)
        len += snprintf(line + len, size - len, "\n");
    if (len >= (int)size) /* cut: it still ends its line */
    {
        len = size - 1;
        line[len - 1] = '\n';
    }
    return len;
}

static inline void usb_line_written(void)
{
    usb_noted = usb_seen;
}
#else
static inline int usb_line(char *line, size_t size)
{
    (void)line;
    (void)size;
    return 0;
}

static inline void usb_line_written(void)
{
}
#endif

/* The kernel's full tables (kernel.h) on a line as the drive's, when they
   were found full more times than at the last line written. Those that panic
   next are left to the panic record. Its length, 0 for none. */
static unsigned int kernel_noted, kernel_seen;

static int kernel_line(char *line, size_t size)
{
    struct kernel_overflows k;
    kernel_get_overflows(&k);

    unsigned int dropped = k.dropped_others;
    for (int i = 0; i < KERNEL_FULL_QUEUE_OWNERS; i++)
        dropped += k.queues[i].dropped;
    kernel_seen = dropped + k.tables[KERNEL_TABLE_TIMEOUTS];
    if (kernel_seen == kernel_noted)
        return 0;

    int len = snprintf(line, size, "%ld kernel: events dropped from full"
                       " queues %u", current_tick / HZ, dropped);
    const char *sep = " (read by ";
    for (int i = 0; i < KERNEL_FULL_QUEUE_OWNERS && len < (int)size; i++)
    {
        if (!k.queues[i].dropped)
            continue;
        k.queues[i].owner[sizeof(k.queues[i].owner) - 1] = '\0';
        len += snprintf(line + len, size - len, "%s%s %u", sep,
                        k.queues[i].owner, k.queues[i].dropped);
        sep = ", ";
    }
    if (k.dropped_others && len < (int)size)
        len += snprintf(line + len, size - len, "%sothers %u", sep,
                        k.dropped_others);
    if (dropped && len < (int)size)
        len += snprintf(line + len, size - len, ")");
    if (len < (int)size)
        len += snprintf(line + len, size - len, "; timeouts lost %u\n",
                        k.tables[KERNEL_TABLE_TIMEOUTS]);
    if (len >= (int)size) /* cut: it still ends its line */
    {
        len = size - 1;
        line[len - 1] = '\n';
    }
    return len;
}

/* The tallies' line (health_tally()), when one has grown since the last
   line written. Its length, 0 for none. */
static struct
{
    const char *name;
    unsigned int count, noted, seen;
} tallies[HEALTH_TALLIES];

void health_fat_reads(unsigned long *reads, unsigned long *us)
{
#ifdef HAVE_FAT_LINES
    fat_read_counts(reads, us);
#else
    *reads = *us = 0;
#endif
}

void health_note_fat_reads(const char *what, const char *const *names,
                           const unsigned long *reads,
                           const unsigned long *us, int n)
{
    char line[200];
    int len = snprintf(line, sizeof(line),
                       "%s, FAT sectors read one at a time:", what);
    const char *sep = " ";
    bool any = false;
    for (int i = 0; i < n && len < (int)sizeof(line); i++)
    {
        if (!reads[i] || !names[i])
            continue;
        len += snprintf(line + len, sizeof(line) - len, "%s%s %lu in %lu.%lu s",
                        sep, names[i], reads[i], us[i] / 1000000,
                        us[i] / 100000 % 10);
        sep = ", ";
        any = true;
    }
    if (any)
        health_note("%s", line);
}

void health_tally(const char *name)
{
    for (int i = 0; i < HEALTH_TALLIES; i++)
    {
        if (!tallies[i].name)
            tallies[i].name = name;
        if (tallies[i].name == name)
        {
            tallies[i].count++;
            return;
        }
    }
}

/* The steps' times (health_step_time()) since the last flush */
static struct
{
    const char *name;
    unsigned long count, least, most, total;
} step_times[HEALTH_STEP_KINDS];

unsigned long health_usec(void)
{
#ifdef USEC_TIMER
    return USEC_TIMER;
#else
    return (unsigned long)current_tick * (1000000 / HZ);
#endif
}

void health_step_time(const char *name, unsigned long since)
{
    const unsigned long us = health_usec() - since;
    for (int i = 0; i < HEALTH_STEP_KINDS; i++)
    {
        if (!step_times[i].name)
            step_times[i].name = name;
        if (step_times[i].name != name)
            continue;
        /* the total in 32 bits: no more once it would wrap */
        if (step_times[i].total + us < step_times[i].total)
            return;
        if (!step_times[i].count || us < step_times[i].least)
            step_times[i].least = us;
        step_times[i].most = MAX(step_times[i].most, us);
        step_times[i].total += us;
        step_times[i].count++;
        return;
    }
}

/* their lines in the notes, and counted from none again */
static void step_times_note(void)
{
    for (int i = 0; i < HEALTH_STEP_KINDS && step_times[i].name; i++)
    {
        const unsigned long n = step_times[i].count;
        if (!n)
            continue;
        const unsigned long least = step_times[i].least / 100,
                            most = step_times[i].most / 100,
                            average = step_times[i].total / n / 100;
        health_note("%s: %lu, %lu.%lu to %lu.%lu ms, %lu.%lu ms on average",
                    step_times[i].name, n, least / 10, least % 10,
                    most / 10, most % 10, average / 10, average % 10);
        step_times[i].count = step_times[i].most = step_times[i].total = 0;
    }
}

static int tally_line(char *line, size_t size)
{
    bool grown = false;
    for (int i = 0; i < HEALTH_TALLIES && tallies[i].name; i++)
    {
        tallies[i].seen = tallies[i].count;
        grown |= tallies[i].seen != tallies[i].noted;
    }
    if (!grown)
        return 0;
    int len = snprintf(line, size, "%ld counts since start:", current_tick / HZ);
    for (int i = 0; i < HEALTH_TALLIES && tallies[i].name && len < (int)size; i++)
        len += snprintf(line + len, size - len, "%s %s %u", i ? ";" : "",
                        tallies[i].name, tallies[i].seen);
    if (len >= (int)size - 1) /* cut: it still ends its line */
        len = size - 2;
    line[len++] = '\n';
    line[len] = '\0';
    return len;
}

static inline void tally_line_written(void)
{
    for (int i = 0; i < HEALTH_TALLIES; i++)
        tallies[i].noted = tallies[i].seen;
}

#ifdef HAVE_FILE_LINES
/* The descriptors' counters (file.h): on the first flush since boot, then
   when one of the faults has grown, or more were open at once than at the
   last line written and three quarters or more of them. Its length, 0 for
   none. */
static struct file_counters files_noted, files_seen;
static bool files_written;

static int files_line(char *line, size_t size)
{
    file_get_counters(&files_seen);
    const struct file_counters *c = &files_seen, *n = &files_noted;
    if (files_written && c->bad_closes == n->bad_closes
        && c->bad_reads == n->bad_reads && c->refused == n->refused
        && (c->most_open <= n->most_open || c->most_open < c->slots * 3 / 4))
        return 0;
    return snprintf(line, size, "%ld files: most open at once %u of %u;"
                    " closes of a number not open %u, reads %u; opens"
                    " refused with all taken %u\n", current_tick / HZ,
                    c->most_open, c->slots, c->bad_closes, c->bad_reads,
                    c->refused);
}

static inline void files_line_written(void)
{
    files_noted = files_seen;
    files_written = true;
}

/* The glyphs the fonts didn't read and the fonts not opened again after USB
   (font.h), by the files' names, when either has grown since the last line
   written. Its length, 0 for none. */
static unsigned int fonts_noted, fonts_seen;

static int fonts_line(char *line, size_t size)
{
    const struct font_failures *f = font_get_failures();
    unsigned int sum = f->other_glyphs + f->reopens;
    for (int i = 0; i < FONT_FAILURES_NAMED; i++)
        sum += f->font[i].glyphs;
    fonts_seen = sum;
    if (sum == fonts_noted)
        return 0;
    int len = snprintf(line, size, "%ld fonts: glyphs not read",
                       current_tick / HZ);
    for (int i = 0; i < FONT_FAILURES_NAMED && f->font[i].name[0]
         && len < (int)size; i++)
        len += snprintf(line + len, size - len, "%s %s %u", i ? "," : "",
                        f->font[i].name, f->font[i].glyphs);
    if (len < (int)size)
        len += snprintf(line + len, size - len, "%s others %u; not opened"
                        " again after USB %u%s%s%s\n",
                        f->font[0].name[0] ? "," : "", f->other_glyphs,
                        f->reopens, f->reopens ? " (the last " : "",
                        f->reopens ? f->reopen_name : "",
                        f->reopens ? ")" : "");
    if (len >= (int)size) /* cut: it still ends its line */
    {
        len = size - 1;
        line[len - 1] = '\n';
    }
    return len;
}

static inline void fonts_line_written(void)
{
    fonts_noted = fonts_seen;
}

/* The memory as the boot set it out, on the first flush's line: the RAM
   found, the buffers' arena, the audio buffer's largest and its size then,
   and what is free */
static bool memory_noted;

static int memory_line(char *line, size_t size)
{
    if (memory_noted)
        return 0;
#if defined(IPOD_VIDEO) && (CONFIG_PLATFORM & PLATFORM_NATIVE)
    const int ram = MEMORYSIZE == 64 && probed_ramsize != 64 ? 32 : MEMORYSIZE;
#else
    const int ram = MEMORYSIZE;
#endif
    return snprintf(line, size, "%ld memory: RAM %d MB; buffers %lu KB, the"
                    " audio buffer %lu KB of them at its largest since start,"
                    " %lu KB now; %lu KB free\n", current_tick / HZ, ram,
                    (unsigned long)(core_arena_size() / 1024),
                    (unsigned long)(audio_get_filebuflen_most() / 1024),
                    (unsigned long)(audio_get_filebuflen() / 1024),
                    (unsigned long)(core_available() / 1024));
}
#else
static inline int files_line(char *line, size_t size)
{
    (void)line;
    (void)size;
    return 0;
}

static inline void files_line_written(void)
{
}

static inline int fonts_line(char *line, size_t size)
{
    (void)line;
    (void)size;
    return 0;
}

static inline void fonts_line_written(void)
{
}

static bool memory_noted;

static inline int memory_line(char *line, size_t size)
{
    (void)line;
    (void)size;
    return 0;
}
#endif /* HAVE_FILE_LINES */

#ifdef HAVE_LCD_PANEL_INFO
/* The iPod Photo's panel as the boot found it, on the first flush's line, as
   the memory's: which type a report of its screen is about
   (lcd_get_panel_info()). Its length, 0 for none. */
static bool panel_noted;

static int panel_line(char *line, size_t size)
{
    if (panel_noted)
        return 0;
    struct lcd_panel_info p;
    lcd_get_panel_info(&p);
    const int n = snprintf(line, size, "%ld lcd: panel type %d on hardware"
                           " revision 0x%lx\n",
                           current_tick / HZ, p.type, p.hw_revision);
    return MIN(n, (int)size - 1);
}
#endif

#ifdef HAVE_LCD_TE_SYNC
/* The classic's updates timed by its panel's TE line since boot
   (lcd_get_te_counters()), when there are more since the last line: whether
   the line's rise came and the starts kept their time. Its length, 0 for
   none. */
static unsigned long te_noted, te_seen;

static int te_line(char *line, size_t size)
{
    struct lcd_te_counters c;
    lcd_get_te_counters(&c);
    te_seen = c.synced + c.missed + c.held;
    if (te_seen == te_noted)
        return 0;
    int len = snprintf(line, size, "%ld lcd: TE sync since boot: %lu"
                       " updates synced, %lu started with no rise; the"
                       " longest %lu us from the copy to the start, %lu us"
                       " of a synced DMA; a start %lu us late, %lu us early"
                       " at most; %lu unboosts waited, the longest %lu us\n",
                       current_tick / HZ, c.synced, c.missed, c.ready_max,
                       c.push_max, c.late_max, c.early_max, c.held,
                       c.held_max);
    if (len >= (int)size) /* cut: it still ends its line */
    {
        len = size - 1;
        line[len - 1] = '\n';
    }
    return len;
}
#endif

#ifdef HAVE_DIRCACHE
/* The dircache once it is built, and again after another build or when
   more entries found no room: those it goes without, which are then found
   on the disk. Its length, 0 for none. */
static struct
{
    long build_ticks;
    unsigned int full;
    bool written;
} dircache_noted, dircache_seen;

static int dircache_line(char *line, size_t size)
{
    struct dircache_info info;
    dircache_get_info(&info);
    if (info.status != DIRCACHE_READY)
        return 0;
    dircache_seen.build_ticks = info.build_ticks;
    dircache_seen.full = info.full_count;
    if (dircache_noted.written
        && dircache_seen.build_ticks == dircache_noted.build_ticks
        && dircache_seen.full == dircache_noted.full)
        return 0;
    return snprintf(line, size, "%ld dircache: %u entries, %lu KB used of"
                    " %lu (at most %lu), built in %ld.%ld s; entries"
                    " without room %u\n", current_tick / HZ,
                    info.entry_count, (unsigned long)(info.sizeused / 1024),
                    (unsigned long)(info.size / 1024),
                    (unsigned long)(info.size_limit / 1024),
                    info.build_ticks / HZ, info.build_ticks % HZ * 10 / HZ,
                    info.full_count);
}

static inline void dircache_line_written(void)
{
    dircache_noted = dircache_seen;
    dircache_noted.written = true;
}
#else
static inline int dircache_line(char *line, size_t size)
{
    (void)line;
    (void)size;
    return 0;
}

static inline void dircache_line_written(void)
{
}
#endif

#ifdef HAVE_FAT_LINES
static bool free_noted; /* since boot */

/* The count is the one kept in memory since the mount (FSInfo's, then every
   cluster taken or freed): nothing is read from the disk for it. */
void health_note_free(void)
{
    sector_t size_kb, free_kb;
    const unsigned int cluster_kb = volume_get_cluster_size(IF_MV(0)) / 1024;
    volume_size(IF_MV(0,) &size_kb, &free_kb);
    if (!cluster_kb)
        return;

    free_noted = true;
    health_note("fat: %lu clusters free of %lu, %u KB each",
                (unsigned long)(free_kb / cluster_kb),
                (unsigned long)(size_kb / cluster_kb), cluster_kb);
}

/* The chains whose freeing stopped short (fat.h), on a line as the drive's,
   when there are more of either kind than at the last line written; and the
   longest search for a free cluster since then, if it was long */
static struct fat_free_stops stops_noted, stops_seen;
static struct fat_search_mark search_seen;

/* 64 of the FAT's sectors, 8192 clusters taken in a row at the least,
   where a search that starts by free space reads one or two */
#define SEARCH_LONG_READS 64

static int fat_line(char *line, size_t size)
{
    /* copies made without a yield: fat.c changes them under other threads */
    stops_seen = *fat_get_free_stops();
    search_seen = *fat_get_search_mark();
    const bool stops = stops_seen.range != stops_noted.range
                       || stops_seen.limit != stops_noted.limit;
    const bool search = search_seen.reads >= SEARCH_LONG_READS;
    if (!stops && !search)
        return 0;

    int len = snprintf(line, size, "%ld fat: ", current_tick / HZ);
    if (stops && len < (int)size)
        len += snprintf(line + len, size - len, "freeing stopped %u times at"
                        " a number outside the volume, %u at the file's"
                        " limit; the last, %s, at cluster %ld after %lu"
                        " freed", stops_seen.range, stops_seen.limit,
                        stops_seen.last == FAT_STOP_RANGE ? "outside"
                                                          : "limit",
                        stops_seen.cluster, stops_seen.freed);
    if (search && len < (int)size)
        len += snprintf(line + len, size - len, "%sthe longest search for a"
                        " free cluster since the last line read %lu of the"
                        " FAT's sectors in %lu ms%s", stops ? "; " : "",
                        search_seen.reads, search_seen.us / 1000,
                        search_seen.found ? "" : " and found none");
    if (len < (int)size)
        len += snprintf(line + len, size - len, "\n");
    if (len >= (int)size) /* cut: it still ends its line */
    {
        len = size - 1;
        line[len - 1] = '\n';
    }
    return len;
}

static inline void fat_line_written(void)
{
    stops_noted = stops_seen;
    fat_search_mark_written(&search_seen);
}
#else
void health_note_free(void)
{
}

static inline int fat_line(char *line, size_t size)
{
    (void)line;
    (void)size;
    return 0;
}

static inline void fat_line_written(void)
{
}
#endif

#ifdef HAVE_CPU_TIME
#define CPU_LINE_MIN (60 * 1000000ull) /* the least time a line tells of */
#define CPU_NAMES    8 /* threads kept by name; any more go as others */
/* the time no clock counts: the sleep at 32 kHz stops the microsecond
   timer and the tick that count it (sleep32.h) */
#ifdef HAVE_SLEEP_32KHZ
#define CPU_NOT_COUNTED "USB and the sleep at 32 kHz"
#else
#define CPU_NOT_COUNTED "USB"
#endif

/* The time no line has told of yet: each flush takes the firmware's into it,
   and it is kept until a line of a minute or more is written */
static struct
{
    uint64_t usec[CPU_TIME_CLOCKS];
    unsigned int raised;
    struct
    {
        char name[CPU_TIME_NAME];
        uint64_t usec;
    } held[CPU_NAMES];
    uint64_t others;
} cpu_kept;

/* not on the stack, which already has the flush's other lines, as deep in
   a screen's or a plugin's calls as the USB came */
static struct cpu_time cpu_taken;
static char cpu_text[384];

static void cpu_take(void)
{
    cpu_time_take(&cpu_taken);
    for (int c = 0; c < CPU_TIME_CLOCKS; c++)
        cpu_kept.usec[c] += cpu_taken.usec[c];
    cpu_kept.raised += cpu_taken.raised;

    for (int i = 0; i < CPU_TIME_HELD; i++)
    {
        const uint64_t usec = cpu_taken.held[i].usec;
        if (!usec)
            continue;
        const char *name = i == CPU_TIME_HELD - 1 ? "ended threads"
                         : cpu_taken.held[i].name[0] ? cpu_taken.held[i].name
                         : "unnamed";
        int k = 0;
        while (k < CPU_NAMES && cpu_kept.held[k].name[0]
               && strcmp(cpu_kept.held[k].name, name))
            k++;
        if (k == CPU_NAMES)
            cpu_kept.others += usec;
        else
        {
            strcpy(cpu_kept.held[k].name, name);
            cpu_kept.held[k].usec += usec;
        }
    }
}

/* ", name 12.3 s" at len, as far as the line has room; its new length */
static int cpu_held_text(int len, const char *sep, const char *name,
                         uint64_t usec)
{
    const unsigned long tenths = (usec + 50000) / 100000;
    len = MIN(len, (int)sizeof(cpu_text) - 1);
    return len + snprintf(cpu_text + len, sizeof(cpu_text) - len,
                          "%s%s %lu.%lu s", sep, name, tenths / 10,
                          tenths % 10);
}

/* The time at each clock since the last line, or since boot, with what
   CPU_NOT_COUNTED names left out, and the threads that held the boost up
   longest; with the flush's second. Its length, 0 for none: under a minute
   is kept for the next. Holds overlap, and so may add up to more than the
   time at 80 MHz. */
static int cpu_line(const char **text)
{
    const size_t size = sizeof(cpu_text);
    char *line = cpu_text;
    *text = line;
    cpu_take();

    uint64_t total = 0;
    for (int c = 0; c < CPU_TIME_CLOCKS; c++)
        total += cpu_kept.usec[c];
    if (total < CPU_LINE_MIN)
        return 0;

    unsigned int pm[CPU_TIME_CLOCKS]; /* per mille, rounded */
    for (int c = 0; c < CPU_TIME_CLOCKS; c++)
        pm[c] = (cpu_kept.usec[c] * 1000 + total / 2) / total;
    const unsigned long secs = (total + 500000) / 1000000;
    const unsigned long secs_80 = (cpu_kept.usec[CPU_TIME_80MHZ] + 500000)
                                  / 1000000;
    int len = snprintf(line, size, "%ld cpu: %lu s since start or the last"
                " cpu line, " CPU_NOT_COUNTED " not counted; 24 MHz %u.%u%%,"
                " 30 MHz %u.%u%%,"
                " 80 MHz %u.%u%% (%lu s, raised %u time%s)", current_tick / HZ,
                secs, pm[CPU_TIME_24MHZ] / 10, pm[CPU_TIME_24MHZ] % 10,
                pm[CPU_TIME_30MHZ] / 10, pm[CPU_TIME_30MHZ] % 10,
                pm[CPU_TIME_80MHZ] / 10, pm[CPU_TIME_80MHZ] % 10, secs_80,
                cpu_kept.raised, cpu_kept.raised == 1 ? "" : "s");

    /* the three that held it longest, then the rest together; one that
       would read 0.0 s goes with the rest */
    bool told[CPU_NAMES] = { false };
    uint64_t others = cpu_kept.others;
    int listed = 0;
    for (; listed < 3; listed++)
    {
        int best = -1;
        for (int k = 0; k < CPU_NAMES; k++)
            if (!told[k] && cpu_kept.held[k].usec >= 50000
                && (best < 0
                    || cpu_kept.held[k].usec > cpu_kept.held[best].usec))
                best = k;
        if (best < 0)
            break;
        told[best] = true;
        len = cpu_held_text(len, listed ? ", " : "; boosted by ",
                            cpu_kept.held[best].name, cpu_kept.held[best].usec);
    }
    for (int k = 0; k < CPU_NAMES; k++)
        if (!told[k])
            others += cpu_kept.held[k].usec;
    if (others >= 50000)
        len = cpu_held_text(len, listed ? ", " : "; boosted by ", "others",
                            others);
    len = MIN(len, (int)size - 2); /* cut: it still ends its line */
    line[len++] = '\n';
    line[len] = '\0';
    return len;
}

static inline void cpu_line_written(void)
{
    memset(&cpu_kept, 0, sizeof(cpu_kept));
}
#endif /* HAVE_CPU_TIME */

#if CONFIG_CHARGING
/* the charge in the battery lines' words; inputs: power_input_status()'s */
static const char *charge_words(unsigned int inputs, bool charging)
{
    if (!(inputs & POWER_INPUT_CHARGER))
        return "on battery";
    const bool usb = inputs & POWER_INPUT_USB_CHARGER;
    if (charging)
        return usb ? "charging, on USB" : "charging, on the charger";
    return usb ? "not charging, on USB" : "not charging, on the charger";
}
#endif

/* The battery as the flush finds it, on the line of each flush that writes:
   the voltage as filtered and the reading last taken into it, the percentage
   shown, and the charge; then the level the one shown follows on battery,
   of the filter compensated for the load, beside the target's tables' of
   the plain one, and the compensation and resistance (powermgmt.c). Never a
   flush of its own: as the iPod falls asleep that would wake the disk for
   it alone. */
static int battery_line(char *line, size_t size)
{
    const int mv = battery_voltage();
    if (mv < 0)
        return 0;
#if CONFIG_CHARGING
    const char *charge = charge_words(power_input_status(), charging_state());
#else
    const char *charge = "on battery";
#endif
    int n = snprintf(line, size, "%ld battery: %d mV, %d mV at the last"
                     " reading; %d%%; %s\n", current_tick / HZ, mv,
                     battery_voltage_read(), battery_level(), charge);
    n = MIN(n, (int)size - 1);
#ifdef HAVE_BATTERY_LEVEL_HOLD
    int level, stock, comp_mv, r_mohm;
    const bool comp = battery_level_comp(&level, &stock, &comp_mv, &r_mohm);
    if (comp)
        n += snprintf(line + n, size - n, "%ld battery level: %d%% (stock"
                      " %d%%), compensation %d mV, R %d mOhm\n",
                      current_tick / HZ, level, stock, comp_mv, r_mohm);
    else
        n += snprintf(line + n, size - n, "%ld battery level: %d%% by"
                      " battery_levels.cfg, not compensated\n",
                      current_tick / HZ, stock);
    n = MIN(n, (int)size - 1);
#endif
    return n;
}

#ifdef HAVE_BATTERY_LEVEL_HOLD
/* The level kept for the boot, on the first flush's lines once
   battery_level_restore() has run: the level, whether a power-off on a
   power input kept it, shown or why not, and the charge it was decided by.
   Its length, 0 for none. */
static bool battery_boot_noted;

static int battery_boot_line(char *line, size_t size)
{
    const struct battery_boot *boot = battery_level_boot();
    if (battery_boot_noted || boot->use == BATTERY_BOOT_UNREAD)
        return 0;
    static const char *const uses[] =
    {
        [BATTERY_BOOT_SHOWN]        = "shown",
        [BATTERY_BOOT_CRASHED]      = "not shown after a crash",
        [BATTERY_BOOT_LATE]         = "not shown, the hold begun",
        [BATTERY_BOOT_ON_BATTERY]   = "not shown on battery",
        [BATTERY_BOOT_NOT_CHARGING] = "not shown, the charger not charging",
    };
    const char *const charge = charge_words(boot->inputs, boot->charging);
    int n;
    if (boot->level < 0)
        n = snprintf(line, size, "%ld battery at boot: none kept; %s\n",
                     boot->tick / HZ, charge);
    else
        n = snprintf(line, size, "%ld battery at boot: %d%% kept%s, %s; %s\n",
                     boot->tick / HZ, boot->level,
                     boot->input ? " at a power-off on a power input" : "",
                     uses[boot->use], charge);
    return MIN(n, (int)size - 1);
}
#else
static bool battery_boot_noted;

static inline int battery_boot_line(char *line, size_t size)
{
    (void)line;
    (void)size;
    return 0;
}
#endif

#ifdef HAVE_SLEEP_LOG
/* The sleeps' lines (powermgmt.c): the battery as each began, at each hour of
   one on battery all along, and as it ended or as the flush finds it going
   on: what a sleep takes, as measured. Written as any flush's lines are:
   at USB, at a power-off and as the next sleep begins. */
#ifdef HAVE_SLEEP_32KHZ
/* With the sleep at 32 kHz, its time there besides, which the seconds after
   start, current_tick's, don't count, and what woke it there; the battery
   as read at once as it first went there and as it last woke, as the
   filter's voltage, at either end of the sleep, took no reading there; and
   after a wake by the wheel, how its press was found and the query's time,
   which is busy while the screen comes on; on the photo, its panel's type.
   A day's, woken by five sources, about 665; a longer one is cut */
#define SLEEP_LINE_MAX (600 + SLEEP_LOG_HOURS * 5)
#if CONFIG_CPU == S5L8702
/* the inline remote's line wakes it as the jack does and refuses it as an
   accessory does (sleep32-6g.c) */
#define SLEEP32_JACK_TEXT      "the headphones or the remote"
#define SLEEP32_ACCESSORY_TEXT "an accessory or the remote's line low"
#else
#define SLEEP32_JACK_TEXT      "the headphones"
#define SLEEP32_ACCESSORY_TEXT "an accessory"
#endif
/* by SLEEP32_BY_'s bits, and by enum sleep32_why */
static const char *const sleep32_wakes[] =
    { "the wheel", "Hold", SLEEP32_JACK_TEXT, "USB", "the dock",
      "the alarm", "the PMU",
#ifdef IPOD_COLOR
      "the remote or nothing seen"
#else
      "nothing seen"
#endif
    };
static const char *const sleep32_whys[] =
    { "", "the clock", "a power input", "the disk", "the LCD's controller on",
      "sound", "Hold changing", "a timer", "the clicker",
      SLEEP32_ACCESSORY_TEXT, "the PMU", "a use just then",
      "the flush not done", "the battery low", "a power-off due",
      "a held Play", "a failure", "quick wakes" };
_Static_assert(ARRAYLEN(sleep32_wakes) == SLEEP32_BY_COUNT, "wakes");
_Static_assert(ARRAYLEN(sleep32_whys) == SLEEP32_WHY_COUNT, "whys");
/* the wheel's wake's press, by enum sleep32_query and enum sleep32_next */
static const char *const sleep32_queries[] =
    { "", "the query read", "the query read nothing held",
      "no answer to the query", "a packet came first" };
static const char *const sleep32_nexts[] =
    { "", "; no packet then by the sleep's end",
      "; then a press, which only woke it",
      "; then a lift: lit, the press taken as lost, the next acts",
      "; then a touch: the press taken as lost, the next acts",
      "; then a touch: the next press only wakes it, unless the touch"
      " lit the screen",
      "; a finger on the ring since a press before the sleep, no lift seen:"
      " no use" };
_Static_assert(ARRAYLEN(sleep32_queries) == SLEEP32_QUERY_PACKET + 1,
               "queries");
_Static_assert(ARRAYLEN(sleep32_nexts) == SLEEP32_NEXT_KEPT + 1, "nexts");
#else
#define SLEEP_LINE_MAX (240 + SLEEP_LOG_HOURS * 5) /* the longest about 355 */
#endif
static struct sleep_log sleep_logs[SLEEP_LOG_KEPT + 1];

#ifdef HAVE_SLEEP_32KHZ
/* the sleep's time at 32 kHz, at line + len of size: its length after */
static int sleep32_text(char *line, int len, size_t size,
                        const struct sleep_log *l)
{
#ifdef HAVE_LCD_PANEL_INFO
    /* the photo's panel type, whose sequences switch it off and on again
       (lcd-color_nano.c): which of them a sleep's report is about */
    struct lcd_panel_info p;
    lcd_get_panel_info(&p);
    if (len < (int)size)
        len += snprintf(line + len, size - len, "; panel type %d", p.type);
#endif
    if (len < (int)size && !l->deep_n)
        return len + snprintf(line + len, size - len, "; not at 32 kHz%s%s",
                              l->deep_why ? ": " : "",
                              sleep32_whys[l->deep_why < SLEEP32_WHY_COUNT
                                           ? l->deep_why : 0]);
    /* in seconds under an hour, to set beside a wait counted by the clock:
       the seconds after start above don't count this time */
    const bool short_deep = l->deep_ticks < 60 * 60 * HZ;
    if (len < (int)size)
        len += snprintf(line + len, size - len, "; at 32 kHz %ld %s of it,"
                        " %u time%s, the battery %d mV %d%% to %d mV %d%% as"
                        " read there; woken there by",
                        l->deep_ticks / (short_deep ? HZ : 60 * HZ),
                        short_deep ? "s" : "min",
                        l->deep_n, l->deep_n == 1 ? "" : "s",
                        l->deep_mv_first, l->deep_level_first,
                        l->deep_mv_last, l->deep_level_last);
    for (int i = 0, n = 0; i < SLEEP32_BY_COUNT && len < (int)size; i++)
        if (l->deep_woke[i])
            len += snprintf(line + len, size - len, "%s %s %u",
                            n++ ? "," : "", sleep32_wakes[i],
                            l->deep_woke[i]);
    for (int i = 0, n = 0; i < SLEEP32_BY_COUNT && len < (int)size; i++)
        if (l->deep_last & (1u << i))
            len += snprintf(line + len, size - len, "%s %s",
                            n++ ? " and" : ", the last time by",
                            sleep32_wakes[i]);
    if (len < (int)size && l->press_query != SLEEP32_QUERY_NONE)
    {
        /* the buttons as button-target.h has them */
        static const struct { int button; const char *name; } held[] =
            { { BUTTON_MENU, "Menu" }, { BUTTON_PLAY, "Play" },
              { BUTTON_SELECT, "Select" }, { BUTTON_LEFT, "Previous" },
              { BUTTON_RIGHT, "Next" } };
        len += snprintf(line + len, size - len, "; the wheel's press: %s",
                        sleep32_queries[l->press_query
                                        < ARRAYLEN(sleep32_queries)
                                        ? l->press_query : 0]);
        for (unsigned int i = 0; i < ARRAYLEN(held) && len < (int)size; i++)
            if (l->press_held & held[i].button)
                len += snprintf(line + len, size - len, " %s", held[i].name);
        if (len < (int)size && l->press_query == SLEEP32_QUERY_HELD)
            len += snprintf(line + len, size - len, " held");
        if (len < (int)size && l->press_tries)
            len += snprintf(line + len, size - len, " (%u tr%s, %u us)",
                            l->press_tries,
                            l->press_tries == 1 ? "y" : "ies",
                            l->press_usec);
        if (len < (int)size)
            len += snprintf(line + len, size - len, "%s",
                            sleep32_nexts[l->press_next
                                          < ARRAYLEN(sleep32_nexts)
                                          ? l->press_next : 0]);
    }
    if (len < (int)size && l->deep_why)
        len += snprintf(line + len, size - len, "; then not there: %s",
                        sleep32_whys[l->deep_why < SLEEP32_WHY_COUNT
                                     ? l->deep_why : 0]);
    return len;
}
#endif

static int sleep_line(char *line, size_t size, const struct sleep_log *l)
{
    static const char *const causes[] =
        { "", " by idle", " by a held Play", " by the Sleep Timer" };
    static const char *const ends[] =
        { "woken", "asleep still, at USB", "asleep, powering off",
          "asleep, powering off after Turn Off After Sleep's hours",
          "asleep, powering off for a low battery",
          "asleep, powering off for Play held" };
#ifdef HAVE_SLEEP_32KHZ
    const long secs = (l->ended - l->begun + l->deep_ticks) / HZ;
#else
    const long secs = (l->ended - l->begun) / HZ;
#endif
    int len = snprintf(line, size, "%ld sleep%s: %ld s to %ld s after start"
                       " (%ld min), %s; %d mV %d%% (%d%% by the voltage) to"
                       " %d mV %d%% (%d%%); %s", current_tick / HZ,
                       causes[l->cause < ARRAYLEN(causes) ? l->cause : 0],
                       l->begun / HZ, l->ended / HZ, secs / 60,
                       l->powered ? "on a power input at times" : "on battery",
                       l->start.mv, l->start.shown, l->start.measured,
                       l->stop.mv, l->stop.shown, l->stop.measured,
                       ends[l->end < ARRAYLEN(ends) ? l->end : 0]);
    if (l->hours && len < (int)size)
        len += snprintf(line + len, size - len, "; mV each hour:");
    for (int i = 0; i < l->hours && len < (int)size; i++)
        len += snprintf(line + len, size - len, " %d", l->hourly_mv[i]);
#ifdef HAVE_SLEEP_32KHZ
    len = sleep32_text(line, len, size, l);
#endif
    len = MIN(len, (int)size - 2); /* cut: it still ends its line */
    line[len++] = '\n';
    line[len] = '\0';
    return len;
}

/* health_sleep_flush()'s: the sleep going on, just begun, not given */
static bool sleep_flush;

/* all of them into text, its length; 0 for none */
static int sleep_lines(char *text, size_t size)
{
    const int n = powermgmt_sleep_log(sleep_logs, ARRAYLEN(sleep_logs),
                                      !sleep_flush);
    int len = 0;
    for (int i = 0; i < n && size - len > SLEEP_LINE_MAX; i++)
        len += sleep_line(text + len, SLEEP_LINE_MAX, &sleep_logs[i]);
    return len;
}
#endif /* HAVE_SLEEP_LOG */

#ifdef HAVE_SLEEP_LOG
void health_sleep_flush(void)
{
    /* read before the flush's first wait, its writes */
    sleep_flush = true;
    health_flush();
    sleep_flush = false;
}
#endif

#ifdef HAVE_USB_SESSION_LINE
/* The disk's time with the computer, as it was given back and mounted
   again: a line when the computer wrote and didn't eject it, or left FAT[1]
   marked in use or with a disk error, or FAT[1] couldn't be read. A car that
   only reads never ejects, and a clean FAT[1] says it's not in use: neither
   is noted. The boot sector's byte is shown but marks nothing: macOS
   doesn't clear it, and on the test iPod it reads 0x01 after a clean eject
   too. Only read: that byte as the mount read it, FAT[1] through the cache
   (fat_host_marks()). */
static void usb_session_line(void)
{
    bool ejected;
    unsigned long writes;
    if (!usb_storage_session_ended(&ejected, &writes))
        return;
    struct fat_host_marks m;
    const bool marks = volume_host_marks(IF_MV(0,) &m);
    const bool marked = marks && (!m.fat_read || !m.fat_clean
                                  || !m.fat_no_error);
    if ((ejected || !writes) && !marked)
        return;
    char fat[64];
    if (!marks)
        strcpy(fat, "not read, the volume not mounted");
    else
        snprintf(fat, sizeof(fat), "boot sector 0x%02x, FAT[1] %s%s",
                 m.boot_state, !m.fat_read ? "not read"
                 : m.fat_clean ? "clean" : "in use",
                 m.fat_read && !m.fat_no_error ? ", a disk error marked" : "");
    health_note("usb: the disk given back %s an eject, after %lu writes by"
                " the computer; its marks: %s", ejected ? "with" : "without",
                writes, fat);
}
#endif /* HAVE_USB_SESSION_LINE */

void health_usb_ended(void)
{
#ifdef HAVE_CPU_TIME
    cpu_time_take(&cpu_taken); /* and dropped */
#endif
#ifdef HAVE_USB_SESSION_LINE
    usb_session_line();
#endif
}

#ifdef HAVE_RESTART_MARK
static const char *restart_name(const char *const *names, unsigned int count,
                                unsigned int i)
{
    return i < count && names[i] ? names[i] : "?";
}

/* Two lines, as one would pass NOTE_MAX: where the UI's path stopped, and
   the USB thread's with what else was seen */
void health_note_restart(void)
{
    struct restart_record r;
    if (!restart_mark_taken(&r))
        return;
    static const char *const uis[RESTART_UI_STEPS] =
    {
        [RESTART_UI_NONE]        = "none",
        [RESTART_UI_SESSION]     = "the session",
        [RESTART_UI_EJECTED]     = "the eject's hand-back asked",
        [RESTART_UI_ENDED]       = "the session's end",
        [RESTART_UI_UNPLUG_WAIT] = "the unplug wait",
        [RESTART_UI_SCREEN_LEFT] = "USB's screen left",
        [RESTART_UI_BOOTFILE]    = "the firmware's folder read",
        [RESTART_UI_AUDIO_STOP]  = "the audio's stop",
        [RESTART_UI_SAVE]        = "the writes before ROLO",
        [RESTART_UI_WAKE]        = "the panel's wake",
        [RESTART_UI_ROLO_READ]   = "ROLO's read",
        [RESTART_UI_ROLO_COP]    = "ROLO's wait for the COP",
        [RESTART_UI_ROLO_FLUSH]  = "ROLO's flush",
        [RESTART_UI_ROLO_JUMP]   = "ROLO's copy and jump",
        [RESTART_UI_ROLO_FAILED] = "ROLO's error",
        [RESTART_UI_STARTED]     = "before its panel's init returned",
        [RESTART_UI_LCD]         = "before its logo",
        [RESTART_UI_LOGO]        = "past its logo",
        [RESTART_UI_ROLO_COP_RESET] = "ROLO's reset",
    };
    static const char *const phases[RESTART_USB_PHASES] =
    {
        [RESTART_USB_NONE]      = "nothing",
        [RESTART_USB_HAND_BACK] = "the hand-back",
        [RESTART_USB_UNPLUG]    = "the unplug",
        [RESTART_USB_BUS_RESET] = "a bus reset",
    };
    static const char *const clocks[] =
    {
        "24 MHz, PLL off", "30 MHz", "80 MHz", "overclocked",
    };
    static const char *const steps[RESTART_USB_STEPS] =
    {
        [0]                       = "-",
        [RESTART_STEP_BEGUN]      = "read, nothing after it",
        [RESTART_STEP_CORE_EXIT]  = "in the core's exit",
        [RESTART_STEP_DRIVERS]    = "in the drivers' disconnect",
        [RESTART_STEP_RELEASE]    = "in the disk's release",
        [RESTART_STEP_DRV_EXIT]   = "in the driver's exit",
        [RESTART_STEP_CONTROLLER] = "in the controller's reset",
        [RESTART_STEP_OFF]        = "off",
        [RESTART_STEP_OFF_BUS]    = "off the bus",
        [RESTART_STEP_ON]         = "in the controller's start",
        [RESTART_STEP_DONE]       = "done",
    };
    const char *how;
    if (r.ui == RESTART_UI_ROLO_JUMP)
        how = r.jump == RESTART_JUMP_THIS ? "this boot came by ROLO's jump"
              : r.jump == RESTART_JUMP_LOST ? "ROLO jumped, then a reset"
                                              " before the new firmware's"
                                              " first mark"
              : r.jump == RESTART_JUMP_COP_RESET ? "ROLO's reset in place of"
                                                   " its jump, the COP's"
                                                   " second answer not come"
              : "a reset in ROLO's copy or the COP's second answer";
    else if (r.ui == RESTART_UI_ROLO_COP_RESET)
        how = r.flags & RESTART_F_COP_NO_THREAD
              ? "ROLO's reset before its copy, no thread free for the COP"
              : "ROLO's reset before its copy, the COP's first answer not"
                " come";
    else if (r.ui >= RESTART_UI_STARTED && r.ui <= RESTART_UI_LOGO)
        how = "a reset in the firmware ROLO started, ";
    else if (r.ui == RESTART_UI_SESSION)
        how = "a reset in a USB session";
    else
        how = "a reset in the restart, at ";
    const bool at = r.ui != RESTART_UI_ROLO_JUMP && r.ui != RESTART_UI_SESSION
                    && r.ui != RESTART_UI_ROLO_COP_RESET;
    /* a session's time counts from its eject, none before one */
    if (r.ui == RESTART_UI_SESSION && !r.ui_ds)
        health_note("restart: %s, no eject before it", how);
    else
        health_note("restart: %s%s, %u.%u s after the eject", how,
                    at ? restart_name(uis, RESTART_UI_STEPS, r.ui) : "",
                    r.ui_ds / 10, r.ui_ds % 10);
    health_note("restart: USB thread: %s, %s, %u.%u s, %s; looks with the"
                " cable out: %u; flags 0x%03x%s%s%s%s%s%s%s%s%s%s%s%s%s%s",
                restart_name(phases, RESTART_USB_PHASES, r.usb_phase),
                restart_name(steps, RESTART_USB_STEPS, r.usb_step),
                r.usb_ds / 10, r.usb_ds % 10,
                restart_name(clocks, ARRAYLEN(clocks), r.clock), r.looks,
                r.flags,
                r.flags & RESTART_F_LOOK_PIN_OUT ? " pin-out" : "",
                r.flags & RESTART_F_LOOK_INSERTED ? " inserted" : "",
                r.flags & RESTART_F_EDGE_OUT ? " edge-out" : "",
                r.flags & RESTART_F_EDGE_IN ? " edge-in" : "",
                r.flags & RESTART_F_EVENT_OUT ? " unplug-posted" : "",
                r.flags & RESTART_F_FLUSH_WAIT ? " in-flush" : "",
                r.flags & RESTART_F_PANEL_ASLEEP ? " panel-asleep" : "",
                r.flags & RESTART_F_COP_NO_THREAD ? " cop-no-thread" : "",
                r.flags & RESTART_F_BEAT ? " beat" : "",
                r.flags & RESTART_F_TICK_ON ? " tick-on" : "",
                r.flags & RESTART_F_THREADS_ON ? " threads-on" : "",
                r.flags & RESTART_F_BCM_WAKE ? " bcm-wake" : "",
                r.flags & RESTART_F_USB_GAVE_UP ? " usb-gave-up" : "",
                r.flags & RESTART_F_BCM_GAVE_UP ? " bcm-gave-up" : "");
}
#else
void health_note_restart(void)
{
}
#endif /* HAVE_RESTART_MARK */

void health_flush(void)
{
#ifdef HAVE_FAT_LINES
    if (!free_noted) /* the first flush since boot, if no USB came before */
        health_note_free();
#endif
    step_times_note();
    /* the drive's line, the bus's, the FAT's, the kernel's and the clocks' go
       to the file itself, after the lines kept: they need no room among them */
    char drive[NOTE_MAX], usb[NOTE_MAX], kernel[NOTE_MAX];
    /* and the FAT's, the memory's, the panel's, the descriptors', the fonts',
       the dircache's and the tallies': static, as the stack has little to
       spare here */
    static char fat[FAT_LINE_MAX], memory[NOTE_MAX], files[NOTE_MAX],
                fonts[NOTE_MAX], dc[NOTE_MAX], tally[NOTE_MAX], battery[192],
                battery_boot[NOTE_MAX];
    const int drive_len = ata_line(drive, sizeof(drive));
    const int usb_len = usb_line(usb, sizeof(usb));
    const int fat_len = fat_line(fat, sizeof(fat));
    const int kernel_len = kernel_line(kernel, sizeof(kernel));
    const int memory_len = memory_line(memory, sizeof(memory));
#ifdef HAVE_LCD_PANEL_INFO
    static char panel[64];
    const int panel_len = panel_line(panel, sizeof(panel));
#else
    const char *panel = NULL;
    const int panel_len = 0;
#endif
#ifdef HAVE_LCD_TE_SYNC
    static char te[NOTE_MAX];
    const int te_len = te_line(te, sizeof(te));
#else
    const char *te = NULL;
    const int te_len = 0;
#endif
    const int files_len = files_line(files, sizeof(files));
    const int fonts_len = fonts_line(fonts, sizeof(fonts));
    const int dc_len = dircache_line(dc, sizeof(dc));
    const int tally_len = tally_line(tally, sizeof(tally));
    const char *cpu = NULL;
#ifdef HAVE_CPU_TIME
    const int cpu_len = cpu_line(&cpu);
#else
    const int cpu_len = 0;
#endif
#ifdef HAVE_SLEEP_LOG
    static char sleeps[(SLEEP_LOG_KEPT + 1) * SLEEP_LINE_MAX + 1];
    const int sleeps_len = sleep_lines(sleeps, sizeof(sleeps));
#else
    const char *sleeps = NULL;
    const int sleeps_len = 0;
#endif
    /* lines that come while this writes wait for the next time */
    const int len = notes_len;
    const int lost = notes_lost;
    const int named = songs_named, named_bytes = songs_named_bytes;
    const unsigned int unnamed = songs_unnamed;
    if (!len && !drive_len && !usb_len && !fat_len && !kernel_len && !cpu_len
        && !memory_len && !panel_len && !te_len && !files_len && !fonts_len
        && !dc_len && !tally_len && !unnamed && !sleeps_len)
        return;
    const int battery_len = battery_line(battery, sizeof(battery));
    const int battery_boot_len = battery_boot_line(battery_boot,
                                                   sizeof(battery_boot));

    int fd = open(HEALTH_FILE, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0 && ffilesize(fd) >= HEALTH_FILE_MAX)
    {
        close(fd);
        /* begun again all the same if it can't be set aside */
        remove(HEALTH_OLD_FILE);
        rename(HEALTH_FILE, HEALTH_OLD_FILE);
        fd = open(HEALTH_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    }
    if (fd < 0)
        return;
    const off_t size = ffilesize(fd);

    char text[112];
    const struct tm *tm = get_time();
    int n;
    if (valid_time(tm))
        n = snprintf(text, sizeof(text),
                     "--- %04d-%02d-%02d %02d:%02d:%02d, %ld s after start, %s\n",
                     tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
                     tm->tm_hour, tm->tm_min, tm->tm_sec, current_tick / HZ,
                     rbversion);
    else
        n = snprintf(text, sizeof(text), "--- %ld s after start, %s\n",
                     current_tick / HZ, rbversion);
    n = MIN(n, (int)sizeof(text) - 1);
    bool ok = write(fd, text, n) == n
              && (!len || write(fd, notes, len) == len);
    if (ok && lost)
    {
        n = snprintf(text, sizeof(text), "%d more lines found no room\n", lost);
        ok = write(fd, text, n) == n;
    }
    if (ok && unnamed)
    {
        n = snprintf(text, sizeof(text), "%u more failed plays of songs not"
                     " named\n", unnamed);
        ok = write(fd, text, n) == n;
    }
    ok = ok && (!memory_len || write(fd, memory, memory_len) == memory_len)
            && (!panel_len || write(fd, panel, panel_len) == panel_len)
            && (!te_len || write(fd, te, te_len) == te_len)
            && (!battery_len || write(fd, battery, battery_len) == battery_len)
            && (!battery_boot_len
                || write(fd, battery_boot, battery_boot_len) == battery_boot_len)
            && (!sleeps_len || write(fd, sleeps, sleeps_len) == sleeps_len)
            && (!drive_len || write(fd, drive, drive_len) == drive_len)
            && (!usb_len || write(fd, usb, usb_len) == usb_len)
            && (!fat_len || write(fd, fat, fat_len) == fat_len)
            && (!dc_len || write(fd, dc, dc_len) == dc_len)
            && (!files_len || write(fd, files, files_len) == files_len)
            && (!fonts_len || write(fd, fonts, fonts_len) == fonts_len)
            && (!tally_len || write(fd, tally, tally_len) == tally_len)
            && (!kernel_len || write(fd, kernel, kernel_len) == kernel_len)
            && (!cpu_len || write(fd, cpu, cpu_len) == cpu_len);
    /* none of it rather than a part: it is all written again next time */
    if (!ok)
        ftruncate(fd, size);
    if (close(fd) < 0 || !ok)
        return;

#ifdef HAVE_SLEEP_LOG
    if (sleeps_len)
        powermgmt_sleep_log_written();
#endif
    if (drive_len)
        ata_line_written();
    if (usb_len)
        usb_line_written();
    if (fat_len)
        fat_line_written();
    if (kernel_len)
        kernel_noted = kernel_seen;
    if (memory_len)
        memory_noted = true;
    if (battery_boot_len)
        battery_boot_noted = true;
#ifdef HAVE_LCD_PANEL_INFO
    if (panel_len)
        panel_noted = true;
#endif
#ifdef HAVE_LCD_TE_SYNC
    if (te_len)
        te_noted = te_seen;
#endif
    if (files_len)
        files_line_written();
    if (fonts_len)
        fonts_line_written();
    if (dc_len)
        dircache_line_written();
    if (tally_len)
        tally_line_written();
#ifdef HAVE_CPU_TIME
    if (cpu_len)
        cpu_line_written();
#endif
    notes_len -= len;
    memmove(notes, notes + len, notes_len);
    notes_lost -= lost;
    /* the names written leave their room, and their songs may be named
       again; those named since wait in the notes */
    songs_named -= named;
    memmove(songs_hash, songs_hash + named,
            songs_named * sizeof(songs_hash[0]));
    songs_named_bytes -= named_bytes;
    songs_unnamed -= unnamed;
}
