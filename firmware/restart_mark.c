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
/* The restart's record (restart_mark.h): 16 bytes, after the database's
 * scan mark in the crash record's reserve, three copies, each with its CRC,
 * as Overclock's mark (turbo_mark.c), whose 48 bytes end the reserve; between
 * them ROLO's jump word. Written through the reserve's uncached alias; the
 * words kept here too, so that an update writes and never reads that RAM. */

#include "config.h"
#include <string.h>
#include "system.h"
#include "kernel.h"
#include "usb.h"
#include "restart_mark.h"

#ifdef HAVE_RESTART_MARK
#include "crc32.h"
#include "panic.h"
#include "panic_record.h"

#define RESTART_MARK_MAGIC  0x32525752u /* "RWR2" */
/* RC2's record, read as this one: its looks in bits 24-29, no flag above
   RESTART_F_BCM_WAKE */
#define RESTART_MARK_MAGIC_RC2 0x53525752u /* "RWRS" */
#define RESTART_MARK_COPIES 3
/* the database's scan mark before it: SCAN_MARK_COPIES of struct scan_mark
   (tagcache.c); Overclock's TURBO_MARK_BYTES after it, at the reserve's end */
#define RESTART_MARK_OFFSET (3 * 36)
#define RESTART_TURBO_ROOM  48
#define RESTART_JUMP_OFFSET \
    (RESTART_MARK_OFFSET + RESTART_MARK_COPIES * sizeof(struct restart_mark))
#define RESTART_ROOM        (RESTART_JUMP_OFFSET + sizeof(uint32_t))
/* A jump word is taken with one of its tag's bits flipped at most. One
   left 0 by a reset in the copy then passes only with at least three of
   the tag's four ones flipped: under 1 time in 10^7, as a reset flips a
   few bits in each 4096. One set fails only with at least two of the
   eight flipped, by a reset after the jump. The word's time is compared
   with the timer's at restart_mark_boot_start(), before system_init(),
   which restarts the timer: between the jump and it only crt0 runs, well
   under RESTART_JUMP_US. After a reset instead, the timer counts from that
   reset through the bootloader's load: that close to the word's time 1
   time in about 1400 (2^32 us) */
#define RESTART_JUMP_US     3000000u

struct restart_mark
{
    uint32_t magic;
    uint32_t steps;  /* ui 0-5, usb phase 6-7, usb step 8-11, flags 12-23,
                        looks 24-27, flags 0x1000 and up 28-29, clock
                        30-31 */
    uint32_t times;  /* ui_ds 0-15, usb_ds 16-31 */
    uint32_t sum;    /* mark_sum() */
};

_Static_assert(RESTART_ROOM + RESTART_TURBO_ROOM
               <= PANIC_REC_RESERVE
                  - PANIC_REC_COPIES * sizeof(struct panic_record),
               "the restart mark's room");
_Static_assert(RESTART_UI_STEPS <= 64 && RESTART_USB_PHASES <= 4
               && RESTART_USB_STEPS <= 16, "the steps' bits");

#define S_UI(s)     ((s) & 0x3f)
#define S_PHASE(s)  (((s) >> 6) & 0x3)
#define S_STEP(s)   (((s) >> 8) & 0xf)
#define S_FLAGS(s)  ((((s) >> 12) & 0xfff) | ((((s) >> 28) & 0x3) << 12))
#define S_LOOKS(s)  (((s) >> 24) & 0xf)
#define S_CLOCK(s)  ((s) >> 30)
#define LOOKS_MAX   15
_Static_assert(RESTART_F_ALL >> 12 <= 0x3, "the flags' bits");

/* RESTART_F_* in the steps word */
static inline uint32_t flag_bits(unsigned int flag)
{
    return ((flag & 0xfff) << 12) | (((flag >> 12) & 0x3) << 28);
}

static struct restart_mark *mark_area; /* uncached; NULL without the room */
static volatile uint32_t *jump_word;   /* ...and the jump's, after it */
static bool active;          /* a session's record being kept */
static bool boot_record;     /* this boot's own, after the jump: only its
                                steps, never the USB thread's */
static bool based;           /* the times count from base */
static long base;
static uint32_t steps, times;
static bool taken_found;
static struct restart_record taken;
static uint32_t boot_usec;   /* USEC_TIMER at restart_mark_boot_start() */
static long last_step;       /* current_tick at the last step, look or set */
static struct timeout beat;
#define LATE_FLAGS ((RESTART_F_TICK_ON | RESTART_F_THREADS_ON) << 12)

/* of the three words before the sum */
static uint32_t mark_sum(uint32_t magic, uint32_t s, uint32_t t)
{
    const uint32_t w[3] = { magic, s, t };
    return crc_32(w, sizeof(w), 0xffffffff);
}

static void mark_write(void)
{
    volatile struct restart_mark *m = mark_area;
    if (!m)
        return;
    const uint32_t sum = mark_sum(RESTART_MARK_MAGIC, steps, times);
    for (int i = 0; i < RESTART_MARK_COPIES; i++)
    {
        m[i].magic = RESTART_MARK_MAGIC;
        m[i].steps = steps;
        m[i].times = times;
        m[i].sum = sum;
    }
}

static void mark_clear(void)
{
    if (!mark_area)
        return;
    memset(mark_area, 0, RESTART_MARK_COPIES * sizeof(struct restart_mark));
    *jump_word = 0;
}

static inline uint32_t vote(uint32_t a, uint32_t b, uint32_t c)
{
    return (a & b) | (a & c) | (b & c);
}

static bool magic_known(uint32_t magic)
{
    return magic == RESTART_MARK_MAGIC || magic == RESTART_MARK_MAGIC_RC2;
}

/* RC2's steps in this layout: its looks cut to LOOKS_MAX */
static uint32_t steps_as_now(uint32_t magic, uint32_t s)
{
    if (magic != RESTART_MARK_MAGIC_RC2)
        return s;
    const uint32_t looks = (s >> 24) & 0x3f;
    return (s & 0xc0ffffffu) | ((looks > LOOKS_MAX ? LOOKS_MAX : looks) << 24);
}

/* the copies' vote whole by its sum, as a reset flips a few bits of that
   RAM; else the first copy whole */
static bool mark_find(uint32_t *s, uint32_t *t)
{
    const volatile struct restart_mark *m = mark_area;
    if (!m)
        return false;
    const uint32_t magic = vote(m[0].magic, m[1].magic, m[2].magic);
    *s = vote(m[0].steps, m[1].steps, m[2].steps);
    *t = vote(m[0].times, m[1].times, m[2].times);
    if (magic_known(magic)
        && vote(m[0].sum, m[1].sum, m[2].sum) == mark_sum(magic, *s, *t))
    {
        *s = steps_as_now(magic, *s);
        return true;
    }
    for (int i = 0; i < RESTART_MARK_COPIES; i++)
    {
        if (magic_known(m[i].magic)
            && m[i].sum == mark_sum(m[i].magic, m[i].steps, m[i].times))
        {
            *s = steps_as_now(m[i].magic, m[i].steps);
            *t = m[i].times;
            return true;
        }
    }
    return false;
}

/* the CPU's clock, as the USB thread steps: a step's wait may need it */
static uint32_t clock_bits(void)
{
#ifdef HAVE_ADJUSTABLE_CPU_FREQ
    const long f = cpu_frequency;
    const uint32_t c = f <= CPUFREQ_DEFAULT ? 0 : f <= CPUFREQ_NORMAL ? 1
                       : f <= CPUFREQ_MAX ? 2 : 3;
    return c << 30;
#else
    return 0;
#endif
}

static unsigned int now_ds(void)
{
    if (!based)
        return 0;
    const unsigned long ds = (unsigned long)(current_tick - base) / (HZ / 10);
    return ds > 0xffff ? 0xffff : ds;
}

/* a step or look: what ran past the last one is past this one now */
static void stepped(void)
{
    last_step = current_tick;
    steps &= ~LATE_FLAGS;
}

/* flag set if it is 2 s since the last step; written only if it changes */
static void late(unsigned int flag)
{
    const uint32_t f = flag << 12;
    if (active && !(steps & f) && TIME_AFTER(current_tick, last_step + 2 * HZ))
    {
        steps |= f;
        mark_write();
    }
}

static int beat_tick(struct timeout *tmo)
{
    (void)tmo;
    const int oldlevel = disable_irq_save();
    if (active && !(steps & (RESTART_F_BEAT << 12)))
    {
        steps |= RESTART_F_BEAT << 12;
        mark_write();
    }
    late(RESTART_F_TICK_ON);
    restore_irq(oldlevel);
    return active ? HZ / 2 : 0;
}

void restart_mark_alive(void)
{
    const int oldlevel = disable_irq_save();
    late(RESTART_F_THREADS_ON);
    restore_irq(oldlevel);
}

/* Interrupts off for each change: the detect's interrupt and the tick's
   timeouts mark too */
void restart_mark_begin(void)
{
    const int oldlevel = disable_irq_save();
    active = true;
    boot_record = false;
    based = false;
    steps = RESTART_UI_SESSION;
    times = 0;
    stepped();
    if (jump_word)
        *jump_word = 0;
    mark_write();
    restore_irq(oldlevel);
    timeout_register(&beat, beat_tick, HZ / 2, 0);
}

void restart_mark_base(void)
{
    const int oldlevel = disable_irq_save();
    if (active && !based)
    {
        based = true;
        base = current_tick;
    }
    restore_irq(oldlevel);
}

void restart_mark_ui(enum restart_ui step)
{
    const int oldlevel = disable_irq_save();
    if (active)
    {
        steps = (steps & ~0x3fu) | (step & 0x3f);
        times = (times & 0xffff0000u) | now_ds();
        stepped();
        mark_write();
    }
    restore_irq(oldlevel);
}

void restart_mark_usb_phase(enum restart_usb_phase phase)
{
    const int oldlevel = disable_irq_save();
    if (active)
    {
        steps = (steps & ~0xc0000fc0u) | ((phase & 0x3) << 6)
                | (RESTART_STEP_BEGUN << 8) | clock_bits();
        times = (times & 0xffffu) | (now_ds() << 16);
        stepped();
        mark_write();
    }
    restore_irq(oldlevel);
}

void restart_mark_usb_step(enum restart_usb_step step)
{
    const int oldlevel = disable_irq_save();
    if (active && S_PHASE(steps) != RESTART_USB_NONE)
    {
        steps = (steps & ~0xc0000f00u) | ((step & 0xf) << 8) | clock_bits();
        times = (times & 0xffffu) | (now_ds() << 16);
        stepped();
        mark_write();
    }
    restore_irq(oldlevel);
}

void restart_mark_flag(unsigned int flag, bool on)
{
    const int oldlevel = disable_irq_save();
    if (active)
    {
        const uint32_t f = flag_bits(flag & RESTART_F_ALL);
        const uint32_t was = steps;
        steps = on ? steps | f : steps & ~f;
        /* one set is an event, as a step is: in a long session the tick's
           and threads' flags would be up from its start */
        if (on && steps != was)
            stepped();
        if (steps != was)
            mark_write();
    }
    restore_irq(oldlevel);
}

void restart_mark_look(void)
{
    const bool out = !usb_plugged();
    const bool inserted = usb_inserted();
    const int oldlevel = disable_irq_save();
    if (active)
    {
        uint32_t looks = S_LOOKS(steps);
        if (out && looks < LOOKS_MAX)
            looks++;
        steps = (steps & ~(flag_bits(RESTART_F_LOOK_PIN_OUT
                                     | RESTART_F_LOOK_INSERTED)
                           | 0xfu << 24))
                | (out ? flag_bits(RESTART_F_LOOK_PIN_OUT) : 0)
                | (inserted ? flag_bits(RESTART_F_LOOK_INSERTED) : 0)
                | looks << 24;
        times = (times & 0xffff0000u) | now_ds();
        stepped();
        mark_write();
    }
    restore_irq(oldlevel);
}

void restart_mark_end(void)
{
    const int oldlevel = disable_irq_save();
    if (active)
    {
        active = false;
        mark_clear();
    }
    restore_irq(oldlevel);
    timeout_cancel(&beat);
}

volatile uint32_t *restart_mark_jump_word(void)
{
    return active ? jump_word : NULL;
}

static bool jump_tagged(uint32_t w)
{
    const uint32_t off = (w ^ RESTART_JUMP_TAG) & 0xff;
    return !(off & (off - 1));
}

/* the word ROLO's reset in place of the jump leaves, as jump_tagged() takes
   the jump's: a zero word passes as rarely, and the tags, each other's
   complement, are 8 bits apart */
static bool cop_reset_tagged(uint32_t w)
{
    return jump_tagged(w ^ (RESTART_JUMP_TAG ^ RESTART_JUMP_TAG_COP));
}

void restart_mark_boot_start(void)
{
    boot_usec = USEC_TIMER;
}

void restart_mark_boot(void)
{
    size_t size;
    unsigned char *spare = panic_record_spare(&size);
    if (spare && size >= RESTART_ROOM)
    {
        mark_area = (struct restart_mark *)(spare + RESTART_MARK_OFFSET);
        jump_word = (volatile uint32_t *)(spare + RESTART_JUMP_OFFSET);
    }
    uint32_t s, t;
    if (!mark_find(&s, &t))
    {
        mark_clear();
        return;
    }
    const uint32_t jumped = *jump_word;
    unsigned int jump = RESTART_JUMP_NONE;
    if (S_UI(s) == RESTART_UI_ROLO_JUMP && jump_tagged(jumped))
        jump = (uint32_t)(boot_usec - (jumped & ~0xffu)) < RESTART_JUMP_US
               ? RESTART_JUMP_THIS : RESTART_JUMP_LOST;
    else if (S_UI(s) == RESTART_UI_ROLO_JUMP && cop_reset_tagged(jumped))
        jump = RESTART_JUMP_COP_RESET;
    taken_found = true;
    taken = (struct restart_record){ S_UI(s), jump, S_PHASE(s), S_STEP(s),
                                     S_FLAGS(s), S_LOOKS(s), S_CLOCK(s),
                                     t & 0xffff, t >> 16 };
    mark_clear();
    if (jump != RESTART_JUMP_THIS)
        return; /* a reset ended that boot: nothing of this one kept */
    /* come by that jump: kept as it was, the step this boot's own, for a
       reset before it is through */
    boot_record = true;
    steps = (s & ~0x3fu & ~((uint32_t)RESTART_F_BEAT << 12) & ~LATE_FLAGS)
            | RESTART_UI_STARTED;
    times = t;
    mark_write();
}

void restart_mark_boot_step(enum restart_ui step)
{
    const int oldlevel = disable_irq_save();
    if (boot_record)
    {
        steps = (steps & ~0x3fu) | (step & 0x3f);
        mark_write();
    }
    restore_irq(oldlevel);
}

void restart_mark_boot_done(void)
{
    const int oldlevel = disable_irq_save();
    if (boot_record)
    {
        boot_record = false;
        mark_clear();
    }
    restore_irq(oldlevel);
}

bool restart_mark_taken(struct restart_record *r)
{
    if (!taken_found)
        return false;
    *r = taken;
    return true;
}
#endif /* HAVE_RESTART_MARK */
