/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2006 by Barry Wardell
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

/* ATA stuff was taken from the iPod code */

#include <stdbool.h>
#include "system.h"
#include "kernel.h"
#include "ata-driver.h"
#include "ata.h"

void ata_reset()
{

}

void ata_enable(bool on)
{
    /* TODO: Implement ata_enable() */
    (void)on;
}

bool ata_is_coldstart()
{
    return false;
    /* TODO: Implement coldstart variable */
}

/* These are PIO timings for 80 Mhz.  At 24 Mhz, the first value is 0 but the
   rest are the same. They go in IDE0_PRI_TIMING0.

   Rockbox used to use 0x10, and test_disk shows that leads to faster PIO.
   However when used with mSATA and some SD adapters this causes corrupt data
   so we now unconditionally use these timings from the OF.
*/
static const unsigned long pio80mhz[] = {
    0xC293, 0x43A2, 0x11A1, 0x7232, 0x3131
};

void ata_device_init()
{
#ifdef SAMSUNG_YH920
    CPU_INT_DIS = (1<<IDE_IRQ);
#endif
#ifdef HAVE_ATA_DMA
    IDE_DMA_CONTROL |= 2;
    IDE_DMA_CONTROL &= ~1;
    IDE0_CFG &= ~0x8010;
    IDE0_CFG |= 0x20;
#else

    /* From ipod-ide.c:ipod_ide_register() */
    IDE0_CFG |= (1<<5);
#ifdef IPOD_NANO
    IDE0_CFG |= (0x10000000); /* cpu > 65MHz */
#else
    IDE0_CFG &=~(0x10000000); /* cpu < 65MHz */
#endif
#endif

    IDE0_PRI_TIMING0 = pio80mhz[0];
    IDE0_PRI_TIMING1 = 0x80002150;
}

/* Setup the timing for PIO mode */
void ata_set_pio_timings(int mode)
{
    IDE0_PRI_TIMING0 = pio80mhz[mode];
}

#ifdef HAVE_ATA_DMA
/* Timings for multi-word and ultra DMA modes.
   These go in IDE0_PRI_TIMING1
 */
static const unsigned long tm_mwdma[] = {
    0xF9F92, 0x56562, 0x45451
};

static const unsigned long tm_udma[] = {
    0x800037C1, 0x80003491, 0x80003371,
#if ATA_MAX_UDMA > 2
    0x80003271, 0x80003071
#endif
};

#if ATA_MAX_UDMA > 2
static bool dma_needs_boost;
#endif
#if !defined(BOOTLOADER) && defined(HAVE_ADJUSTABLE_CPU_FREQ) && \
    (ATA_MAX_UDMA >= 2 || defined(IPOD_COLOR))
/* UDMA 2 is stable from 30 MHz up (ata-target.h): a transfer runs boosted
   while the unboosted clock is the lower one, the iPod's sleep at 24 MHz,
   the Video's sleeping LCD's or the radio's idle clock, even if another's
   boost has the CPU at 80 MHz as it starts: that boost may end before the
   transfer does. The sleep lowers the clock only while the disk is idle
   (powermgmt.c). The Video's LCD falls asleep whenever its time comes, from
   the backlight thread, and a transfer that began unboosted at 30 MHz, or
   under another's boost, may be going on: on the Video one not boosted
   holds the clock at 30 MHz at least until it ends (DMA_HOLD_NORMAL), which
   keeps the radio's idle clock from coming during one too. On the photo
   the radio's still can, as it always could. The iPod photo's UDMA 1 is
   said to be stable at 24 MHz, but nothing but the sleep runs it there:
   boosted too, as a flash card read in the half second a wake takes to
   raise the clock would run it */
#define DMA_BOOST_BELOW_NORMAL
#ifdef HAVE_LCD_SLEEP_LOW_CLOCK
#define DMA_HOLD_NORMAL
static bool dma_held = false; /* cpu_hold_normal() up for this transfer */
#endif
#endif
#if ATA_MAX_UDMA > 2 || defined(DMA_BOOST_BELOW_NORMAL)
static bool dma_boosted = false;
#endif

static unsigned long dma_bytes; /* of the transfer going on, 0 for a write */

/* This function sets up registers for 80 Mhz.
   Ultra DMA mode 2 works at 30 Mhz.
 */
void ata_dma_set_mode(unsigned char mode) {
    int modeidx;

    (*(volatile unsigned long *)(0x600060C4)) = 0xC0000000; /* 80 Mhz */
#if !defined(IPOD_NANO)
    IDE0_CFG &= ~0x10000000;
#endif

    modeidx = mode & 7;
    mode &= 0xF8;
    if (mode == 0x40 && modeidx <= ATA_MAX_UDMA) {
        IDE0_PRI_TIMING1 = tm_udma[modeidx];
#if ATA_MAX_UDMA > 2
        if (modeidx > 2)
            dma_needs_boost = true;
        else
            dma_needs_boost = false;
#endif
    } else if (mode == 0x20 && modeidx <= ATA_MAX_MWDMA)
        IDE0_PRI_TIMING1 = tm_mwdma[modeidx];

#if !defined(IPOD_NANO)
    IDE0_CFG |= 0x20000000; /* >= 50 Mhz */
#endif
}

#define IDE_CFG_INTRQ           8
#define IDE_DMA_CONTROL_READ    8

/* This waits for an ATA interrupt using polling.
   In ATA_CONTROL, CONTROL_nIEN must be cleared.
 */
static ICODE_ATTR int ata_wait_intrq(void)
{
    long timeout = current_tick + HZ*10;
    const unsigned long begun = ata_wait_begin();

    do
    {
        if (IDE0_CFG & IDE_CFG_INTRQ)
        {
            ata_wait_done();
            return 1;
        }
        ata_keep_active();
        ata_wait_yield(begun);
    } while (TIME_BEFORE(current_tick, timeout));

    return 0; /* timeout */
}

/* This function checks if parameters are appropriate for DMA,
   and if they are, it sets up for DMA.

   If return value is false, caller may use PIO for this transfer.

   If return value is true, caller must issue a DMA ATA command
   and then call ata_dma_finish().
 */
bool ata_dma_setup(void *addr, unsigned long bytes, bool write) {
    /* Require cacheline alignment for reads to prevent interference. */
    if (!write && ((unsigned long)addr & 15))
        return false;

    /* Writes only need to be word-aligned, but by default DMA
     * is not used for writing on non-SSDs as it appears to be slower.
     * Asked each time: flash can be known only once it has been read.
     */
    if (write) {
        if ((unsigned long)addr & 3)
            return false;
        if (!ata_disk_isssd())
            return false;
    }

#if ATA_MAX_UDMA > 2
    if (dma_needs_boost && !dma_boosted) {
        cpu_boost(true);
        dma_boosted = true;
    }
#endif
#ifdef DMA_BOOST_BELOW_NORMAL
    if (!dma_boosted) {
        if (cpu_unboosted_is_low() || cpu_frequency < CPUFREQ_NORMAL) {
            cpu_boost(true);
            dma_boosted = true;
        }
#ifdef DMA_HOLD_NORMAL
        /* Taken under the clock's lock before the transfer starts: a low
           clock that came between the test above and this is raised again
           here, and one asked for after it waits for ata_dma_finish() */
        else if (!dma_held) {
            cpu_hold_normal(true);
            dma_held = true;
        }
#endif
    }
#endif

    if (write) {
        /* If unflushed, old data may be written to disk */
        commit_dcache();
    }
    else {
        /* Invalidate cache because new data may be present in RAM */
        commit_discard_dcache();
    }

    /* Clear pending interrupts so ata_dma_finish() can wait for an
       interrupt from this transfer
     */
    IDE0_CFG |= IDE_CFG_INTRQ;

    IDE_DMA_CONTROL |= 2;
    IDE_DMA_LENGTH = bytes - 4;
    dma_bytes = write ? 0 : bytes;

#if !defined(BOOTLOADER) || defined (HAVE_BOOTLOADER_USB_MODE)
    if ((unsigned long)addr < DRAM_START)
        /* Rockbox remaps DRAM to start at 0 */
        IDE_DMA_ADDR = (unsigned long)addr + DRAM_START;
    else
#endif
        IDE_DMA_ADDR = (unsigned long)addr;

    if (write)
        IDE_DMA_CONTROL &= ~IDE_DMA_CONTROL_READ;
    else
        IDE_DMA_CONTROL |= IDE_DMA_CONTROL_READ;

    IDE0_CFG |= 0x8000;

    return true;
}

/* This function waits for a DMA transfer to end.
   It must be called to finish what ata_dma_setup started.

   Return value is true if DMA completed before the timeout, and false
   if a timeout happened.
 */
bool ata_dma_finish(void) {
    bool res;

    /* It may be okay to put this at the end of setup */
    IDE_DMA_CONTROL |= 1;

    /* On flash a read is over in about the time it takes at 12 MB/s, sooner
       than a thread yielded to may give the CPU back: waited for here, up to
       4 ms, by a thread that may keep the CPU (ata_wait_may_keep()), as the
       UI for its frames. A write to flash takes longer, and a disk seeks:
       they yield at once. */
    if (dma_bytes && ata_disk_isssd() && ata_wait_may_keep())
    {
        const unsigned long start = USEC_TIMER;
        const unsigned long most = MIN(dma_bytes / 12 + 500, 4000);
        while (!(IDE0_CFG & IDE_CFG_INTRQ) && USEC_TIMER - start < most)
            ;
    }

    /* Wait for end of transfer.
       Reading standard ATA status while DMA is in progress causes
       failures and hangs.  Because of that, another wait is used.
     */
    res = ata_wait_intrq();

    IDE0_CFG &= ~0x8000;
    IDE_DMA_CONTROL &= ~0x80000001;

#if ATA_MAX_UDMA > 2 || defined(DMA_BOOST_BELOW_NORMAL)
    if (dma_boosted) {
        cpu_boost(false);
        dma_boosted = false;
    }
#endif
#ifdef DMA_HOLD_NORMAL
    if (dma_held) {
        cpu_hold_normal(false);
        dma_held = false;
    }
#endif

    return res;
}

#endif /* HAVE_ATA_DMA */
