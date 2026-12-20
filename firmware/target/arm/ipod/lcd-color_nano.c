/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Rockbox driver for iPod LCDs
 *
 * Based on code from the ipodlinux project - http://ipodlinux.org/
 * Adapted for Rockbox in November 2005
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
#include "config.h"
#include "cpu.h"
#include "lcd.h"
#include "kernel.h"
#include "system.h"
#include "hwcompat.h"
#include "backlight-target.h"
#include "backlight.h"
#include "hang.h"

/* LCD command codes for HD66789R */
#define LCD_CNTL_RAM_ADDR_SET           0x21
#define LCD_CNTL_WRITE_TO_GRAM          0x22
#define LCD_CNTL_HORIZ_RAM_ADDR_POS     0x44
#define LCD_CNTL_VERT_RAM_ADDR_POS      0x45

#if CONFIG_LCD == LCD_IPODCOLOR
/* lcd_type 0 and 2: the panel is portrait, 176 by 220. It refreshes its
   lines one after another, each one of our columns, from our right edge
   leftwards. Register 0x18 sets the order it takes pixels in:
   - ROWS, as lcd_init_device() sets it: along our rows. Each row crossed the
     refresh, so a picture changing showed in diagonal pieces for a frame;
   - COLUMNS, as Apple's firmware sets it for each update: along the panel's
     lines, each of our columns top to bottom, from the right one leftwards.
     The refresh then shows every column whole, the old one or the new. */
#define LCD_TYPE0_ENTRY_MODE            0x18
#define LCD_TYPE0_ENTRY_ROWS            0x6
#define LCD_TYPE0_ENTRY_COLUMNS         0x0
/* lcd_type 1 and 3: the panel as type 0's, taken to refresh along our
   columns too, as Apple's firmware 1.2.1 writes it. Their entry mode, R03:
   - ROWS (I/D 01, AM 1): along our rows, as lcd_blit_yuv() sends them;
   - COLUMNS (HWM, I/D 11, AM 0), as Apple's firmware sets it: each of our
     columns top to bottom, from the right one leftwards. The high speed
     write mode takes the column's pixels in groups of 4, and 8 at least */
#define LCD_TYPE13_ENTRY_MODE           0x03
#define LCD_TYPE13_ENTRY_ROWS           0x0018
#define LCD_TYPE13_ENTRY_COLUMNS        0x0230
#endif

/*** globals ***/
int lcd_type = 1; /* 0,2 = "old" Color/Photo; 1,3 = similar to HD66789R */

#ifdef HAVE_LCD_SLEEP
/* The panel off, of every lcd_type: by lcd_sleep(), as the backlight thread
   asks while the iPod sleeps; on by lcd_awake(); by lcd_shutdown() too.
   Nothing is sent to it while it's off, nor while a sequence of type 1 or 3
   switches it either way (lcd_switching). Read on either core: uncached */
static bool lcd_off SHAREDBSS_ATTR;
/* lcd_type 1 or 3: a sequence switching the panel off or on under way,
   lcd_off all along. Apple's waits in them, 330 ms off, 230 and 210 ms on,
   are slept (lcd_wait_us()). Set and read by the CPU's threads; cleared
   also with interrupts off, by the HANG screen's lcd_awake_crash() and
   ROLO's lcd_awake_rolo() */
static bool lcd_switching;
/* the updates sent, for lcd_awake_redrawn()'s wait; under lcd_cl */
static unsigned int lcd_updates SHAREDBSS_ATTR;
#if NUM_CORES > 1
/* the panel's power changes between the commands of no update, from either
   core: mpegplayer's video thread updates from the COP */
static struct corelock lcd_cl SHAREDBSS_ATTR;
#endif
/* those sequences one at a time: the backlight thread's, and
   lcd_shutdown()'s from the thread that powers off; the CPU's threads
   only */
static struct mutex lcd_switch_mtx;

#if NUM_CORES > 1 && !defined(BOOTLOADER)
/* With interrupts off, as panicf, UIE and the HANG screen draw (on the CPU),
   the other core's update is waited for 50 ms at most, then the panel drawn
   all the same, as the Video's BCM is taken (lcd_take_bcm()): a COP stuck
   in an update would hold the lock for good. Only the CPU's crash screen
   sets this, and only an unlock there acts on it: any other took the lock
   as always and gives it back. */
static bool lcd_lock_skipped;

static inline bool lcd_crash_drawing(void)
{
    return !irq_enabled() && CURRENT_CORE == CPU;
}
#endif

static inline void lcd_lock(void)
{
#if NUM_CORES > 1
#ifndef BOOTLOADER
    if (lcd_crash_drawing())
    {
        const unsigned long start = USEC_TIMER;
        while (!corelock_try_lock(&lcd_cl))
        {
            if (USEC_TIMER - start > 50000)
            {
                lcd_lock_skipped = true;
                return;
            }
        }
        return;
    }
#endif
    corelock_lock(&lcd_cl);
#endif
}

static inline void lcd_unlock(void)
{
#if NUM_CORES > 1
#ifndef BOOTLOADER
    if (lcd_lock_skipped && lcd_crash_drawing())
    {
        lcd_lock_skipped = false;
        return;
    }
#endif
    corelock_unlock(&lcd_cl);
#endif
}
#endif /* HAVE_LCD_SLEEP */

static inline void lcd_wait_write(void)
{
    while (LCD2_PORT & LCD2_BUSY_MASK);
}

static void lcd_cmd_data(unsigned cmd, unsigned data)
{
    if ((lcd_type&1) == 0) {  /* 16 bit transfers */
        lcd_wait_write();
        LCD2_PORT = LCD2_CMD_MASK | cmd;
        lcd_wait_write();
        LCD2_PORT = LCD2_CMD_MASK | data;
    } else {
        lcd_wait_write();
        LCD2_PORT = LCD2_CMD_MASK;
        LCD2_PORT = LCD2_CMD_MASK | cmd;
        lcd_wait_write();
        LCD2_PORT = LCD2_DATA_MASK | (data >> 8);
        LCD2_PORT = LCD2_DATA_MASK | (data & 0xff);
    }
}

/*** hardware configuration ***/

#ifdef HAVE_LCD_CONTRAST
void lcd_set_contrast(int val)
{
  /* TODO: Implement lcd_set_contrast() */
  (void)val;
}
#endif

#ifdef HAVE_LCD_INVERT
void lcd_set_invert_display(bool yesno)
{
#ifdef IPOD_NANO    /* this has only been tested on the ipod nano */
    lcd_cmd_data(0x07, 0x73 | (yesno ? 0 : (1<<2)));
#endif
}
#endif

#ifdef HAVE_LCD_FLIP
/* turn the display upside down (call lcd_update() afterwards) */
void lcd_set_flip(bool yesno)
{
  /* TODO: Implement lcd_set_flip() */
  (void)yesno;
}
#endif

#if defined(HAVE_LCD_SHUTDOWN) || defined(HAVE_LCD_SLEEP)
/* lcd_type 0 and 2: the panel off, as Apple's firmware turns it off (in its
   1.x osos at 0x169b68, the same sequence; 1.2.1's at 0x1a0cb0, its driver
   0, which drives both types) */
static void lcd_type0_off(void)
{
    lcd_cmd_data(0x00EF, 0x0000);
    lcd_cmd_data(0x0080, 0x0000); udelay(1000);
    lcd_cmd_data(0x0001, 0x0001);
}

/* A sequence of lcd_type 1 or 3, as Apple's firmware sends it: registers'
   values and the waits between them */
struct lcd_seq
{
    unsigned short reg; /* the register, or one of these: */
    unsigned short val;
};
#define LCD_SEQ_MS   0x100 /* a wait of val milliseconds at least */
#define LCD_SEQ_US   0x101 /* a wait of val microseconds at least */
#define LCD_SEQ_SYNC 0x102 /* four zero command bytes, as Apple's sends a
                              type 3 panel before its first register */

/* us microseconds at least: a tick or more slept by a thread, sleep()
   waiting its ticks in full; less, or with interrupts off, as for the HANG
   screen, counted out */
static void lcd_wait_us(unsigned long us)
{
    if (irq_enabled() && us >= 1000000 / HZ)
        sleep((us * HZ + 999999) / 1000000);
    else
    {
        const unsigned long start = USEC_TIMER;
        while (USEC_TIMER - start < us);
    }
}

static void lcd_send_seq(const struct lcd_seq *seq, size_t count)
{
    for (; count > 0; count--, seq++)
    {
        if (seq->reg == LCD_SEQ_MS)
            lcd_wait_us(seq->val * 1000UL);
        else if (seq->reg == LCD_SEQ_US)
            lcd_wait_us(seq->val);
        else if (seq->reg == LCD_SEQ_SYNC)
        {
            for (int i = 0; i < 4; i++)
            {
                lcd_wait_write();
                LCD2_PORT = LCD2_CMD_MASK;
            }
        }
        else
            lcd_cmd_data(seq->reg, seq->val);
    }
}

/* lcd_type 1 off, as Apple's firmware 1.2.1 turns it off, asleep and at a
   power-off alike (its osos at 0x1a0830, driver 1) */
static const struct lcd_seq lcd_type1_off[] =
{
    { 0x07, 0x0236 }, { LCD_SEQ_MS, 40 },
    { 0x07, 0x0226 }, { LCD_SEQ_MS, 40 },
    { 0x07, 0x0204 },
    { 0x10, 0x7574 }, { LCD_SEQ_MS, 200 },
    { 0x10, 0x7504 }, { LCD_SEQ_MS, 50 },
    { 0x10, 0x0501 },
};

/* lcd_type 3 off: the osos at 0x1a0a40, driver 3; as lcd_type1_off */
static const struct lcd_seq lcd_type3_off[] =
{
    { 0x07, 0x4016 }, { LCD_SEQ_MS, 20 },
    { 0x59, 0x0011 }, { LCD_SEQ_MS, 20 },
    { 0x59, 0x0003 }, { LCD_SEQ_MS, 20 },
    { 0x59, 0x0002 }, { LCD_SEQ_MS, 20 },
    { 0x10, 0x6360 }, { LCD_SEQ_MS, 200 },
    { 0x10, 0x6300 }, { LCD_SEQ_MS, 50 },
    { 0x10, 0x0300 },
    { 0x59, 0x0000 },
    { 0x07, 0x4004 },
    { 0x10, 0x0301 },
};
#endif

#ifdef HAVE_LCD_SLEEP
/* lcd_type 1 on again, as Apple's firmware 1.2.1 powers it on (its osos at
   0x1a07fc): out of standby, then its init (0x19faa4). Each update here
   sets its own registers again: R03's entry mode, the window and the
   address; the others keep the init's values, which Apple's firmware runs
   with after its own wake */
static const struct lcd_seq lcd_type1_on[] =
{
    { 0x00, 0x0001 }, { LCD_SEQ_MS, 10 },
    { 0x10, 0x0504 },
    /* the init */
    { 0x11, 0x0004 }, { 0x12, 0x0004 }, { 0x13, 0x100f },
    { 0x10, 0x0004 }, { 0x10, 0x0064 },
    { 0x11, 0x0204 }, { 0x12, 0x0014 }, { LCD_SEQ_MS, 40 },
    { 0x13, 0x300f }, { 0x10, 0x0560 }, { LCD_SEQ_MS, 100 },
    { 0x01, 0x0a1b }, { 0x02, 0x0700 }, { 0x03, 0x0028 },
    { 0x04, 0x0000 }, { 0x05, 0x0000 }, { 0x08, 0x0503 },
    { 0x09, 0x0010 }, { 0x0b, 0x0008 }, { 0x0c, 0x0000 },
    { 0x0d, 0x8611 }, { 0x0e, 0x0611 }, { 0x0f, 0x0016 },
    { 0x21, 0x0000 }, { 0x22, 0x0000 }, { 0x23, 0x0000 }, { 0x24, 0x0000 },
    { 0x30, 0x0000 }, { 0x31, 0x0401 }, { 0x32, 0x0305 }, { 0x33, 0x0000 },
    { 0x34, 0x0104 }, { 0x35, 0x0603 }, { 0x36, 0x0707 }, { 0x37, 0x0000 },
    { 0x38, 0x0f01 }, { 0x39, 0x0309 },
    { 0x40, 0x0002 }, { 0x41, 0x00ec }, { 0x42, 0xdf04 }, { 0x43, 0xffff },
    { 0x44, 0xaf00 }, { 0x45, 0xdb00 },
    { 0x10, 0x6560 },
    { 0x07, 0x0205 }, { LCD_SEQ_MS, 40 },
    { 0x07, 0x0225 }, { 0x07, 0x0227 }, { LCD_SEQ_MS, 40 },
    { 0x07, 0x0237 },
};

/* lcd_type 3 on again: the osos at 0x1a0a14, then its init at 0x1a00d4; as
   lcd_type1_on */
static const struct lcd_seq lcd_type3_on[] =
{
    { 0x00, 0x0001 }, { 0x10, 0x0300 },
    /* the init */
    { 0x00, 0x0001 }, { LCD_SEQ_MS, 10 }, { LCD_SEQ_SYNC, 0 },
    { 0x07, 0x4005 }, { LCD_SEQ_MS, 20 },
    { 0x59, 0x0000 },
    { 0x01, 0x001b }, { 0x02, 0x0700 }, { 0x03, 0x0230 },
    { 0x08, 0x0402 }, { 0x09, 0x0000 }, { 0x0b, 0x0000 }, { 0x0c, 0x0000 },
    { 0x0d, 0x0409 }, { 0x0e, 0x0409 },
    { 0x30, 0x0000 }, { 0x31, 0x0100 }, { 0x32, 0x0104 }, { 0x33, 0x0400 },
    { 0x34, 0x0306 }, { 0x35, 0x0706 }, { 0x36, 0x0707 }, { 0x37, 0x0004 },
    { 0x38, 0x0000 }, { 0x39, 0x0000 }, { 0x3a, 0x0001 },
    { 0x44, 0xaf00 }, { 0x45, 0xdb00 }, { 0x42, 0xdb00 }, { 0x21, 0x0000 },
    { 0x50, 0x0000 }, { 0x51, 0x0e00 }, { 0x52, 0x0d01 }, { 0x53, 0x0000 },
    { 0x58, 0x0000 }, { 0x5a, 0x0e01 },
    { 0x11, 0x0812 }, { 0x12, 0x0003 }, { 0x13, 0x0909 },
    { 0x10, 0x0040 }, { LCD_SEQ_MS, 40 },
    { 0x10, 0x0340 }, { LCD_SEQ_MS, 60 },
    { 0x10, 0x3340 },
    { 0x07, 0x4007 }, { LCD_SEQ_US, 300 },
    { 0x07, 0x4017 },
    { 0x5b, 0x0000 },
    { 0x59, 0x0011 }, { LCD_SEQ_MS, 20 },
    { 0x59, 0x0011 }, { LCD_SEQ_MS, 20 },
    { 0x59, 0x0071 }, { LCD_SEQ_MS, 20 },
    { 0x59, 0x03f5 }, { LCD_SEQ_MS, 20 },
};

/* lcd_type 1 or 3 off, unless it is already, with no update after;
   under lcd_switch_mtx */
static void lcd_off13(void)
{
    lcd_lock();
    const bool was_off = lcd_off;
    lcd_off = true;
    lcd_switching = !was_off;
    lcd_unlock();
    if (was_off)
        return;

    if (lcd_type == 1)
        lcd_send_seq(lcd_type1_off, ARRAYLEN(lcd_type1_off));
    else
        lcd_send_seq(lcd_type3_off, ARRAYLEN(lcd_type3_off));
    lcd_switching = false;
}

/* lcd_type 1 or 3 on again; lcd_off still set, as nothing else may be sent
   meanwhile */
static void lcd_on13(void)
{
    if (lcd_type == 1)
        lcd_send_seq(lcd_type1_on, ARRAYLEN(lcd_type1_on));
    else
        lcd_send_seq(lcd_type3_on, ARRAYLEN(lcd_type3_on));
}
#endif /* HAVE_LCD_SLEEP */

/* LCD init */
void lcd_init_device(void)
{
#if defined(HAVE_LCD_SLEEP) && NUM_CORES > 1
    corelock_init(&lcd_cl);
#endif
#ifdef HAVE_LCD_SLEEP
    mutex_init(&lcd_switch_mtx);
#endif
#if CONFIG_LCD == LCD_IPODCOLOR
    if (IPOD_HW_REVISION == 0x60000) {
        lcd_type = 0;
    } else {
        lcd_type = (GPIOA_INPUT_VAL & 0x2) | ((GPIOA_INPUT_VAL & 0x10) >> 4);
    }
    if ((lcd_type&1) == 0) {
        lcd_cmd_data(0xef, 0x0);
        lcd_cmd_data(0x01, 0x0);
        lcd_cmd_data(0x80, 0x1);
        lcd_cmd_data(0x10, 0xc);
        lcd_cmd_data(0x18, 0x6);
        lcd_cmd_data(0x7e, 0x4);
        lcd_cmd_data(0x7e, 0x5);
        lcd_cmd_data(0x7f, 0x1);
    }
#elif CONFIG_LCD == LCD_IPODNANO
    /* iPodLinux doesn't appear have any LCD init code for the Nano */
#endif
}

#ifdef HAVE_LCD_PANEL_INFO
void lcd_get_panel_info(struct lcd_panel_info *info)
{
    info->type = lcd_type;
    info->hw_revision = IPOD_HW_REVISION;
}
#endif

#ifdef HAVE_LCD_SHUTDOWN
void lcd_shutdown(void) {
    /* Immediately switch off the backlight to avoid flashing. */
#if defined(IPOD_NANO)
    _backlight_hw_enable(false);
#elif defined(IPOD_COLOR)
    backlight_hw_off();
#endif

    if ((lcd_type&1) == 0) {
        /* lcd_type 0 and 2 */
#ifdef HAVE_LCD_SLEEP
        /* once, if lcd_sleep() hasn't already; and no update after */
        lcd_lock();
        if (!lcd_off)
            lcd_type0_off();
        lcd_off = true;
        lcd_unlock();
#else
        lcd_type0_off();
#endif
    } else {
        /* lcd_type 1 and 3 */
#ifdef HAVE_LCD_SLEEP
        /* once, if lcd_sleep() hasn't already, after a sequence of the
           backlight thread's under way; and no update after */
        mutex_lock(&lcd_switch_mtx);
        lcd_off13();
        mutex_unlock(&lcd_switch_mtx);
#else
        if (lcd_type == 1)
            lcd_send_seq(lcd_type1_off, ARRAYLEN(lcd_type1_off));
        else
            lcd_send_seq(lcd_type3_off, ARRAYLEN(lcd_type3_off));
#endif
    }
}
#endif

/* Helper function to set up drawing region and start drawing */
static void lcd_setup_drawing_region(int x, int y, int width, int height)
{
    int y0, x0, y1, x1;
    
    /* calculate the drawing region */
#if CONFIG_LCD == LCD_IPODNANO
    y0 = x;                         /* start horiz */
    y1 = (x + width) - 1;           /* max horiz */
    x0 = y;                         /* start vert */
    x1 = (y + height) - 1;          /* max vert */
#elif CONFIG_LCD == LCD_IPODCOLOR
    y0 = y;                         /* start vert */
    y1 = (y + height) - 1;          /* end vert */
    x1 = (LCD_WIDTH - 1) - x;       /* end horiz */
    x0 = (x1 - width) + 1;          /* start horiz */
#endif

    /* setup the drawing region */
    if ((lcd_type&1) == 0) {
#if CONFIG_LCD == LCD_IPODCOLOR
        /* lcd_update_rect() leaves the panel taking columns */
        lcd_cmd_data(LCD_TYPE0_ENTRY_MODE, LCD_TYPE0_ENTRY_ROWS);
#endif
        /* x0 and x1 need to be swapped until 
         * proper direction setup is added */
        lcd_cmd_data(0x12, y0);      /* start vert */
        lcd_cmd_data(0x13, x1);      /* start horiz */
        lcd_cmd_data(0x15, y1);      /* end vert */
        lcd_cmd_data(0x16, x0);      /* end horiz */
    } else {
#if CONFIG_LCD == LCD_IPODCOLOR
        /* as for type 0 */
        lcd_cmd_data(LCD_TYPE13_ENTRY_MODE, LCD_TYPE13_ENTRY_ROWS);
#endif
        /* max horiz << 8 | start horiz */
        lcd_cmd_data(LCD_CNTL_HORIZ_RAM_ADDR_POS, (y1 << 8) | y0);
        /* max vert << 8 | start vert */
        lcd_cmd_data(LCD_CNTL_VERT_RAM_ADDR_POS, (x1 << 8) | x0);

        /* start vert = max vert */
#if CONFIG_LCD == LCD_IPODCOLOR
        x0 = x1;
#endif

        /* position cursor (set AD0-AD15) */
        /* start vert << 8 | start horiz */
        lcd_cmd_data(LCD_CNTL_RAM_ADDR_SET, ((x0 << 8) | y0));

        /* start drawing */
        lcd_wait_write();
        LCD2_PORT = LCD2_CMD_MASK;
        LCD2_PORT = (LCD2_CMD_MASK|LCD_CNTL_WRITE_TO_GRAM);
    }
}

/* Line write helper function for lcd_yuv_blit. Writes two lines of yuv420. */
extern void lcd_write_yuv420_lines(unsigned char const * const src[3],
                                   const unsigned int lcd_baseadress,
                                   int width,
                                   int stride);

/* Performance function to blit a YUV bitmap directly to the LCD */
void lcd_blit_yuv(unsigned char * const src[3],
                  int src_x, int src_y, int stride,
                  int x, int y, int width, int height)
{
    int z;
    unsigned char const * yuv_src[3];

    width  = (width  + 1) & ~1; /* ensure width is even  */
    height = (height + 1) & ~1; /* ensure height is even */

#ifdef HAVE_LCD_SLEEP
    lcd_lock();
    if (lcd_off)
    {
        lcd_unlock();
        return;
    }
#endif

    lcd_setup_drawing_region(x, y, width, height);

    z = stride * src_y;
    yuv_src[0] = src[0] + z + src_x;
    yuv_src[1] = src[1] + (z >> 2) + (src_x >> 1);
    yuv_src[2] = src[2] + (yuv_src[1] - src[1]);

    while (height > 0) {
        int r, h, pixels_to_write;

        pixels_to_write = (width * height) * 2;
        h = height;

        /* calculate how much we can do in one go */
        if (pixels_to_write > 0x10000) {
            h = ((0x10000/2) / width) & ~1; /* ensure h is even */
            pixels_to_write = (width * h) * 2;
        }
        
        LCD2_BLOCK_CTRL   = 0x10000080;
        LCD2_BLOCK_CONFIG = 0xc0010000 | (pixels_to_write - 1);
        LCD2_BLOCK_CTRL   = 0x34000000;

        r = h>>1; /* lcd_write_yuv420_lines writes two lines at once */
        do {
            lcd_write_yuv420_lines(yuv_src, LCD2_BASE, width, stride);
            yuv_src[0] += stride << 1;
            yuv_src[1] += stride >> 1;
            yuv_src[2] += stride >> 1;
        } while (--r > 0);
        
        /* transfer of pixels_to_write bytes finished */
        while (!(LCD2_BLOCK_CTRL & LCD2_BLOCK_READY));
        LCD2_BLOCK_CONFIG = 0;

        height -= h;
    }
#ifdef HAVE_LCD_SLEEP
    lcd_unlock();
#endif
}

/* Helper function writes 'count' consecutive pixels from src to LCD IF */
static void lcd_write_line(int count, unsigned long *src)
{
    do {
#if LCD_PIXELFORMAT == RGB565
        /* the panel takes each pixel's bytes the other way round than the
           framebuffer, which is RGB565 as on the iPod Video (ipodcolor.h) */
        unsigned long p = *src++;
        p = ((p & 0x00ff00ff) << 8) | ((p >> 8) & 0x00ff00ff);
        while (!(LCD2_BLOCK_CTRL & LCD2_BLOCK_TXOK)); /* FIFO wait */
        LCD2_BLOCK_DATA = p;                          /* output 2 pixels */
#else
        while (!(LCD2_BLOCK_CTRL & LCD2_BLOCK_TXOK)); /* FIFO wait */
        LCD2_BLOCK_DATA = *src++;                     /* output 2 pixels */
#endif
        count -= 2;
    } while (count > 0);
}

#ifdef HAVE_LCD_TINT
/* The two pixels of a word warmed (lcd_set_tint()), as lcd-as-video.S warms
   them: a field of either times a gain under 256 stays within its halfword */
static inline unsigned long tint_pair(unsigned long p, unsigned long green,
                                      unsigned long blue)
{
    const unsigned long b = ((p & 0x001f001f) * blue >> 8) & 0x001f001f;
    const unsigned long g = (((p >> 5) & 0x003f003f) * green >> 8) & 0x003f003f;
    return (p & 0xf800f800) | b | g << 5;
}

/* lcd_write_line() warmed by tint. Its arithmetic goes on while the FIFO
   empties: the bus takes about 50 cycles a word (LCD_BUS_CYCLES_PX) */
static void lcd_write_line_tint(int count, unsigned long *src,
                                unsigned int tint)
{
    const unsigned long green = (tint >> 8) & 0xff, blue = tint & 0xff;
    do {
        unsigned long p = tint_pair(*src++, green, blue);
        p = ((p & 0x00ff00ff) << 8) | ((p >> 8) & 0x00ff00ff); /* as above */
        while (!(LCD2_BLOCK_CTRL & LCD2_BLOCK_TXOK)); /* FIFO wait */
        LCD2_BLOCK_DATA = p;                          /* output 2 pixels */
        count -= 2;
    } while (count > 0);
}

/* lcd_write_line(), warmed if tint: lcd_tint as read for the rectangle.
   Inlined: a test and a branch more than before, untinted */
static FORCE_INLINE void write_line(int count, unsigned long *src,
                                    unsigned int tint)
{
    if (tint)
        lcd_write_line_tint(count, src, tint);
    else
        lcd_write_line(count, src);
}
#else
#define write_line(count, src, tint) lcd_write_line(count, src)
#endif

/* The rectangle within the screen; false if nothing's left of it. Out of the
   screen, the panel's region and the count of pixels sent wouldn't agree */
static bool clip_rect(int *x, int *y, int *width, int *height)
{
    if (*x < 0)
    {
        *width += *x;
        *x = 0;
    }
    if (*y < 0)
    {
        *height += *y;
        *y = 0;
    }
    if (*x + *width > LCD_WIDTH)
        *width = LCD_WIDTH - *x;
    if (*y + *height > LCD_HEIGHT)
        *height = LCD_HEIGHT - *y;

    if ((*width <= 0) || (*height <= 0))
        return false; /* Nothing left to do. */

    return true;
}

#if CONFIG_LCD == LCD_IPODCOLOR
/* Writes 'pairs' pairs of pixels down a column, from 'src', to LCD IF. Not
   inlined: its loop stays in registers then */
static NO_INLINE void lcd_write_column(const fb_data *src, int pairs)
{
    do {
        unsigned long p = src[0] | ((unsigned long)src[LCD_WIDTH] << 16);
        src += 2*LCD_WIDTH;
#if LCD_PIXELFORMAT == RGB565
        p = ((p & 0x00ff00ff) << 8) | ((p >> 8) & 0x00ff00ff); /* as above */
#endif
        while (!(LCD2_BLOCK_CTRL & LCD2_BLOCK_TXOK)); /* FIFO wait */
        LCD2_BLOCK_DATA = p;                          /* output 2 pixels */
    } while (--pairs);
}

#ifdef HAVE_LCD_TINT
/* lcd_write_column() warmed by tint, as lcd_write_line_tint() */
static NO_INLINE void lcd_write_column_tint(const fb_data *src, int pairs,
                                            unsigned int tint)
{
    const unsigned long green = (tint >> 8) & 0xff, blue = tint & 0xff;
    do {
        unsigned long p = src[0] | ((unsigned long)src[LCD_WIDTH] << 16);
        src += 2*LCD_WIDTH;
        p = tint_pair(p, green, blue);
        p = ((p & 0x00ff00ff) << 8) | ((p >> 8) & 0x00ff00ff); /* as above */
        while (!(LCD2_BLOCK_CTRL & LCD2_BLOCK_TXOK)); /* FIFO wait */
        LCD2_BLOCK_DATA = p;                          /* output 2 pixels */
    } while (--pairs);
}
#endif

/* The panel's region for a rectangle sent column by column, in the order the
   panel refreshes them (LCD_TYPE0_ENTRY_COLUMNS, LCD_TYPE13_ENTRY_COLUMNS) */
static void lcd_columns_region(int x, int y, int width, int height)
{
    /* the panel's address of our rightmost column, the first */
    const int v0 = (LCD_WIDTH - 1) - (x + width - 1);

    if ((lcd_type&1) == 0) {
        lcd_cmd_data(LCD_TYPE0_ENTRY_MODE, LCD_TYPE0_ENTRY_COLUMNS);
        lcd_cmd_data(0x12, y);                             /* start vert */
        lcd_cmd_data(0x13, v0);                            /* start horiz */
        lcd_cmd_data(0x15, y + height - 1);                /* end vert */
        lcd_cmd_data(0x16, (LCD_WIDTH - 1) - x);           /* end horiz */
    } else {
        lcd_cmd_data(LCD_TYPE13_ENTRY_MODE, LCD_TYPE13_ENTRY_COLUMNS);
        lcd_cmd_data(LCD_CNTL_HORIZ_RAM_ADDR_POS, ((y + height - 1) << 8) | y);
        lcd_cmd_data(LCD_CNTL_VERT_RAM_ADDR_POS,
                     (((LCD_WIDTH - 1) - x) << 8) | v0);
        lcd_cmd_data(LCD_CNTL_RAM_ADDR_SET, (v0 << 8) | y);

        lcd_wait_write();
        LCD2_PORT = LCD2_CMD_MASK;
        LCD2_PORT = (LCD2_CMD_MASK|LCD_CNTL_WRITE_TO_GRAM);
    }
}

/* The panel's frame time. A write that crosses the screen as fast as the
   refresh does can't meet it, wherever each starts, so each column gets
   1/LCD_WIDTH of a frame. Faster or slower, the two would meet in about
   |1 - write/frame| of whole-screen updates, fewer of narrower ones, and
   that frame would show the picture cut along a column. On the iPod Photo
   M9829 the refresh is 60 Hz: 16.667 ms per screen showed no tearing,
   16.0 and 16.333 a rare cut, 15 and 17 more */
#define LCD_FRAME_US        16667
/* Paced from this height: text lines, 12 px and up in the 220x176 themes,
   and list rows, 22 and up, are. Thinner bars aren't: Updating Library's,
   6 px, Modern's and Neo's, 9 and 11. From one of their steps to the next
   only a bar's end changes, so a cut through it can't show */
#define LCD_PACE_HEIGHT     12
/* The LCD bus runs at the CPU's clock, a pixel in about 25 of its cycles:
   a screen takes 12 ms at 80 MHz, 31 at 30 */
#define LCD_BUS_CYCLES_PX   26

/* Every lcd_type: the rectangle column by column, in the order the panel
   refreshes them, at the pace above, tuned on a type 0 panel */
static void lcd_update_rect_columns(int x, int y, int width, int height)
{
    /* paced where a cut could be seen: not in a bar, nor with the backlight
       off, unless boosted for a whole screen, as for a button's redraw, which
       may come before the backlight thread lights the screen */
    bool pace = height >= LCD_PACE_HEIGHT;
#if defined(HAVE_BACKLIGHT) && !defined(BOOTLOADER)
    if (pace && !is_backlight_on(true))
        pace = cpu_frequency == CPUFREQ_MAX &&
               width == LCD_WIDTH && height == LCD_HEIGHT;
#endif

    if (lcd_type & 1) {
        /* the high speed write mode's groups of 4 down each column, from a
           multiple of 4, and 8 at least: at the bottom edge, from 168 */
        height += y & 3;
        y &= ~3;
        height = MAX((height + 3) & ~3, 8);
        if (y + height > LCD_HEIGHT)
            y = LCD_HEIGHT - height;
    } else {
        /* the pixels go in pairs down each column */
        height += y & 1;
        y &= ~1;
        height = (height + 1) & ~1;
    }

    /* a column's slot, in 1/16 us */
    const unsigned long step = (LCD_FRAME_US << 4) / LCD_WIDTH;

#if defined(HAVE_ADJUSTABLE_CPU_FREQ) && !defined(BOOTLOADER)
    /* boosted if its columns don't fit their slots at this clock, as a
       whole screen's don't at 30 MHz. Not with interrupts off (a panic's
       screen); nor on the COP, by choice: nothing there needs the pace */
    const bool boost = pace && cpu_frequency != CPUFREQ_MAX &&
                       irq_enabled() && CURRENT_CORE == CPU &&
                       (unsigned long)height * (LCD_BUS_CYCLES_PX << 4) >
                       step * (cpu_frequency / 1000000);
    if (boost)
        cpu_boost(true);
#endif

    lcd_columns_region(x, y, width, height);

    /* horiz runs against our x: the rightmost column goes first */
    const fb_data *column = FBADDR(x + width - 1, y);
    const int column_bytes = height * sizeof(fb_data);
#ifdef HAVE_LCD_TINT
    const unsigned int tint = lcd_tint;
#endif
    unsigned long slot = USEC_TIMER << 4;

    while (width > 0) {
        int c, columns = width;

        /* calculate how much we can do in one go */
        if (columns * column_bytes > 0x10000)
            columns = 0x10000 / column_bytes;

        LCD2_BLOCK_CTRL   = 0x10000080;
        LCD2_BLOCK_CONFIG = 0xc0010000 | (columns * column_bytes - 1);
        LCD2_BLOCK_CTRL   = 0x34000000;

        for (c = 0; c < columns; c++, column--) {
#ifdef HAVE_LCD_TINT
            if (tint)
                lcd_write_column_tint(column, height / 2, tint);
            else
#endif
            lcd_write_column(column, height / 2);

            /* to the next column's slot, if there's one */
            slot += step;
            if (pace && (c < columns - 1 || width > columns))
                while ((long)(slot - (USEC_TIMER << 4)) > 0);
        }

        /* transfer of the block finished */
        while (!(LCD2_BLOCK_CTRL & LCD2_BLOCK_READY));
        LCD2_BLOCK_CONFIG = 0;

        width -= columns;
    }

    /* back in the row order, for a firmware started from this one without a
       reset (ROLO after a USB copy, the bootloader's jump): no earlier
       firmware sets R03 on these panels, and their rows need it */
    if (lcd_type & 1)
        lcd_cmd_data(LCD_TYPE13_ENTRY_MODE, LCD_TYPE13_ENTRY_ROWS);

#if defined(HAVE_ADJUSTABLE_CPU_FREQ) && !defined(BOOTLOADER)
    if (boost)
        cpu_boost(false);
#endif
}
#endif /* CONFIG_LCD == LCD_IPODCOLOR */

/* The framebuffer's rectangle, within the screen, to the panel */
static void write_rect(int x, int y, int width, int height)
{
    unsigned long *addr;

#if CONFIG_LCD == LCD_IPODCOLOR
    /* every lcd_type; the rows below are the Nano's */
    lcd_update_rect_columns(x, y, width, height);
    return;
#endif

    /* x and width even, to read the framebuffer 32 bits at a time */
    width = (width + (x & 1) + 1) & ~1;
    x &= ~1;

    lcd_setup_drawing_region(x, y, width, height);

    addr = (unsigned long*)FBADDR(x, y);
#ifdef HAVE_LCD_TINT
    const unsigned int tint = lcd_tint;
#endif

    while (height > 0) {
        int r, h, pixels_to_write;

        pixels_to_write = (width * height) * 2;
        h = height;

        /* calculate how much we can do in one go */
        if (pixels_to_write > 0x10000) {
            h = ((0x10000/2) / width) & ~1; /* ensure h is even */
            pixels_to_write = (width * h) * 2;
        }

        LCD2_BLOCK_CTRL   = 0x10000080;
        LCD2_BLOCK_CONFIG = 0xc0010000 | (pixels_to_write - 1);
        LCD2_BLOCK_CTRL   = 0x34000000;

        if (LCD_WIDTH == width) {
            /* for each row and column in a single call */
            write_line(h*width, addr, tint);
            addr += LCD_WIDTH/2*h;
        } else {
            /* for each row */
            for (r = 0; r < h; r++) {
                write_line(width, addr, tint);
                addr += LCD_WIDTH/2;
            }
        }

        /* transfer of pixels_to_write bytes finished */
        while (!(LCD2_BLOCK_CTRL & LCD2_BLOCK_READY));
        LCD2_BLOCK_CONFIG = 0;

        height -= h;
    }
}

/* Update a fraction of the display. */
void lcd_update_rect(int x, int y, int width, int height)
{
    lcd_update_filter_rect(x, y, width, height);
    /* a screen drawn in full before it shows, as for the menus' slide: the
       driver holds its updates, as the iPod Video's does */
    if (lcd_update_held(&x, &y, &width, &height))
        return;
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

#ifdef HAVE_LCD_SLEEP
    lcd_lock();
    if (!lcd_off)
    {
        write_rect(x, y, width, height);
        lcd_updates++;
    }
    lcd_unlock();
#else
    write_rect(x, y, width, height);
#endif
}

/* Update the display.
   This must be called after all other LCD functions that change the display. */
void lcd_update(void)
{
    lcd_update_rect(0, 0, LCD_WIDTH, LCD_HEIGHT);
}

#ifdef HAVE_LCD_SLEEP
/* From the backlight thread, the light off */
void lcd_sleep(void)
{
    if (lcd_type & 1)
    {
        /* off already, or lcd_shutdown()'s sequence under way */
        if (lcd_off)
            return;
#ifdef HAVE_HOLD_CLICKS
        /* a Hold Clicks pattern's second pulse at its tick, not after the
           330 ms below */
        backlight_hold_clicks_finish();
#endif
        /* its waits yield: one sequence at a time */
        mutex_lock(&lcd_switch_mtx);
        lcd_off13();
        mutex_unlock(&lcd_switch_mtx);
        return;
    }

    /* lcd_type 0 and 2 */
    lcd_lock();
    if (!lcd_off)
    {
        lcd_type0_off();
        lcd_off = true;
    }
    lcd_unlock();
}

/* lcd_type 0 and 2, under lcd_cl, the panel off */
static void lcd_power_on(void)
{
    /* as Apple's firmware powers it on (in its 1.x osos at 0x169b68; 1.2.1's
       at 0x1a0c60, its driver 0), which sets none of lcd_init_device()'s
       other registers again */
    lcd_cmd_data(0xef, 0x0);
    lcd_cmd_data(0x01, 0x0);
    lcd_cmd_data(0x80, 0x1); udelay(1000);
    lcd_cmd_data(0x7e, 0x5);
    lcd_cmd_data(0x7f, 0x1);
    lcd_off = false;
}

#ifdef HAVE_HANG_CATCHER
/* lcd_awake() for the HANG screen (panic.c), interrupts off: without the
   activation's event, whose handlers would draw, and with its lock bounded
   (lcd_lock()); the screen is drawn whole right after */
void lcd_awake_crash(void)
{
    if (!lcd_off)
        return;
    lcd_lock();
    if (lcd_off)
    {
        if (lcd_type & 1)
        {
            /* Apple's waits counted out (lcd_wait_us()); a sequence the
               crash stopped midway is overtaken by the whole power-on */
            lcd_on13();
            lcd_off = false;
            lcd_switching = false;
        }
        else
            lcd_power_on();
    }
    lcd_unlock();
}
#endif

/* ROLO's (rolo.c), interrupts off, just before the jump: lcd_init_device()
   sends types 1 and 3 nothing, as the flash's loader sets them up, so the
   started firmware needs them on. Powered on as for the HANG screen, also
   from a sequence stopped midway; no light, no picture */
void lcd_awake_rolo(void)
{
    if (!(lcd_type & 1) || !lcd_off)
        return;
    lcd_lock();
    lcd_on13();
    /* the rows, as every update leaves R03 (lcd_update_rect_columns()) */
    lcd_cmd_data(LCD_TYPE13_ENTRY_MODE, LCD_TYPE13_ENTRY_ROWS);
    lcd_off = false;
    lcd_switching = false;
    lcd_unlock();
}

/* From the backlight thread: before the light comes on (lcd_awake_redrawn()),
   as the iPod's sleep ends, the light off (backlight.c), and at a shutdown */
void lcd_awake(void)
{
    /* without the lock while it's on, as it is at every light: only the CPU's
       threads change it, which switch only as they yield */
    if (!lcd_off)
        return;

    if (lcd_type & 1)
    {
#ifdef HAVE_HOLD_CLICKS
        /* as in lcd_sleep() */
        backlight_hold_clicks_finish();
#endif
        /* its waits yield: one sequence at a time, and lcd_off kept all
           along, so that no update comes between its registers */
        mutex_lock(&lcd_switch_mtx);
        if (!lcd_off)
        {
            mutex_unlock(&lcd_switch_mtx);
            return;
        }
        lcd_switching = true;
        lcd_on13();
        lcd_lock();
        lcd_off = false;
        /* as below */
        write_rect(0, 0, LCD_WIDTH, LCD_HEIGHT);
        lcd_unlock();
        lcd_switching = false;
        mutex_unlock(&lcd_switch_mtx);
        send_event(LCD_EVENT_ACTIVATION, NULL);
        return;
    }

    /* lcd_type 0 and 2 */
    lcd_lock();
    if (!lcd_off)
    {
        lcd_unlock();
        return;
    }

    lcd_power_on();

    /* the framebuffer's whole picture before the light shows the panel,
       whatever the panel kept, and whatever lcd_update_held() would hold:
       none of the updates since it went off reached it */
    write_rect(0, 0, LCD_WIDTH, LCD_HEIGHT);
    lcd_unlock();

    /* what wasn't drawn for a screen off (lcd_active()), drawn now */
    send_event(LCD_EVENT_ACTIVATION, NULL);
}

/* As the light comes on (backlight-4g_color.c): the panel on, if it was off,
   and the light kept back until the screens that stopped drawing while it
   was off (lcd_active()) have drawn again, the status bar's clock first:
   their first update and those right after it, LCD_REDRAW_TICKS at most.
   Lit at once, the picture of the moment the panel went off showed, a night's
   old clock. From the backlight thread, which sleeps meanwhile. */
#define LCD_REDRAW_TICKS (HZ / 5)

void lcd_awake_redrawn(void)
{
    if (!lcd_off)
        return;
    lcd_awake();

    /* the activation's redraw is the UI thread's: posted, not drawn yet.
       Boosted meanwhile: the clock may still be the sleep's 24 MHz, which
       the power thread raises only after the UI has run */
    cpu_boost(true);
    unsigned int seen = lcd_updates;
    bool drawn = false;
    const long until = current_tick + LCD_REDRAW_TICKS;
    while (TIME_BEFORE(current_tick, until))
    {
        sleep(1);
        if (lcd_updates != seen)
        {
            seen = lcd_updates;
            drawn = true;
        }
        else if (drawn)
            break; /* a tick without one, after it drew */
    }
    cpu_boost(false);
}

bool lcd_active(void)
{
    return !lcd_off;
}

/* The panel off, with no sequence switching it under way: for the sleep at
   32 kHz (sleep32-ipod.c), which stops the tick that a type 1 or 3 panel's
   sequence sleeps by, and would leave it switched halfway meanwhile */
bool lcd_switched_off(void)
{
    return lcd_off && !lcd_switching;
}
#endif /* HAVE_LCD_SLEEP */
