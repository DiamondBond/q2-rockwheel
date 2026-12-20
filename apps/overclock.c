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
/* Settings > Overclock, experimental, on the iPod Video: the boost at
 * 100 MHz in place of 80 while the screen is lit, the disk, USB and the
 * BCM's transfers at 80 still (the governor, firmware/system.c).
 *
 * On only through a red warning and a check of about 30 s that passed, the
 * music stopped for it; Off at once. While it's On, each boot checks again
 * for a second or so before anything else needs the memory. A fault at the
 * raised clock or in a check is marked where a reset keeps it (turbo.h):
 * nothing is written to the disk from that boot, and the next boot turns
 * the setting Off, saves that and says so once.
 *
 * The check is Debug > Turbo stress's of stage A at its one clock, 100 MHz,
 * as it ran 30 minutes clean on the owner's Video. The clock is raised only
 * within a slice, between two of the tick's interrupts, both cores' IRQ and
 * FIQ off: the CPU's for each slice, the COP's for a whole round of them
 * (its load) and the 80 MHz between them. A slice begins as a tick has been
 * taken; the CPU checks, interrupts off, that no USB is in, the I2C is idle
 * and the clock is at 80 MHz as set_cpu_frequency() leaves it, under the
 * frequency's lock, held to the end; turbo_switch() raises it, with its
 * bounded lock; the load runs; the same switch brings it back. A round of
 * about fifty slices runs under the drive's lock (ata_turbo_take()): no ATA
 * command under way, none begun. Between rounds, at 80 MHz, the screen is
 * drawn and every other thread runs. The load (turbo_load.c), on both
 * cores, in a buffer from buflib, the music stopped: March C- through the
 * cache, around it and over IRAM, a pseudo-random fill by either path, CRCs
 * of fills made at 80 MHz and of 256 KB of the firmware's code, memcpy() and
 * memmove(), words between the cores through IRAM; first a slice, the COP
 * idle, that times a loop in IRAM at 80 and at 100 MHz and takes the CRC of
 * the IRAM image at both, then the code's CRC.
 *
 * The simulator has no clock to raise: its check runs the CPU's load at
 * its own pace for the screens' look, RBSIM_OVERCLOCK=fail failing the
 * check as it's switched On, =boot-fail the boot's. */
#include "config.h"
#include "overclock.h"

#ifdef HAVE_CPU_OVERCLOCK

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "string-extra.h"
#include "system.h"
#include "kernel.h"
#include "thread.h"
#include "lcd.h"
#include "font.h"
#include "action.h"
#include "button.h"
#include "misc.h"
#include "audio.h"
#include "usb.h"
#include "power.h"
#include "powermgmt.h"
#include "backlight.h"
#include "core_alloc.h"
#include "buflib.h"
#include "settings.h"
#include "lang.h"
#include "language.h"
#include "list.h"
#include "menu.h"
#include "screen_access.h"
#include "statusbar-skinned.h"
#include "viewport.h"
#include "transition.h"
#include "ui_theme.h"
#include "usb_screen.h"
#include "turbo.h"
#include "turbo_load.h"

#ifdef HAVE_CPUFREQ_TURBO
#if NUM_CORES != 2
#error "Overclock's check is for the PP5022's two cores"
#endif
#define OC_NATIVE 1
#else
#define OC_NATIVE 0 /* the simulator: the screens' look */
#endif

/** The two checks **/

struct oc_kind
{
    uint32_t load_us;      /* under load at 100 MHz, to pass */
    uint32_t wall_most;    /* ticks: not as much load by then, not run */
    uint32_t round_us;     /* the slices of a round, under the drive's lock */
    size_t buf_most, buf_least;
    int check;             /* TURBO_CHECK_* */
};

/* As it's switched On, about 30 s with the screen's draws between the
   rounds, a second each; at the boot, a second or so, under the logo, in
   rounds of a quarter of a second, the other threads between them */
static const struct oc_kind oc_on =
    { 22000000, 90 * HZ, 1000000, 16 * 1024 * 1024, 4 * 1024 * 1024,
      TURBO_CHECK_ON };
static const struct oc_kind oc_at_boot =
    { 1000000, 4 * HZ, 250000, 4 * 1024 * 1024, 4 * 1024 * 1024,
      TURBO_CHECK_BOOT };

#define OC_LOOP_N          20000 /* 1 ms at 80 MHz, 4 cycles a turn */
#define OC_LOOP_PERMILLE   20    /* the loop's clock within 2 % */
#define OC_COP_ACK_US      3000
/* the slice's budget for the switch back and the COP's stop until each has
   been seen once: generous, as a tick lost costs only a late tick */
#define OC_LEAVE_GUESS_US  1000
#define OC_STOP_GUESS_US   1500
#define OC_COP_ARM_US      200000
#define OC_COP_READY_TICKS (10 * HZ)
#define OC_BATTERY_STOP    10
#define OC_COP_STACK       8192
#define OC_CODE_OFFSET     0x10000 /* past the vectors' page */
#define OC_CODE_BYTES      (256 * 1024)
/* i2c-pp.c's: a transfer under way */
#define OC_I2C_STATUS      (*(volatile unsigned char *)(0x7000c01c))
#define OC_I2C_BUSY        0x40
/* the check's last screen before the restart, or with its pass */
#define OC_FAILED_TICKS    (4 * HZ)
#define OC_PASSED_TICKS    (HZ * 3 / 2)

#define OC_BEFORE(a, b) ((long)((a) - (b)) < 0)

/** A check's state **/

enum { OC_PH_CHECK, OC_PH_CODE, OC_PH_LOAD };

static struct
{
    const struct oc_kind *kind;
    int handle;
    unsigned char *buf;
    size_t size;
    int phase;
    uint32_t leave_most;       /* the switch back, worst seen, us */
    uint32_t stop_most;        /* the COP's stop, worst seen, us */
    bool leave_seen, stop_seen;
    bool cop_made, cop_alive;
    unsigned int cop_id;
    bool disk_held;            /* the drive's lock kept, a fault's */
    bool pll_broken;           /* at 24 MHz for good: no unboost */
    uint32_t macro, go;
    uint32_t *table;
    struct tl_crc code_check;  /* the CODE phase's, the COP idle */
    const uint32_t *code;
    uint32_t code_words, code_crc;
    uint32_t *cpu_crc;         /* the CPU's fill, made after the COP's start */
    uint32_t cpu_crc_words;
    uint32_t load_us;          /* under load at 100 MHz */
    uint32_t slices, skip_disk, skip_i2c;
    long start_tick;
    uint32_t loop_khz;         /* the clock the CHECK phase's loop ran at */
} oc;

static struct tl_load oc_cpu;    /* the CPU's alone */
static struct tl_error oc_err;   /* the CPU's first */

/* Shared with the COP, in IRAM, uncached */
enum { OC_COP_NONE, OC_COP_READY, OC_COP_DONE };
static struct oc_ctl
{
    volatile uint32_t macro, macro_end, armed, parked;
    volatile uint32_t go, stop, ack;
    volatile uint32_t quit, cop_state;
    struct tl_error cop_err;
    /* the COP's layout, set before it starts */
    struct tl_load *cop_load;  /* in the buffer, the COP's alone */
    uint32_t *table;
    uint32_t *march, march_words;
    uint32_t *unc, unc_words;
    uint32_t *pattern, pattern_words;
    uint32_t *crc, crc_words;
} oc_ctl IBSS_ATTR;
static uint32_t oc_iram_cpu[256] IBSS_ATTR;
#if OC_NATIVE
static struct tl_box oc_to_cop IBSS_ATTR;
static struct tl_box oc_to_cpu IBSS_ATTR;
static struct tl_ping oc_ping IBSS_ATTR;
static uint32_t oc_iram_cop[128] IBSS_ATTR;
static struct semaphore oc_cop_sem SHAREDBSS_ATTR;
#endif

/* the setting's On came from the boot's config.cfg or a check that passed
   (overclock_apply()) */
static bool oc_allowed;
/* the boot's word to say (overclock_boot_tell()): a LANG_ id, or 0 */
static int oc_tell;

void tl_cache_commit_discard(void)
{
#if OC_NATIVE
    commit_discard_dcache();
#endif
}

/** The hardware **/

#if OC_NATIVE
extern unsigned char _iramstart[], _iramend[], _loadaddress[], _textend[];

#define OC_UNCACHED(p) UNCACHED_ADDR(p)

static inline unsigned long oc_usec(void)
{
    return USEC_TIMER;
}

/* n turns of a two-instruction loop in IRAM (SUBS, BNE: 4 cycles a turn on
   the ARM7TDMI), timed */
static uint32_t oc_loop(uint32_t n) ICODE_ATTR __attribute__((noinline));
static uint32_t oc_loop(uint32_t n)
{
    const unsigned long t0 = USEC_TIMER;
    asm volatile ("1:                  \n\t"
                  "subs   %0, %0, #1   \n\t"
                  "bne    1b           \n\t"
                  : "+r" (n) : : "cc");
    return USEC_TIMER - t0;
}

/* the IRAM image: the core's code, constants and few variables, which
   nothing changes while interrupts are off and the COP is idle */
static uint32_t oc_iram_crc(void)
{
    return tl_crc_end(tl_crc_words(oc.table, tl_crc_begin(),
                                   (const uint32_t *)_iramstart,
                                   (_iramend - _iramstart) / 4));
}

static inline bool oc_usb_in(void)
{
    return usb_plugged() || usb_inserted();
}

static inline bool oc_i2c_busy(void)
{
    return (OC_I2C_STATUS & OC_I2C_BUSY) != 0;
}

/* PP_VER2's bytes "PP50", PP_VER1's "22" or "21" (as the debug screen
   spells the chip, "PP5022C"), and the speed grade's strap: 0 or 1 */
static bool oc_chip(void)
{
    const unsigned long v2 = PP_VER2, v1 = PP_VER1;
    const unsigned long part = v1 >> 16;
    return v2 == 0x50503530ul && (part == 0x3232ul || part == 0x3231ul)
           && ((STRAP_OPT_A >> 5) & 3) <= 1;
}

static inline void oc_hold(unsigned int hold, bool on)
{
    cpu_turbo_hold(hold, on);
}

#else /* !OC_NATIVE: the simulator */

#define OC_UNCACHED(p) (p)

static inline unsigned long oc_usec(void)
{
    return (unsigned long)current_tick * (1000000 / HZ);
}

static inline bool oc_usb_in(void) { return usb_inserted(); }
static inline bool oc_chip(void) { return true; }
static inline void oc_hold(unsigned int hold, bool on)
{
    (void)hold;
    (void)on;
}
static inline bool ata_turbo_take(void) { return true; }
static inline void ata_turbo_give(void) {}
static inline void ata_turbo_hold(void) {}
#define TURBO_HOLD_OFF   0
#define TURBO_HOLD_CHECK 0
#define TURBO_HOLD_FAULT 0

/* RBSIM_OVERCLOCK's: the check that fails, "fail" as it's switched On,
   "boot-fail" the boot's */
static bool oc_sim_fails(int check)
{
    const char *e = getenv("RBSIM_OVERCLOCK");
    if (!e)
        return false;
    return check == TURBO_CHECK_ON ? !strcmp(e, "fail")
                                   : !strcmp(e, "boot-fail");
}
#endif /* OC_NATIVE */

/* 0: offered to no chip, so the row is hidden, a saved On is turned Off at
   the boot (overclock_boot()) and nothing raises the clock */
#define OC_OFFERED 0

bool overclock_offered(void)
{
    return OC_OFFERED && oc_chip() && turbo_mark_available();
}

/** The COP's side **/

#if OC_NATIVE
static void oc_cop_thread(void)
{
    struct oc_ctl *c = &oc_ctl;
    /* none of the buffer's lines left in its cache from their last user */
    commit_discard_dcache();
    /* its own table, made after that, as all it uses of the buffer */
    tl_crc_table_make(c->table);

    struct tl_load *l = c->cop_load;
    memset(l, 0, sizeof(*l));
    l->core = 1;
    l->cop = true;
    l->ping = &oc_ping;
    tl_march_init(&l->march_c, c->march, c->march_words, TL_MARCH_CACHED);
    tl_march_init(&l->march_u, OC_UNCACHED(c->unc), c->unc_words,
                  TL_MARCH_UNCACHED);
    tl_march_init(&l->march_i, oc_iram_cop, ARRAYLEN(oc_iram_cop),
                  TL_MARCH_IRAM);
    tl_pattern_init(&l->pattern, c->pattern, OC_UNCACHED(c->pattern),
                    c->pattern_words);
    /* its fill and the CRC to check it against, at 80 MHz, the clock now */
    tl_fill_random(c->crc, c->crc_words, 0x0c0ffee1u);
    const uint32_t ref = tl_crc_end(tl_crc_words(c->table, tl_crc_begin(),
                                                 c->crc, c->crc_words));
    commit_dcache(); /* for its reads around the cache */
    tl_crc_init(&l->crc, c->table, c->crc, OC_UNCACHED(c->crc),
                c->crc_words, ref, TL_CRC);
    c->cop_state = OC_COP_READY;

    while (1)
    {
        semaphore_wait(&oc_cop_sem, TIMEOUT_BLOCK);
        if (c->quit)
            break;
        /* a round: slices from go to stop, interrupts off throughout */
        const uint32_t macro = c->macro;
        const int irq = disable_interrupt_save(IRQ_FIQ_STATUS);
        uint32_t last = c->go;
        c->armed = macro;
        while (c->macro_end != macro)
        {
            const uint32_t go = c->go;
            if (go == last)
                continue;
            last = go;
            while (c->stop != go)
            {
                if (!c->cop_err.valid)
                    tl_piece(l, &c->cop_err);
            }
            c->ack = go;
        }
        restore_interrupt(irq);
        c->parked = macro;
    }
    /* none of its lines of the buffer left for the next user */
    commit_discard_dcache();
    c->cop_state = OC_COP_DONE;
}
#endif /* OC_NATIVE: the COP */

/** A slice **/

enum
{
    OC_W_OK = 0,
    OC_W_PHASE_DONE,
    OC_W_I2C,
    OC_W_USB,
    OC_W_ERROR,
    OC_W_COP,
    OC_W_PLL,
    OC_W_PLL_80,
    OC_W_CLOCK,
    OC_W_NO_TICK,
};

#if OC_NATIVE
/* After a lock that didn't come, at 24 MHz: back to 80 MHz, once more; if
   that doesn't lock either, the PLL off and 24 MHz as Rockbox sets it, for
   good. Nothing then sets the PLL again until the restart, as each stock
   switch on it waits for its lock without end: the fault's hold up at once,
   with no clock applied, so that the governor never switches up again
   (system.c's boosted_apply()), and the boost kept (oc_end()), as an
   unboost would switch to 30 MHz */
static bool oc_back_after_failure(void)
{
    struct turbo_lock lk;
    if (turbo_switch(TURBO_PLL_80, TURBO_TIMING_80, &lk))
        return true;
    set_cpu_frequency(CPUFREQ_DEFAULT); /* under the lock, held */
    cpu_turbo_hold_locked(TURBO_HOLD_FAULT);
    oc.pll_broken = true;
    return false;
}

static int oc_slice(void)
{
    const int phase = oc.phase;

    /* the edge: a tick that the slice before held back has been taken as
       interrupts came back on, before this; the next one is on time */
    const long t0 = current_tick;
    const unsigned long w0 = oc_usec();
    while (current_tick == t0)
    {
        if (oc_usec() - w0 > 3 * TL_TICK_US)
            return OC_W_NO_TICK;
    }
    const unsigned long edge = oc_usec();

    int rc = OC_W_OK;
    bool raised = false;
    const int irq = disable_interrupt_save(IRQ_FIQ_STATUS);
    if (oc_usb_in())
    {
        restore_interrupt(irq);
        return OC_W_USB;
    }
    if (oc_i2c_busy())
    {
        restore_interrupt(irq);
        return OC_W_I2C;
    }
    cpu_boost_lock();
    if (cpu_frequency != CPUFREQ_MAX || PLL_CONTROL != TURBO_PLL_80
        || CLOCK_SOURCE != TURBO_SOURCE_PLL || DEV_TIMING1 != TURBO_TIMING_80)
    {
        rc = OC_W_CLOCK;
        goto out;
    }

    uint32_t loop80 = 0, iram80 = 0;
    if (phase == OC_PH_CHECK)
    {
        iram80 = oc_iram_crc();
        loop80 = oc_loop(OC_LOOP_N);
    }

    /* from here to the clock's return, an exception's, a panic's or a
       hang's screen drops it to 24 MHz first and marks the fault
       (turbo_fault()) */
    turbo_slice = 1;
    raised = true;
    struct turbo_lock up;
    if (!turbo_switch(TURBO_PLL_100, TURBO_TIMING_100, &up))
    {
        rc = oc_back_after_failure() ? OC_W_PLL : OC_W_PLL_80;
        goto out;
    }

    const unsigned long in = oc_usec();
    const uint32_t leave = oc.leave_seen ? oc.leave_most : OC_LEAVE_GUESS_US;
    const uint32_t stop = phase != OC_PH_LOAD ? 0
                        : oc.stop_seen ? oc.stop_most : OC_STOP_GUESS_US;
    const unsigned long load_end = edge + tl_load_us(leave, stop);

    if (phase == OC_PH_CHECK)
    {
        const uint32_t loop = oc_loop(OC_LOOP_N);
        const uint32_t iram = oc_iram_crc();
        oc.loop_khz = loop ? (uint32_t)((uint64_t)80000 * loop80 / loop) : 0;
        const uint32_t want = 100000;
        const uint32_t off = oc.loop_khz > want ? oc.loop_khz - want
                                                : want - oc.loop_khz;
        if (iram != iram80)
        {
            tl_error_set(&oc_err, TL_CRC_IRAM, 0, 0, iram80, iram, 0);
            rc = OC_W_ERROR;
        }
        else if (off * 1000 > want * OC_LOOP_PERMILLE)
        {
            tl_error_set(&oc_err, TL_LOOP, 0, 0, want, oc.loop_khz, loop);
            rc = OC_W_ERROR;
        }
        else
            rc = OC_W_PHASE_DONE;
    }
    else if (phase == OC_PH_CODE)
    {
        rc = oc.code_words ? OC_W_OK : OC_W_PHASE_DONE;
        while (rc == OC_W_OK && OC_BEFORE(oc_usec(), load_end))
        {
            const int r = tl_crc_run(&oc.code_check, 1024, &oc_err, 0);
            if (r == TL_FAIL)
                rc = OC_W_ERROR;
            else if (r == TL_PASS_DONE)
                rc = OC_W_PHASE_DONE;
        }
    }
    else
    {
        oc_ctl.go = ++oc.go;
        while (OC_BEFORE(oc_usec(), load_end))
        {
            if (!tl_piece(&oc_cpu, &oc_err) || oc_ctl.cop_err.valid)
            {
                rc = OC_W_ERROR;
                break;
            }
        }
        const unsigned long s0 = oc_usec();
        oc_ctl.stop = oc.go;
        bool acked = true;
        while (oc_ctl.ack != oc.go)
        {
            if (oc_usec() - s0 > OC_COP_ACK_US)
            {
                acked = false;
                break;
            }
        }
        const uint32_t stop_us = oc_usec() - s0;
        if (!acked)
        {
            oc.cop_alive = false;
            if (rc == OC_W_OK)
                rc = OC_W_COP;
        }
        else
        {
            if (stop_us > oc.stop_most)
                oc.stop_most = stop_us;
            oc.stop_seen = true;
        }
        oc.load_us += oc_usec() - in;
    }

    struct turbo_lock down;
    if (!turbo_switch(TURBO_PLL_80, TURBO_TIMING_80, &down))
    {
        rc = oc_back_after_failure() ? OC_W_PLL : OC_W_PLL_80;
        goto out;
    }
    if (down.wait_us > oc.leave_most)
        oc.leave_most = MIN(down.wait_us, (uint32_t)TURBO_LOCK_LIMIT_US);
    oc.leave_seen = true;

out:
    if (raised)
        turbo_slice_end(); /* at 80 MHz, or 24 after a lock that didn't come */
    cpu_boost_unlock();
    restore_interrupt(irq);
    return rc;
}

#else /* !OC_NATIVE */

/* the simulator's: the CPU's load a while each tick, counted as a slice
   on the iPod counts it; the error RBSIM_OVERCLOCK asks for at 40 % */
static int oc_slice(void)
{
    const long t0 = current_tick;
    while (current_tick == t0)
        yield();
    if (oc.phase != OC_PH_LOAD)
        return OC_W_PHASE_DONE;
    if (oc_sim_fails(oc.kind->check) && oc.load_us >= oc.kind->load_us / 5 * 2)
    {
        struct tl_march *m = &oc_cpu.march_c;
        if (m->words)
            m->base[(m->pos + 64) % m->words] ^= 0x100;
    }
    for (int n = 0; n < 200; n++)
    {
        if (!tl_piece(&oc_cpu, &oc_err))
            return OC_W_ERROR;
    }
    oc.load_us += 8000; /* as a slice of 16 ms at the iPod's two ticks */
    return OC_W_OK;
}
#endif /* OC_NATIVE */

/** A round of slices, under the drive's lock **/

#if OC_NATIVE
static int oc_park_cop(int why)
{
    oc_ctl.macro_end = oc.macro;
    const unsigned long p0 = oc_usec();
    while (oc_ctl.parked != oc.macro)
    {
        if (oc_usec() - p0 > OC_COP_ARM_US)
        {
            oc.cop_alive = false;
            /* an end without an error becomes the COP's: it may still run
               the load, in the buffer */
            return tl_end_taints(why) ? why : TL_END_COP;
        }
    }
    return why;
}
#endif /* OC_NATIVE */

static int oc_round(void)
{
    int why = TL_END_NONE;

    if (!ata_turbo_take())
    {
        oc.skip_disk++; /* a command is under way: the next round */
        return TL_END_NONE;
    }
#if OC_NATIVE
    const bool cop = oc.phase == OC_PH_LOAD;
    if (cop)
    {
        oc_ctl.macro = ++oc.macro;
        semaphore_release(&oc_cop_sem);
        const unsigned long a0 = oc_usec();
        while (oc_ctl.armed != oc.macro)
        {
            if (oc_usec() - a0 > OC_COP_ARM_US)
            {
                oc.cop_alive = false;
                oc.disk_held = true; /* kept: the end is a fault */
                return TL_END_COP;
            }
        }
    }
#endif

    const unsigned long r0 = oc_usec();
    bool phase_changed = false;
    while (why == TL_END_NONE && !phase_changed
           && OC_BEFORE(oc_usec(), r0 + oc.kind->round_us))
    {
        const int rc = oc_slice();
        oc.slices++;
        switch (rc)
        {
        case OC_W_OK:
            break;
        case OC_W_PHASE_DONE:
            if (oc.phase == OC_PH_CHECK)
                oc.phase = OC_PH_CODE;
            else if (oc.phase == OC_PH_CODE)
            {
                /* the COP comes in at the next round */
                oc.phase = OC_PH_LOAD;
                phase_changed = true;
            }
            break;
        case OC_W_I2C:
            oc.skip_i2c++;
            break;
        case OC_W_USB:     why = TL_END_USB; break;
        case OC_W_ERROR:   why = TL_END_ERROR; break;
        case OC_W_COP:     why = TL_END_COP; break;
        case OC_W_PLL:     why = TL_END_PLL; break;
        case OC_W_PLL_80:  why = TL_END_PLL_80; break;
        case OC_W_CLOCK:   why = TL_END_CLOCK; break;
        default:           why = TL_END_TICK; break;
        }
        if (oc.load_us >= oc.kind->load_us)
            break;
    }

#if OC_NATIVE
    if (cop && oc.cop_alive)
        why = oc_park_cop(why);
#endif
    /* After a fault, the drive's lock stays taken until the restart, before
       any other thread runs again: none of the RAM a slice may have spoilt
       reaches the disk */
    if (tl_end_taints(why))
        oc.disk_held = true;
    else
        ata_turbo_give();

    if (why == TL_END_NONE && oc.load_us >= oc.kind->load_us)
        why = TL_END_PASSED;
    return why;
}

/** Start and end **/

static unsigned char *oc_align(unsigned char *p)
{
    return (unsigned char *)(((uintptr_t)p + 63) & ~(uintptr_t)63);
}

/* the buffer laid out: the COP's stack first */
static void oc_setup(void)
{
    unsigned char *p = oc_align(oc.buf);
    unsigned char *const end = oc.buf + oc.size;

    /* none of its lines left in the CPU's cache from their last user */
    tl_cache_commit_discard();

    p += OC_COP_STACK;
    oc.table = (uint32_t *)p;
    p = oc_align(p + 256 * sizeof(uint32_t));
    uint32_t *cop_table = (uint32_t *)p;
    p = oc_align(p + 256 * sizeof(uint32_t));
    struct tl_load *cop_load = (struct tl_load *)p;
    p = oc_align(p + sizeof(struct tl_load));
    uint8_t *copy_dst = p;
    p = oc_align(p + TL_COPY_DST_BYTES);

    /* 32 parts of the rest: 31 used, 512 KB each with 16 MB */
    const uint32_t part = ((uint32_t)(end - p) / 32) & ~63u;
    uint32_t *cpu_march = (uint32_t *)p;   p += 8 * part;
    uint32_t *cpu_unc = (uint32_t *)p;     p += 1 * part;
    uint32_t *cpu_pattern = (uint32_t *)p; p += 3 * part;
    uint32_t *cpu_crc = (uint32_t *)p;     p += 4 * part;
    uint32_t *cop_march = (uint32_t *)p;   p += 8 * part;
    uint32_t *cop_unc = (uint32_t *)p;     p += 1 * part;
    uint32_t *cop_pattern = (uint32_t *)p; p += 2 * part;
    uint32_t *cop_crc = (uint32_t *)p;
    const uint32_t words = part / 4;

    oc.cpu_crc = cpu_crc;
    oc.cpu_crc_words = 4 * words;

    memset(&oc_cpu, 0, sizeof(oc_cpu));
    memset(&oc_err, 0, sizeof(oc_err));
    oc_cpu.core = 0;
    tl_march_init(&oc_cpu.march_c, cpu_march, 8 * words, TL_MARCH_CACHED);
    tl_march_init(&oc_cpu.march_u, OC_UNCACHED(cpu_unc), words,
                  TL_MARCH_UNCACHED);
    tl_march_init(&oc_cpu.march_i, oc_iram_cpu, ARRAYLEN(oc_iram_cpu),
                  TL_MARCH_IRAM);
    tl_pattern_init(&oc_cpu.pattern, cpu_pattern, OC_UNCACHED(cpu_pattern),
                    3 * words);
    tl_copy_init(&oc_cpu.copy, (const uint8_t *)cpu_crc, 16 * words,
                 copy_dst);

    memset(&oc_ctl, 0, sizeof(oc_ctl));
    oc_ctl.cop_load = cop_load;
    oc_ctl.table = cop_table;
    oc_ctl.march = cop_march;
    oc_ctl.march_words = 8 * words;
    oc_ctl.unc = cop_unc;
    oc_ctl.unc_words = words;
    oc_ctl.pattern = cop_pattern;
    oc_ctl.pattern_words = 2 * words;
    oc_ctl.crc = cop_crc;
    oc_ctl.crc_words = 4 * words;
#if OC_NATIVE
    tl_ping_init(&oc_ping, &oc_to_cop, &oc_to_cpu);
    oc_cpu.ping = &oc_ping;
#endif
}

/* The CPU's table, its fill and the CRCs to check against, at 80 MHz, made
   once the COP has started: its first commit_discard_dcache() may write
   back lines a last user of the buffer left in its cache, before these, not
   over them. Each core has its own table. */
static void oc_setup_fill(void)
{
    tl_crc_table_make(oc.table);
    tl_fill_random(oc.cpu_crc, oc.cpu_crc_words, 0x5eed1234u);
    const uint32_t crc_ref = tl_crc_end(tl_crc_words(oc.table, tl_crc_begin(),
                                                     oc.cpu_crc,
                                                     oc.cpu_crc_words));
#if OC_NATIVE
    oc.code = (const uint32_t *)(_loadaddress + OC_CODE_OFFSET);
    uint32_t code_bytes = OC_CODE_BYTES;
    if (_textend < (const unsigned char *)oc.code + code_bytes)
        code_bytes = _textend - (const unsigned char *)oc.code;
    oc.code_words = code_bytes / 4;
#else
    oc.code = NULL;
    oc.code_words = 0;
#endif
    oc.code_crc = oc.code_words
        ? tl_crc_end(tl_crc_words(oc.table, tl_crc_begin(), oc.code,
                                  oc.code_words))
        : 0;
    tl_crc_init(&oc_cpu.crc, oc.table, oc.cpu_crc, OC_UNCACHED(oc.cpu_crc),
                oc.cpu_crc_words, crc_ref, TL_CRC);
    tl_crc_init(&oc_cpu.crc_code, oc.table, oc.code, OC_UNCACHED(oc.code),
                oc.code_words, oc.code_crc, TL_CRC_CODE);
    tl_crc_init(&oc.code_check, oc.table, oc.code, OC_UNCACHED(oc.code),
                oc.code_words, oc.code_crc, TL_CRC_CODE);
    /* the fill in memory for the reads around the cache */
#if OC_NATIVE
    commit_dcache();
#endif
}

/* TL_END_NONE begun, the boost up and the check's hold on; or why not */
static int oc_start(const struct oc_kind *kind)
{
    memset(&oc, 0, sizeof(oc));
    oc.kind = kind;
    int handle = -1;
    size_t size;
    for (size = kind->buf_most; size >= kind->buf_least; size /= 2)
    {
        handle = core_alloc_ex(size, &buflib_ops_locked);
        if (handle > 0)
            break;
    }
    if (handle <= 0)
        return TL_END_NO_START;
    oc.handle = handle;
    oc.buf = core_get_data(handle);
    oc.size = size;
    oc.start_tick = current_tick;

    /* a fault from now on is the check's, its 80 MHz between the slices
       too (turbo_fault()) */
    turbo_check = kind->check;
    /* the governor at 80 MHz meanwhile: the slices raise it themselves */
    oc_hold(TURBO_HOLD_CHECK, true);
    cpu_boost(true); /* 80 MHz between the slices, and for the setup */
    oc_setup();

#if OC_NATIVE
    semaphore_init(&oc_cop_sem, 1, 0);
    unsigned char *cop_stack = oc_align(oc.buf);
    oc.cop_id = create_thread(oc_cop_thread, cop_stack, OC_COP_STACK, 0,
                              "overclock" IF_PRIO(, PRIORITY_USER_INTERFACE)
                              IF_COP(, COP));
    if (oc.cop_id == 0)
    {
        cpu_boost(false);
        oc_hold(TURBO_HOLD_CHECK, false);
        turbo_check = 0;
        core_free(handle);
        oc.handle = 0;
        return TL_END_NO_START;
    }
    oc.cop_made = true;
    oc.cop_alive = true;
    const long t = current_tick;
    while (oc_ctl.cop_state != OC_COP_READY)
    {
        /* it may still go on in the buffer: never given back */
        if (TIME_AFTER(current_tick, t + OC_COP_READY_TICKS))
        {
            oc.cop_alive = false;
            return TL_END_COP;
        }
        sleep(1);
    }
#endif
    oc_setup_fill();
    oc.phase = OC_PH_CHECK;
    return TL_END_NONE;
}

/* the check ended for why: the COP stopped, the memory given back, the
   boost down; why as it ends */
static int oc_end(int why)
{
#if OC_NATIVE
    if (oc.cop_made && oc.cop_alive)
    {
        oc_ctl.quit = 1;
        semaphore_release(&oc_cop_sem);
        const long t = current_tick;
        while (oc_ctl.cop_state != OC_COP_DONE
               && !TIME_AFTER(current_tick, t + 2 * HZ))
            sleep(1);
        if (oc_ctl.cop_state == OC_COP_DONE)
            thread_wait(oc.cop_id);
        else
            oc.cop_alive = false;
    }
#endif
    /* the COP didn't stop when told: an error, not a stop */
    if (oc.cop_made && !oc.cop_alive && !tl_end_taints(why))
        why = TL_END_COP;

    tl_cache_commit_discard();
    /* the COP may still use it otherwise */
    if (!oc.cop_made || oc.cop_alive)
    {
        core_free(oc.handle);
        oc.handle = 0;
    }
    if (!oc.pll_broken)
    {
        cpu_boost(false);
    }
    /* a fault keeps them both up until the restart */
    if (!tl_end_taints(why))
    {
        oc_hold(TURBO_HOLD_CHECK, false);
        turbo_check = 0;
    }
    return why;
}

/* between rounds, at 80 MHz: what stops the check, no error found */
static int oc_conditions(void)
{
    if (audio_status())
        return TL_END_MUSIC;
    if (oc_usb_in())
        return TL_END_USB;
    /* the On check's 30 s: the boot's second runs before the power thread
       may have measured the battery (percent_now 0 until then) */
    const int pct = battery_level();
    if (oc.kind->check == TURBO_CHECK_ON && pct >= 0 && pct < OC_BATTERY_STOP
        && !(power_input_status() & POWER_INPUT_MAIN_CHARGER))
        return TL_END_BATTERY;
    /* rounds that couldn't run, the disk busy throughout: not run */
    if (TIME_AFTER(current_tick, oc.start_tick + (long)oc.kind->wall_most))
        return TL_END_NO_START;
    return TL_END_NONE;
}

/* the share of the load done, 0..100 */
static int oc_percent(void)
{
    return (int)MIN(oc.load_us / 1000 * 100 / (oc.kind->load_us / 1000), 100u);
}

/* A fault, marked for the next boot, which turns the setting Off: the
   drive's lock kept, so that no other thread's write reaches the disk, the
   clock held at 80 MHz, and a restart. words, if not NULL, as the check's
   screen's for a while first: the mark then says so (TURBO_MARK_TOLD) */
static void NORETURN_ATTR oc_fault_restart(int why, const char *words,
                                           int percent)
{
    const unsigned int fault = why == TL_END_PLL || why == TL_END_PLL_80
                               ? TURBO_FAULT_PLL : TURBO_FAULT_CHECK;
    turbo_mark_set(fault, oc.kind->check == TURBO_CHECK_ON ? TURBO_MARK_CHECK
                                                           : TURBO_MARK_BOOT);
    if (!oc.disk_held)
    {
        ata_turbo_hold();
        oc.disk_held = true;
    }
    oc_hold(TURBO_HOLD_FAULT, true);
    if (words)
    {
        backlight_on();
        library_screen_show(words, "", percent, 0, 0);
        turbo_mark_set(fault, TURBO_MARK_TOLD);
        /* nothing answered: a button, USB, a power-off */
        sleep(OC_FAILED_TICKS);
    }
    system_reboot();
    while (1);
}

/** The boot **/

void overclock_boot(void)
{
    unsigned int fault = 0, flags = 0;
    const bool found = turbo_mark_take(&fault, &flags);
    const int word = tl_boot_mark(found, flags & TURBO_MARK_CHECK,
                                  flags & TURBO_MARK_TOLD,
                                  &global_settings.overclock);
    bool saved = true;
    switch (word)
    {
    case TL_BOOT_TURNED_OFF:
        /* Off on the disk now, in this thread, and the mark cleared only
           then: a reset before finds it again and turns Overclock Off
           again. A save that failed is tried again at the disk's idle,
           and the mark kept for the next boot, or until a check passes for
           On in this one (overclock_changed()) */
        saved = settings_save_now();
        if (!saved)
            settings_save();
        oc_tell = LANG_OVERCLOCK_TURNED_OFF;
        break;
    case TL_BOOT_FAILED:
        oc_tell = LANG_OVERCLOCK_FAILED;
        break;
    default:
        break;
    }
    if (tl_boot_clears(word, saved))
        turbo_mark_clear();
    if (!global_settings.overclock)
        return;
    /* a config.cfg of another iPod's, or the mark's place lost: Off */
    if (!overclock_offered())
    {
        global_settings.overclock = false;
        settings_save();
        return;
    }
    oc_allowed = true;
    int why = oc_start(&oc_at_boot);
    /* TL_END_COP: begun, its COP not ready */
    const bool begun = why != TL_END_NO_START;
    if (why == TL_END_NONE)
    {
        while ((why = oc_conditions()) == TL_END_NONE
               && (why = oc_round()) == TL_END_NONE)
            sleep(0); /* the other threads, between the rounds */
    }
    if (begun)
        why = oc_end(why);
#if !OC_NATIVE
    if (why == TL_END_PASSED && oc_sim_fails(TURBO_CHECK_BOOT))
        why = TL_END_ERROR;
#endif
    switch (tl_end_outcome(why))
    {
    case TL_OUT_PASSED:
        oc_hold(TURBO_HOLD_OFF, false);
        break;
    case TL_OUT_FAULT:
        oc_fault_restart(why, NULL, 0);
        break;
    default:
        /* USB in, the disk busy, no memory: On, at 80 MHz this boot */
        break;
    }
}

/** The screens **/

#ifdef UI_220X176
#define OC_EDGE 6   /* the texts from the screen's sides */
#else
#define OC_EDGE 10
#endif

static struct viewport oc_vp;
static bool oc_was_wide;

/* a page under the status bar, its title Overclock's, the whole width the
   theme's, as Volume Limit's */
static void oc_page_begin(void)
{
    oc_was_wide = menu_wide();
    if (!oc_was_wide)
        menu_set_wide(true);
    sb_set_persistent_title(str(LANG_OVERCLOCK), Icon_NOICON, SCREEN_MAIN);
    viewportmanager_theme_enable(SCREEN_MAIN, true, &oc_vp);
    /* its lines placed here, from the text's side: right to left kept */
    oc_vp.flags &= ~VP_FLAG_ALIGN_CENTER;
}

static void oc_page_end(void)
{
    viewportmanager_theme_undo(SCREEN_MAIN, false);
    if (!oc_was_wide)
        menu_set_wide(false);
}

/* text's lines in font as wide as width at most, broken between words */
static int oc_lines(const char *text, int font, int width)
{
    int n = 0;
    for (const char *p = text; *p;)
    {
        const char *end = list_line_end(p, font, width);
        if (end <= p)
            break;
        n++;
        p = end;
        while (*p == ' ')
            p++;
    }
    return n;
}

/* them drawn from y, from the text's side (the viewport right to left in
   Arabic and Hebrew), or each in the middle; the y after them */
static int oc_put_lines(const char *text, int font, int y, unsigned colour,
                        bool middle)
{
    struct screen *display = &screens[SCREEN_MAIN];
    const int width = oc_vp.width - 2 * OC_EDGE;
    const int h = font_get(font)->height;
    char line[MAX_PATH];
    oc_vp.font = font;
    display->set_drawmode(DRMODE_FG);
    display->set_foreground(colour);
    for (const char *p = text; *p && y < oc_vp.height;)
    {
        const char *end = list_line_end(p, font, width);
        if (end <= p)
            break;
        strlcpy(line, p, MIN((size_t)(end - p) + 1, sizeof(line)));
        int w = 0;
        font_getstringsize((const unsigned char *)line, &w, NULL, font);
        /* from the right in a viewport right to left, as the lcd lays it */
        display->putsxy(middle ? (width - w) / 2 + OC_EDGE : OC_EDGE, y,
                        (const unsigned char *)line);
        y += h;
        p = end;
        while (*p == ' ')
            p++;
    }
    display->set_drawmode(DRMODE_SOLID);
    return y;
}

/* The warning, in red, and the keys under it, as the page's middle: in the
   list's font, or the hints' if that is too tall for the page */
static void oc_warning_draw(void)
{
    struct screen *display = &screens[SCREEN_MAIN];
    display->set_viewport(&oc_vp);
    display->clear_viewport();
    const char *warning = str(LANG_OVERCLOCK_WARNING);
    const char *keys = str(LANG_OVERCLOCK_WARNING_KEYS);
    const int width = oc_vp.width - 2 * OC_EDGE;
    int font = display->getuifont();
    int h = font_get(font)->height;
    int height = (oc_lines(warning, font, width) + oc_lines(keys, font, width))
                 * h + h / 2;
    if (height > oc_vp.height - 2 * OC_EDGE)
    {
        const int hint = font_find(ui_font_file(UI_FONT_HINT));
        if (hint >= 0)
        {
            font = hint;
            h = font_get(font)->height;
            height = (oc_lines(warning, font, width)
                      + oc_lines(keys, font, width)) * h + h / 2;
        }
    }
    int y = MAX((oc_vp.height - height) / 2, 0);
    y = oc_put_lines(warning, font, y, ui_theme_warning(ui_theme_dark()),
                     false);
    oc_put_lines(keys, font, y + h / 2, ui_colour(UI_COLOUR_TEXT), false);
    display->update_viewport();
    display->set_viewport(NULL);
}

/* Select goes on: true; Menu, USB or another event: false */
static bool oc_warning(void)
{
    transition_begin(TRANSITION_FORWARD);
    oc_page_begin();
    bool redraw = true;
    int ret = -1;
    while (ret < 0)
    {
        if (redraw)
            oc_warning_draw();
        redraw = false;
        const int action = get_action(CONTEXT_STD, HZ / 2);
        switch (action)
        {
        case ACTION_STD_OK:
            ret = 1;
            break;
        case ACTION_STD_CANCEL:
            transition_begin(TRANSITION_BACK);
            ret = 0;
            break;
        case ACTION_REDRAW:
            redraw = true;
            break;
        default:
            if (IS_SYSEVENT(action))
            {
                ret = 0;
                oc_page_end();
                default_event_handler(action);
                return false;
            }
            break;
        }
    }
    oc_page_end();
    return ret == 1;
}

/* The check as it's switched On, the music stopped, on Updating Library's
   screen as Use Sort Fields' Sorting Library is: its end */
static int oc_check_screen(void)
{
    const char *words = str(LANG_OVERCLOCK_CHECKING);
    FOR_NB_SCREENS(i)
        viewportmanager_theme_enable(i, false, NULL);
    backlight_on();
    backlight_keep_on(true);
    library_screen_show(words, "", 0, 0, 0);
    long event = 0;
    int why = oc_start(&oc_on);
    const bool begun = why != TL_END_NO_START;
    int percent = 0;
    while (why == TL_END_NONE)
    {
        const int action = get_action(CONTEXT_STD, HZ / 50);
        if (action == ACTION_STD_CANCEL)
            why = TL_END_USER;
        else if (IS_SYSEVENT(action) && event_waits_for_operation(action))
        {
            why = action == SYS_USB_CONNECTED ? TL_END_USB : TL_END_EVENT;
            event = action;
        }
        else
        {
            /* another event answered at once, as the screen goes on */
            if (IS_SYSEVENT(action))
                default_event_handler(action);
            why = oc_conditions();
        }
        if (why == TL_END_NONE)
            why = oc_round();
        const int now = oc_percent();
        if (now != percent)
            library_screen_bar(percent = now);
        library_screen_turn();
    }
    if (begun)
        why = oc_end(why);
    const int outcome = tl_end_outcome(why);
    if (outcome == TL_OUT_FAULT)
        oc_fault_restart(why, str(LANG_OVERCLOCK_FAILED), percent);
    if (outcome == TL_OUT_PASSED)
    {
        library_screen_bar(100);
        library_screen_count(str(LANG_OVERCLOCK_PASSED));
        sleep(OC_PASSED_TICKS);
    }
    /* the presses made under it are its own, not for the list under it */
    button_clear_pressed();
    lcd_set_background(UI_SETTINGS_GROUND);
    lcd_set_foreground(UI_SETTINGS_TEXT);
    lcd_clear_display();
    FOR_NB_SCREENS(i)
        viewportmanager_theme_undo(i, true);
    backlight_keep_on(false);
    if (event)
        default_event_handler(event);
    return why;
}

void overclock_changed(bool on)
{
    /* a .cfg's line, read at the boot or loaded: its loader keeps it, or
       turns it Off (settings_load_config()), and settings_apply() holds the
       clock by it */
    if (settings_loading_config())
        return;
    if (!on)
    {
        /* at 80 MHz at once */
        oc_allowed = false;
        oc_hold(TURBO_HOLD_OFF, true);
        return;
    }
    /* On already: an apply shortcut's string_to_cfg() calls this whatever
       the value was */
    if (oc_allowed)
        return;
    /* Off until the check has passed: never saved On before */
    global_settings.overclock = false;
    if (!overclock_offered() || !oc_warning())
        return;
    if (audio_status())
        audio_stop();
    if (oc_check_screen() != TL_END_PASSED)
        return;
    global_settings.overclock = true;
    oc_allowed = true;
    /* A mark this boot kept, as its save of Off failed (overclock_boot()),
       is over now that On is chosen and checked again: left, a reset would
       turn it Off again "after a fault". Kept until here, not cleared as
       the check starts, so that a check left or failed leaves it for the
       next boot as before. A fault from now on marks afresh */
    turbo_mark_clear();
    settings_save();
    oc_hold(TURBO_HOLD_OFF, false);
}

void overclock_apply(void)
{
    if (global_settings.overclock && oc_allowed)
        return;
    global_settings.overclock = false;
    oc_allowed = false;
    oc_hold(TURBO_HOLD_OFF, true);
}

void overclock_boot_tell(void)
{
    const int lang = oc_tell;
    oc_tell = 0;
    if (!lang)
        return;
    struct screen *display = &screens[SCREEN_MAIN];
    oc_page_begin();
    bool redraw = true;
    bool done = false;
    while (!done)
    {
        if (redraw)
        {
            display->set_viewport(&oc_vp);
            display->clear_viewport();
            const int font = display->getuifont();
            const int h = font_get(font)->height;
            const int width = oc_vp.width - 2 * OC_EDGE;
            const int lines = oc_lines(str(lang), font, width);
            oc_put_lines(str(lang), font, MAX((oc_vp.height - lines * h) / 2, 0),
                         ui_colour(UI_COLOUR_TEXT), true);
            display->update_viewport();
            display->set_viewport(NULL);
        }
        redraw = false;
        /* until any button but the wheel's */
        const int action = get_action(CONTEXT_STD, HZ / 2);
        switch (action)
        {
        case ACTION_STD_OK:
        case ACTION_STD_CANCEL:
        case ACTION_STD_MENU:
        case ACTION_STD_CONTEXT:
            done = true;
            break;
        case ACTION_REDRAW:
            redraw = true;
            break;
        default:
            /* The system's events answered and the page kept, drawn again
               for whatever the answer drew: those of the boot, as the
               headphones' or the charger's plug and the battery's level,
               would otherwise end it before it was read. An answer of
               SYS_USB_CONNECTED ends it, as it ends the screens that pass
               their events on. A USB session gives it: its screen came
               over the page, and the work after it runs under the screen
               next. So do the charge-only screen (SYS_USB_CHARGE_HOST),
               which came over the page too, and the work after an earlier
               session (SYS_USB_AFTER) when the screen is to be drawn
               again, as after the library's screen came over it: that
               work has run under the page itself. */
            if (IS_SYSEVENT(action))
            {
                if (default_event_handler(action) == SYS_USB_CONNECTED)
                    done = true;
                else
                    redraw = true;
            }
            break;
        }
    }
    oc_page_end();
}

#endif /* HAVE_CPU_OVERCLOCK */
