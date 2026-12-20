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
/* Settings > Overclock's firmware side (HAVE_CPU_OVERCLOCK, the Video): the
 * fault mark a reset keeps, and on the iPod the governor of the boost's
 * clock and the switch to 100 MHz (HAVE_CPUFREQ_TURBO). apps/overclock.c has
 * the setting, its warning, its checks and what the mark does at the boot. */
#ifndef _TURBO_H_
#define _TURBO_H_

#include "config.h"
#include <stdint.h>
#include <stdbool.h>
#include "gcc_extensions.h"

#ifdef HAVE_CPU_OVERCLOCK

/** The fault mark **/

/* What ended a boot with the clock raised, or within a check, kept where a
 * reset leaves the RAM as it was: the crash record's reserve, after the
 * database's scan mark (panic_record_spare()), its last TURBO_MARK_BYTES, in
 * three copies, each with its own sum, read by a vote of the three. The next
 * boot reads it, at 80 MHz, before anything raises the clock
 * (overclock_boot()): Overclock On turns Off and is saved, the mark cleared
 * only then, or, if that save failed, once On is chosen and checked again in
 * that boot (overclock_changed()), and says so once. Nothing is written to the
 * disk by the boot that set it: the screens of a crash, a panic or a hang stop
 * the other core for good as they mark it (turbo_fault()) and keep their own
 * core, its interrupts off, in their wait for a reset, so that no thread runs
 * on; the panic's and the hang's take the drive's power off too, the crash's
 * doesn't. A failed check holds the drive's lock until its restart. */
enum turbo_fault
{
    TURBO_FAULT_NONE = 0,
    TURBO_FAULT_EXCEPTION, /* uie_show(): an abort, an undefined instruction */
    TURBO_FAULT_PANIC,     /* panicf() */
    TURBO_FAULT_HANG,      /* the hang catcher's HANG screen */
    TURBO_FAULT_PLL,       /* the PLL not locked within 2 ms, up or down */
    TURBO_FAULT_CHECK,     /* a check found an error */
    TURBO_FAULTS
};

/* the mark's flags */
#define TURBO_MARK_RAISED  0x01 /* at 100 MHz then, or in a check's slice;
                                   else within TURBO_RECENT of it */
#define TURBO_MARK_CHECK   0x02 /* in Overclock's check as it's switched On:
                                   the setting still Off, never saved On */
#define TURBO_MARK_BOOT    0x04 /* in the boot's check */
#define TURBO_MARK_TOLD    0x08 /* the check's screen said so already */

/* a fault this soon after the clock came down from 100 MHz counts too, as
   what went wrong at 100 may show only after it */
#define TURBO_RECENT (HZ)

#define TURBO_MARK_BYTES 48

/* the mark's place is there and kept by a reset: false in a boot that found
   the crash record's reserve misplaced (core_alloc.c), where Overclock then
   isn't offered */
bool turbo_mark_available(void);
/* from a crash's screen too, with interrupts off: no lock, no library */
void turbo_mark_set(unsigned int fault, unsigned int flags);
/* the mark at the boot, if the vote of its copies or one copy is whole:
   true and *fault, *flags set. Not cleared: turbo_mark_clear() does that,
   once what the mark asks is saved, or On is checked again in that boot */
bool turbo_mark_take(unsigned int *fault, unsigned int *flags);
/* the copies cleared, found or not: what a reset left of an older one is no
   mark. Only after turbo_mark_take() */
void turbo_mark_clear(void);

/* Overclock's check, running: TURBO_CHECK_ON as it's switched On,
   TURBO_CHECK_BOOT at the boot; 0 none. Set by apps/overclock.c for the
   whole check, slices and the 80 MHz between them; the fault hook marks
   TURBO_MARK_CHECK or _BOOT by it, on either core: in the shared, uncached
   data, as the COP reads it too */
#define TURBO_CHECK_ON   1
#define TURBO_CHECK_BOOT 2
extern volatile int turbo_check;

#ifdef HAVE_CPUFREQ_TURBO

/** The governor (firmware/system.c) **/

/* The boost runs at CPUFREQ_TURBO in place of CPUFREQ_MAX while none of
 * these holds is up; the clock is at most CPUFREQ_MAX while any is, and
 * comes down at once as one goes up. Set and cleared from threads only,
 * never from an interrupt, nor with interrupts off (the crash screens' draws,
 * the check's slices), where each call does nothing; but for
 * cpu_turbo_hold_locked(), a slice's, which sets the clock not at all. */
#define TURBO_HOLD_OFF      0x001 /* Overclock Off, not checked, or not for
                                     this chip */
#define TURBO_HOLD_DARK     0x002 /* the light off: dark, asleep, Hold dark */
#define TURBO_HOLD_USB      0x004 /* a cable in (usb.c) */
#define TURBO_HOLD_ATA      0x008 /* a disk command, and TURBO_ATA_DELAY
                                     after the last */
#define TURBO_HOLD_BCM_CPU  0x010 /* a frame written to the BCM by the CPU */
#define TURBO_HOLD_BCM_COP  0x020 /* or by the COP (Moving Cover) */
#define TURBO_HOLD_BCM_INIT 0x040 /* the BCM started or put to sleep */
#define TURBO_HOLD_CHECK    0x080 /* a check runs its own slices */
#define TURBO_HOLD_FAULT    0x100 /* a fault was marked: never again; and the
                                     governor (boosted_apply()) then only
                                     switches down from 100 MHz, never up,
                                     as after a lock that didn't come the
                                     stock switch to 80 would wait for one
                                     without end. The first boost and the
                                     last unboost (cpu_boost()), and the
                                     unboosted clock's changes, still set
                                     the clock themselves: after such a
                                     lock the check holds its own boost
                                     until the restart (oc_end()), so none
                                     of them comes */

#define TURBO_ATA_DELAY (HZ / 5)

void cpu_turbo_hold(unsigned int hold, bool on);
/* hold off, without raising the clock again now: as a frame's part is
   written, for the next part's own hold (lcd_send_rect()); the next call
   that looks raises it */
void cpu_turbo_hold_release_later(unsigned int hold);
/* hold on, the clock left as it is, under the frequency's lock, held, with
   interrupts off: a check's slice after a lock that didn't come, at 24 MHz
   for good (TURBO_HOLD_FAULT, apps/overclock.c) */
void cpu_turbo_hold_locked(unsigned int hold);
/* ata.c, under its lock: a command begins (true) or ends */
void cpu_turbo_ata(bool on);
/* the drive's tick (Q_STORAGE_TICK): the ATA hold let go TURBO_ATA_DELAY
   after the last command, and the clock raised again if it is due */
void cpu_turbo_poll(void);
/* the holds up now */
unsigned int cpu_turbo_holds(void);

/** The switch (firmware/target/arm/pp/turbo-pp502x.c) **/

/* the PLL's word for 100 MHz, (24 MHz x 25 / 3) / 2, and DEV_TIMING1 by
   Apple's 90 ns rule; CPUFREQ_MAX's, as set_cpu_frequency() sets them */
#define TURBO_PLL_100    0x8a121903u
#define TURBO_TIMING_100 0x00000a0au
#define TURBO_PLL_80     0x8a121403u
#define TURBO_TIMING_80  0x00000808u
#define TURBO_SOURCE_PLL 0x20007777u
/* the lock bit read from the word's write, counted only from this on (the
   bit may still be set from before, c6437185b7), and waited for at most */
#define TURBO_LOCK_WAIT_US  250
#define TURBO_LOCK_LIMIT_US 2000

struct turbo_lock
{
    uint32_t wait_us;  /* from the word's write to the switch */
    uint32_t clear_us; /* the lock bit last read clear */
    bool cleared;
};

/* To 24 MHz, the PLL set to word, its lock waited for as above, then the
   PLL as the clock with timing. false if it didn't lock: the clock stays at
   24 MHz, DEV_TIMING1 0x0303. Under the frequency's lock; interrupts off
   only for the writes of the clock's source (scale_suspend_core()), as
   set_cpu_frequency() has them, or off throughout in a check's slice.
   cpu_frequency is the caller's. In IRAM. */
bool turbo_switch(uint32_t word, uint32_t timing, struct turbo_lock *lk);

/* A check's slice above 80 MHz: from before its switch up to after its
   switch back (apps/overclock.c), with interrupts off */
extern volatile int turbo_slice;
void turbo_slice_end(void);

/* The exception's, the panic's and the hang's screens call this before
   anything else, with interrupts off. Raised now, in a check's slice,
   within TURBO_RECENT of either, or anywhere in a check (turbo_check): the
   other core suspended for good with its interrupts off, the mark set, and
   true: the caller then doesn't set the clock, which would wake that core.
   Raised or in a slice, the clock to 24 MHz without the PLL too; otherwise
   it stays as it is, at 80 MHz or less. False, nothing done, for any other
   fault. */
bool turbo_fault(unsigned int fault);

/* set_cpu_frequency()'s, for system.c: the switch to or from 100 MHz didn't
   lock, and the clock is at 80 or 24 MHz (cpu_frequency); system.c marks it
   and panics once out of the frequency's lock */
extern volatile int turbo_pll_failed;
/* that panic */
void NORETURN_ATTR turbo_pll_fault(void);

/* ata.c: the check runs its slices with no disk command under way and none
   begun until it gives this back, the drive's lock taken only if free
   (false: a command is under way); after a fault, the lock for good, so no
   other thread's write reaches the disk until the restart */
bool ata_turbo_take(void);
void ata_turbo_give(void);
void ata_turbo_hold(void);

#endif /* HAVE_CPUFREQ_TURBO */
#endif /* HAVE_CPU_OVERCLOCK */
#endif /* _TURBO_H_ */
