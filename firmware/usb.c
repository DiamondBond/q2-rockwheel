/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 by Linus Nielsen Feltzing
 *
 * iPod driver based on code from the ipodlinux project - http://ipodlinux.org
 * Adapted for Rockbox in January 2006
 * Original file: podzilla/usb.c
 * Copyright (C) 2005 Adam Johnston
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
#include "kernel.h"
#include "thread.h"
#include "system.h"
#include "debug.h"
#include "storage.h"
#include "disk.h"
#include "panic.h"
#include "lcd.h"
#include "usb.h"
#include "turbo.h"
#include "restart_mark.h"
#include "button.h"
#include "string.h"
#ifdef HAVE_USBSTACK
#include "usb_core.h"
#endif
#include "logf.h"
#include "screendump.h"
#include "powermgmt.h"

#ifndef BOOTLOADER
#include "misc.h"
#include "gui/yesno.h"
#include "settings.h"
#include "lang_enum.h"
#include "gui/skin_engine/skin_engine.h"
#endif

#if defined(HIBY_R3PROII) || defined(HIBY_R1) || defined(HIDIZS_AP80MAX)
#include "usb-hiby-gadget.h"
#endif
#if defined(DX50) || defined(DX90)
#include "usb-ibasso.h"
#endif

#if defined(IPOD_ACCESSORY_PROTOCOL)
#include "iap.h"
#endif
#ifdef USB_ENABLE_IAP
#include "usb_iap2.h"
#endif
#include "usb_fallback.h"

#if (!defined(BOOTLOADER) || defined(HAVE_BOOTLOADER_USB_MODE))
#define USB_FULL_INIT
#endif

/* USB detect debouncing interval (200ms taken from the usb polling code) */
#define USB_DEBOUNCE_POLL (200*HZ/1000)
/* NOTE: "usb_dw_gonak_effective:failed!" *PANIC*s can be observed when
         disconnecting the FiiO M3K from USB with the debounce interval
         for USB_STATUS_BY_EVENT set to 200ms, as above (see e75a3fb).
         Adjusting the interval to 10ms reduces likelihood of a panic. */
#define USB_DEBOUNCE_TIME (10*HZ/1000)

bool do_screendump_instead_of_usb = false;

#if !defined(SIMULATOR) && !defined(USB_NONE)
/* We assume that the USB cable is extracted */
static int usb_state = USB_EXTRACTED;
#if (CONFIG_STORAGE & STORAGE_MMC) && defined(USB_FULL_INIT) && !defined(HAVE_USBSTACK)
static int usb_mmc_countdown = 0;
#endif
#if defined(HAVE_USB_POWER) || defined(HAVE_USB_ADB)
#ifdef USB_FULL_INIT
static bool usb_power_only = false;
#endif
static int usb_mode = USBMODE_DEFAULT;
void usb_set_mode(int mode)
{
    usb_mode = mode;
#if defined(DX50) || defined(DX90)
    ibasso_set_usb_mode(mode);
#elif defined(HIBY_R3PROII) || defined(HIBY_R1) || defined(HIDIZS_AP80MAX)
    hiby_set_usb_mode(mode);
#endif
}
#endif

#ifdef USB_FULL_INIT
/* Make sure there's enough stack space for screendump */
#ifndef USB_EXTRA_STACK
#   define USB_EXTRA_STACK 0x0 /*Define in firmware/export/config/[target].h*/
#endif
#ifdef USB_ENABLE_IAP
#define IAP_EXTRA_STACK DEFAULT_STACK_SIZE*2
#else
#define IAP_EXTRA_STACK 0
#endif
static long usb_stack[(DEFAULT_STACK_SIZE*4 + DUMP_BMP_LINESIZE + IAP_EXTRA_STACK + USB_EXTRA_STACK)/sizeof(long)];
static const char usb_thread_name[] = "usb";
static unsigned int usb_thread_entry = 0;
static bool usb_monitor_enabled = false;
static bool exclusive_storage_enabled = false;
static bool exclusive_storage_requested = false;
static struct event_queue usb_queue SHAREDBSS_ATTR;
#ifdef USB_ENABLE_HID
static bool usb_hid = USB_HID_DEFAULT;
#endif
#ifdef USB_ENABLE_SERIAL
static bool usb_serial = false;
#endif
#ifdef USB_ENABLE_AUDIO
static int usb_audio = 0;
#endif
static bool usb_host_present = false;
static int usb_num_acks_to_expect = 0;
#if defined(HAVE_USB_ASK) && defined(HAVE_USBSTACK)
/* Why a host has the iPod in charge-only, for the UI's screens
   (usb_screen.c): set at each connection, the disk's soft reconnects
   included; Car's keeps it, as its host's (usb_reconnect()) */
static enum {
    CHARGE_FOR_NONE,    /* Sync: the disk offered */
    CHARGE_FOR_SETTING, /* Charge Only, or Sync with a button held */
    CHARGE_FOR_ASK,     /* Ask Every Time, not answered */
    CHARGE_FOR_EJECT,   /* the disk given back after an eject */
} usb_charge_reason = CHARGE_FOR_NONE;
static bool usb_charge_told;          /* this connection's host counted */
static unsigned int usb_charge_seq;   /* connections counted */
#endif
static uint32_t usb_broadcast_seqnum = 0x80000000;
#if defined(USB_FIREWIRE_HANDLING) || \
    (defined(USB_APPLE_DISK_MODE) && !defined(BOOTLOADER))
static void try_reboot(void)
{
#ifdef HAVE_DISK_STORAGE
    storage_sleepnow(); /* Immediately spindown the disk. */
    sleep(HZ*2);
#endif

#ifdef IPOD_ARCH  /* The following code is based on ipodlinux */
#if CONFIG_CPU == PP5020
    memcpy((void *)0x40017f00, "diskmode\0\0hotstuff\0\0\1", 21);
#elif CONFIG_CPU == PP5022
    memcpy((void *)0x4001ff00, "diskmode\0\0hotstuff\0\0\1", 21);
#endif /* CONFIG_CPU */
#endif /* IPOD_ARCH */

#ifdef IPOD_NANO2G
    memcpy((void *)0x0002bf00, "diskmodehotstuff\1\0\0\0", 20);
#endif

    system_reboot(); /* Reboot */
}
#endif /* USB_FIRWIRE_HANDLING || USB_APPLE_DISK_MODE */

/* Screen dump */
static inline bool usb_do_screendump(void)
{
    if(do_screendump_instead_of_usb)
    {
        screen_dump();
#ifdef HAVE_REMOTE_LCD
        remote_screen_dump();
#endif /* HAVE_REMOTE_LCD */
        return true;
    }
    return false;
}

#ifdef USB_FIREWIRE_HANDLING
static inline bool usb_reboot_button(void)
{
#ifdef HAVE_USB_POWER
    return (button_status() & ~USBPOWER_BTN_IGNORE);
#else
    return false;
#endif
}
#endif /* USB_FIREWIRE_HANDLING */


/*--- Routines that differ depending upon the presence of a USB stack ---*/

#ifdef HAVE_USBSTACK
/* Enable / disable USB when the stack is enabled - otherwise a noop */
static inline void usb_stack_enable(bool enable)
{
    usb_enable(enable);
}

#ifdef HAVE_HOTSWAP
static inline void usb_handle_hotswap(long id)
{
    switch(id)
    {
    case SYS_HOTSWAP_INSERTED:
    case SYS_HOTSWAP_EXTRACTED:
        usb_core_hotswap_event(1, id == SYS_HOTSWAP_INSERTED);
        break;
    }
    /* Note: No MMC storage handling is needed with the stack atm. */
}
#endif /* HAVE_HOTSWAP */

static inline void usb_configure_drivers(int for_state)
{
#ifdef USB_ENABLE_AUDIO
    // FIXME: doesn't seem to get set when loaded at boot...
    usb_audio = global_settings.usb_audio;
#endif
    switch(for_state)
    {
    case USB_POWERED:
#ifdef USB_ENABLE_STORAGE
        usb_core_enable_driver(USB_DRIVER_MASS_STORAGE, false);
#endif
#ifdef USB_ENABLE_HID
#ifdef USB_ENABLE_CHARGING_ONLY
        usb_core_enable_driver(USB_DRIVER_HID, false);
#else
        usb_core_enable_driver(USB_DRIVER_HID, true);
#endif /* USB_ENABLE_CHARGING_ONLY */
#endif /* USB_ENABLE_HID */
#ifdef USB_ENABLE_SERIAL
        usb_core_enable_driver(USB_DRIVER_SERIAL, usb_serial);
#endif
#ifdef USB_ENABLE_AUDIO
        usb_core_enable_driver(USB_DRIVER_AUDIO, (usb_audio == 1) || (usb_audio == 2)); // while "always" or "only in charge-only mode"
#endif /* USB_ENABLE_AUDIO */
#ifdef USB_ENABLE_IAP
        /* a car charging the iPod still plays it; with Car's USB Drive,
           iAP's configuration is offered but doesn't answer, and the plain
           drive has none (usb_iap_offered()) */
        usb_core_enable_driver(USB_DRIVER_IAP, usb_iap_offered());
#endif

#ifdef USB_ENABLE_CHARGING_ONLY
        usb_core_enable_driver(USB_DRIVER_CHARGING_ONLY, true);
#endif

        usb_attach();
        break;
        /* USB_POWERED: */

    case USB_INSERTED:
#ifdef USB_ENABLE_STORAGE
        usb_core_enable_driver(USB_DRIVER_MASS_STORAGE, true);
#endif
#ifdef USB_ENABLE_HID
        usb_core_enable_driver(USB_DRIVER_HID, usb_hid);
#endif
#ifdef USB_ENABLE_SERIAL
        usb_core_enable_driver(USB_DRIVER_SERIAL, usb_serial);
#endif
#ifdef USB_ENABLE_AUDIO
        usb_core_enable_driver(USB_DRIVER_AUDIO, (usb_audio == 1) || (usb_audio == 3)); // while "always" or "only in mass-storage mode"
#endif /* USB_ENABLE_AUDIO */
#ifdef USB_ENABLE_IAP
        usb_core_enable_driver(USB_DRIVER_IAP, usb_iap_offered());
#endif
#ifdef USB_ENABLE_CHARGING_ONLY
        usb_core_enable_driver(USB_DRIVER_CHARGING_ONLY, false);
#endif

        usb_attach();
        break;
        /* USB_INSERTED: */

    case USB_EXTRACTED:
        /* do not call usb_release_exclusive_storage.
         * usb core handles it */
        break;
        /* USB_EXTRACTED: */
    }
}

#if defined(USB_ENABLE_STORAGE) && defined(USB_IPOD_IDENTITY) \
    && !defined(BOOTLOADER)
/* The disk's time with a computer (usb_storage_session_ended()): from its
   handover to its return, through every bus reset and new configuration
   between, which keep it the computer's. At its return the drivers have
   disconnected, the writes behind done (usb_storage_disconnect()), and
   the eject is the last connection's (usb_storage_init_connection()). */
static struct
{
    unsigned long writes_before;  /* usb_storage_writes() at its handover */
    unsigned long writes;         /* the computer's, at its return */
    bool ejected;
    bool ended;                   /* not yet taken */
} usb_session;

bool usb_storage_session_ended(bool *ejected, unsigned long *writes)
{
    if(!usb_session.ended)
        return false;
    usb_session.ended = false;
    *ejected = usb_session.ejected;
    *writes = usb_session.writes;
    return true;
}

static void usb_session_mark(bool on)
{
    if(on)
        usb_session.writes_before = usb_storage_writes();
    else
    {
        usb_session.writes = usb_storage_writes() - usb_session.writes_before;
        usb_session.ejected = usb_storage_ejected();
        usb_session.ended = true;
    }
}
#else
#define usb_session_mark(on) ((void)(on))
#endif

static inline void usb_slave_mode(bool on)
{
    int rc;

    if(on)
    {
        disk_unmount_all();
        usb_session_mark(true);
    }
    else
    {
        usb_session_mark(false);
        /* Entered exclusive mode */
        rc = disk_mount_all();
        if(rc <= 0) /* no partition */
            panicf("mount: %d",rc);
    }
}

void usb_signal_transfer_completion(
    struct usb_transfer_completion_event_data* event_data)
{
    queue_post(&usb_queue, USB_TRANSFER_COMPLETION, (intptr_t)event_data);
}

void usb_clear_pending_transfer_completion_events(void)
{
#ifdef HAVE_EXTENDED_MESSAGING_AND_NAME
    /* The count is of filters after the first */
    while (queue_peek_ex(&usb_queue, NULL,
                         0 | QPEEK_REMOVE_EVENTS,
                         QPEEK_FILTER1(USB_TRANSFER_COMPLETION)));
#endif
}

void usb_signal_notify(long id, intptr_t data)
{
    queue_post(&usb_queue, id, data);
}

#else  /* !HAVE_USBSTACK */

static inline void usb_stack_enable(bool enable)
{
    (void)enable;
}

#ifdef HAVE_HOTSWAP
static inline void usb_handle_hotswap(long id)
{
#if (CONFIG_STORAGE & STORAGE_MMC)
    switch(id)
    {
    case SYS_HOTSWAP_INSERTED:
    case SYS_HOTSWAP_EXTRACTED:
        if(usb_state == USB_INSERTED)
        {
            usb_enable(false);
            usb_mmc_countdown = HZ/2; /* re-enable after 0.5 sec */
        }
        break;
    case USB_REENABLE:
        if(usb_state == USB_INSERTED)
            usb_enable(true);  /* reenable only if still inserted */
        break;
    }
#endif /* STORAGE_MMC */
    (void)id;
}
#endif /* HAVE_HOTSWAP */

static inline void usb_configure_drivers(int for_state)
{
    switch(for_state)
    {
    case USB_POWERED:
        exclusive_storage_requested = false;
        break;
    case USB_INSERTED:
        usb_request_exclusive_storage();
        break;
    case USB_EXTRACTED:
        usb_release_exclusive_storage();
        break;
    }
}

static inline void usb_slave_mode(bool on)
{
    int rc;

    if(on)
    {
        DEBUGF("Entering USB slave mode\n");
        disk_unmount_all();
        storage_soft_reset();
        storage_init();
        storage_enable(false);
        usb_enable(true);
        cpu_idle_mode(true);
    }
    else
    {
        DEBUGF("Leaving USB slave mode\n");

        cpu_idle_mode(false);

        /* Let the ISDx00 settle */
        sleep(HZ*1);

        usb_enable(false);

        rc = storage_init();
        if(rc)
            panicf("storage: %d",rc);

        sleep(HZ/10);
        rc = disk_mount_all();
        if(rc <= 0) /* no partition */
            panicf("mount: %d",rc);
    }
}
#endif /* HAVE_USBSTACK */

static void usb_set_host_present(bool present)
{
    if(usb_host_present == present)
        return;

    usb_host_present = present;

    if(!usb_host_present)
    {
        usb_configure_drivers(USB_EXTRACTED);
        return;
    }

#ifdef HAVE_USB_POWER
    if (usb_power_only)
    {
        /* Only charging is desired */
        usb_configure_drivers(USB_POWERED);
    }
    else
#endif
    {
        usb_configure_drivers(USB_INSERTED);
    }

#ifdef HAVE_USB_FALLBACK
    /* A host's first request (ARC detects by request), the drivers set for
       it: with Car's USB Drive, the clock for a host that takes no
       configuration, and the watch for one that takes iAP's
       (usb_fallback.h). By Car itself: iAP is offered there too */
    usb_fallback_host(usb_car_usb_drive());
#endif
}

#if defined(HAVE_USB_ASK) && defined(HAVE_USBSTACK)
/* A new connection, by the cable or a soft reconnect: its host not yet
   counted, its reason the one given */
static void usb_charge_connection(int reason)
{
    usb_charge_reason = reason;
    usb_charge_told = false;
}

/* a host that proved itself an iPhone Mode car: never the disk
   (usb_core.c), and so never asked or shown the charging screen */
static inline bool usb_charge_host_is_car(void)
{
#ifdef HAVE_USB_IAP2
    return usb_iap2_host_is_car();
#else
    return false;
#endif
}

void usb_host_configured(int config)
{
    /* Sync, as before: it returns at once */
    if(!usb_power_only)
        return;
    /* a computer, or a car reading a drive: configuration 1; a car on iAP
       takes 2, and is asked nothing. Once told, it stays so until the
       connection ends, through a bus reset and its configuration again */
    if(config != 1 || usb_charge_told || usb_charge_host_is_car()
       || (usb_charge_reason != CHARGE_FOR_SETTING
           && usb_charge_reason != CHARGE_FOR_ASK))
        return;
    usb_charge_told = true;
    usb_charge_seq++;
    /* never waits, and isn't lost to the keys before it: one of it kept in
       the UI's queue, as the plug events are */
    button_queue_post_remove_head(SYS_USB_CHARGE_HOST, 0);
}

unsigned int usb_charge_host(void)
{
    return usb_charge_told && !usb_charge_host_is_car()
           && (usb_charge_reason == CHARGE_FOR_SETTING
               || usb_charge_reason == CHARGE_FOR_ASK) ? usb_charge_seq : 0;
}

bool usb_charge_host_asks(void)
{
    return usb_charge_reason == CHARGE_FOR_ASK;
}

/* usb_reconnect()'s reasons, USB_RECONNECT's but the last */
enum
{
    RECONNECT_HAND_BACK,  /* the disk given back after an eject */
    RECONNECT_OFFER_DISK, /* Ask Every Time answered Sync */
    RECONNECT_CAR,        /* Car's offer changed (usb_car_changed()) */
    RECONNECT_FALLBACK,   /* USB Drive's host took no configuration, or
                             iAP's: the plain drive (usb_fallback.h), by
                             the USB thread itself */
};

void usb_offer_disk(void)
{
    queue_post(&usb_queue, USB_RECONNECT, RECONNECT_OFFER_DISK);
}

void usb_hand_back(void)
{
    queue_post(&usb_queue, USB_RECONNECT, RECONNECT_HAND_BACK);
}

#ifdef HAVE_USB_IAP2
void usb_car_changed(void)
{
    queue_post(&usb_queue, USB_RECONNECT, RECONNECT_CAR);
}
#endif

/* The disk offered after Ask Every Time's Sync, or given back to the player
   after the host ejected it, the cable still in: the bus let go as an unplug
   lets it go, the disk given back by that same path if the host had it
   (usb_core_exit(): its drivers' disconnect, usb_release_exclusive_storage(),
   SYS_USB_DISCONNECTED), and taken again a moment later in the new mode, so
   that the host enumerates the iPod anew: the disk then, or charge-only with
   no disk at all, which no command of the host's can reach.
   Or Car changed with a host that has the iPod, which only a new
   enumeration shows it: the same way, the mode, the charge-only screen's
   reason and its host counted kept, as for the same host, so that it is
   neither asked again nor shown that screen again. A car's session ends as
   at an unplug (usb_iap.c's disconnect: the music paused as an iPod taken
   off its dock, the sink given back), and the next is as at a plug-in.
   Or USB Drive's host has chosen no configuration in time, or iAP's: the
   same way, the mode kept as for Car's, the iPod back with the plain
   drive's IDs (usb_fallback.h), which the disk's two reconnects keep,
   unless Car has left USB Drive meanwhile, and Car's gives up. Not with
   the disk handed over or about to be, nor without a host; but Car's
   change reaches a plain drive whose host is quiet. */
static void usb_reconnect(int why)
{
    if(why == RECONNECT_HAND_BACK)
        restart_mark_usb_phase(RESTART_USB_HAND_BACK);
    /* the cable out meanwhile, or the state not what was asked for by now */
    if(usb_state != USB_INSERTED && usb_state != USB_POWERED)
        return;
    switch(why)
    {
    case RECONNECT_OFFER_DISK:
        if(!usb_power_only || usb_charge_reason != CHARGE_FOR_ASK
           || usb_charge_host_is_car())
            return;
        break;
    case RECONNECT_HAND_BACK:
        if(!exclusive_storage_enabled || !usb_storage_ejected())
            return;
        break;
    default:
        /* a host's first request sets usb_host_present (ARC detects by
           request): a charger's is never. The plain drive's host may be
           quiet, as it was on the iPod's IDs: Car's change, which gives
           the iPod's back, reaches it all the same. */
        if((!usb_host_present
            && !(why == RECONNECT_CAR && usb_fallback_plain()))
           || exclusive_storage_requested || exclusive_storage_enabled)
            return;
        break;
    }

#ifdef HAVE_USB_FALLBACK
    /* the connection ending, and the IDs of those to come */
    if(why == RECONNECT_FALLBACK)
        usb_fallback_take();
    else
        usb_fallback_ended(why == RECONNECT_CAR ? USB_FALLBACK_CAR
                           : why == RECONNECT_HAND_BACK ? USB_FALLBACK_EJECTED
                           : USB_FALLBACK_SYNC);
#endif
    usb_stack_enable(false);
    usb_set_host_present(false);
    /* what the bus left queued belongs to the connection just ended: the
       filter is a range, the transfers through the class drivers' notices,
       SET_ADDRESS's, SET_CONFIG's and bus resets' with them (usb.h) */
    while(queue_peek_ex(&usb_queue, NULL, QPEEK_REMOVE_EVENTS,
                        QPEEK_FILTER2(USB_TRANSFER_COMPLETION,
                                      USB_NOTIFY_CLASS_DRIVER)));
    /* off the bus long enough for any host and hub to see the iPod gone,
       before it shows itself again */
    restart_mark_usb_step(RESTART_STEP_OFF_BUS);
    sleep(HZ/2);

    if(why != RECONNECT_CAR && why != RECONNECT_FALLBACK)
    {
        usb_power_only = why == RECONNECT_HAND_BACK;
        usb_charge_connection(why == RECONNECT_OFFER_DISK ? CHARGE_FOR_NONE
                                                          : CHARGE_FOR_EJECT);
    }
    usb_state = USB_POWERED;
    usb_stack_enable(true);
    restart_mark_usb_step(RESTART_STEP_DONE);
}
#endif /* HAVE_USB_ASK && HAVE_USBSTACK */

/*--- General driver code ---*/
static void NORETURN_ATTR usb_thread(void)
{
    struct queue_event ev;

    while(1)
    {
#ifdef HAVE_USB_FALLBACK
        /* woken too as USB Drive's clock runs out (usb_fallback.h) */
        queue_wait_w_tmo(&usb_queue, &ev, usb_fallback_wait());
        if(ev.id != SYS_TIMEOUT)
#else
        queue_wait(&usb_queue, &ev);
#endif
        reset_poweroff_timer(); /* Any USB event counts */

        switch(ev.id)
        {
        /*** Main USB thread duties ***/

#ifdef HAVE_USBSTACK
        case USB_NOTIFY_SET_ADDR:
#ifdef USB_DETECT_BY_REQUEST
            /* first sign of a host that addresses before anything else;
             * the class drivers must be on before interfaces are assigned */
            if(usb_state > USB_EXTRACTED) {
                usb_state = USB_INSERTED;
                usb_set_host_present(true);
            }
#endif
            /* intentional fallthrough */
        case USB_NOTIFY_SET_CONFIG:
        case USB_NOTIFY_BUS_RESET:
        case USB_NOTIFY_CLASS_DRIVER:
            if(usb_state <= USB_EXTRACTED)
                break;
            usb_core_handle_notify(ev.id, ev.data);
            break;
        case USB_TRANSFER_COMPLETION:
            if(usb_state <= USB_EXTRACTED)
                break;

#ifdef USB_DETECT_BY_REQUEST
            usb_state = USB_INSERTED;
            usb_set_host_present(true);
#endif

            usb_core_handle_transfer_completion(
                (struct usb_transfer_completion_event_data*)ev.data);
            break;
#endif /* HAVE_USBSTACK */

        case USB_INSERTED:
            if(usb_state != USB_EXTRACTED)
                break;

#ifdef HAVE_CPUFREQ_TURBO
            /* Overclock: at 80 MHz at most while a cable is in, from before
               the stack starts until it's out */
            cpu_turbo_hold(TURBO_HOLD_USB, true);
#endif
#ifdef HAVE_IDLE_SLEEP
            /* a cable in, a computer's or a charger's, also as it wakes a
               sleep: the first press after it acts (button.c) */
            button_wake_silence(false);
#endif

            if(usb_do_screendump())
            {
                usb_state = USB_SCREENDUMP;
                break;
            }

            usb_state = USB_POWERED;

            usb_stack_enable(true);
#ifndef BOOTLOADER
#ifndef HAVE_USB_POWER
            int usb_mode = -1;
#endif
            send_event(SYS_EVENT_USB_INSERTED, &usb_mode);
#endif
#ifdef HAVE_USB_POWER
            /* Power (charging-only) button */
            usb_power_only = usb_mode != USB_MODE_MASS_STORAGE;
            if(button_status() & ~USBPOWER_BTN_IGNORE) {
                usb_power_only = !usb_power_only;
            }
#if defined(HAVE_USB_ASK) && defined(HAVE_USBSTACK)
            /* Ask Every Time charges until answered; a button held turns it,
               as Charge Only, to Sync at once */
            usb_charge_connection(!usb_power_only ? CHARGE_FOR_NONE
                                  : usb_mode == USB_MODE_ASK ? CHARGE_FOR_ASK
                                  : CHARGE_FOR_SETTING);
#endif
#endif

#ifndef USB_DETECT_BY_REQUEST
            usb_state = USB_INSERTED;
            usb_set_host_present(true);
#endif
            break;
            /* USB_INSERTED */

        case SYS_USB_CONNECTED_ACK:
            if((uint32_t)ev.data != usb_broadcast_seqnum) {
                DEBUGF("usb: late ack %lX < %lX", ev.data, usb_broadcast_seqnum);
                break;
            }
            if(usb_num_acks_to_expect == 0) {
                DEBUGF("usb: unexpected ack");
                break;
            }
            if(--usb_num_acks_to_expect > 0) {
                DEBUGF("usb: got ack, %d to go...\n", usb_num_acks_to_expect);
                break;
            }

            DEBUGF("usb: all threads have acknowledged the connect.\n");
#if defined(USB_APPLE_DISK_MODE) && !defined(BOOTLOADER)
            /* Playback has stopped and everything is saved and closed, as for
               our own USB mode, so Apple's disk mode can have the disk, when
               our own can't pass for an iPod; never for USB Drive's plain
               drive, which passes for none */
            if(usb_host_present && exclusive_storage_requested
               && !usb_fallback_plain()
#ifdef USB_IPOD_IDENTITY
               && !usb_storage_load_ipod_xml()
#endif
               )
            {
                /* and unmounted as by usb_slave_mode(true): a file still
                   open for writing is closed, its last sectors on the disk
                   before the disk sleeps and the iPod reboots */
                disk_unmount_all();
                try_reboot();
            }
#elif defined(USB_IPOD_IDENTITY) && !defined(BOOTLOADER)
            /* No Apple's disk mode to hand over to (the classic): the
               description for the computer, which an iPod with its GUID
               and serial number (usb_storage_ipod_identity()) always has,
               as the plain drive needs none */
            if(usb_host_present && exclusive_storage_requested
               && !usb_fallback_plain())
                usb_storage_load_ipod_xml();
#endif
            if(usb_host_present && exclusive_storage_requested) {
                usb_slave_mode(true);
                exclusive_storage_enabled = true;
                usb_fallback_disk();
#ifdef USB_ENABLE_STORAGE
                usb_signal_class_notify(USB_DRIVER_MASS_STORAGE, 0);
#endif
            }
            break;
            /* SYS_USB_CONNECTED_ACK */

        case USB_EXTRACTED:
            if(usb_state == USB_EXTRACTED)
                break;
            restart_mark_usb_phase(RESTART_USB_UNPLUG);

            /* noted if the plain drive's, whose IDs go with the cable */
            usb_fallback_ended(USB_FALLBACK_UNPLUGGED);
            if(usb_state == USB_POWERED || usb_state == USB_INSERTED)
                usb_stack_enable(false);

#ifdef IPOD_ACCESSORY_PROTOCOL
            iap_reset_state(IF_IAP_MP(0));
#endif

            usb_state = USB_EXTRACTED;
            restart_mark_usb_step(RESTART_STEP_DONE);
#if defined(HAVE_USB_ASK) && defined(HAVE_USBSTACK)
            usb_charge_connection(CHARGE_FOR_NONE);
#endif
#ifndef BOOTLOADER
            send_event(SYS_EVENT_USB_EXTRACTED, NULL);
#endif
            usb_set_host_present(false);
#ifdef HAVE_CPUFREQ_TURBO
            cpu_turbo_hold(TURBO_HOLD_USB, false);
#endif
            break;
            /* USB_EXTRACTED: */

#if defined(HAVE_USB_ASK) && defined(HAVE_USBSTACK)
        case USB_RECONNECT:
            usb_reconnect(ev.data);
            break;
#endif

        /*** Miscellaneous USB thread duties ***/

        /* HOTSWAP */
#ifdef HAVE_HOTSWAP
        case SYS_HOTSWAP_INSERTED:
        case SYS_HOTSWAP_EXTRACTED:
#if (CONFIG_STORAGE & STORAGE_MMC)
        case USB_REENABLE:
#endif
            usb_handle_hotswap(ev.id);
            break;
#endif

        /* FIREWIRE */
#ifdef USB_FIREWIRE_HANDLING
        case USB_REQUEST_REBOOT:
            if(usb_reboot_button())
                try_reboot();
            break;
#endif

        /* CHARGING */
#if defined(HAVE_USB_CHARGING_ENABLE) && defined(HAVE_USBSTACK)
        case USB_CHARGER_UPDATE:
            usb_charging_maxcurrent_change(usb_charging_maxcurrent());
            break;
#endif

        /* CLOSE */
#ifdef USB_DRIVER_CLOSE
        case USB_QUIT:
            thread_exit();
            break;
#endif
        } /* switch */

#ifdef HAVE_USB_FALLBACK
        /* After each event, so that a host that keeps asking can't hold the
           clock off, and one whose configuration came in time, queued, has
           stopped it; and right after a car's SET_CONFIGURATION 2. Once a
           connection: then the plain drive's IDs. */
        if(usb_fallback_due())
            usb_reconnect(RECONNECT_FALLBACK);
#endif
    } /* while */
}

#if defined(HAVE_USB_CHARGING_ENABLE) && defined(HAVE_USBSTACK)
void usb_charger_update(void)
{
    queue_post(&usb_queue, USB_CHARGER_UPDATE, 0);
}
#endif

#ifdef USB_STATUS_BY_EVENT
#if 0 /* usb_dw_gonak_effective: failed! PANIC */
static int usb_status_tmo_callback(struct timeout* tmo)
{
    if(usb_monitor_enabled)
    {
        int current_status = usb_detect();
        int* last_status = (int*)tmo->data;

        if(current_status != *last_status)
        {
            /* Signal changed during the timeout; wait longer */
            *last_status = current_status;
            return USB_DEBOUNCE_TIME;
        }

        /* Signal is stable, post the event. The thread will deal with
         * any spurious transitions (like inserted -> inserted). */
        queue_post(&usb_queue, current_status, 0);
    }

    return 0;
}
#endif

void usb_status_event(int current_status)
{
#if 0 /* usb_dw_gonak_effective: failed! PANIC */
    static struct timeout tmo;
    static int last_status = USB_EXTRACTED;
#endif

    /* Caller isn't expected to filter for changes in status.
     * current_status:
     *   USB_INSERTED, USB_EXTRACTED
     */
    if(usb_monitor_enabled)
    {
        int oldstatus = disable_irq_save(); /* Dual-use function */
#if 0 /* usb_dw_gonak_effective: failed! PANIC */
        last_status = current_status;
        timeout_register(&tmo, usb_status_tmo_callback, USB_DEBOUNCE_TIME,
                         (intptr_t)&last_status);
#else
        queue_remove_from_head(&usb_queue, current_status);
        queue_post(&usb_queue, current_status, 0);
        if(current_status == USB_EXTRACTED)
            restart_mark_flag(RESTART_F_EVENT_OUT, true);
#endif
        restore_irq(oldstatus);
    }
}

void usb_start_monitoring(void)
{
    int oldstatus = disable_irq_save(); /* Sync to event */
    int status = usb_detect();

    usb_monitor_enabled = true;

    /* An event may have been missed because it was sent before monitoring
     * was enabled due to the connector already having been inserted before
     * before or during boot. */
    usb_status_event(status);

#ifdef USB_FIREWIRE_HANDLING
    if(firewire_detect())
        usb_firewire_connect_event();
#endif

    restore_irq(oldstatus);
}

#ifdef USB_FIREWIRE_HANDLING
void usb_firewire_connect_event(void)
{
    queue_post(&usb_queue, USB_REQUEST_REBOOT, 0);
}
#endif /* USB_FIREWIRE_HANDLING */

#else /* !USB_STATUS_BY_EVENT */

static void usb_tick(void)
{
    static int usb_countdown = -1;
    static int last_usb_status = USB_EXTRACTED;
#ifdef USB_FIREWIRE_HANDLING
    static int firewire_countdown = -1;
    static int last_firewire_status = false;
#endif

    if(usb_monitor_enabled)
    {
#ifdef USB_FIREWIRE_HANDLING
        int current_firewire_status = firewire_detect();
        if(current_firewire_status != last_firewire_status)
        {
            last_firewire_status = current_firewire_status;
            firewire_countdown = USB_DEBOUNCE_POLL;
        }
        else
        {
            /* Count down until it gets negative */
            if(firewire_countdown >= 0)
                firewire_countdown--;

            /* Report status when the signal has been stable long enough */
            if(firewire_countdown == 0)
            {
                queue_post(&usb_queue, USB_REQUEST_REBOOT, 0);
            }
        }
#endif /* USB_FIREWIRE_HANDLING */

        int current_status = usb_detect();

        /* Only report when the status has changed */
        if(current_status != last_usb_status)
        {
            last_usb_status = current_status;
            usb_countdown = USB_DEBOUNCE_POLL;
        }
        else
        {
            /* Count down until it gets negative */
            if(usb_countdown >= 0)
                usb_countdown--;

            /* Report status when the signal has been stable long enough */
            if(usb_countdown == 0)
            {
                queue_post(&usb_queue, current_status, 0);
            }
        }
    }
#if (CONFIG_STORAGE & STORAGE_MMC)
    if(usb_mmc_countdown > 0)
    {
        usb_mmc_countdown--;
        if(usb_mmc_countdown == 0)
            queue_post(&usb_queue, USB_REENABLE, 0);
    }
#endif
}
void usb_start_monitoring(void)
{
    usb_monitor_enabled = true;
}
#endif /* USB_STATUS_BY_EVENT */

void usb_acknowledge(long id, intptr_t seqnum)
{
    queue_post(&usb_queue, id, seqnum);
}
#endif /* USB_FULL_INIT */

void usb_init(void)
{
    /* Do required hardware inits first. For software USB the driver has
     * to make sure this won't trigger a transfer completion before the
     * queue and thread are created. */
    usb_init_device();

#ifdef USB_FULL_INIT
    usb_enable(false);

    queue_init(&usb_queue, true);

    usb_thread_entry = create_thread(usb_thread, usb_stack,
                       sizeof(usb_stack), 0, usb_thread_name
                       IF_PRIO(, PRIORITY_SYSTEM) IF_COP(, CPU));

#ifndef USB_STATUS_BY_EVENT
    tick_add_task(usb_tick);
#endif
#endif /* USB_FULL_INIT */
}

void usb_wait_for_disconnect(struct event_queue *q)
{
#ifdef USB_FULL_INIT
    struct queue_event ev;

    /* Don't return until we get SYS_USB_DISCONNECTED */
    while(1)
    {
        queue_wait(q, &ev);
        if(ev.id == SYS_USB_DISCONNECTED)
            return;
    }
#endif /* USB_FULL_INIT */
    (void)q;
}

int usb_wait_for_disconnect_w_tmo(struct event_queue *q, int ticks)
{
#ifdef USB_FULL_INIT
    struct queue_event ev;

    /* Don't return until we get SYS_USB_DISCONNECTED or SYS_TIMEOUT */
    while(1)
    {
        queue_wait_w_tmo(q, &ev, ticks);
        switch(ev.id)
        {
            case SYS_USB_DISCONNECTED:
                return 0;
            case SYS_TIMEOUT:
                return 1;
        }
    }
#endif /* USB_FULL_INIT */
    (void)q; (void)ticks;
    return 0;
}

#ifdef USB_DRIVER_CLOSE
void usb_close(void)
{
    unsigned int thread = usb_thread_entry;
    usb_thread_entry = 0;

    if(thread == 0)
        return;

#ifndef USB_STATUS_BY_EVENT
    tick_remove_task(usb_tick);
#endif
    usb_monitor_enabled = false;
    queue_post(&usb_queue, USB_QUIT, 0);
    thread_wait(thread);
}
#endif /* USB_DRIVER_CLOSE */

bool usb_inserted(void)
{
    return usb_state == USB_INSERTED || usb_state == USB_POWERED;
}

#if defined(USB_FULL_INIT)
bool usb_exclusive_storage(void)
{
    /* Storage isn't actually exclusive until slave mode has been entered */
    return exclusive_storage_enabled;
}

/* exclusive storage mode transision
 * HAVE_USBSTACK:
 * (inserted)
 * usb_set_host_present(true)
 *   usb_configure_drivers(USB_INSERTED)
 * ...
 * (SET_CONFIG(n) which requires exclusive storage)
 * usb_core_do_set_config(n)
 *   usb_request_exclusive_storage()
 *     exclusive_storage_requested = true
 * ...
 * (all threads acked)
 * usb_slave_mode(true)
 *   disk_unmount_all()
 * exclusive_storage_enabled = true
 * (exclusive mode done)
 * ...
 * (extracted, or SET_CONFIG(m) which does not require exclusive storage)
 * usb_core_do_set_config(m)
 *   usb_release_exclusive_storage()
 *     exclusive_storage_requested = false
 *     exclusive_storage_enabled = false
 *       usb_slave_mode(false)
 *         disk_mount_all()
 *
 * !HAVE_USBSTACK:
 * (inserted)
 * usb_set_host_present(true)
 *   usb_configure_drivers(USB_INSERTED)
 *     usb_request_exclusive_storage()
 *       exclusive_storage_requested = true
 * ...
 * (all threads acked)
 * usb_slave_mode(true)
 *   disk_unmount_all()
 * exclusive_storage_enabled = true
 * ...
 * (extracted)
 *    usb_set_host_present(false)
 *      usb_configure_drivers(USB_EXTRACTED)
 *          usb_release_exclusive_storage()
 *          ..
 * */

void usb_request_exclusive_storage(void)
{
    if(exclusive_storage_requested)
        return;

    exclusive_storage_requested = true;
    usb_broadcast_seqnum += 1;
    usb_num_acks_to_expect = queue_broadcast(SYS_USB_CONNECTED, usb_broadcast_seqnum) - 1;
    DEBUGF("usb: waiting for %d acks...\n", usb_num_acks_to_expect);
    if(usb_num_acks_to_expect == 0 && usb_host_present) {
        usb_slave_mode(true);
        exclusive_storage_enabled = true;
        usb_fallback_disk();
#ifdef USB_ENABLE_STORAGE
        usb_signal_class_notify(USB_DRIVER_MASS_STORAGE, 0);
#endif
    }
}

void usb_release_exclusive_storage(void)
{
    int bccount;
    if(!exclusive_storage_requested) {
        return;
    }
    exclusive_storage_requested = false;
    usb_num_acks_to_expect = 0;

    if(exclusive_storage_enabled) {
        usb_slave_mode(false);
    }
    exclusive_storage_enabled = false;

    /* Tell all threads that we are back in business */
    bccount = queue_broadcast(SYS_USB_DISCONNECTED, 0) - 1;
#ifdef DEBUG
    DEBUGF("USB extracted. Broadcast to %d threads...\n", bccount);
#else
    (void)bccount;
#endif
    return;
}

bool usb_handover_wanted(void)
{
    return exclusive_storage_requested;
}

#ifdef USB_ENABLE_HID
void usb_set_hid(bool enable)
{
    usb_hid = enable;
    usb_core_enable_driver(USB_DRIVER_HID, usb_hid);
}
#endif /* USB_ENABLE_HID */

#ifdef USB_ENABLE_SERIAL
void usb_set_serial(bool enable)
{
    usb_serial = enable;
    usb_core_enable_driver(USB_DRIVER_SERIAL, usb_serial);
}

bool usb_get_serial(void)
{
    return usb_serial;
}
#endif /* USB_ENABLE_SERIAL */

#ifdef USB_ENABLE_AUDIO
void usb_set_audio(int value)
{
    usb_audio = value;
}
#endif /* USB_ENABLE_AUDIO */

#ifdef HAVE_USB_POWER
bool usb_powered_only(void)
{
    return usb_power_only;
}
#endif /* HAVE_USB_POWER */

#endif /* HAVE_USBSTACK && defined(USB_FULL_INIT) */

#elif defined(USB_NONE)
/* Dummy functions for USB_NONE  */

bool usb_inserted(void)
{
    return false;
}

void usb_acknowledge(long id, intptr_t seqnum)
{
    (void)id;
    (void)seqnum;
}

bool usb_handover_wanted(void)
{
    return false;
}

void usb_init(void)
{
}

void usb_start_monitoring(void)
{
}

int usb_detect(void)
{
    return USB_EXTRACTED;
}

void usb_wait_for_disconnect(struct event_queue *q)
{
   (void)q;
}
#endif /* USB_NONE */
