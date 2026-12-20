/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 Randy D. Wood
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
#include "lcd.h"
#ifdef HAVE_REMOTE_LCD
#include "lcd-remote.h"
#endif
#include "scroll_engine.h"
#include "thread.h"
#include "kernel.h"
#include "button.h"
#include "file.h"
#include "system.h"
#include "i2c.h"
#include "adc.h"
#include "string.h"
#include "core_alloc.h"
#include "storage.h"
#include "rolo.h"
#include "hang.h"
#include "turbo.h"
#include "restart_mark.h"
#include "font.h"

#include "loader_strerror.h"
#if defined(MI4_FORMAT)
#include "mi4-loader.h"
#define LOAD_FIRMWARE(a,b,c) load_mi4(a,b,c)
#elif defined(RKW_FORMAT)
#include "rkw-loader.h"
#define LOAD_FIRMWARE(a,b,c) load_rkw(a,b,c)
#else
#include "rb-loader.h"
#define LOAD_FIRMWARE(a,b,c) load_firmware(a,b,c)
#endif

#if defined(HAVE_BOOTDATA) && !defined(SIMULATOR)
#include "multiboot.h"
#include "bootdata.h"
#include "crc32.h"
#endif

#if defined(HAVE_DEVICEDATA) && !defined(SIMULATOR)
#include "devicedata.h"
#endif

#if CONFIG_CPU == AS3525v2
#include "ascodec.h"
#endif

#if defined(FIIO_M3K) || defined(SONY_NWZE370)
#include "backlight-target.h"
#endif

#define IRQ0_EDGE_TRIGGER 0x80

static int rolo_handle;
#ifdef CPU_PP
/* Handle the COP properly - it needs to jump to a function outside SDRAM while
 * the new firmware is being loaded, and then jump to the start of SDRAM
 * TODO: Use the mailboxes built into the PP processor for this
 */

#if NUM_CORES > 1
volatile unsigned char IDATA_ATTR cpu_message = 0;
volatile unsigned char IDATA_ATTR cpu_reply = 0;
extern int cop_idlestackbegin[];

/* Each of the COP's two answers is waited for this long at most, then the
   iPod reset instead: the bootloader starts the firmware file on the disk,
   for an update the one ROLO was loading (another file, as the file
   browser loads, is not) */
#define ROLO_COP_US 2000000ul

/* The COP's thread, on the COP: out of SDRAM until the jump */
void rolo_restart_cop(void) ICODE_ATTR;
void rolo_restart_cop(void)
{
    COP_INT_DIS = -1;

    /* Invalidate cache */
    commit_discard_idcache();

    /* Disable cache */
    CACHE_CTL = CACHE_CTL_DISABLE;

    /* Tell the main core that we're ready to reload */
    cpu_reply = 1;

    /* Wait while RoLo loads the image into SDRAM */
    /* TODO: Accept checksum failure gracefully */
    while(cpu_message != 1);

    /* Acknowledge the CPU and then reload */
    cpu_reply = 2;

    asm volatile(
        "bx    %0   \n"
        : : "r"(DRAM_START)
    );
}

/* The COP's thread made and its first answer waited for: false if no slot
   was free for it, or it didn't answer in ROLO_COP_US */
static bool rolo_cop_ready(void)
{
    if (!create_thread(rolo_restart_cop, cop_idlestackbegin,
                       IDLE_STACK_SIZE, 0, "rolo COP"
                       IF_PRIO(, PRIORITY_REALTIME) IF_COP(, COP)))
    {
        restart_mark_flag(RESTART_F_COP_NO_THREAD, true);
        return false;
    }
    const unsigned long start = USEC_TIMER;
    while (cpu_reply != 1)
    {
        if (USEC_TIMER - start >= ROLO_COP_US)
            return cpu_reply == 1;
    }
    return true;
}

/* No COP to hand over to, nothing copied yet: the disk's cache flushed, as
   for the jump, for the writes before ROLO (rolo_load_saving()), then a
   reset */
static void rolo_cop_reset(void)
{
    restart_mark_ui(RESTART_UI_ROLO_COP_RESET);
#ifdef HAVE_STORAGE_FLUSH
    storage_flush();
#endif
    system_reboot();
}
#endif /* NUM_CORES > 1 */
#endif /* CPU_PP */

/* rolo_load_quiet()'s load: the screen left as it is unless it fails */
static bool rolo_quiet;

static void rolo_error(const char *text)
{
    restart_mark_ui(RESTART_UI_ROLO_FAILED);
    hang_hold(HANG_HOLD_ROLO, false); /* the UI reads buttons again */
    rolo_handle = core_free(rolo_handle);
    /* Quiet, the caller's fonts may have their files closed (USB's screen
       still up), and a glyph not in a font's cache would draw as a
       placeholder: the lines in the whole screen's viewport, in the system
       font, and the viewport and its font given back after */
    struct viewport *last_vp = NULL;
    int last_font = FONT_SYSFIXED;
    if (rolo_quiet)
    {
        last_vp = lcd_set_viewport(NULL);
        last_font = lcd_getfont();
        lcd_setfont(FONT_SYSFIXED);
    }
    lcd_clear_display();
    lcd_puts(0, 0, "ROLO error:");
    lcd_puts_scroll(0, 1, text);
    lcd_update();
    button_get(true);
    button_get(true);
    button_get(true);
    lcd_scroll_stop();
    if (rolo_quiet)
    {
        lcd_setfont(last_font);
        lcd_set_viewport(last_vp);
    }
}

#if CONFIG_CPU == IMX31L || CONFIG_CPU == RK27XX || CONFIG_CPU == X1000 \
 || CONFIG_CPU == X1600
/* this is in firmware/target/arm/imx31/rolo_restart.c for IMX31 */
/* this is in firmware/target/arm/rk27xx/rolo_restart.c for rk27xx */
/* this is in firmware/target/mips/ingenic_x1000/boot-x1000.c for X1000 */
/* this is in firmware/target/mips/ingenic_x1600/boot-x1600.c for X1600 */
extern void rolo_restart(const unsigned char* source, unsigned char* dest,
                         int length);
#else

/* explicitly put this code in iram, ICODE_ATTR is defined to be null for some
   targets that are low on iram, like the gigabeat F/X */
void rolo_restart(const unsigned char* source, unsigned char* dest,
                  long length) __attribute__ ((section(".icode")));
void rolo_restart(const unsigned char* source, unsigned char* dest,
                  long length)
{
    long i;
    unsigned char* localdest = dest;
#ifdef CPU_PP
    /* asked before the copy writes over the code that knows it */
    volatile uint32_t *const jump_word = restart_mark_jump_word();
#endif

    /* This is the equivalent of a call to memcpy() but this must be done from
       iram to avoid overwriting itself and we don't want to depend on memcpy()
       always being in iram */
    for(i = 0;i < length;i++)
        *localdest++ = *source++;

#if defined(CPU_COLDFIRE)
    asm (
        "movec.l %0,%%vbr    \n"
        "move.l  (%0)+,%%sp  \n"
        "move.l  (%0),%0     \n"
        "jmp     (%0)        \n"
        : : "a"(dest)
    );
#elif defined(CPU_PP)
    CPU_INT_DIS = -1;

    /* Flush cache */
    commit_discard_idcache();

    /* Disable cache */
    CACHE_CTL = CACHE_CTL_DISABLE;

    /* Reset the memory mapping registers to zero */
    {
        volatile unsigned long *mmap_reg;
        for (mmap_reg = &MMAP_FIRST; mmap_reg <= &MMAP_LAST; mmap_reg++)
            *mmap_reg = 0;
    }

#if NUM_CORES > 1
    /* Tell the COP it's safe to continue rebooting */
    cpu_message = 1;

    /* Wait for the COP to tell us it is rebooting, ROLO_COP_US at most: then
       a reset, by registers alone, the word telling the next boot why */
    const unsigned long start = USEC_TIMER;
    while (cpu_reply != 2)
    {
        if (USEC_TIMER - start >= ROLO_COP_US)
        {
            if (jump_word)
                *jump_word = RESTART_JUMP_WORD_COP(USEC_TIMER);
            pp_system_reset();
        }
    }
#endif
    if (jump_word)
        *jump_word = RESTART_JUMP_WORD(USEC_TIMER);

    asm volatile(
        "bx    %0   \n"
        : : "r"(DRAM_START)
    );

#elif defined(CPU_ARM)
    /* Flush and invalidate caches */
    commit_discard_idcache();
    asm volatile(
        "bx    %0   \n"
        : : "r"(dest)
    );
#elif defined(CPU_MIPS)
    commit_discard_idcache();
    asm volatile(
        "jr     %0               \n"
        "nop\n"
        : : "r"(dest)
    );
#endif
}
#endif

/* This is assigned in the linker control file */
extern unsigned long loadaddress;

/* On the way to the boot logo there's nothing here to read; and quiet,
   nothing is drawn at all, not even the clears */
#ifdef STOCK_BOOT_LOGO
#define rolo_puts(x, y, text) do {} while (0)
#else
#define rolo_puts(x, y, text) do { if (!rolo_quiet) lcd_puts(x, y, text); } while (0)
#endif
#define rolo_clear() do { if (!rolo_quiet) lcd_clear_display(); } while (0)
#define rolo_update() do { if (!rolo_quiet) lcd_update(); } while (0)

/***************************************************************************
 *
 * Name: rolo_load(const char *filename)
 * Filename must be a fully defined filename including the path and extension
 *
 * Must call audio_hard_stop() before calling us!
 ***************************************************************************/
int rolo_load(const char* filename)
{
    unsigned char* ramstart = (void*)&loadaddress;
    unsigned char* filebuf;
    size_t filebuf_size;
    int err, length;

    /* the file is read by the UI, which reads no button meanwhile, and the
       wait for the COP spins: no hang catcher, unless it fails */
    hang_hold(HANG_HOLD_ROLO, true);
    restart_mark_ui(RESTART_UI_ROLO_READ);
    rolo_clear();
    rolo_puts(0, 0, "ROLO");
    rolo_puts(0, 1, "Loading...");
    rolo_update();
#ifdef HAVE_REMOTE_LCD
    if (!rolo_quiet)
    {
        lcd_remote_clear_display();
        lcd_remote_puts(0, 0, "ROLO");
        lcd_remote_puts(0, 1, "Loading...");
        lcd_remote_update();
    }
#endif

    /* get the system buffer. release only in case of error, otherwise
     * we don't return anyway */
    rolo_handle = core_alloc_maximum(&filebuf_size, &buflib_ops_locked);
    if (rolo_handle < 0)
    {
        rolo_error("OOM");
        return -1;
    }

    filebuf = core_get_data(rolo_handle);

    err = LOAD_FIRMWARE(filebuf, filename, filebuf_size);
#if defined(HAVE_BOOTDATA) && !defined(SIMULATOR)
    // Write bootdata as long as the existing bootdata is valid
    if (boot_data_valid)
    {
        int volume = 0;

        if (boot_data.version == 0)
            volume = boot_data._boot_volume;
        else if (boot_data.version == 1)
        {
            for (int i = 0; i < NUM_VOLUMES; ++i)
            {
                if (volume_drive(i) == boot_data.boot_drive &&
                    volume_partition(i) == boot_data.boot_partition)
                {
                    volume = i;
                    break;
                }
            }
        }

        write_bootdata(filebuf, filebuf_size, volume);
    }
#endif

#if defined(HAVE_DEVICEDATA)
    write_devicedata(filebuf, filebuf_size);
#endif

    if (err <= 0)
    {
        rolo_error(loader_strerror(err));
        return -1;
    }
    else
        length = err;

    restart_mark_ui(RESTART_UI_ROLO_COP);
#ifdef HAVE_CPUFREQ_TURBO
    /* the firmware loaded starts at 80 MHz at most, as from a boot */
    cpu_turbo_hold(TURBO_HOLD_OFF, true);
#endif
#if defined(CPU_PP) && NUM_CORES > 1
    rolo_puts(0, 2, "Waiting for coprocessor...");
    rolo_update();
    if (!rolo_cop_ready())
        rolo_cop_reset();
    rolo_clear();
    rolo_puts(0, 0, "ROLO");
    rolo_puts(0, 1, "Loading...");
    rolo_update();
#endif

    restart_mark_ui(RESTART_UI_ROLO_FLUSH);
#ifdef HAVE_STORAGE_FLUSH
    rolo_puts(0, 1, "Flushing storage buffers...");
    rolo_update();
    storage_flush();
    rolo_clear();
    rolo_puts(0, 0, "ROLO");
    rolo_update();
#endif

    rolo_puts(0, 1, "Executing...");
    rolo_update();
#ifdef HAVE_REMOTE_LCD
    if (!rolo_quiet)
    {
        lcd_remote_puts(0, 1, "Executing...");
        lcd_remote_update();
    }
#endif

#if defined(FIIO_M3K) || defined(SONY_NWZE370)
    /* Avoids the LCD backlight ramping down & up weirdly */
    backlight_hw_off();
#endif

    adc_close();
#if CONFIG_CPU == AS3525v2
    /* Set CVDD1 power supply to default*/
    ascodec_write_pmu(0x17, 1, 0);
#endif
#if defined(SANSA_FUZEV2) || defined(SANSA_CLIPPLUS) || defined(SANSA_CLIPZIP)
    /* It is necessary for proper detection AMSv2 variant 1.
     * We should restore initial state of GPIOB_PIN(5) as it used for
     * variant detection, but can be changed if we switch SD card. */
    if (amsv2_variant == 1)
        GPIOB_PIN(5) = 1 << 5;
#endif

#if CONFIG_CPU != IMX31L /* We're not finished yet */
#if defined(CPU_ARM_CLASSIC)
    /* Should do these together since some ARM version should never have
     * FIQ disabled and not IRQ (imx31 errata). */
    disable_interrupt(IRQ_FIQ_STATUS);
#else
    /* Some targets have a higher disable level than HIGEST_IRQ_LEVEL */
    set_irq_level(DISABLE_INTERRUPTS);
#endif
#endif /* CONFIG_CPU == IMX31L */

#if defined(LCD_SLEEP_ASLEEP_ONLY) && !defined(SIMULATOR)
    /* the photo's panel on, which the started firmware's init powers on
       only for some panel types */
    lcd_awake_rolo();
#endif
#ifdef HAVE_LCD_TE_SYNC
    lcd_te_rolo();
#endif

    /* the last mark but rolo_restart()'s word: the copy writes over this
       code */
    restart_mark_ui(RESTART_UI_ROLO_JUMP);
    rolo_restart(filebuf, ramstart, length);

    /* never reached */
    return 0;
}

int rolo_load_quiet(const char* filename)
{
    rolo_quiet = true;
    const int rc = rolo_load(filename);
    rolo_quiet = false;
    return rc;
}
