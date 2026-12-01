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
#ifndef USB_ACCLOG_H
#define USB_ACCLOG_H

#include "config.h"
#include <stdbool.h>
#include <stddef.h>

/* What a host asks of the USB stack, in the accessory log (acclog.h), for a
 * car that takes the iPod and says nothing over iAP: the configuration it
 * sets, its vendor requests, the strings past the iPod's own four and every
 * request the iPod refuses, each with the answer, and a control write
 * refused for its length. A distinct request is noted as it first comes, at
 * most eight of them a connection; its repeats are counted, and noted as a
 * car's connection ends.
 *
 * Configuration 2 set, a vendor request but 0x40, and a control write too
 * long mark the log (acclog_mark()), so that it is written: a car's; and
 * such a connection marks it again for what it notes later, as does one
 * kept for USB Drive's fallback (usb_acclog_keep()). A computer's
 * ordinary connection marks nothing, so its notes go unwritten:
 * configuration 1, 0x40 (Macs and Linux's apple-mfi-fastcharge send it to
 * every iPod), the strings 0 to 3. */

#if defined(USB_ENABLE_IAP) && !defined(BOOTLOADER)
#define HAVE_USB_ACCLOG
#endif

struct usb_ctrlrequest;

#ifdef HAVE_USB_ACCLOG
/* On the USB thread, around each request it handles (usb_core.c): before,
 * the request; the answer, as usb_core_control_response() is given it;
 * after, noted or counted if the log keeps it */
void usb_acclog_request(const struct usb_ctrlrequest *req);
void usb_acclog_answer(bool stall, const void *data, size_t size);
void usb_acclog_handled(void);
/* the configuration a host has set, not 0, on the USB thread: iap for
 * configuration 2 */
void usb_acclog_config(int config, bool iap, bool highspeed);
/* A control write longer than the stack takes, refused in the interrupt
 * handler before any driver sees it: counted there, the first since the
 * USB thread's last look kept, and noted by the USB thread at its next
 * event (usb_acclog_catch_up()). From the interrupt handler, or with
 * interrupts off. */
void usb_acclog_too_long(const struct usb_ctrlrequest *req);
/* what the interrupt handler counted, noted: on the USB thread */
void usb_acclog_catch_up(void);
/* The connection's end (usb_core_exit()): its repeats noted, the requests
 * forgotten. On the USB thread, or at boot. */
void usb_acclog_ended(void);
/* This connection's notes are the log's, as a car's, though it marked
 * nothing: those taken and those to come, its repeats at its end. For USB
 * Drive's fallback and its plain drive (usb_fallback.h), on the USB
 * thread. */
void usb_acclog_keep(void);
#else
static inline void usb_acclog_request(const struct usb_ctrlrequest *req)
{
    (void)req;
}
static inline void usb_acclog_answer(bool stall, const void *data,
                                     size_t size)
{
    (void)stall; (void)data; (void)size;
}
static inline void usb_acclog_handled(void)
{
}
static inline void usb_acclog_config(int config, bool iap, bool highspeed)
{
    (void)config; (void)iap; (void)highspeed;
}
static inline void usb_acclog_too_long(const struct usb_ctrlrequest *req)
{
    (void)req;
}
static inline void usb_acclog_catch_up(void)
{
}
static inline void usb_acclog_ended(void)
{
}
static inline void usb_acclog_keep(void)
{
}
#endif

#endif /* USB_ACCLOG_H */
