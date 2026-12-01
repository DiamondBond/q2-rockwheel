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
#ifndef USB_FALLBACK_H
#define USB_FALLBACK_H

#include "config.h"
#include <stdbool.h>
#include <stdint.h>
#include "usb.h"

/* Car's USB Drive (usb_iap2.h) for a host that turns an iPod down: the iPod
 * connects as an iPod, as in every mode, and a computer or a car that plays
 * iPods chooses a configuration at once. A host that has made its first
 * request and chosen no configuration USB_FALLBACK_AFTER later, as car
 * stereos that refuse Apple's IDs do, sees the iPod leave the bus and come
 * back half a second later as a plain USB drive (usb.c usb_reconnect()):
 * - the IDs below, "RockWheel" and "USB Drive" for its names (usb_core.c);
 * - "Rockbox" and "RockWheel Drive" in SCSI INQUIRY, and no description in
 *   its vital product data (usb_storage.c);
 * - the serial number, the configuration, its endpoints and the disk as
 *   before.
 * It stays so, through bus resets and the disk's soft reconnects (the
 * hand-back after an eject, Ask Every Time's Sync), until the cable is
 * pulled or Car is changed. Car's own reconnect gives the iPod its IDs
 * again at once; a change without one (settings loaded, or Car's reconnect
 * refused with the disk handed over) at the next connection's first
 * request, so that the plain drive never goes with iAP's configuration.
 * Standard and iPhone Mode never fall back; nor does a charger, which asks
 * nothing.
 *
 * The fallback and each connection of the plain drive mark the accessory
 * log (acclog.h), with notes of what the host asked before it went quiet;
 * then of the plain drive's configuration, the disk's handover, its SCSI
 * commands and how the connection ended. A host that configures the iPod
 * in time leaves nothing. All on the USB thread but
 * usb_fallback_bus_reset(). */

#if defined(HAVE_USB_ASK) && defined(HAVE_USBSTACK) \
    && defined(USB_ENABLE_IAP) && defined(USB_DETECT_BY_REQUEST) \
    && !defined(BOOTLOADER)
#define HAVE_USB_FALLBACK
#endif

/* The plain drive's IDs: a common USB 2.0 stick's, SanDisk's Cruzer
 * Blade, which car stereos that read sticks take and Linux has no quirk
 * for. One pair, to be swapped if a car needs another. */
#define USB_PLAIN_VENDOR_ID  0x0781
#define USB_PLAIN_PRODUCT_ID 0x5567
#define USB_PLAIN_BCD_DEVICE 0x0100

/* From a host's first request to its configuration: a Mac, Windows with
 * its driver and a car that plays iPods take a fraction of it. To be tuned
 * from the logs' fallback notes, which give the host's last request. */
#define USB_FALLBACK_AFTER (3 * HZ)

/* how a connection ended, for usb_fallback_ended() */
enum
{
    USB_FALLBACK_UNPLUGGED, /* the cable pulled: the iPod's IDs again */
    USB_FALLBACK_CAR,       /* Car changed: the iPod's IDs, its new offer */
    USB_FALLBACK_EJECTED,   /* the disk given back after an eject: kept */
    USB_FALLBACK_SYNC,      /* Ask Every Time answered Sync: kept */
};

struct usb_ctrlrequest;

#ifdef HAVE_USB_FALLBACK
/* the plain drive's IDs are the host's to read: from the USB thread */
bool usb_fallback_plain(void);

/* A host's first request of a connection (usb.c, as the drivers are set
 * for it): with Car's USB Drive, usb_drive, the clock starts, but for the
 * plain drive, whose connection marks the log; without it, iAP offered,
 * the plain drive's IDs are given up first */
void usb_fallback_host(bool usb_drive);
/* its requests, as usb_core.c handles them, and SET_ADDRESS, which the
 * controller answers: counted, for the notes */
void usb_fallback_request(const struct usb_ctrlrequest *req);
void usb_fallback_addressed(void);
/* a bus reset, counted: from the interrupt handler */
void usb_fallback_bus_reset(void);
/* a configuration not 0 set: the clock stops for good in this connection */
void usb_fallback_configured(int config);
/* the disk handed over to the host (usb.c) */
void usb_fallback_disk(void);
/* the plain drive's SCSI commands (usb_storage.c): each one's status as
 * it is sent, and the block size READ CAPACITY gives */
void usb_fallback_scsi(int opcode, bool good);
void usb_fallback_capacity(unsigned long block_size);

/* The USB thread's wait for its next event: TIMEOUT_BLOCK without a
 * clock, else the ticks left to the fallback */
int usb_fallback_wait(void);
/* The clock has run out: true once, after which the thread takes the
 * fallback (usb_fallback_take()) by a soft reconnect */
bool usb_fallback_due(void);
/* The fallback, the cable still in and the stack on: noted, the log
 * marked, and the plain drive's IDs for the connections that follow */
void usb_fallback_take(void);
/* A connection's end (USB_FALLBACK_*), the stack still on: the plain
 * drive's noted; the cable pulled or Car changed, the iPod's IDs again */
void usb_fallback_ended(int how);
#else
static inline bool usb_fallback_plain(void) { return false; }
static inline void usb_fallback_host(bool usb_drive) { (void)usb_drive; }
static inline void usb_fallback_request(const struct usb_ctrlrequest *req)
{
    (void)req;
}
static inline void usb_fallback_addressed(void) { }
static inline void usb_fallback_bus_reset(void) { }
static inline void usb_fallback_configured(int config) { (void)config; }
static inline void usb_fallback_disk(void) { }
static inline void usb_fallback_scsi(int opcode, bool good)
{
    (void)opcode; (void)good;
}
static inline void usb_fallback_capacity(unsigned long block_size)
{
    (void)block_size;
}
static inline void usb_fallback_ended(int how) { (void)how; }
#endif

#endif /* USB_FALLBACK_H */
