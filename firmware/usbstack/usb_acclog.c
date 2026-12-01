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

/* What a host asks of the USB stack, in the accessory log (usb_acclog.h).
 * Setup requests are handled on the USB thread (usb_core.c), where notes
 * may be taken; only a control write too long is refused in the interrupt
 * handler, which keeps a count for the USB thread to note. */

#include <stdio.h>
#include <string.h>
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "usb_ch9.h"
#include "usb_core.h"
#include "acclog.h"
#include "usb_acclog.h"

/* Apple's "set available current", which a Mac sends any iPod (usb_iap.h) */
#define APPLE_SET_AVAIL_CURRENT 0x40

#define KEPT_MAX   8 /* distinct requests noted in a connection */
#define DATA_SHOWN 8 /* an answer's bytes in its note */

enum
{
    ANSWER_NONE,     /* none given while it was handled */
    ANSWER_ACK,      /* an empty one */
    ANSWER_DATA,
    ANSWER_STALL,
    ANSWER_TOO_LONG, /* the interrupt handler's STALL */
};

/* this connection's distinct requests, and their answers */
static struct
{
    struct usb_ctrlrequest req;
    uint8_t answer;
    uint16_t size;
    uint16_t repeats;  /* saturating */
    long last;         /* the last repeat's tick */
} kept[KEPT_MAX];
static unsigned kept_n;
static unsigned not_kept;  /* requests past KEPT_MAX distinct ones */
/* This connection marked the log: what it notes later marks it again, as
 * a flush meanwhile may have taken the mark (a car on the disk's
 * configuration) */
static bool marked;

/* the request being handled, and its answer */
static bool watching;
static struct usb_ctrlrequest watched;
static uint8_t answer;
static uint16_t answer_size;
static uint8_t answer_data[DATA_SHOWN];

/* control writes too long, since the USB thread's last look, and the first */
static volatile unsigned too_long;
static struct usb_ctrlrequest too_long_req;

static int time_text(char *buf, size_t size, long tick)
{
    return snprintf(buf, size, "%lu.%02lu", (unsigned long)(tick / HZ),
                    (unsigned long)(tick % HZ * 100 / HZ));
}

static void note(const struct usb_ctrlrequest *r, const char *what)
{
    acclog_note("usb setup %02x %02x v=%04x i=%04x l=%u: %s",
                r->bRequestType, r->bRequest, r->wValue, r->wIndex,
                (unsigned)r->wLength, what);
}

static int answer_text(char *buf, size_t size, uint8_t ans, uint16_t bytes)
{
    switch (ans)
    {
    case ANSWER_ACK:
        return snprintf(buf, size, "ACK");
    case ANSWER_STALL:
        return snprintf(buf, size, "STALL");
    case ANSWER_TOO_LONG:
        return snprintf(buf, size, "too long, STALL");
    case ANSWER_DATA:
        return snprintf(buf, size, "%u bytes", (unsigned)bytes);
    default:
        return snprintf(buf, size, "no answer");
    }
}

/* noted the first time, counted after: times at once for the interrupt
 * handler's count */
static void keep(const struct usb_ctrlrequest *r, uint8_t ans, uint16_t size,
                 const uint8_t *data, unsigned times)
{
    for (unsigned i = 0; i < kept_n; i++)
    {
        if (memcmp(&kept[i].req, r, sizeof(*r)) || kept[i].answer != ans
            || kept[i].size != size)
            continue;
        kept[i].repeats = MIN(kept[i].repeats + times, 0xffffu);
        kept[i].last = current_tick;
        return;
    }
    if (kept_n == KEPT_MAX)
    {
        not_kept += times;
        return;
    }
    kept[kept_n].req = *r;
    kept[kept_n].answer = ans;
    kept[kept_n].size = size;
    kept[kept_n].repeats = MIN(times - 1, 0xffffu);
    kept[kept_n].last = current_tick;
    kept_n++;
    if (marked)
        acclog_mark();

    char what[DATA_SHOWN * 3 + 16];
    int n = answer_text(what, sizeof(what), ans, size);
    const unsigned shown = data && ans == ANSWER_DATA ? MIN(size, DATA_SHOWN)
                                                      : 0;
    for (unsigned i = 0; i < shown; i++)
        n += snprintf(what + n, sizeof(what) - n, " %02x", data[i]);
    note(r, what);
}

void usb_acclog_request(const struct usb_ctrlrequest *req)
{
    watching = true;
    watched = *req;
    answer = ANSWER_NONE;
    answer_size = 0;
}

void usb_acclog_answer(bool stall, const void *data, size_t size)
{
    if (!watching)
        return;
    if (stall)
        answer = ANSWER_STALL;
    else if (size && data)
    {
        answer = ANSWER_DATA;
        answer_size = MIN(size, 0xffffu);
        memcpy(answer_data, data, MIN(size, sizeof(answer_data)));
    }
    else
        answer = ANSWER_ACK;
}

void usb_acclog_handled(void)
{
    if (!watching)
        return;
    watching = false;
    const struct usb_ctrlrequest *r = &watched;
    const bool vendor = (r->bRequestType & USB_TYPE_MASK) == USB_TYPE_VENDOR;
    /* iPhone Mode's configuration name, Microsoft's 0xEE, ... */
    const bool other_string =
        r->bRequestType == (USB_DIR_IN | USB_TYPE_STANDARD | USB_RECIP_DEVICE)
        && r->bRequest == USB_REQ_GET_DESCRIPTOR
        && r->wValue >> 8 == USB_DT_STRING
        && (r->wValue & 0xff) >= USB_STRING_INDEX_MAX;
    if (vendor && r->bRequest != APPLE_SET_AVAIL_CURRENT)
    {
        marked = true;
        acclog_mark();
    }
    if (vendor || other_string || answer == ANSWER_STALL)
        keep(r, answer, answer_size, answer_data, 1);
}

void usb_acclog_config(int config, bool iap, bool highspeed)
{
    acclog_note("usb configuration %d at %s speed", config,
                highspeed ? "high" : "full");
    if (iap)
        marked = true;
    if (marked)
        acclog_mark();
}

void usb_acclog_too_long(const struct usb_ctrlrequest *req)
{
    if (!too_long)
        too_long_req = *req;
    too_long++;
    acclog_mark();
}

void usb_acclog_catch_up(void)
{
    const int level = disable_irq_save();
    const unsigned n = too_long;
    const struct usb_ctrlrequest r = too_long_req;
    too_long = 0;
    restore_irq(level);
    if (n)
    {
        marked = true;
        acclog_mark();
        keep(&r, ANSWER_TOO_LONG, 0, NULL, n);
    }
}

void usb_acclog_keep(void)
{
    marked = true;
    acclog_mark();
}

/* a computer's repeats, unmarked, would only be dropped at the flush */
void usb_acclog_ended(void)
{
    usb_acclog_catch_up();
    for (unsigned i = 0; marked && i < kept_n; i++)
    {
        if (!kept[i].repeats)
            continue;
        acclog_mark();
        char what[64], until[16];
        const int n = answer_text(what, sizeof(what), kept[i].answer,
                                  kept[i].size);
        time_text(until, sizeof(until), kept[i].last);
        snprintf(what + n, sizeof(what) - n, ", %u more times, the last at %s",
                 (unsigned)kept[i].repeats, until);
        note(&kept[i].req, what);
    }
    if (marked && not_kept)
    {
        acclog_mark();
        acclog_note("usb setup: %u more requests, not noted", not_kept);
    }
    kept_n = 0;
    not_kept = 0;
    marked = false;
    watching = false;
}
