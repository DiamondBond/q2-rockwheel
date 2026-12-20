/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2009 by Dave Chapman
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
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "config.h"

#include "kernel.h"
#include "system.h"
#include "cpu.h"
#include "lcd.h"
#ifdef IPOD_6G
#include "pmu-target.h"
#endif
#include "backlight-target.h"

#include "s5l87xx.h"
#include "clocking-s5l8702.h"
#include "dma-s5l8702.h"
#include "lcd-s5l8702.h"
#include "lcd-target.h"
#if defined(HAVE_COMPOSITE_VIDEO_OUT) && !defined(BOOTLOADER)
#include "videoout.h"
#endif
#ifdef HAVE_LCD_TE_SYNC
#include "gpio-s5l8702.h"
#endif


// TODO TODO TODO: HAVE_LCD_ENABLE

/* Switch command/frame mode:
 *
 * XXX: WIP, TBC
 *
 * Configures MPU interface and pixel mode.
 *
 * Frame mode:
 *   6g:
 *       16-bit 8080-series parallel MPU interface
 *       pixel mode: RBG565/1-transfer
 *       APB[15:0] -> D[17:10,8:1]
 *   nano3g:
 *       9-bit 8080-series parallel PMU interface (TBC)
 *       pixel mode: RGB565/2-transfers (TBC)
 *       APB[15:0] -> D[8:1] + D[8:1] (TBC)
 *
 * Command mode:
 *   LCD HW that uses 8-bit command set (6g, nano3g):
 *       8-bit 8080-series parallel MPU interface
 *       APB[7:0] -> D[8:1]
 *   LCD HW that uses 16-bit command set (6g):
 *       18-bit 8080-series parallel MPU interface (TBC)
 *       APB[15:0] -> D[17:10,8:1]
 *
 * See ILI9320, ILI9326, ILI9340 DS.
 */
/* XXX: see ili9340, pg.27 for MCU interface selection,
 *      bit31 could be the one that selects interface D[7:0] or D[8:1] for 8-bit), Type-I uses D[7:0] and Type-II uses D[17:10] (ILI9340)
 *                                                                           9-bit               D[8:0]                D[17:9]
 *                                                                          16-bit               D[15:0]               D[17:10],D[8:1]
 *                                                                          18-bit               D[17:0]               D[17:0]
 *      bit24 could be the one that selects interface D[8:1] or D[17:10]
 *                                          MCU_interface Mode          Pins            Write                           Read
 * #define LCD_MODE_8      0x80000c20       8080 MCU 8-bit bus iface    D[8:1]          APB[7:0] -> D[8:1]              D[8:1] -> LCD_DBUFF[8:1]
 * #define LCD_MODE_9      0x81100db8                9-bit
 * #define LCD_MODE_16     0x80100db0               16-bit              D[17:10,8:1]    APB[15:0] -> D[17:10,8:1]
 * #define LCD_MODE_18     0x80000da8               18-bit              D[17:0]         APB[17:0] -> D[17:0] (TBC)
 *
 * #define LCD_MODE_8      0x80000c20          // LCD_MODE_P8T1        // paralled 8-bit, 1 transfer, TBC: DB[17:10] or DB[8:1] ???
 * #define LCD_MODE_9      0x81100db8          // LCD_MODE_P9T2        // TBC: DB[8:1] or DB[17:10] ???, 2-transfers or 1.5-transfers, RGB565 or RBG666 ???
 * #define LCD_MODE_16     0x80100db0          // LCD_MODE_P16T1       // TBC: DB[17:10,8:1]
 * #define LCD_MODE_18     0x80000da8          // LCD_MODE_P18T1       // TBC: DB[17:10,8:1]
 */

#define LCD_MODE_P8     0x80000c20          // LCD_MODE_P8T1        // paralled 8-bit, 1 transfer, TBC: DB[17:10] or DB[8:1] ???
#define LCD_MODE_P8b    0x80100c20          // TODO: see if it influences, so far we are using it in nano3g with 0x80000c20 and it seems to be working fine
                                            // It may be a "pixel format" setting for 8 bit, which would only affect DATA and not CMD ???
#define LCD_MODE_P9     0x81100db8          // LCD_MODE_P9T2        // TBC: DB[8:1] or DB[17:10] ???, 2-transfers or 1.5-transfers, RGB565 or RBG666 ???
#define LCD_MODE_P16    0x80100db0          // LCD_MODE_P16T1       // TBC: DB[17:10,8:1]
#define LCD_MODE_P18    0x80000da8          // LCD_MODE_P18T1       // TBC: DB[17:10,8:1]

#define LCD_MODE_S8     0x41000c20          // nano4g
#define LCD_MODE_S9     0x41100db8          // nano4g



#ifdef S5L_LCD_WITH_CMDSET16
/* LCD type 16-bit register defines */
#define R_HORIZ_GRAM_ADDR_SET     0x200
#define R_VERT_GRAM_ADDR_SET      0x201
#define R_WRITE_DATA_TO_GRAM      0x202
#define R_HORIZ_ADDR_START_POS    0x210
#define R_HORIZ_ADDR_END_POS      0x211
#define R_VERT_ADDR_START_POS     0x212
#define R_VERT_ADDR_END_POS       0x213
#endif

/* LCD type 8-bit register defines */
#define R_COLUMN_ADDR_SET         0x2a
#define R_ROW_ADDR_SET            0x2b
#define R_MEMORY_WRITE            0x2c


/** globals **/

int lcd_type; /* also needed in debug-s5l8702.c */
static struct mutex lcd_mutex;
static uint16_t lcd_dblbuf[LCD_HEIGHT][LCD_WIDTH] CACHEALIGN_ATTR;
static bool lcd_ispowered;

/* TODO: there is no info about these specific drivers,
   some useful info on similar HW such as ILI9320, ILI9326, ILI9340 and */

static struct lcd_info_rec *lcd_info;
static void (*lcd_run_seq)(void*);

/* LCD_CONFIG values for command/frame modes */
static uint32_t lcd_cmd_mode IDATA_ATTR;
static uint32_t lcd_frame_mode IDATA_ATTR;


// TODO
/* Each target must define a list containing all supported LCD types */
// extern struct lcd_info_rec lcd_info_list[];
// static struct lcd_info_rec lcd_info_list[];


/* DMA configuration */

/* One single transfer at once, needed LLIs:
 *   screen_size / (DMAC_LLI_MAX_COUNT << swidth) =
 *   (320*240*2) / (4095*2) = 19
 */
#define LCD_DMA_TSKBUF_SZ   1   /* N tasks, MUST be pow2 */
#define LCD_DMA_LLIBUF_SZ   32  /* N LLIs, MUST be pow2 */

static struct dmac_tsk lcd_dma_tskbuf[LCD_DMA_TSKBUF_SZ];
static struct dmac_lli volatile \
            lcd_dma_llibuf[LCD_DMA_LLIBUF_SZ] CACHEALIGN_ATTR;

#ifdef HAVE_LCD_TE_SYNC
static void te_pushed(void *data) ICODE_ATTR;
#endif

static struct dmac_ch lcd_dma_ch =
{
    .dmac = &s5l8702_dmac0,
    .prio = DMAC_CH_PRIO(4),
#ifdef HAVE_LCD_TE_SYNC
    .cb_fn = te_pushed,
#else
    .cb_fn = NULL,
#endif

    .tskbuf = lcd_dma_tskbuf,
    .tskbuf_mask = LCD_DMA_TSKBUF_SZ - 1,
    .queue_mode = QUEUE_NORMAL,

    .llibuf = lcd_dma_llibuf,
    .llibuf_mask = LCD_DMA_LLIBUF_SZ - 1,
    .llibuf_bus = DMAC_MASTER_AHB1,
};

static struct dmac_ch_cfg lcd_dma_ch_cfg =
{
    .srcperi = S5L8702_DMAC0_PERI_MEM,
    .dstperi = S5L8702_DMAC0_PERI_LCD_WR,
    .sbsize  = DMACCxCONTROL_BSIZE_1,
    .dbsize  = DMACCxCONTROL_BSIZE_1,
    .swidth  = DMACCxCONTROL_WIDTH_16,
    .dwidth  = DMACCxCONTROL_WIDTH_16,
    .sbus    = DMAC_MASTER_AHB1,
    .dbus    = DMAC_MASTER_AHB1,
    .sinc    = DMACCxCONTROL_INC_ENABLE,
    .dinc    = DMACCxCONTROL_INC_DISABLE,
    .prot    = DMAC_PROT_CACH | DMAC_PROT_BUFF | DMAC_PROT_PRIV,
    .lli_xfer_max_count = DMAC_LLI_MAX_COUNT,
};


/*** clocks ***/

#if defined(HAVE_COMPOSITE_VIDEO_OUT) && !defined(BOOTLOADER)
static bool lcd_clocks_requested = true;
#endif

// TODO: In mks5lboot --mkraw put a command to specify the address of the binary,
// for example --address 0x6000, it must be greater than 0x310 which would be the default address,
// pass this address (0x310..128Kb) in the dfu_options flag

// TODO: to lcd-target.c
static void lcd_target_enable_clocks(bool enable)
{
#if defined(HAVE_COMPOSITE_VIDEO_OUT) && !defined(BOOTLOADER)
    lcd_clocks_requested = enable;

    /* The composite mixer shares this LCD AHB gate. Keep the controller
     * clocked while video output is scanning even if the backlight sleeps. */
    if (!enable && videoout_lcd_clock_required())
        return;
#endif

    clockgate_enable(CLOCKGATE_LCD, enable);
#ifdef IPOD_NANO4G
    clockgate_enable(CLOCKGATE_LCD_2, enable);
#endif
}

#if defined(HAVE_COMPOSITE_VIDEO_OUT) && !defined(BOOTLOADER)
void lcd_videoout_clock_acquire(void)
{
    clockgate_enable(CLOCKGATE_LCD, true);
}

void lcd_videoout_clock_release(void)
{
    if (!lcd_clocks_requested)
        clockgate_enable(CLOCKGATE_LCD, false);
}
#endif


/*** LCD controller - low level functions ***/

static void s5l_lcd_write_config(uint32_t config) ICODE_ATTR;
static void s5l_lcd_write_config(uint32_t config)
{
    while (!(LCD_STATUS & 0x2));
    udelay(1);
    LCD_CON = config;
}

static void s5l_lcd_write_cmd(uint16_t cmd) ICODE_ATTR;
static void s5l_lcd_write_cmd(uint16_t cmd)
{
    while (LCD_STATUS & 0x10);
    LCD_WCMD = cmd;
}

static void s5l_lcd_write_data(uint16_t data) ICODE_ATTR;
static void s5l_lcd_write_data(uint16_t data)
{
    while (LCD_STATUS & 0x10);
    LCD_WDATA = data;
}

static void s5l_lcd_send_cmd8(uint8_t cmd, int len, uint8_t *data) ICODE_ATTR;
static void s5l_lcd_send_cmd8(uint8_t cmd, int len, uint8_t *data)
{
    s5l_lcd_write_cmd(cmd);
    while (len--)
        s5l_lcd_write_data(*data++);
}

#ifdef S5L_LCD_WITH_READID
static void s5l_lcd_recv_cmd8(uint8_t cmd, int len, uint8_t *buf)
{
    s5l_lcd_write_cmd(cmd);
    while (len--) {
        while (!(LCD_STATUS & 0x2));
        LCD_RDATA = 0;
        while (!(LCD_STATUS & 1));
        *buf++ = LCD_DBUFF >> 1;
    }
}
#endif

#define s5l_lcd_set_command_mode()  s5l_lcd_write_config(lcd_cmd_mode)
#define s5l_lcd_set_frame_mode()    s5l_lcd_write_config(lcd_frame_mode)

static void s5l_lcd_run_seq8(void *seq8)
{
    uint8_t *seq = seq8;

    while (1) switch (*seq++)
    {
        case CMD:
        {
            uint8_t cmd = *seq++;
            int len = *seq++;
            s5l_lcd_send_cmd8(cmd, len, seq);
            seq += len;
            break;
        }
        case SLEEP:
            sleep(*seq++);
            break;
        case END:
        default:
            /* bye */
            return;
    }
}

#ifdef S5L_LCD_WITH_CMDSET16
static void s5l_lcd_write_reg(uint16_t cmd, uint16_t data) ICODE_ATTR;
static void s5l_lcd_write_reg(uint16_t cmd, uint16_t data)
{
    s5l_lcd_write_cmd(cmd);
    s5l_lcd_write_data(data);
}

static void s5l_lcd_run_seq16(void *seq16)
{
    uint16_t *seq = seq16;
    int action, param;
    uint16_t reg;

    while (1)
    {
        action = *seq & 0xff;
        param = *seq++ >> 8;

        switch (action)
        {
            case CMD:
                s5l_lcd_write_cmd(*seq++);
                break;
            case MREG:
                reg = *seq++;
                while (param--)
                    s5l_lcd_write_reg(reg++, *seq++);
                break;
            case SLEEP:
                sleep(param);
                break;
            case DELAY:
                udelay(param<<6);
                break;
            case END:
            default:
                /* bye */
                return;
        }
    }
}
#endif /* S5L_LCD_WITH_CMDSET16 */


/*** Update functions ***/

/* Update the display.
   This must be called after all other LCD functions that change the display. */
void lcd_update(void) ICODE_ATTR;
void lcd_update(void)
{
    lcd_update_rect(0, 0, LCD_WIDTH, LCD_HEIGHT);
}

static void displaylcd_setup(int x, int y, int width, int height) ICODE_ATTR;
static void displaylcd_setup(int x, int y, int width, int height)
{
    int xe = (x + width) - 1;           /* max horiz */
    int ye = (y + height) - 1;          /* max vert */

    s5l_lcd_set_command_mode();

#ifdef S5L_LCD_WITH_CMDSET16
    if (lcd_info->cmdset == LCD_CMDSET_16BIT)
    {
        s5l_lcd_write_reg(R_HORIZ_ADDR_START_POS, x);
        s5l_lcd_write_reg(R_HORIZ_ADDR_END_POS,   xe);
        s5l_lcd_write_reg(R_VERT_ADDR_START_POS,  y);
        s5l_lcd_write_reg(R_VERT_ADDR_END_POS,    ye);

        s5l_lcd_write_reg(R_HORIZ_GRAM_ADDR_SET,  x);
        s5l_lcd_write_reg(R_VERT_GRAM_ADDR_SET,   y);

        s5l_lcd_write_cmd(R_WRITE_DATA_TO_GRAM);
    }
    else
#endif
    {
        uint8_t col[] = { x >> 8, x & 0xff, xe >> 8, xe & 0xff };
        uint8_t row[] = { y >> 8, y & 0xff, ye >> 8, ye & 0xff };
        s5l_lcd_send_cmd8(R_COLUMN_ADDR_SET, 4, col);
        s5l_lcd_send_cmd8(R_ROW_ADDR_SET, 4, row);

        s5l_lcd_write_cmd(R_MEMORY_WRITE);
    }
}

/* the copy in lcd_dblbuf on its way, frame mode on and the cache written
   back */
static void displaylcd_dma_start(int pixels) ICODE_ATTR;
static void displaylcd_dma_start(int pixels)
{
    dmac_ch_queue(&lcd_dma_ch, lcd_dblbuf,
            (void*)S5L8702_DADDR_PERI_LCD_WR, pixels*2, NULL);
}

static void displaylcd_dma(int pixels) ICODE_ATTR;
static void displaylcd_dma(int pixels)
{
    s5l_lcd_set_frame_mode();
    commit_dcache();
    displaylcd_dma_start(pixels);
}

#ifdef HAVE_LCD_TE_SYNC
/*** the DMA timed by the panel's TE line (LCD_TE_* in lcd-target.h) ***/

/* An update readied for the line, its window set, its copy in lcd_dblbuf,
   frame mode on and the cache written back, waits for INT_TIMERH() to start
   its DMA: its delay after the line's next rise (te_rise()), or without
   the line LCD_TE_RISE_US after it was readied. Set by a thread with
   interrupts off, then left to those interrupts until it is TE_IDLE */
enum te_state
{
    TE_IDLE,  /* none readied */
    TE_RISE,  /* waiting for the rise */
    TE_DELAY, /* waiting for its delay after it */
};

static struct
{
    volatile enum te_state state;
    int pixels;
    unsigned long delay;    /* us after the rise */
    unsigned long ready_at; /* USEC_TIMER's, as are the next two */
    unsigned long rise_at;
    unsigned long start_at; /* a synced DMA's */
    volatile bool pushing;  /* a synced DMA under way */
    int misses;             /* readied in a row with no rise */
} lcd_te;

static struct lcd_te_counters te_counters;

/* the line rises once a period */
#define LCD_TE_RISE_US  (LCD_TE_PERIOD_US + LCD_TE_PERIOD_US / 3)
/* readied for longer, started by the thread, should the timer not have */
#define LCD_TE_STUCK_US 50000
/* an unboost's wait at most: a readied update's start and its DMA */
#define LCD_TE_HOLD_US  80000
/* readied in a row with no rise: no sync till the panel wakes again */
#define LCD_TE_MISSES   3

/* TIMERH, unused besides, at 1 MHz from ECLK as TIMERE's USEC_TIMER: one
   interrupt us from now. Its interrupt is on only while it runs, for a
   firmware ROLO starts, which may not handle it. Its status is cleared
   after TH_CLR, which loads THDATA0 (s5l8700 DS, as in timer_set()): one
   from the counter and the compare value before it could fire at once */
static void ICODE_ATTR te_timer(unsigned long us)
{
    THCMD = 0;
    THCON = (1 << 12) |             /* TH_INT0_EN */
            (4 << 8) |              /* TH_CS = ECLK / 1 */
            (1 << 6) |              /* select ECLK */
            (0 << 4);               /* interval mode */
    THPRE = S5L8702_OSC0_HZ / 1000000 - 1;
    THDATA0 = us;
    THCMD = (1 << 1);               /* TH_CLR */
    TSTAT = 0x07;                   /* TIMERH's interrupts */
    THCMD = (1 << 0);               /* TH_EN */
}

static void ICODE_ATTR te_timer_stop(void)
{
    THCMD = 0;
    THCON = 0;
    TSTAT = 0x07;
}

/* the readied update's DMA, interrupts off; synced if its delay after the
   rise has passed */
static void ICODE_ATTR te_start(bool synced)
{
    const unsigned long now = USEC_TIMER;
    struct lcd_te_counters *c = &te_counters;
    lcd_te.state = TE_IDLE;
    if (synced)
    {
        const long late = (long)(now - lcd_te.rise_at - lcd_te.delay);
        c->synced++;
        if (late > 0 && (unsigned long)late > c->late_max)
            c->late_max = late;
        else if (late < 0 && (unsigned long)-late > c->early_max)
            c->early_max = -late;
        lcd_te.misses = 0;
        lcd_te.start_at = now;
        lcd_te.pushing = true;
    }
    else
    {
        c->missed++;
        lcd_te.misses++;
    }
    c->ready_max = MAX(c->ready_max, now - lcd_te.ready_at);
    displaylcd_dma_start(lcd_te.pixels);
}

static void ICODE_ATTR te_rise(struct eic_handler *h)
{
    eint_unregister(h);
    if (lcd_te.state != TE_RISE)
        return;
    lcd_te.rise_at = USEC_TIMER;
    lcd_te.state = TE_DELAY;
    te_timer(lcd_te.delay);
}

static struct eic_handler te_eint =
{
    .gpio_n = LCD_TE_GPIO,
    .type   = EIC_INTTYPE_EDGE,
    .level  = EIC_INTLEVEL_HIGH, /* the rise */
    .isr    = te_rise,
};

void ICODE_ATTR INT_TIMERH(void)
{
    te_timer_stop();
    const enum te_state state = lcd_te.state;
    if (state == TE_IDLE)
        return;
    if (state == TE_RISE)
        eint_unregister(&te_eint);
    te_start(state == TE_DELAY);
}

/* the DMA's end, from its interrupt: a synced one's time */
static void ICODE_ATTR te_pushed(void *data)
{
    (void)data;
    if (!lcd_te.pushing)
        return;
    lcd_te.pushing = false;
    te_counters.push_max = MAX(te_counters.push_max,
                               USEC_TIMER - lcd_te.start_at);
}

/* none readied any more, nor its interrupts; interrupts off */
static void te_drop(void)
{
    te_timer_stop();
    eint_unregister(&te_eint);
    lcd_te.state = TE_IDLE;
}

/* The thread's side, from here, out of the IRAM of displaylcd_rect() and
   displaylcd_wait_dma(), which call it */

/* boosted, at the clock the delays are for, and the line not missing */
static bool NO_INLINE te_wanted(void)
{
    return lcd_te.misses < LCD_TE_MISSES && irq_enabled()
           && cpu_frequency == CPUFREQ_MAX && get_cpu_boost_counter() > 0;
}

/* us after the rise for a rectangle's DMA to start: once the scan has read
   its first row, and where the DMA is the faster, once the scan reads its
   last before the DMA reaches it. The scan reads a row in the line's low
   time / 240; the DMA writes one of the screen's width in
   LCD_TE_PUSH_US / 240 */
static unsigned long NO_INLINE te_delay(int y, int width, int height)
{
    const unsigned long scan = LCD_TE_PERIOD_US - LCD_TE_HIGH_US;
    const unsigned long rest = height - 1; /* the rows after the first */
    const unsigned long scan_rest = rest * scan / LCD_HEIGHT;
    const unsigned long push_rest =
        rest * width * LCD_TE_PUSH_US / (LCD_WIDTH * LCD_HEIGHT);
    return LCD_TE_START_US + y * scan / LCD_HEIGHT
           + (scan_rest > push_rest ? scan_rest - push_rest : 0);
}

/* the copy in lcd_dblbuf readied for the line, delay us after its rise */
static void NO_INLINE te_ready(int pixels, unsigned long delay)
{
    s5l_lcd_set_frame_mode();
    commit_dcache();
    const int flags = disable_irq_save();
    lcd_te.pixels = pixels;
    lcd_te.delay = delay;
    lcd_te.ready_at = USEC_TIMER;
    lcd_te.state = TE_RISE;
    te_timer(LCD_TE_RISE_US);
    eint_register(&te_eint);
    restore_irq(flags);
}

/* None readied: the one there started by its interrupts, or here once they
   should have; with interrupts off, as for a crash screen, where neither
   they nor its DMA's come, dropped for the update that follows */
static void NO_INLINE te_wait_started(void)
{
    if (lcd_te.state == TE_IDLE)
        return;
    if (!irq_enabled())
    {
        te_drop();
        return;
    }
    while (lcd_te.state != TE_IDLE)
    {
        if (USEC_TIMER - lcd_te.ready_at >= LCD_TE_STUCK_US)
        {
            const int flags = disable_irq_save();
            if (lcd_te.state != TE_IDLE)
            {
                te_timer_stop();
                eint_unregister(&te_eint);
                te_start(false);
            }
            restore_irq(flags);
            break;
        }
        yield();
    }
}

/* an update readied for the line, or a synced DMA under way */
static bool te_synced_out(void)
{
    return lcd_te.state != TE_IDLE
           || (lcd_te.pushing && dmac_ch_running(&lcd_dma_ch));
}

bool lcd_te_wait_unboost(void)
{
    if (!irq_enabled() || !te_synced_out())
        return false;
    const unsigned long since = USEC_TIMER;
    /* boosted again meanwhile, by another thread, which syncs its own
       updates: the clock stays up, nothing to wait for */
    while (te_synced_out() && get_cpu_boost_counter() == 0
           && USEC_TIMER - since < LCD_TE_HOLD_US)
        yield();
    const unsigned long waited = USEC_TIMER - since;
    te_counters.held++;
    te_counters.held_max = MAX(te_counters.held_max, waited);
    return true;
}

void lcd_te_rolo(void)
{
    te_drop();
}

void lcd_get_te_counters(struct lcd_te_counters *counters)
{
    const int flags = disable_irq_save();
    *counters = te_counters;
    restore_irq(flags);
}
#endif /* HAVE_LCD_TE_SYNC */

// TODO: wait if there is a DMA transfer in progress
static void displaylcd_wait_dma(void) ICODE_ATTR;
static void displaylcd_wait_dma(void)
{
#ifdef HAVE_LCD_TE_SYNC
    te_wait_started();
#endif
    while (dmac_ch_running(&lcd_dma_ch))
        yield();
}

#ifdef HAVE_LCD_UPDATE_WAIT
void lcd_update_wait(void)
{
    /* under the lock: an update another thread has begun, which may yield
       for the DMA before it, copies and sends first, and is waited for */
    mutex_lock(&lcd_mutex);
    displaylcd_wait_dma();
    mutex_unlock(&lcd_mutex);
}
#endif

#ifdef HAVE_LCD_TINT
/* count pixels from src to dst, each warmed by tint (lcd_set_tint()) as
   lcd_tint_pixel() warms it; both word-aligned, dst may be src
   (lcd-asm-s5l8702.S) */
extern void lcd_copy_tint(uint16_t *dst, const fb_data *src, int count,
                          unsigned int tint);
#endif

/* A rectangle of the framebuffer to the display, as it is: with lcd_mutex
   held and the LCD powered; if te, timed by the TE line where it can be */
static void displaylcd_rect(int x, int y, int width, int height,
                            bool te) ICODE_ATTR;
static void displaylcd_rect(int x, int y, int width, int height, bool te)
{
    int pixels = width * height;
#ifdef HAVE_LCD_TE_SYNC
    /* before the copy counts height down */
    const unsigned long te_after = te_delay(y, width, height);
#else
    (void)te;
#endif
#if defined(HAVE_COMPOSITE_VIDEO_OUT) && !defined(BOOTLOADER)
    int original_height = height;
#endif
    fb_data* p = FBADDR(x,y);
    uint16_t* out = lcd_dblbuf[0];
#ifdef HAVE_LCD_TINT
    /* read once: the rectangle goes out at one tint */
    const unsigned int tint = lcd_tint;
#endif

    // XXX: We contemplate the case where the LCD has entered SLEEP,
    //      the s5l_lcd_set_command_mode() writes LCD_CONFIG
    // XXX: It is also possible that if the LCD clockgate has been disabled,
    //      the LCD_CONFIG = xxx may still be blocked by the while(status == ok),
    //      since it does not check the same status bit as when writing command/data

    displaylcd_wait_dma();

    displaylcd_setup(x, y, width, height);

    /* Copy display bitmap to hardware */
#ifdef HAVE_LCD_TINT
    /* warmed as it's copied, whole rows from a word; else the rows copied as
       they are, then warmed where they lie in lcd_dblbuf */
    bool warmed = false;
    if (tint && LCD_WIDTH == width && !((uintptr_t)p & 3)) {
        lcd_copy_tint(out, p, pixels, tint);
        warmed = true;
    } else
#endif
    if (LCD_WIDTH == width) {
        /* Write all lines at once */
        memcpy(out, p, pixels * 2);
    } else {
        do {
            /* Write a single line */
            memcpy(out, p, width * 2);
            p += LCD_WIDTH;
            out += width;
        } while (--height);
    }
#ifdef HAVE_LCD_TINT
    if (tint && !warmed)
        lcd_copy_tint(lcd_dblbuf[0], lcd_dblbuf[0], pixels, tint);
#endif

#if defined(HAVE_COMPOSITE_VIDEO_OUT) && !defined(BOOTLOADER)
    videoout_mirror_rgb565(lcd_dblbuf[0], x, y, width,
                                  original_height, width);
#endif
#ifdef HAVE_LCD_TE_SYNC
    if (te && te_wanted())
    {
        te_ready(pixels, te_after);
        return;
    }
#endif
    displaylcd_dma(pixels);
}

/* Update a fraction of the display. */
void lcd_update_rect(int, int, int, int) ICODE_ATTR;
void lcd_update_rect(int x, int y, int width, int height)
{
    lcd_update_filter_rect(x, y, width, height);
    /* a screen drawn in full before it shows, as for the menus' slide: the
       driver holds its updates, as the iPod Video's does; or, once the hold
       is over, the whole screen */
    if (lcd_update_held(&x, &y, &width, &height))
        return;
#ifdef HAVE_LCD_TINT
    /* after a change of tint, once: no part of the screen keeps the old */
    if (lcd_tint_whole && lcd_tint_take_whole())
    {
        x = y = 0;
        width = LCD_WIDTH;
        height = LCD_HEIGHT;
    }
#endif

    /* FIXME: ISR()->panicf()->lcd_update() blocks forever */
    mutex_lock(&lcd_mutex);
    if (lcd_ispowered)
        displaylcd_rect(x, y, width, height, true);
    mutex_unlock(&lcd_mutex);
}

/* Line write helper function for lcd_yuv_blit. Writes two lines of yuv420. */
extern void lcd_write_yuv420_lines(unsigned char const * const src[3],
                                   uint16_t* outbuf,
                                   int width,
                                   int stride);

/* Blit a YUV bitmap directly to the LCD */
void lcd_blit_yuv(unsigned char * const src[3],
                  int src_x, int src_y, int stride,
                  int x, int y, int width, int height) ICODE_ATTR;
void lcd_blit_yuv(unsigned char * const src[3],
                  int src_x, int src_y, int stride,
                  int x, int y, int width, int height)
{
    unsigned int z;
    unsigned char const * yuv_src[3];

    width = (width + 1) & ~1;       /* ensure width is even */

#if defined(HAVE_COMPOSITE_VIDEO_OUT) && !defined(BOOTLOADER)
    int original_height = height;
#endif
    int pixels = width * height;
    uint16_t* out = lcd_dblbuf[0];
#if defined(HAVE_COMPOSITE_VIDEO_OUT) && !defined(BOOTLOADER)
    bool videoout_yuv_mirrored = false;
#endif

    z = stride * src_y;
    yuv_src[0] = src[0] + z + src_x;
    yuv_src[1] = src[1] + (z >> 2) + (src_x >> 1);
    yuv_src[2] = src[2] + (yuv_src[1] - src[1]);

    /* TODO: ISR()->panicf()->lcd_update() blocks forever */
    mutex_lock(&lcd_mutex);
    if (lcd_ispowered)
    {
        displaylcd_wait_dma();

#if defined(HAVE_COMPOSITE_VIDEO_OUT) && !defined(BOOTLOADER)
        /* MPEG playback already supplies planar YUV420. Send those planes
         * directly to the qualified VP path instead of converting twice. */
        videoout_yuv_mirrored = videoout_mirror_yuv420(
            yuv_src[0], yuv_src[1], yuv_src[2], 0, 0, stride,
            x, y, width, height);
#endif

        displaylcd_setup(x, y, width, height);

        height >>= 1;

        do {
            lcd_write_yuv420_lines(yuv_src, out, width, stride);
            yuv_src[0] += stride << 1;
            yuv_src[1] += stride >> 1; /* Skip down one chroma line */
            yuv_src[2] += stride >> 1;
            out += width << 1;
        } while (--height);

#if defined(HAVE_COMPOSITE_VIDEO_OUT) && !defined(BOOTLOADER)
        if (!videoout_yuv_mirrored)
            videoout_mirror_rgb565(lcd_dblbuf[0], x, y, width,
                                          original_height, width);
#endif

        displaylcd_dma(pixels);
    }
    mutex_unlock(&lcd_mutex);
}


/*** hardware configuration ***/

int lcd_default_contrast(void)
{
    return 0x1f;
}

void lcd_set_contrast(int val)
{
    (void)val;
}

void lcd_set_invert_display(bool yesno)
{
    (void)yesno;
}

void lcd_set_flip(bool yesno)
{
    (void)yesno;
}

#if defined(HAVE_LCD_ENABLE) || defined(HAVE_LCD_SLEEP)
bool lcd_active(void)
{
    return lcd_ispowered;
}
#endif

#if defined(HAVE_LCD_SHUTDOWN) || defined(HAVE_LCD_SLEEP)
static void lcd_powersave(void)
{
    mutex_lock(&lcd_mutex);

    displaylcd_wait_dma();
                                   // XXX: Do not change modes while data is being sent
    s5l_lcd_set_command_mode();
    lcd_run_seq(lcd_info->seq_sleep);

    lcd_target_enable_clocks(false);

    lcd_ispowered = false;

    mutex_unlock(&lcd_mutex);
}
#endif /* HAVE_LCD_SHUTDOWN || HAVE_LCD_SLEEP */

#ifdef HAVE_LCD_SHUTDOWN
void lcd_shutdown(void)
{
    backlight_hw_kill();  /* Kill the backlight, instantly. */
    lcd_powersave();
}
#endif

#ifdef HAVE_LCD_SLEEP
void lcd_sleep(void)
{
#if defined(HAVE_COMPOSITE_VIDEO_OUT) && !defined(BOOTLOADER)
    if (videoout_lcd_clock_required())
        return;
#endif
    lcd_powersave();
}

void lcd_awake(void)
{
    mutex_lock(&lcd_mutex);
    /* awake already, as at power-off: an update readied or under way is
       sent first, the command mode would break it */
    displaylcd_wait_dma();

    lcd_target_enable_clocks(true);
    s5l_lcd_set_command_mode();
    lcd_run_seq(lcd_info->seq_awake);
    lcd_ispowered = true;
#ifdef HAVE_LCD_TE_SYNC
    lcd_te.misses = 0;
#endif

    /* the framebuffer's whole picture, whatever lcd_update_held() would
       hold: none of the updates while the LCD slept reached it. Waited for
       before returning, at once: the panel just out of its sleep */
    displaylcd_rect(0, 0, LCD_WIDTH, LCD_HEIGHT, false);
    // XXX: we should really do sleep_out + lcd_update + display_on,
    //      we can put a command in the sequence to do it
    displaylcd_wait_dma();

    mutex_unlock(&lcd_mutex);
    send_event(LCD_EVENT_ACTIVATION, NULL);
}
#endif

#ifdef S5L_LCD_WITH_READID
// TODO: protect it with mutex and while(dma) if you want to call it from other places (e.g. DEBUG)
void lcd_read_display_id(int mpuiface, uint8_t *lcd_id)
{
    s5l_lcd_write_config(
            (mpuiface == LCD_MPUIFACE_SERIAL) ? LCD_MODE_S8 : LCD_MODE_P8);
    s5l_lcd_recv_cmd8(4, 4, lcd_id);
}
#endif

/* LCD init */
void lcd_init_device(void)
{
    mutex_init(&lcd_mutex);

    lcd_target_enable_clocks(true);
#if defined(IPOD_6G) || defined(IPOD_NANO3G)
    LCD_PHTIME = 0x33;
#elif defined(IPOD_NANO4G) && defined(BOOTLOADER)
    cg16_config(&CG16_LCD, true, CG16_SEL_PLL0, 16, 1, 0x0);
    s5l_lcd_write_config(LCD_MODE_S9);
    cg16_config(&CG16_LCD, false, CG16_SEL_PLL0, 16, 1, 0x0);
    LCD_PHTIME = 0x11;
#endif

    lcd_info = lcd_target_get_info();
    lcd_type = lcd_info->lcd_type;

    /* select mode to send commands */
#ifdef S5L_LCD_WITH_CMDSET16
    if (lcd_info->cmdset == LCD_CMDSET_16BIT)
    {
        lcd_cmd_mode = LCD_MODE_P18;
        lcd_run_seq = s5l_lcd_run_seq16;
    }
    else /* LCD_CMDSET_8BIT */
#endif
    {
        if (lcd_info->mpuiface == LCD_MPUIFACE_SERIAL)
            lcd_cmd_mode = LCD_MODE_S8;
        else
            lcd_cmd_mode = LCD_MODE_P8;
        lcd_run_seq = s5l_lcd_run_seq8;
    }

    /* select mode to send RGB565 data */
    if (lcd_info->mpuiface == LCD_MPUIFACE_PAR9)
        lcd_frame_mode = LCD_MODE_P9;
    else if (lcd_info->mpuiface == LCD_MPUIFACE_PAR18)
        lcd_frame_mode = LCD_MODE_P16;
    else /* LCD_MPUIFACE_SERIAL */
        lcd_frame_mode = LCD_MODE_S9;

    s5l_lcd_set_command_mode();

    /* Configure DMA channel */                             // TODO: this right after mutex_init()
    dmac_ch_init(&lcd_dma_ch, &lcd_dma_ch_cfg);

#ifdef BOOTLOADER
    lcd_run_seq(lcd_info->seq_init);
#endif

    lcd_ispowered = true;
}
