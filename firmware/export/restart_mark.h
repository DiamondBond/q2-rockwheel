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
/* The end of a USB session and the restart into a new firmware after it,
 * step by step (HAVE_RESTART_MARK): the USB screen's steps on the UI thread,
 * the USB thread's hand-back and unplug, the detect's interrupt, and ROLO's,
 * kept where a reset leaves the RAM as it was, the crash record's reserve
 * (panic_record_spare()), between the database's scan mark and Overclock's
 * fault mark, in three copies, each with its CRC, and beside them the word
 * ROLO's last code sets just before its jump (restart_mark_jump_word()).
 * The next boot reads them before anything else writes there
 * (restart_mark_boot()), and two lines in its health.log say where the last
 * boot's restart stopped, or that this boot came by its jump. Plain code, no
 * lock, nothing on the disk: from threads and interrupts alike, on the CPU
 * only. Each call does nothing outside a session's record, but
 * restart_mark_begin() and the boot's own. */
#ifndef _RESTART_MARK_H_
#define _RESTART_MARK_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "config.h"
#include "system.h"

#if defined(HAVE_PANIC_RECORD) && !defined(SIMULATOR) && defined(CPU_PP) \
    && defined(HAVE_USBSTACK) && !defined(BOOTLOADER)
#define HAVE_RESTART_MARK
#endif

/* The UI thread's step, the last begun */
enum restart_ui
{
    RESTART_UI_NONE = 0,
    RESTART_UI_SESSION,      /* the USB screen up, the computer may have the
                                disk */
    RESTART_UI_EJECTED,      /* the eject seen, the disk asked back */
    RESTART_UI_ENDED,        /* the session's end read (SYS_USB_DISCONNECTED) */
    RESTART_UI_UNPLUG_WAIT,  /* "OK to disconnect." for a new firmware, until
                                usb_inserted() is false */
    RESTART_UI_SCREEN_LEFT,  /* the screen's loop left */
    RESTART_UI_BOOTFILE,     /* check_bootfile(true): the firmware's folder
                                read */
    RESTART_UI_AUDIO_STOP,   /* audio_hard_stop() */
    RESTART_UI_SAVE,         /* the place and the idle writes before ROLO */
    RESTART_UI_WAKE,         /* the panel woken for the new firmware */
    RESTART_UI_ROLO_READ,    /* rolo_load(): the file read */
    RESTART_UI_ROLO_COP,     /* the COP asked to stop, waited for */
    RESTART_UI_ROLO_FLUSH,   /* the drive's cache flushed */
    RESTART_UI_ROLO_JUMP,    /* interrupts off: the copy, the COP's second
                                answer and the jump (struct restart_record's
                                jump) */
    RESTART_UI_ROLO_FAILED,  /* rolo_error()'s screen */
    RESTART_UI_STARTED,      /* the next boot, come by that jump: from its
                                allocator's start... */
    RESTART_UI_LCD,          /* ...past its panel's init (lcd_init())... */
    RESTART_UI_LOGO,         /* ...past its first frame, the boot logo */
    RESTART_UI_ROLO_COP_RESET, /* ROLO's COP not answering, or no thread for
                                it: nothing copied, the disk's cache flushed,
                                then a reset in place of the jump */
    RESTART_UI_STEPS
};

/* The USB thread's: a phase, and a step in it (restart_mark_usb_step()) */
enum restart_usb_phase
{
    RESTART_USB_NONE = 0,
    RESTART_USB_HAND_BACK,   /* the disk given back after the eject */
    RESTART_USB_UNPLUG,      /* USB_EXTRACTED */
    RESTART_USB_BUS_RESET,   /* a configured connection's bus reset, its
                                drivers' disconnect (usb_core.c) */
    RESTART_USB_PHASES
};

enum restart_usb_step
{
    RESTART_STEP_BEGUN = 1,  /* read; left here, the hand-back turned down
                                (usb_reconnect()'s state or eject not as
                                asked) */
    RESTART_STEP_CORE_EXIT,  /* usb_enable(false): usb_core_exit()... */
    RESTART_STEP_DRIVERS,    /* ...the class drivers' disconnect: the
                                write-behind's wait, iAP's pause... */
    RESTART_STEP_RELEASE,    /* ...the disk mounted again, then
                                SYS_USB_DISCONNECTED broadcast... */
    RESTART_STEP_DRV_EXIT,   /* ...the controller's driver stopped */
    RESTART_STEP_CONTROLLER, /* the controller's reset, its PHY's wait */
    RESTART_STEP_OFF,        /* usb_enable(false) returned */
    RESTART_STEP_OFF_BUS,    /* the hand-back's half second off the bus */
    RESTART_STEP_ON,         /* usb_enable(true): the controller's reset and
                                its PHY's start */
    RESTART_STEP_DONE,       /* back on the bus charging; or for the unplug,
                                usb_state set USB_EXTRACTED */
    RESTART_USB_STEPS
};

/* What else was seen. Of the screen's last look in the unplug wait: */
#define RESTART_F_LOOK_PIN_OUT  0x001 /* the detect's pin out (cable out) */
#define RESTART_F_LOOK_INSERTED 0x002 /* usb_inserted() true */
/* Of the detect, since the record began: */
#define RESTART_F_EDGE_OUT      0x004 /* its interrupt saw the pin go out */
#define RESTART_F_EDGE_IN       0x008 /* ...or in: the cable back, or a bounce;
                                         the session's own came before */
#define RESTART_F_EVENT_OUT     0x010 /* USB_EXTRACTED posted to the USB
                                         thread */
/* Under way now: */
#define RESTART_F_FLUSH_WAIT    0x020 /* the controller's flush of its
                                         endpoints (usb-drv-arc.c): all, as
                                         at a bus reset, or one, iAP audio's
                                         too */
/* Of the way to the jump: */
#define RESTART_F_PANEL_ASLEEP  0x040 /* rolo's wake found the panel asleep */
#define RESTART_F_COP_NO_THREAD 0x080 /* ROLO's thread for the COP not made:
                                         no slot free */
/* After the last step, look or flag set, from a tick-time timeout every
   half second and the power thread's turns. A thread that spins without
   yielding stops every other thread, not the tick; an interrupt's spin, or
   interrupts off, stops both: */
#define RESTART_F_BEAT          0x100 /* the timeout ran (its slot taken) */
#define RESTART_F_TICK_ON       0x200 /* the tick ran 2 s past it */
#define RESTART_F_THREADS_ON    0x400 /* ...and so did the threads */
/* Under way now: */
#define RESTART_F_BCM_WAKE      0x800 /* the Video's display processor woken:
                                         its power, its code's upload, its
                                         first frame (lcd_awake()) */
/* Since the record began: */
#define RESTART_F_USB_GAVE_UP  0x1000 /* a wait for the USB controller or its
                                         PHY given up at its bound, the
                                         controller left off the bus */
#define RESTART_F_BCM_GAVE_UP  0x2000 /* the Video's display processor not
                                         answering at its port: given up
                                         until its next wake */
#define RESTART_F_ALL          0x3fff

/* ROLO's jump word (restart_mark_jump_word()): the microsecond timer's
   bits 8-31, and in 0-7 a tag that the few bits a reset flips do not make
   of a word left 0 (restart_mark_boot()): the jump's, or that of the reset
   made in its place when the COP's second answer didn't come. The two tags
   are each other's complement */
#define RESTART_JUMP_TAG        0xa5u
#define RESTART_JUMP_TAG_COP    0x5au
#define RESTART_JUMP_WORD(usec) \
    (((uint32_t)(usec) & ~0xffu) | RESTART_JUMP_TAG)
#define RESTART_JUMP_WORD_COP(usec) \
    (((uint32_t)(usec) & ~0xffu) | RESTART_JUMP_TAG_COP)

/* Of a record left in RESTART_UI_ROLO_JUMP */
enum restart_jump
{
    RESTART_JUMP_NONE = 0,   /* not made: a reset in the copy or the COP's
                                second answer */
    RESTART_JUMP_THIS,       /* this boot came by it */
    RESTART_JUMP_LOST,       /* made, but too long before this boot: a reset
                                came before the firmware it started marked
                                anything */
    RESTART_JUMP_COP_RESET,  /* not made: the copy done, the COP's second
                                answer didn't come, a reset in its place */
};

/* The last boot's record, as restart_mark_boot() found it */
struct restart_record
{
    unsigned int ui;        /* enum restart_ui */
    unsigned int jump;      /* enum restart_jump */
    unsigned int usb_phase; /* enum restart_usb_phase */
    unsigned int usb_step;  /* enum restart_usb_step */
    unsigned int flags;     /* RESTART_F_* */
    unsigned int looks;     /* the unplug wait's looks with the pin out,
                               15 at most */
    unsigned int clock;     /* the CPU's at the USB thread's step: 0 24 MHz
                               with the PLL off, 1 30 MHz, 2 80 MHz, 3 more */
    unsigned int ui_ds;     /* the UI's step, or its last look, and the USB */
    unsigned int usb_ds;    /* thread's step, in tenths of a second after
                               the eject or the session's end (65535 at
                               most); 0 for one before */
};

#ifdef HAVE_RESTART_MARK
/* the USB screen up: a record begun, in RESTART_UI_SESSION */
void restart_mark_begin(void);
/* the eject seen, or the session's end without one: the times count from
   the first of these in a record */
void restart_mark_base(void);
void restart_mark_ui(enum restart_ui step);
void restart_mark_usb_phase(enum restart_usb_phase phase);
void restart_mark_usb_step(enum restart_usb_step step);
void restart_mark_flag(unsigned int flag, bool on);
/* the unplug wait's look: the detect's pin and usb_inserted() noted */
void restart_mark_look(void);
/* the restart's path over without a jump: the record cleared */
void restart_mark_end(void);
/* For ROLO's last code (rolo_restart()), read before its copy, which
   writes over the code that knows it: the word to set to
   RESTART_JUMP_WORD(USEC_TIMER) just before the jump, uncached; NULL
   without a session's record */
volatile uint32_t *restart_mark_jump_word(void);
/* the power thread's turn: threads still take turns on the CPU */
void restart_mark_alive(void);

/* The boot's first, before system_init(), which restarts the microsecond
   timer: the timer's count kept for restart_mark_boot() */
void restart_mark_boot_start(void);
/* The boot's, right after core_allocator_init(): the last boot's record
   taken and kept for restart_mark_taken(), and in RAM only what this boot
   then marks, if it came by that boot's jump */
void restart_mark_boot(void);
/* the boot's own steps: RESTART_UI_LCD, RESTART_UI_LOGO */
void restart_mark_boot_step(enum restart_ui step);
/* the boot through: its own record cleared */
void restart_mark_boot_done(void);
/* the last boot's record: false if none */
bool restart_mark_taken(struct restart_record *r);
#else
static inline void restart_mark_begin(void) {}
static inline void restart_mark_base(void) {}
static inline void restart_mark_ui(enum restart_ui step) { (void)step; }
static inline void restart_mark_usb_phase(enum restart_usb_phase phase)
{
    (void)phase;
}
static inline void restart_mark_usb_step(enum restart_usb_step step)
{
    (void)step;
}
static inline void restart_mark_flag(unsigned int flag, bool on)
{
    (void)flag;
    (void)on;
}
static inline void restart_mark_look(void) {}
static inline void restart_mark_end(void) {}
static inline volatile uint32_t *restart_mark_jump_word(void)
{
    return NULL;
}
static inline void restart_mark_alive(void) {}
static inline void restart_mark_boot_start(void) {}
static inline void restart_mark_boot(void) {}
static inline void restart_mark_boot_step(enum restart_ui step)
{
    (void)step;
}
static inline void restart_mark_boot_done(void) {}
static inline bool restart_mark_taken(struct restart_record *r)
{
    (void)r;
    return false;
}
#endif /* HAVE_RESTART_MARK */

#endif /* _RESTART_MARK_H_ */
