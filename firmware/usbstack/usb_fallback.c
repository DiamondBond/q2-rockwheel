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

/* USB Drive's plain drive, for a host that turns an iPod down
 * (usb_fallback.h): its clock, its IDs' flag and its notes. The soft
 * reconnect itself is usb.c's. */

#include <stdio.h>
#include <string.h>
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "usb_ch9.h"
#include "acclog.h"
#include "usb_acclog.h"
#include "usb_fallback.h"

#ifdef HAVE_USB_FALLBACK

/* the plain drive's IDs, from the fallback until the cable or Car */
static bool plain;
/* the clock: a USB Drive connection as an iPod, its host heard, no
   configuration yet */
static bool running;
/* this connection is USB Drive's on the iPod's IDs, and its host chose
   configuration 2: the plain drive due until taken */
static bool usb_drive_now;
static bool car_chose;
/* Car at this connection's first request: USB Drive's (usb_fallback.h) */
static bool connection_usb_drive;

/* this connection's: what its host asked, from its first request */
static struct
{
    bool heard;
    long first, last;   /* its first and latest request's ticks */
    unsigned requests;  /* through usb_core.c's handler */
    unsigned device, config, string; /* GET_DESCRIPTOR's of each */
    unsigned address;   /* SET_ADDRESS, which the controller answers */
    bool configured;
    int config_value;
    long configured_at; /* the first configuration's tick */
    long car_chose_at;  /* configuration 2's, in USB Drive */
    bool disk;
    long disk_at;
    unsigned scsi_good, scsi_failed;
    int scsi_first_failed;  /* the first failed command's opcode */
    unsigned long block_size; /* READ CAPACITY's, 0 not asked */
} c;
static volatile unsigned resets; /* bus resets, counted from the interrupt */

/* "12.34" for a tick, or a number of ticks */
static void time_text(char *buf, size_t size, long tick)
{
    snprintf(buf, size, "%lu.%02lu", (unsigned long)(tick / HZ),
             (unsigned long)(tick % HZ * 100 / HZ));
}

static void forget_connection(void)
{
    memset(&c, 0, sizeof(c));
    resets = 0;
}

bool usb_fallback_plain(void)
{
#ifdef USB_PLAIN_WITHOUT_IDENTITY
    if (!usb_storage_ipod_identity())
        return true;
#endif
    return plain;
}

bool usb_fallback_iap_offered(bool usb_drive)
{
#ifdef USB_PLAIN_WITHOUT_IDENTITY
    if (!usb_storage_ipod_identity())
        return false;
#endif
    return !(usb_drive && plain);
}

bool usb_fallback_usb_drive(void)
{
    return connection_usb_drive;
}

void usb_fallback_host(bool usb_drive)
{
    forget_connection();
    c.heard = true;
    c.first = c.last = current_tick;
    /* Car left USB Drive with no reconnect of its own (settings loaded, or
       Car's refused with the disk handed over), and a disk's reconnect kept
       the plain drive: its IDs given up before this host reads any, so that
       they never go with iAP's configuration */
    if (plain && !usb_drive)
    {
        plain = false;
        acclog_mark();
        acclog_note("usb plain drive: given up, Car no longer USB Drive");
    }
    running = usb_drive && !plain;
    usb_drive_now = running;
    connection_usb_drive = usb_drive;
    car_chose = false;
    /* what the plain drive's host asks is the log's, as a car's */
    if (plain)
        usb_acclog_keep();
}

void usb_fallback_request(const struct usb_ctrlrequest *req)
{
    c.requests++;
    c.last = current_tick;
    if (req->bRequestType != (USB_DIR_IN | USB_TYPE_STANDARD
                              | USB_RECIP_DEVICE)
        || req->bRequest != USB_REQ_GET_DESCRIPTOR)
        return;
    switch (req->wValue >> 8)
    {
    case USB_DT_DEVICE:
        c.device++;
        break;
    case USB_DT_CONFIG:
        c.config++;
        break;
    case USB_DT_STRING:
        c.string++;
        break;
    }
}

void usb_fallback_addressed(void)
{
    c.address++;
    c.last = current_tick;
}

void usb_fallback_bus_reset(void)
{
    resets++;
}

void usb_fallback_configured(int config)
{
    running = false;
    /* a car that plays iPods: no computer chooses iAP's configuration */
    if (usb_drive_now && !plain && config == USB_FALLBACK_IAP_CONFIG
        && !car_chose)
    {
        car_chose = true;
        c.car_chose_at = current_tick;
    }
    if (!c.configured)
    {
        c.configured = true;
        c.configured_at = current_tick;
    }
    c.config_value = config;
}

void usb_fallback_disk(void)
{
    if (c.disk)
        return;
    c.disk = true;
    c.disk_at = current_tick;
}

void usb_fallback_scsi(int opcode, bool good)
{
    if (!plain)
        return;
    if (good)
        c.scsi_good++;
    else if (!c.scsi_failed++)
        c.scsi_first_failed = opcode;
}

void usb_fallback_capacity(unsigned long block_size)
{
    if (plain)
        c.block_size = block_size;
}

int usb_fallback_wait(void)
{
    /* the reconnect tried again as the disk is let go, should it have been
       refused for it */
    if (car_chose)
        return HZ / 10;
    if (!running)
        return TIMEOUT_BLOCK;
    const long left = c.first + USB_FALLBACK_AFTER - current_tick;
    return left > 0 ? (int)left : 0;
}

bool usb_fallback_due(void)
{
    if (car_chose)
        return true;
    if (!running || TIME_BEFORE(current_tick, c.first + USB_FALLBACK_AFTER))
        return false;
    running = false;
    return true;
}

void usb_fallback_take(void)
{
    char after[16], last[16];
    /* this connection's own notes and repeats too (usb_acclog.c) */
    usb_acclog_keep();
    if (car_chose)
    {
        time_text(after, sizeof(after), c.car_chose_at - c.first);
        acclog_note("usb drive: configuration %d chosen, a car with iPod"
                    " support: now the plain drive %04x:%04x",
                    USB_FALLBACK_IAP_CONFIG, USB_PLAIN_VENDOR_ID,
                    USB_PLAIN_PRODUCT_ID);
        acclog_note("usb drive: chosen %s s after the first request,"
                    " resets %u", after, resets);
    }
    else
    {
        time_text(after, sizeof(after), current_tick - c.first);
        time_text(last, sizeof(last), c.last);
        acclog_note("usb fallback: no configuration %s s after the first"
                    " request, the last at %s", after, last);
        acclog_note("usb fallback: asked device %u, config %u, strings %u,"
                    " other %u, address %u, resets %u", c.device, c.config,
                    c.string, c.requests - c.device - c.config - c.string,
                    c.address, resets);
        acclog_note("usb fallback: now the plain drive %04x:%04x",
                    USB_PLAIN_VENDOR_ID, USB_PLAIN_PRODUCT_ID);
    }
    plain = true;
    running = false;
    usb_drive_now = false;
    car_chose = false;
    forget_connection();
}

/* the plain drive's connection, as it ends */
static void note_plain_end(int how)
{
    static const char *const ends[] =
    {
        [USB_FALLBACK_UNPLUGGED] = "unplugged",
        [USB_FALLBACK_CAR]       = "Car changed",
        [USB_FALLBACK_EJECTED]   = "ejected",
        [USB_FALLBACK_SYNC]      = "Sync chosen",
    };
    const char *end = (unsigned)how < ARRAYLEN(ends) ? ends[how] : "ended";
    char a[16], b[16];

    acclog_mark();
    if (!c.heard)
        acclog_note("usb plain drive: %s; no request from the host", end);
    else if (!c.configured)
    {
        time_text(a, sizeof(a), c.last);
        acclog_note("usb plain drive: %s; %u requests to %s, no"
                    " configuration, resets %u", end, c.requests, a,
                    resets);
    }
    else
    {
        time_text(a, sizeof(a), c.configured_at);
        time_text(b, sizeof(b), c.disk_at);
        acclog_note("usb plain drive: %s; configuration %d at %s, %s%s,"
                    " resets %u", end, c.config_value, a,
                    c.disk ? "the disk at " : "no disk", c.disk ? b : "",
                    resets);
    }
    if (c.scsi_good || c.scsi_failed)
    {
        char failed[24] = "";
        if (c.scsi_failed)
            snprintf(failed, sizeof(failed), " (the first %02x)",
                     c.scsi_first_failed & 0xff);
        if (c.block_size)
            acclog_note("usb plain drive: SCSI %u answered, %u failed%s,"
                        " blocks of %lu bytes", c.scsi_good, c.scsi_failed,
                        failed, c.block_size);
        else
            acclog_note("usb plain drive: SCSI %u answered, %u failed%s,"
                        " no READ CAPACITY", c.scsi_good, c.scsi_failed,
                        failed);
    }
}

void usb_fallback_ended(int how)
{
    running = false;
    usb_drive_now = false;
    car_chose = false;
    if (plain)
    {
        note_plain_end(how);
        if (how == USB_FALLBACK_UNPLUGGED || how == USB_FALLBACK_CAR)
            plain = false;
    }
    forget_connection();
}
#endif /* HAVE_USB_FALLBACK */
