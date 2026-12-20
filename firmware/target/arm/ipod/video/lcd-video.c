/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * LCD driver for iPod Video
 *
 * Based on code from the ipodlinux project - http://ipodlinux.org/
 * Adapted for Rockbox in December 2005
 *
 * Original file: linux/arch/armnommu/mach-ipod/fb.c
 *
 * Copyright (c) 2003-2005 Bernard Leach (leachbj@bouncycastle.org)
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

#include <sys/types.h> /* off_t */
#include "config.h"
#include "cpu.h"
#include "lcd.h"
#include "kernel.h"
#include "system.h"
#ifdef HAVE_LCD_SLEEP
/* Included only for lcd_awake() prototype */
#include "backlight-target.h"
#endif
#include "hang.h"
#include "turbo.h"
#include "restart_mark.h"
#include "bounded_wait.h"
#include "lcd-bcm.h"
#ifdef HAVE_LCD_SLEEP
#include "hwcompat.h"
#endif

/* The BCM bus width is 16 bits. But since the low address bits aren't decoded
 * by the chip (the 3 BCM address bits are mapped to address bits 16..18 of the
 * PP5022), writing 32 bits (and even more, using 'stmia') at once works. */
#define BCM_DATA      (*(volatile unsigned short*)(0x30000000))
#define BCM_DATA32    (*(volatile unsigned long *)(0x30000000))
#define BCM_WR_ADDR   (*(volatile unsigned short*)(0x30010000))
#define BCM_WR_ADDR32 (*(volatile unsigned long *)(0x30010000))
#define BCM_RD_ADDR   (*(volatile unsigned short*)(0x30020000))
#define BCM_RD_ADDR32 (*(volatile unsigned long *)(0x30020000))
#define BCM_CONTROL   (*(volatile unsigned short*)(0x30030000))

#define BCM_ALT_DATA      (*(volatile unsigned short*)(0x30040000))
#define BCM_ALT_DATA32    (*(volatile unsigned long *)(0x30040000))
#define BCM_ALT_WR_ADDR   (*(volatile unsigned short*)(0x30050000))
#define BCM_ALT_WR_ADDR32 (*(volatile unsigned long *)(0x30050000))
#define BCM_ALT_RD_ADDR   (*(volatile unsigned short*)(0x30060000))
#define BCM_ALT_RD_ADDR32 (*(volatile unsigned long *)(0x30060000))
#define BCM_ALT_CONTROL   (*(volatile unsigned short*)(0x30070000))

/* Time until the BCM is considered stalled and will be re-kicked.
 * Must be guaranteed to be >~ 20ms. */
#define BCM_UPDATE_TIMEOUT (HZ/20)
/* An LCD update command done while the LCD is off needs >~ 200ms */
#define BCM_LCDINIT_TIMEOUT (HZ/2)
/* Far above a working BCM's waits, as BCM_PORT_WAIT_US at its port
   (lcd-bcm.h): a bootstrap step, as long as a first update may take; the
   wake's first frame, which the tick kicks again after
   BCM_LCDINIT_TIMEOUT. A wait at its bound gives the BCM up
   (bcm_gave_up()). */
#define BCM_BOOT_WAIT_US  500000
#define BCM_WAKE_TIMEOUT  HZ

/* Addresses within BCM */
#define BCMA_SRAM_BASE   0
#define BCMA_COMMAND     0x1F8
#define BCMA_STATUS      0x1FC
#define BCMA_CMDPARAM    0xE0000    /* Parameters/data for commands */
#define BCMA_SDRAM_BASE  0xC0000000
#define BCMA_TV_FB       0xC0000000 /* TV out framebuffer */
#define BCMA_TV_BMPDATA  0xC0200000 /* BMP data for TV out functions */

/* BCM commands.  Write them to BCMA_COMMAND.  Note BCM_CMD encoding. */
#define BCM_CMD(x) ((~((unsigned long)x) << 16) | ((unsigned long)x))
#define BCMCMD_LCD_UPDATE     BCM_CMD(0)
/* Execute "M25 Diagnostics".  Status displayed on LCD.  Takes <40s */
#define BCMCMD_SELFTEST       BCM_CMD(1)
#define BCMCMD_TV_PALBMP      BCM_CMD(2)
#define BCMCMD_TV_NTSCBMP     BCM_CMD(3)
/* BCM_CMD(4) may be another TV-related command */
/* The following might do more depending on word at 0xE00000 */
#define BCMCMD_LCD_UPDATERECT BCM_CMD(5)
#define BCMCMD_LCD_SLEEP      BCM_CMD(8)
/* Apple's bootloader sends this 50 ms after the panel's model, or
   BCMCMD_LCD_SLEEP in its place: probably the panel's power-on */
#define BCMCMD_LCD_ON         BCM_CMD(10)
/* BCM_CMD(12) involved in shutdown */
/* Macrovision analog copy prevention is on by default on TV output.
   Execute this command after enabling TV out to turn it off.
 */
#define BCMCMD_TV_MVOFF       BCM_CMD(14)
/* The panel's "model": the vmcs keeps the gamma and power registers of some
   panels in two setups, and powers the panel on with the one of the model
   sent since its upload, model 1 if none (BCM_CMD(19) for it). Apple's
   bootloader and firmware send model 2 on the 5.5G (panel_model2). */
#define BCMCMD_PANEL_MODEL2   BCM_CMD(20)

enum lcd_status
{
    LCD_IDLE,
    LCD_INITIAL,
    LCD_NEED_UPDATE,
    LCD_UPDATING
};

struct
{
    long update_timeout;  /* also used to ensure BCM stays off for >= 50 ms */
    long show_at;         /* the tick an update sent early is shown at */
    enum lcd_status state;
    bool blocked;
    bool bcm_lost;        /* given up since its last power-up: nothing sent */
#if NUM_CORES > 1
    struct corelock cl;   /* inter-core sync */
#endif
#ifdef HAVE_LCD_SLEEP
    bool display_on;
    bool waking;
    struct semaphore initwakeup;
#endif
} lcd_state IBSS_ATTR;


#ifdef HAVE_LCD_SLEEP
const fb_data *flash_vmcs_offset;
unsigned flash_vmcs_length;
/* BCMCMD_PANEL_MODEL2 to be sent after each upload of the vmcs, by Apple's
   rule: hardware revision 0xB0010 and above of the 0xB (5G) family, i.e. the
   5.5G. On a 5.5G's panel measured, model 1 lifts black and the darkest
   greys. */
static bool panel_model2;

#ifdef HAVE_LCD_SLEEP_LOW_CLOCK
/* The low clock asked for by lcd_sleep(), until lcd_awake() ends it: only
   that one, not the ROLO boot's wake (lcd_init_device()), which comes before
   any request */
static bool lcd_clock_low;
#endif

#define ROM_BASE        0x20000000
#define ROM_ID(a,b,c,d) (unsigned int)(  ((unsigned int)(d))        | \
                                        (((unsigned int)(c)) << 8)  | \
                                        (((unsigned int)(b)) << 16) | \
                                        (((unsigned int)(a)) << 24) )

/* Get address and length of iPod flash section.
   Based on part of FS#6721.  This may belong elsewhere.
   (BCM initialization uploads the vmcs section to the BCM.)
 */
static bool flash_get_section(const unsigned int imageid,
                              void **offset,
                              unsigned int *length)
{
    unsigned long *p = (unsigned long*)(ROM_BASE + 0xffe00);
    unsigned char *csp, *csend;
    unsigned long checksum;

    /* Find the image in the directory */
    while (1)
    {
        if (p[0] != ROM_ID('f','l','s','h'))
            return false;
        if (p[1] == imageid)
            break;
        p += 10;
    }

    *offset = (void *)(ROM_BASE + p[3]);
    *length = p[4];

    /* Verify checksum.  Probably unnecessary, but it's fast. */
    checksum = 0;
    csend = (unsigned char *)(ROM_BASE + p[3] + p[4]);
    for(csp = (unsigned char *)(ROM_BASE + p[3]); csp < csend; csp++)
    {
        checksum += *csp;
    }

    return checksum == p[7];
}
#endif /* HAVE_LCD_SLEEP */

#ifdef HAVE_LCD_SLEEP
static void continue_lcd_awake(void)
{
    lcd_state.waking = false;
    semaphore_release(&(lcd_state.initwakeup));
}
#endif

/* The BCM not answering at its port: taken for off, nothing more sent to
   it, until lcd_awake() boots it again from power-off; a wake waiting for
   its first update goes on. From the tick or a thread, on either core;
   marked on the CPU only, as the record is kept (restart_mark.h). */
static void bcm_gave_up(void)
{
    lcd_state.bcm_lost = true;
#ifdef HAVE_LCD_SLEEP
    lcd_state.display_on = false;
    lcd_state.state = LCD_IDLE;
    if (lcd_state.waking)
        continue_lcd_awake();
#endif
    if (CURRENT_CORE == CPU)
        restart_mark_flag(RESTART_F_BCM_GAVE_UP, true);
}

/* false, the BCM given up, if it didn't take the address */
static inline bool bcm_write_addr(unsigned address)
{
    if (lcd_state.bcm_lost)
        return false;

    BCM_WR_ADDR32 = address;       /* write destination address */

    /* wait for it to be write ready */
    if (BOUNDED_WAIT(BCM_CONTROL & 0x2, BCM_PORT_WAIT_US))
        return true;
    bcm_gave_up();
    return false;
}

static inline void bcm_write32(unsigned address, unsigned value)
{
    if (bcm_write_addr(address))   /* set destination address */
        BCM_DATA32 = value;        /* write value */
}

/* 0xFFFF, read as busy, the BCM given up, if it didn't answer */
static inline unsigned bcm_read32(unsigned address)
{
    if (lcd_state.bcm_lost)
        return 0xFFFF;

    if (BOUNDED_WAIT(BCM_RD_ADDR & 1, BCM_PORT_WAIT_US))
    {
        BCM_RD_ADDR32 = address;   /* write source address */

        /* wait for it to be read ready */
        if (BOUNDED_WAIT(BCM_CONTROL & 0x10, BCM_PORT_WAIT_US))
            return BCM_DATA32;     /* read value */
    }
    bcm_gave_up();
    return 0xFFFF;
}

#ifndef BOOTLOADER
static void lcd_tick(void)
{
    /* No core level interrupt mask - already in interrupt context */
#if NUM_CORES > 1
    corelock_lock(&lcd_state.cl);
#endif

    if (!lcd_state.blocked && !lcd_state.bcm_lost
        && lcd_state.state >= LCD_NEED_UPDATE)
    {
        unsigned data = bcm_read32(BCMA_COMMAND);
        bool bcm_is_busy = (data == BCMCMD_LCD_UPDATE || data == 0xFFFF);

        if (lcd_state.bcm_lost)
        {
            /* given up just now: nothing kicked */
        }
        else if (((lcd_state.state == LCD_NEED_UPDATE) && !bcm_is_busy
             && !TIME_BEFORE(current_tick, lcd_state.show_at))
            /* Update requested, due and BCM is no longer busy. */
         || (TIME_AFTER(current_tick, lcd_state.update_timeout) && bcm_is_busy))
            /* BCM still busy after timeout, i.e. stalled. */
        {
            bcm_write32(BCMA_COMMAND, BCMCMD_LCD_UPDATE);  /* Kick off update */
            BCM_CONTROL = 0x31;
            lcd_state.update_timeout = current_tick + BCM_UPDATE_TIMEOUT;
            lcd_state.state = LCD_UPDATING;
#ifdef HAVE_LCD_SLEEP
            if (lcd_state.waking)
                continue_lcd_awake();
#endif
        }
        else if ((lcd_state.state == LCD_UPDATING) && !bcm_is_busy)
        {
            /* Update finished properly and no new update pending. */
            lcd_state.state = LCD_IDLE;
#ifdef HAVE_LCD_SLEEP
            if (lcd_state.waking)
                continue_lcd_awake();
#endif
        }
    }
#if NUM_CORES > 1
    corelock_unlock(&lcd_state.cl);
#endif
}

/* The BCM, for a write of pixels, or to switch it off: the tick doesn't kick an
   update meanwhile, and the other core waits. A flag set by either alone let
   Cover Flow's COP write a frame as the CPU wrote one, or switched the BCM
   off: one's pixels went over the other's address, the BCM's own memory, and
   the BCM was left wedged, the screen frozen or dark for good. */
#ifdef HAVE_CPUFREQ_TURBO
/* Overclock: the frame's write at 80 MHz at most, each core's its own hold,
   from before the BCM is taken to its update kicked (turbo.h); nothing with
   interrupts off, as the crash screens draw, at 24 MHz */
static inline unsigned int lcd_turbo_hold(void)
{
    return CURRENT_CORE == CPU ? TURBO_HOLD_BCM_CPU : TURBO_HOLD_BCM_COP;
}
#endif

static void lcd_take_bcm(void)
{
#ifdef HAVE_CPUFREQ_TURBO
    cpu_turbo_hold(lcd_turbo_hold(), true);
#endif
    /* With interrupts off, as panicf and the crash screens draw, there is no
       thread to yield to: the other core is waited for 50 ms at most, then the
       BCM taken all the same, as before the lock, for the crash to be seen */
    const bool may_yield = irq_enabled();
    const unsigned long start = USEC_TIMER;
    while (1)
    {
        int oldlevel = disable_irq_save();
#if NUM_CORES > 1
        corelock_lock(&lcd_state.cl);
#endif
        const bool taken = !lcd_state.blocked;
        lcd_state.blocked = true;
#if NUM_CORES > 1
        corelock_unlock(&lcd_state.cl);
#endif
        restore_irq(oldlevel);
        if (taken)
            return;
        if (may_yield)
            yield();
        else if (USEC_TIMER - start > 50000)
            return;
    }
}

static void lcd_give_bcm(void)
{
    int oldlevel = disable_irq_save();
#if NUM_CORES > 1
    corelock_lock(&lcd_state.cl);
#endif
    lcd_state.blocked = false;
#if NUM_CORES > 1
    corelock_unlock(&lcd_state.cl);
#endif
    restore_irq(oldlevel);
#ifdef HAVE_CPUFREQ_TURBO
    /* not raised again for a part of a frame (lcd_send_rect()): the next
       part's switch down would follow at once; the frame's end raises it */
    cpu_turbo_hold_release_later(lcd_turbo_hold());
#endif
}

/* Taken for a write of pixels, until lcd_unblock_and_update(); false, and not
   taken, if the display went off meanwhile */
static bool lcd_block_tick(void)
{
    lcd_take_bcm();
#ifdef HAVE_LCD_SLEEP
    if (!lcd_state.display_on)
    {
        lcd_give_bcm();
        return false;
    }
#endif
    return true;
}

/* Shown at show_at, by the tick, if that's to come; any other update shows it
   with its own first */
static void lcd_unblock_and_update_at(long show_at)
{
    unsigned data;
    bool bcm_is_busy;
    /* With interrupts off, as panicf and the crash screens draw, no tick will
       kick an update posted now: it would be lost, and the screen keep the
       one before (the request at a panic's foot, after its trace). So the
       BCM's update in progress is waited for, as long as the tick's timeout
       at most, and this one kicked all the same. */
    const bool no_tick = !irq_enabled();
    int oldlevel = disable_irq_save();

#if NUM_CORES > 1
    corelock_lock(&lcd_state.cl);
#endif
    data = bcm_read32(BCMA_COMMAND);
    bcm_is_busy = (data == BCMCMD_LCD_UPDATE || data == 0xFFFF);
    if (no_tick)
    {
        const unsigned long start = USEC_TIMER;
        while (bcm_is_busy && !lcd_state.bcm_lost
               && USEC_TIMER - start < BCM_UPDATE_TIMEOUT * (1000000 / HZ))
        {
            data = bcm_read32(BCMA_COMMAND);
            bcm_is_busy = (data == BCMCMD_LCD_UPDATE || data == 0xFFFF);
        }
    }
    if (lcd_state.bcm_lost)
    {
        /* given up, in this frame's push or just now: no update kicked */
        lcd_state.blocked = false;
#if NUM_CORES > 1
        corelock_unlock(&lcd_state.cl);
#endif
        restore_irq(oldlevel);
#ifdef HAVE_CPUFREQ_TURBO
        cpu_turbo_hold(lcd_turbo_hold(), false);
#endif
        return;
    }
    /* one posted before, due sooner, isn't put off */
    if (lcd_state.state == LCD_NEED_UPDATE
        && TIME_BEFORE(lcd_state.show_at, show_at))
        show_at = lcd_state.show_at;
    lcd_state.show_at = show_at;

    if (!no_tick && lcd_state.state != LCD_INITIAL
        && TIME_BEFORE(current_tick, show_at))
        lcd_state.state = LCD_NEED_UPDATE;
    else if (no_tick || !bcm_is_busy || (lcd_state.state == LCD_INITIAL) ||
        TIME_AFTER(current_tick, lcd_state.update_timeout))
    {
        bcm_write32(BCMA_COMMAND, BCMCMD_LCD_UPDATE);  /* Kick off update */
        BCM_CONTROL = 0x31;
        lcd_state.update_timeout = current_tick + BCM_UPDATE_TIMEOUT;
        lcd_state.state = LCD_UPDATING;
#ifdef HAVE_LCD_SLEEP
        if (lcd_state.waking)
            continue_lcd_awake();
#endif
    }
    else
    {
         lcd_state.state = LCD_NEED_UPDATE; /* Post update request */
    }
    lcd_state.blocked = false;

#if NUM_CORES > 1
    corelock_unlock(&lcd_state.cl);
#endif
    restore_irq(oldlevel);
#ifdef HAVE_CPUFREQ_TURBO
    cpu_turbo_hold(lcd_turbo_hold(), false);
#endif
}

static void lcd_unblock_and_update(void)
{
    lcd_unblock_and_update_at(current_tick);
}

#else /* BOOTLOADER */

#define lcd_block_tick() true
#define lcd_take_bcm()
#define lcd_give_bcm()

static void lcd_unblock_and_update(void)
{
    unsigned data;

    if (lcd_state.state != LCD_INITIAL)
    {
        data = bcm_read32(BCMA_COMMAND);
        while ((data == BCMCMD_LCD_UPDATE || data == 0xFFFF)
               && !lcd_state.bcm_lost)
        {
            yield();
            data = bcm_read32(BCMA_COMMAND);
        }
    }
    bcm_write32(BCMA_COMMAND, BCMCMD_LCD_UPDATE);  /* Kick off update */
    BCM_CONTROL = 0x31;
    lcd_state.state = LCD_IDLE;
}
#endif /* BOOTLOADER */

/*** hardware configuration ***/

void lcd_set_contrast(int val)
{
  /* TODO: Implement lcd_set_contrast() */
  (void)val;
}

void lcd_set_invert_display(bool yesno)
{
  /* TODO: Implement lcd_set_invert_display() */
  (void)yesno;
}

/* turn the display upside down (call lcd_update() afterwards) */
void lcd_set_flip(bool yesno)
{
  /* TODO: Implement lcd_set_flip() */
  (void)yesno;
}

/* LCD init */
void lcd_init_device(void)
{
    /* These port initializations are supposed to be done when initializing
       the BCM.  None of it is changed when shutting down the BCM.
     */
    GPO32_ENABLE |= 0xC000;
    GPIO_CLEAR_BITWISE(GPIOC_ENABLE, 0x80);
    /* This pin is used for BCM interrupts */
    GPIOC_ENABLE |= 0x40;
    GPIOC_OUTPUT_EN &= ~0x40;
    GPO32_ENABLE &= ~1;

    lcd_state.blocked = false;
    lcd_state.state = LCD_INITIAL;
#ifndef BOOTLOADER
#if NUM_CORES > 1
    corelock_init(&lcd_state.cl);
#endif
#ifdef HAVE_LCD_SLEEP
    if (!flash_get_section(ROM_ID('v', 'm', 'c', 's'),
                           (void **)(&flash_vmcs_offset), &flash_vmcs_length))
        /* BCM cannot be shut down because firmware wasn't found */
        flash_vmcs_length = 0;
    else
    {
        /* lcd_write_data needs an even number of 16 bit values */
        flash_vmcs_length = ((flash_vmcs_length + 3) >> 1) & ~1;
    }
    const unsigned long hw_rev = IPOD_HW_REVISION;
    panel_model2 = (hw_rev >> 16) == 0xB && (hw_rev & 0xFFFF) >= 0x10;
    semaphore_init(&(lcd_state.initwakeup), 1, 0);
    lcd_state.waking = false;

    if (GPO32_VAL & 0x4000)
    {
        /* BCM is powered.  Assume it is initialized, the panel's model
           sent by Apple's bootloader. */
        lcd_state.display_on = true;
        tick_add_task(&lcd_tick);
    }
    else
    {
        /* BCM is not powered, so it needs to be initialized.
           This can only happen when loading Rockbox via ROLO.
         */
        lcd_state.update_timeout = current_tick;
        lcd_state.display_on = false;
        lcd_awake();
    }
#else /* !HAVE_LCD_SLEEP */
    tick_add_task(&lcd_tick);
#endif
#endif /* !BOOTLOADER */
}

/*** update functions ***/

/* The rectangle within the screen; false if nothing's left of it */
static bool clip_rect(int *x, int *y, int *width, int *height)
{
    if (*x + *width >= LCD_WIDTH)
        *width = LCD_WIDTH - *x;
    if (*y + *height >= LCD_HEIGHT)
        *height = LCD_HEIGHT - *y;

    if ((*width <= 0) || (*height <= 0))
        return false; /* Nothing left to do. */

    /* Ensure x and width are both even. The BCM doesn't like small unaligned
     * writes and would just ignore them. */
    *width = (*width + (*x & 1) + 1) & ~1;
    *x &= ~1;
    return true;
}

#ifdef HAVE_LCD_TINT
/* lcd_write_data() with the tint (lcd-as-video.S) */
extern void lcd_write_data_tint(const fb_data *addr, int pixelcount,
                                unsigned int tint);

/* the pixels to the BCM, warmed if tint, lcd_tint as read for the rectangle.
   Not lcd_write_data() itself: it uploads the BCM's firmware too. Inlined,
   for no call of its own: a test and a branch more than before, untinted */
static FORCE_INLINE void write_pixels(const fb_data *addr, int count,
                                      unsigned int tint)
{
    if (tint)
        lcd_write_data_tint(addr, count, tint);
    else
        lcd_write_data(addr, count);
}
#else
#define write_pixels(addr, count, tint) lcd_write_data(addr, count)
#endif

/* addr, the rectangle's first pixel, to the BCM taken */
static void write_rect(const fb_data *addr, int x, int y, int width, int height)
{
    unsigned bcmaddr = BCMA_CMDPARAM + (LCD_WIDTH*2) * y + (x << 1);
#ifdef HAVE_LCD_TINT
    const unsigned int tint = lcd_tint;
#endif

    if (width == LCD_WIDTH)
    {
        if (bcm_write_addr(bcmaddr))
            write_pixels(addr, width * height, tint);
    }
    else
    {
        do
        {
            if (!bcm_write_addr(bcmaddr))
                return;
            bcmaddr += (LCD_WIDTH*2);
            write_pixels(addr, width, tint);
            addr += LCD_WIDTH;
        }
        while (--height > 0);
    }
}

/* Update a fraction of the display. */
void lcd_update_rect(int x, int y, int width, int height)
{
    lcd_update_filter_rect(x, y, width, height);
    /* the first update as it wakes, which waking waits for, goes through */
    if (lcd_state.state != LCD_INITIAL && lcd_update_held(&x, &y, &width, &height))
        return;
#ifdef HAVE_LCD_SLEEP
    if (!lcd_state.display_on)
        return;
#endif
#ifdef HAVE_LCD_TINT
    if (lcd_tint_whole && lcd_tint_take_whole())
    {
        x = y = 0;
        width = LCD_WIDTH;
        height = LCD_HEIGHT;
    }
#endif

    if (!clip_rect(&x, &y, &width, &height))
        return;

    /* Prevent the tick from triggering BCM updates while we're writing. */
    if (!lcd_block_tick())
        return;

    write_rect(FBADDR(x, y), x, y, width, height);
    lcd_unblock_and_update();
}

#ifdef HAVE_LCD_SEND_RECT
extern struct frame_buffer_t lcd_framebuffer_default;

void lcd_send_rect(int x, int y, int width, int height, bool last,
                   long show_at)
{
#ifdef HAVE_LCD_SLEEP
    if (!lcd_state.display_on)
        return;
#endif
    if (!clip_rect(&x, &y, &width, &height) || !lcd_block_tick())
        return;
    /* not FBADDR(): the current viewport is the CPU's, changing meanwhile */
    write_rect(lcd_framebuffer_default.fb_ptr + y * LCD_WIDTH + x,
               x, y, width, height);
    if (last)
        lcd_unblock_and_update_at(show_at);
    else
        lcd_give_bcm();
}
#endif

#ifdef HAVE_LCD_UPDATE_FROM
void lcd_update_from(const fb_data *frame)
{
#ifdef HAVE_LCD_SLEEP
    if (!lcd_state.display_on)
        return;
#endif
    /* Prevent the tick from triggering BCM updates while we're writing. */
    if (!lcd_block_tick())
        return;
    if (bcm_write_addr(BCMA_CMDPARAM))
        write_pixels(frame, LCD_WIDTH * LCD_HEIGHT, lcd_tint);
    lcd_unblock_and_update();
}
#endif

/* Update the display.
   This must be called after all other LCD functions that change the display. */
void lcd_update(void)
{
    lcd_update_rect(0, 0, LCD_WIDTH, LCD_HEIGHT);
}

/* Performance function to blit a YUV bitmap directly to the LCD */
void lcd_blit_yuv(unsigned char * const src[3],
                  int src_x, int src_y, int stride,
                  int x, int y, int width, int height)
{
    unsigned bcmaddr;
    off_t z;
    unsigned char const * yuv_src[3];

#ifdef HAVE_LCD_SLEEP
    if (!lcd_state.display_on)
        return;
#endif

    /* Sorry, but width and height must be >= 2 or else */
    width &= ~1;

    z = stride * src_y;
    yuv_src[0] = src[0] + z + src_x;
    yuv_src[1] = src[1] + (z >> 2) + (src_x >> 1);
    yuv_src[2] = src[2] + (yuv_src[1] - src[1]);

    /* Prevent the tick from triggering BCM updates while we're writing. */
    if (!lcd_block_tick())
        return;

    bcmaddr = BCMA_CMDPARAM + (LCD_WIDTH*2) * y + (x << 1);
    height >>= 1;

    do
    {
        if (!lcd_write_yuv420_lines(yuv_src, bcmaddr, width, stride))
        {
            bcm_gave_up();
            break;
        }
        bcmaddr += (LCD_WIDTH*4);  /* Skip up two lines */
        yuv_src[0] += stride << 1;
        yuv_src[1] += stride >> 1; /* Skip down one chroma line */
        yuv_src[2] += stride >> 1;
    }
    while (--height > 0);

    lcd_unblock_and_update();
}

#ifdef HAVE_LCD_SLEEP
/* Executes a BCM command immediately and waits for it to complete, 200 ms
   at most: a vmcs that didn't know the panel's model or BCMCMD_LCD_ON might
   never answer them. With interrupts off (polled) waited for by the clock
   alone. Other BCM commands (eg. LCD updates or lcd_tick) must not
   interfere. */
static void bcm_command_bounded(unsigned cmd, bool polled)
{
    bcm_write32(BCMA_COMMAND, cmd);

    BCM_CONTROL = 0x31;

    const unsigned long start = USEC_TIMER;
    while (!lcd_state.bcm_lost)
    {
        const unsigned status = bcm_read32(BCMA_COMMAND);
        if ((status != cmd && status != 0xFFFF)
            || USEC_TIMER - start > 200000)
            break;
        if (!polled)
            yield();
    }
}

static void bcm_powerdown(void)
{
    /* Immediately switch off the backlight to avoid flashing. */
    _backlight_hw_enable(false);
    
    /* Not sure what this does. */
    bcm_write32(0x10001400, bcm_read32(0x10001400) & ~0xF0);

    /* Blanks the LCD and decreases power consumption
       below what clearing the LCD would achieve.
       Executing an LCD update command wakes it.
     */
    bcm_command_bounded(BCMCMD_LCD_SLEEP, false);

    /* Not sure if this does anything */
    bcm_command_bounded(BCM_CMD(0xC), false);

    /* Further cuts power use, probably by powering down BCM.
       After this point, BCM needs to be bootstrapped
     */
    GPO32_VAL &= ~0x4000;
}

/* Data written to BCM_CONTROL and BCM_ALT_CONTROL */
const unsigned char bcm_bootstrapdata[] =
{
    0xA1, 0x81, 0x91, 0x02, 0x12, 0x22, 0x72, 0x62
};

/* polled: with interrupts off, for the HANG screen (lcd_awake_crash()), the
   waits by the clock instead of sleep() and yield(). False, the BCM given
   up, if a step's wait didn't end. */
static bool bcm_init(bool polled)
{
    int i;

    /* Power up BCM */
    GPO32_VAL |= 0x4000;
    lcd_state.bcm_lost = false;
    if (polled)
        udelay(50000);
    else
        sleep(HZ/20);

    /* Bootstrap stage 1 */

    STRAP_OPT_A &= ~0xF00;
    outl(0x1313, 0x70000040);

    /* Interrupt-related code for future use
       GPIOC_INT_LEV |= 0x40;
       GPIOC_INT_EN |= 0x40;
       CPU_HI_INT_EN |= 0x40000;
    */

    /* Bootstrap stage 2 */

    if (!BOUNDED_WAIT(!(BCM_ALT_CONTROL & 0x80), BCM_BOOT_WAIT_US)
        || !BOUNDED_WAIT(BCM_ALT_CONTROL & 0x40, BCM_BOOT_WAIT_US))
        goto lost;

    for (i = 0; i < 8; i++)
    {
        BCM_CONTROL = bcm_bootstrapdata[i];
    }

    for (i = 3; i < 8; i++)
    {
        BCM_ALT_CONTROL = bcm_bootstrapdata[i];
    }

    if (!BOUNDED_WAIT((BCM_RD_ADDR & 1) && (BCM_ALT_RD_ADDR & 1),
                      BCM_BOOT_WAIT_US))
        goto lost;

    (void)BCM_WR_ADDR;
    (void)BCM_ALT_WR_ADDR;

    /* Bootstrap stage 3: upload firmware */

    if (!BOUNDED_WAIT(!(BCM_ALT_CONTROL & 0x80), BCM_BOOT_WAIT_US)
        || !BOUNDED_WAIT(BCM_ALT_CONTROL & 0x40, BCM_BOOT_WAIT_US))
        goto lost;

    /* Upload firmware to BCM SRAM */
    if (!bcm_write_addr(BCMA_SRAM_BASE))
        return false;
    lcd_write_data(flash_vmcs_offset, flash_vmcs_length);

    bcm_write32(BCMA_COMMAND,  0);
    bcm_write32(0x10000C00, 0xC0000000);

    /* 0xFFFF as given up ends it too */
    if (!BOUNDED_WAIT(bcm_read32(0x10000C00) & 1, BCM_BOOT_WAIT_US))
        goto lost;

    bcm_write32(0x10000C00, 0);
    bcm_write32(0x10000400, 0xA5A50002);

    /* the vmcs's start: with interrupts off the screen tries all the same,
       the record already kept */
    const unsigned long start = USEC_TIMER;
    while (bcm_read32(BCMA_COMMAND) == 0)
    {
        if (USEC_TIMER - start > 1000000)
        {
            if (polled)
                break;
            goto lost;
        }
        if (!polled)
            yield();
    }
    if (lcd_state.bcm_lost)
        return false;

    /* The panel's model, as Apple's bootloader sends it after its upload:
       before the first update, which powers the panel on with the model's
       setup, so the light never shows model 1's. The wait is a sleep(), so
       the other threads, playback's among them, run meanwhile; with the
       display off nothing else uses the BCM. */
    if (panel_model2)
    {
        bcm_command_bounded(BCMCMD_PANEL_MODEL2, polled);
        if (polled)
            udelay(50000);
        else
            sleep(HZ/20);
        bcm_command_bounded(BCMCMD_LCD_ON, polled);
    }

    /* sleep(HZ/2) apparently unneeded */
    return !lcd_state.bcm_lost;

lost:
    bcm_gave_up();
    return false;
}

void lcd_awake(void)
{
    if (!lcd_state.display_on && flash_vmcs_length != 0)
    {
        restart_mark_flag(RESTART_F_BCM_WAKE, true);
        /* given up while on, or as it booted: off first, as from off it
           boots the same way each time */
        if (GPO32_VAL & 0x4000)
        {
            tick_remove_task(&lcd_tick);
            GPO32_VAL &= ~0x4000;
            sleep(HZ/20);
        }
        /* Ensure BCM has been off for >= 50 ms */
        long sleepwait = lcd_state.update_timeout + HZ/20 - current_tick;
        if (sleepwait > 0 && sleepwait < HZ/20)
            sleep(sleepwait);

#ifdef HAVE_LCD_SLEEP_LOW_CLOCK
        /* on the PLL again before the vmcs's upload, which goes as fast as
           before, and the UI's first frames */
        if (lcd_clock_low)
        {
            lcd_clock_low = false;
            cpu_lcd_sleep_mode(false);
        }
#endif
#ifdef HAVE_CPUFREQ_TURBO
        /* the vmcs's upload and the first update at 80 MHz at most */
        cpu_turbo_hold(TURBO_HOLD_BCM_INIT, true);
#endif
        const bool booted = bcm_init(false);
        if (booted)
        {
            /* Start the first LCD update, which also initializes the LCD */
            lcd_state.state = LCD_INITIAL;
            lcd_state.display_on = true;
            lcd_update();
            lcd_state.update_timeout = current_tick + BCM_LCDINIT_TIMEOUT;

            /* Wait for end of first LCD update, so LCD isn't white
               when the backlight turns on: BCM_WAKE_TIMEOUT at most, the
               wake then let go of as the tick would, and its signal, if it
               came just after, taken back for the next wake's wait.
             */
            lcd_state.waking = true;
            tick_add_task(&lcd_tick);
            if (semaphore_wait(&(lcd_state.initwakeup), BCM_WAKE_TIMEOUT)
                == OBJ_WAIT_TIMEDOUT)
            {
                const int oldlevel = disable_irq_save();
                lcd_state.waking = false;
                restore_irq(oldlevel);
                semaphore_wait(&(lcd_state.initwakeup), TIMEOUT_NOBLOCK);
            }
        }
        else
        {
            /* not booted: off, the light over a blank panel, tried again at
               the next wake */
            GPO32_VAL &= ~0x4000;
            lcd_state.update_timeout = current_tick;
        }
#ifdef HAVE_CPUFREQ_TURBO
        cpu_turbo_hold(TURBO_HOLD_BCM_INIT, false);
#endif
        restart_mark_flag(RESTART_F_BCM_WAKE, false);

        if (booted && lcd_state.display_on)
            send_event(LCD_EVENT_ACTIVATION, NULL);
    }
}

#ifdef HAVE_HANG_CATCHER
/* lcd_awake() for the HANG screen (panic.c), interrupts off: polled, with no
   tick task, semaphore or event. Powered off first, whatever a sleep or a
   wake the hang cut short left the BCM in, as from off it boots the same
   way each time, then kept off 50 ms as lcd_awake() keeps it. The first
   update, which also starts the panel, is waited for as lcd_awake() waits
   for it, so that the light shows no white. The LCD's low clock is left
   asked for: the HANG screen has set 24 MHz already (panic.c), or, after a
   hang that Overclock marked at 80 MHz or less, left the clock as it was
   (turbo_fault()); bcm_init(true) waits by the microsecond timer at either,
   and only a restart ends it. */
void lcd_awake_crash(void)
{
    if (lcd_state.display_on || flash_vmcs_length == 0)
        return;

    GPO32_VAL &= ~0x4000;
    udelay(50000);
    bcm_init(true); /* tried all the same */

    lcd_state.state = LCD_INITIAL;
    lcd_state.waking = false;
    lcd_state.display_on = true;
    lcd_update();

    const unsigned long start = USEC_TIMER;
    while (USEC_TIMER - start < BCM_LCDINIT_TIMEOUT * (1000000 / HZ))
    {
        const unsigned data = bcm_read32(BCMA_COMMAND);
        if (data != BCMCMD_LCD_UPDATE && data != 0xFFFF)
            break;
    }
}
#endif /* HAVE_HANG_CATCHER */

void lcd_sleep(void)
{
    if (flash_vmcs_length == 0)
        return;

    if (!lcd_state.display_on)
    {
        if (!lcd_state.bcm_lost || !(GPO32_VAL & 0x4000))
            return;
        /* given up while on: off as it is, nothing sent */
        tick_remove_task(&lcd_tick);
        GPO32_VAL &= ~0x4000;
    }
    else
    {
        /* a write of pixels going on, from the other core, is over first, and
           none starts after this */
        lcd_take_bcm();
        lcd_state.display_on = false;
        lcd_give_bcm();

        /* Wait for BCM to finish work, as long as the tick takes to give a
           first update up at most */
        const long until = current_tick + BCM_LCDINIT_TIMEOUT + HZ/10;
        while (lcd_state.state != LCD_INITIAL && lcd_state.state != LCD_IDLE
               && TIME_BEFORE(current_tick, until))
            yield();

        tick_remove_task(&lcd_tick);
#ifdef HAVE_CPUFREQ_TURBO
        cpu_turbo_hold(TURBO_HOLD_BCM_INIT, true);
#endif
        bcm_powerdown();
#ifdef HAVE_CPUFREQ_TURBO
        cpu_turbo_hold(TURBO_HOLD_BCM_INIT, false);
#endif
    }

#ifdef HAVE_LCD_SLEEP_LOW_CLOCK
    /* With nothing to draw, unboosted time runs at 24 MHz with the PLL
       off (from PodBox, 1f959ac3e). Nothing heard depends on the PLL:
       the codec is the I2S master, on the 24 MHz crystal's clock
       (wmcodec-pp.c), and the UART and timers run from the crystal too.
       A boost relocks the PLL first. A DMA transfer begun meanwhile is
       boosted, and one going on now keeps at least 30 MHz until it ends
       (ata-pp5020.c). The iPod's sleep and the radio ask for the same
       clock with flags of their own: neither ends this one. */
    lcd_clock_low = true;
    cpu_lcd_sleep_mode(true);
#endif

    /* Remember time to ensure BCM stays off for >= 50 ms */
    lcd_state.update_timeout = current_tick;
}

bool lcd_active(void)
{
    return lcd_state.display_on;
}

bool lcd_powered(void)
{
    return lcd_state.display_on
           || (lcd_state.bcm_lost && (GPO32_VAL & 0x4000));
}

#ifdef HAVE_LCD_SHUTDOWN
void lcd_shutdown(void)
{
    lcd_sleep();
}
#endif /* HAVE_LCD_SHUTDOWN */
#endif /* HAVE_LCD_SLEEP */
