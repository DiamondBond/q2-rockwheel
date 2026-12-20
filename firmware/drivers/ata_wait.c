/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2026 Sergei Sarkisian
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
/* How long the ATA drivers' waits for the drive may keep the CPU (ata.h) */
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "button.h"
#include "ata.h"

#if !defined(BOOTLOADER) && defined(USEC_TIMER)
/* The scheduler doesn't preempt, and flash is often ready before a wait
   first looks: a run of transfers could keep the CPU with no switch for
   longer than the hang catcher allows (HANG_NO_YIELD_S). A thread on flash
   gives it up at its next wait once it has had it this long since it got it
   (thread_running_usec()), in microseconds: any thread ATA_HOLD_USEC; the
   UI's (button_ui_thread()) ATA_UI_HOLD_USEC, so that its own reads, a
   list's covers before a frame (ata_spin_waits()) among them, aren't cut
   into turns of the threads beside it, yet end within a fiftieth of
   HANG_NO_YIELD_S. A hard disk is found busy at a transfer's first look and
   yields there: its waits are left as they were. */
#define ATA_HOLD_USEC     8000
#define ATA_UI_HOLD_USEC  200000

static bool ata_held_long(void)
{
#ifdef HAVE_PRIORITY_SCHEDULING
    const unsigned long held = thread_running_usec();
    if (held < ATA_HOLD_USEC || !ata_disk_isssd())
        return false;
    return held >= ATA_UI_HOLD_USEC || thread_self() != button_ui_thread();
#else
    return false;
#endif
}

#define ATA_SPIN_USEC 4000 /* the most a spinning thread's wait keeps it */
static unsigned int ata_spinning_thread;

void ata_spin_waits(bool on)
{
    if (on)
        ata_spinning_thread = thread_self();
    else if (ata_spinning_thread == thread_self())
        ata_spinning_thread = 0;
}
#else
static inline bool ata_held_long(void)
{
    return false;
}
#endif /* !BOOTLOADER && USEC_TIMER */

unsigned long ata_wait_begin(void)
{
#ifdef USEC_TIMER
    return USEC_TIMER;
#else
    return 0;
#endif
}

void ata_wait_yield(unsigned long begun)
{
#if !defined(BOOTLOADER) && defined(USEC_TIMER)
    if (ata_spinning_thread && ata_spinning_thread == thread_self()
        && USEC_TIMER - begun < ATA_SPIN_USEC && !ata_held_long())
        return;
#else
    (void)begun;
#endif
    yield();
}

#ifndef BOOTLOADER
void ata_wait_done(void)
{
    if (ata_held_long())
        yield();
}
#endif

#ifdef HAVE_ATA_DMA
static unsigned int ata_dma_yielding_thread; /* 0 for none */

void ata_dma_yield_always(bool on)
{
    if (on)
        ata_dma_yielding_thread = thread_self();
    else if (ata_dma_yielding_thread == thread_self())
        ata_dma_yielding_thread = 0;
}

/* A thread before the UI has the CPU back as soon as the UI lets it go */
bool ata_wait_may_keep(void)
{
    if (thread_self() == ata_dma_yielding_thread)
        return false;
#ifdef HAVE_PRIORITY_SCHEDULING
    if (thread_get_priority(thread_self()) < PRIORITY_USER_INTERFACE)
        return false;
#endif
    return !ata_held_long();
}
#endif /* HAVE_ATA_DMA */
