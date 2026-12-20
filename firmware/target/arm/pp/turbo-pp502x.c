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
/* Settings > Overclock's clock on the PP5022 (turbo.h), #included by
 * system-pp502x.c after scale_suspend_core(), for set_cpu_frequency().
 *
 * 100 MHz is the PLL at (24 MHz x 25 / 3) / 2, DEV_TIMING1 0x0a0a by Apple's
 * 90 ns rule, as Debug > Turbo stress ran it on the owner's Video for 30
 * minutes without an error, with 116 MHz the first to fail. The switch to it
 * and back, and from it to 30 MHz, goes through 24 MHz as CPUFREQ_MAX's
 * does, but its lock is bounded: the lock bit is counted only from 250 us
 * after the word's write, as it may still be set from the last lock
 * (c6437185b7), and waited for 2 ms at most. A lock that doesn't come leaves
 * the clock at 80 MHz, or at 24 without the PLL if 80 doesn't lock either,
 * and system.c then panics, the fault marked (turbo_pll_fault()). The other
 * switches of set_cpu_frequency() are as they were. */

#include "turbo.h"
#include "panic.h"

/* in a check's slice, apps/overclock.c's */
volatile int turbo_slice IBSS_ATTR;
/* from before the switch up to after the switch down, set_cpu_frequency()'s */
static volatile int turbo_up IBSS_ATTR;
/* when the clock last came down from above 80 MHz, if it ever did */
static volatile long turbo_left_tick IBSS_ATTR;
static volatile int turbo_left_valid IBSS_ATTR;
volatile int turbo_pll_failed SHAREDBSS_ATTR;
static uint32_t turbo_failed_us SHAREDBSS_ATTR;

bool turbo_switch(uint32_t word, uint32_t timing, struct turbo_lock *lk)
    ICODE_ATTR __attribute__((noinline));
bool turbo_switch(uint32_t word, uint32_t timing, struct turbo_lock *lk)
{
    DEV_INIT2    |= INIT_PLL;    /* enable PLL power */
    PLL_CONTROL  |= 0x88000000;  /* enable PLL */
    scale_suspend_core(true);
    CLOCK_SOURCE  = 0x20002222;  /* source #2: 24 MHz */
    DEV_TIMING1   = 0x00000303;
    scale_suspend_core(false);
    PLL_CONTROL   = word;
    const unsigned long start = USEC_TIMER;
    unsigned long now;
    bool cleared = false;
    unsigned long clear_us = 0;
    while (1)
    {
        const bool locked = (PLL_STATUS & 0x80000000) != 0;
        now = USEC_TIMER - start;
        if (!locked)
        {
            cleared = true;
            clear_us = now;
        }
        else if (now >= TURBO_LOCK_WAIT_US)
            break;
        if (now >= TURBO_LOCK_LIMIT_US)
        {
            lk->wait_us = now;
            lk->clear_us = clear_us;
            lk->cleared = cleared;
            return false;
        }
    }
    lk->wait_us = now;
    lk->clear_us = clear_us;
    lk->cleared = cleared;
    scale_suspend_core(true);
    DEV_TIMING1   = timing;
    CLOCK_SOURCE  = TURBO_SOURCE_PLL; /* source #2: PLL */
    scale_suspend_core(false);
    return true;
}

static void turbo_left(void)
{
    turbo_left_tick = current_tick;
    turbo_left_valid = 1;
    turbo_up = 0;
}

void turbo_slice_end(void)
{
    turbo_left();
    turbo_slice = 0;
}

/* at 24 MHz after a lock that didn't come: the PLL off, as the default
   branch of set_cpu_frequency() leaves it */
static void turbo_crystal(void)
{
    cpu_frequency = CPUFREQ_DEFAULT;
    PLL_CONTROL  |=  0x08000000;
    scale_suspend_core(true);
    CLOCK_SOURCE  =  0x20002222; /* source #2: 24 MHz */
    DEV_TIMING1   =  0x00000303;
    scale_suspend_core(false);
    PLL_CONTROL  &= ~0x80000000; /* disable PLL */
    DEV_INIT2    &= ~INIT_PLL;   /* disable PLL power */
}

/* set_cpu_frequency()'s switch to 100 MHz, and from it to 80 or 30: true
   if it did it, false for the others, whose own branch then runs */
static bool turbo_frequency(long frequency)
{
    struct turbo_lock lk;
    if (frequency == CPUFREQ_TURBO)
    {
        if (cpu_frequency == CPUFREQ_TURBO)
            return true;
        turbo_up = 1;
        if (turbo_switch(TURBO_PLL_100, TURBO_TIMING_100, &lk))
        {
            cpu_frequency = CPUFREQ_TURBO;
            return true;
        }
        turbo_failed_us = lk.wait_us;
        turbo_pll_failed = 1;
        if (turbo_switch(TURBO_PLL_80, TURBO_TIMING_80, &lk))
            cpu_frequency = CPUFREQ_MAX;
        else
            turbo_crystal();
        turbo_left();
        return true;
    }
    if (cpu_frequency != CPUFREQ_TURBO)
        return false;

    uint32_t word, timing;
    switch (frequency)
    {
    case CPUFREQ_MAX:
        word = TURBO_PLL_80;
        timing = TURBO_TIMING_80;
        break;
    case CPUFREQ_NORMAL:
        word = 0x8a220501; /* 30 MHz = (5/1 * 24MHz) / 4, as its branch */
        timing = 0x00000303;
        break;
    default:
        /* 24 MHz or the sleep's: from the crystal, no lock to wait for */
        turbo_left();
        return false;
    }
    if (turbo_switch(word, timing, &lk))
        cpu_frequency = frequency;
    else
    {
        turbo_failed_us = lk.wait_us;
        turbo_pll_failed = 1;
        turbo_crystal();
    }
    turbo_left();
    return true;
}

bool turbo_fault(unsigned int fault) ICODE_ATTR;
bool turbo_fault(unsigned int fault)
{
    bool raised = turbo_slice || turbo_up;
    const bool recent = turbo_left_valid
                        && TIME_BEFORE(current_tick,
                                       turbo_left_tick + TURBO_RECENT);
    /* and anywhere in a check, its 80 MHz between the slices too */
    const int check = turbo_check;
    if (!raised && !recent && !check)
        return false;

    /* The other core stopped for good first, whatever the clock: its
       interrupts off and asleep, with nothing to wake it, as the caller then
       calls no set_cpu_frequency(), whose scale_suspend_core(false) would.
       A COP that went wrong, a load or a frame, goes no further and doesn't
       touch the display; a CPU's threads, the storage's among them, write
       nothing more to the disk from this boot (turbo.h) */
    const unsigned int core = CURRENT_CORE;
    if (core == CPU)
    {
        COP_INT_DIS = -1;
        COP_HI_INT_DIS = -1;
    }
    else
    {
        CPU_INT_DIS = -1;
        CPU_HI_INT_DIS = -1;
    }
    PROC_CTL(1 - core) = 0x40000000; nop;
    /* read again, now that the other core can't have begun a switch up
       since */
    raised = raised || turbo_slice || turbo_up;
    turbo_mark_set(fault, (raised ? TURBO_MARK_RAISED : 0)
                          | (check == TURBO_CHECK_ON ? TURBO_MARK_CHECK : 0)
                          | (check == TURBO_CHECK_BOOT ? TURBO_MARK_BOOT : 0));
    turbo_slice = 0;
    turbo_up = 0;
    if (!raised)
        return true; /* at 80 MHz or less: the clock and the PLL as they are */

    /* As Debug > Turbo stress's drop (stage A): the clock at 24 MHz without
       the PLL, as set_cpu_frequency()'s default branch, with no lock to
       wait for. The other core stays asleep: it isn't woken at the end
       either. */
    cpu_frequency = CPUFREQ_DEFAULT;
    PLL_CONTROL  |=  0x08000000;
    scale_suspend_core(true);    /* the other core asleep, this paused */
    CLOCK_SOURCE  =  0x20002222; /* source #2: 24 MHz */
    DEV_TIMING1   =  0x00000303;
    /* scale_suspend_core(false)'s pause for this core, without its wake of
       the other one, nor its restore of interrupts, which stay off */
    PROC_CTL(core) = 0x4800001f; nop;
    PLL_CONTROL  &= ~0x80000000; /* disable PLL */
    DEV_INIT2    &= ~INIT_PLL;   /* disable PLL power */
    return true;
}

void turbo_pll_fault(void)
{
    turbo_pll_failed = 0;
    turbo_mark_set(TURBO_FAULT_PLL, TURBO_MARK_RAISED);
    panicf("Overclock: the PLL didn't lock in %lu us",
           (unsigned long)turbo_failed_us);
}
