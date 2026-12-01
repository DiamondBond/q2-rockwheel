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
#ifndef _ACCLOG_H
#define _ACCLOG_H

#include "config.h"
#include <stddef.h>
#include "gcc_extensions.h"

/* The accessory log: what docks, remotes and cars said over iAP and what the
   iPod answered, and what a car asked of the USB stack (usb_acclog.h), kept
   in a static buffer in RAM and written to ROCKBOX_DIR "/accessory.log"
   only as the computer connects over USB or at power off, never while it is
   in use. Nothing is written unless an accessory sent a packet since the
   last time, or was heard (acclog_mark()): the iPod's own packets and notes
   alone are dropped then, as a computer's connection's are. For someone
   whose accessory misbehaves to send. */

#if !defined(BOOTLOADER) \
    && (defined(IPOD_ACCESSORY_PROTOCOL) || defined(USB_ENABLE_IAP))
#define HAVE_ACCLOG
#endif

/* direction */
#define ACCLOG_IN  0 /* from the accessory to the iPod */
#define ACCLOG_OUT 1 /* from the iPod to the accessory */
/* source */
#define ACCLOG_SERIAL 0 /* the dock's serial port */
#define ACCLOG_USB    1 /* iAP over USB */

#ifdef HAVE_ACCLOG
/* A packet, from its lingo byte on (no sync, length or checksum): the first
   bytes are kept, and its length. The same packet again right after it is
   counted on its line rather than kept again. From any thread of the CPU or
   an interrupt handler; not from the COP. Allocates nothing, touches no
   file. */
void acclog_packet(int direction, int source, const void *data, size_t len);

/* A short line of an event: identified, lingo set, a configuration chosen,
   an error. From threads of the CPU only, not from an interrupt handler.
   Allocates nothing, touches no file. */
void acclog_note(const char *fmt, ...) ATTRIBUTE_PRINTF(1, 2);

/* An accessory was heard, though nothing it sent made a packet, as a car's
   USB requests that a computer never makes (usb_acclog.h): the next flush
   writes, as for a packet. From any thread of the CPU or an interrupt
   handler. */
void acclog_mark(void);

/* What came since the last time, written if an accessory sent a packet in
   that time, else dropped: from system_flush(), so as USB connects and at
   power off; not during use */
void acclog_flush(void);
#else
static inline void acclog_packet(int direction, int source,
                                 const void *data, size_t len)
{
    (void)direction; (void)source; (void)data; (void)len;
}
#define acclog_note(...) do { } while (0)
static inline void acclog_mark(void)
{
}
static inline void acclog_flush(void)
{
}
#endif

#endif /* _ACCLOG_H */
