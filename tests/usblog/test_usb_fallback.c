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

/* USB Drive's fallback to a plain drive: firmware/usbstack/usb_fallback.c,
 * with usb_acclog.c and acclog.c, as they are, the log written over
 * simfs.c. The USB stack's side is played here as usb.c and usb_core.c
 * call them: a host's first request, its requests and resets, a
 * configuration, the USB thread's wait and its check after each event, the
 * soft reconnects and the cable. USB Drive offers Standard's two
 * configurations, the plain drive the disk's alone. A host that takes
 * configuration 1 in time never sees the plain drive, and leaves no file;
 * one that takes 2, iAP's, is shown it at once, and one that takes none
 * USB_FALLBACK_AFTER after its first request, bus resets and repeated
 * reads or not, until the cable or Car, never in Standard or iPhone Mode;
 * and the log tells what happened. usb.c's guards (a refused reconnect)
 * are played as the calls they leave out. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "config.h"
#include "kernel.h"
#include "file.h"
#include "rbpaths.h"
#include "usb_ch9.h"
#include "acclog.h"
#include "usb_acclog.h"
#include "usb_fallback.h"
#include "check.h"
#include "stubs.h"

/* what acclog.c calls that the tests' stubs don't have */
int set_irq_level(int level)
{
    static int now;
    const int was = now;
    now = level;
    return was;
}

struct tm *get_time(void)
{
    static struct tm tm;
    return &tm;
}

bool valid_time(const struct tm *tm)
{
    (void)tm;
    return false;
}

const char rbversion[] = "test";

static bool verbose; /* the logs written, printed */

/* ---- usb.c and usb_core.c's side ----------------------------------------- */

static bool host_present;  /* usb.c's usb_host_present */
static int fallbacks;      /* soft reconnects for the plain drive */
static long fell_at;       /* the last one's tick */

/* the stack off, as usb_core_exit() */
static void stack_off(void)
{
    usb_acclog_ended();
    host_present = false;
}

/* usb_reconnect(RECONNECT_FALLBACK): its notes, half a second off */
static void reconnect_fallback(void)
{
    usb_fallback_take();
    stack_off();
    fallbacks++;
    fell_at = current_tick;
    current_tick += HZ / 2;
}

/* the USB thread, after each event */
static void event_done(void)
{
    if (usb_fallback_due())
        reconnect_fallback();
}

/* The thread's wait for ticks with no event: woken as its clock runs out,
 * as queue_wait_w_tmo() returns SYS_TIMEOUT */
static void idle(long ticks)
{
    const long until = current_tick + ticks;
    while (current_tick < until)
    {
        const int wait = usb_fallback_wait();
        if (wait == TIMEOUT_BLOCK || current_tick + wait >= until)
        {
            current_tick = until;
            event_done();
            break;
        }
        current_tick += wait;
        event_done();
    }
}

/* a request, its first in the connection setting the drivers
 * (usb_set_host_present()): usb_drive, Car's USB Drive */
static void request(bool usb_drive, uint8_t type, uint8_t req, uint16_t value,
                    uint16_t index, uint16_t length, bool stall)
{
    const struct usb_ctrlrequest r = {type, req, value, index, length};
    if (!host_present)
    {
        host_present = true;
        usb_fallback_host(usb_drive);
    }
    usb_acclog_request(&r);
    usb_fallback_request(&r);
    if (stall)
        usb_acclog_answer(true, NULL, 0);
    else if (type & USB_DIR_IN)
        usb_acclog_answer(false, "\x12\x01\x00\x02", 4);
    else
        usb_acclog_answer(false, NULL, 0);
    usb_acclog_handled();
    current_tick += 1;
    event_done();
}

/* SET_ADDRESS, which the controller answers, then its notice */
static void addressed(bool usb_drive)
{
    if (!host_present)
    {
        host_present = true;
        usb_fallback_host(usb_drive);
    }
    usb_fallback_addressed();
    current_tick += 1;
    event_done();
}

/* What Linux reads, as a stereo does: the device's first 64 bytes, a
 * reset, the address, the device, the configuration twice, the strings 0
 * to 3 */
static void read_descriptors(bool usb_drive)
{
    request(usb_drive, 0x80, 0x06, 0x0100, 0, 64, false);
    usb_fallback_bus_reset();
    addressed(usb_drive);
    request(usb_drive, 0x80, 0x06, 0x0100, 0, 18, false);
    request(usb_drive, 0x80, 0x06, 0x0200, 0, 9, false);
    request(usb_drive, 0x80, 0x06, 0x0200, 0, 32, false);
    for (int i = 0; i < 4; i++)
        request(usb_drive, 0x80, 0x06, 0x0300 | i, i ? 0x0409 : 0, 255,
                false);
}

/* SET_CONFIGURATION as usb_core_do_set_config() takes it */
static void configure(bool usb_drive, int config)
{
    usb_acclog_config(config, config == 2, true);
    usb_fallback_configured(config);
    request(usb_drive, 0x00, 0x09, config, 0, 0, false);
}

/* the ends of a connection: usb.c's USB_EXTRACTED, and usb_reconnect()'s */
static void unplug(void)
{
    usb_fallback_ended(USB_FALLBACK_UNPLUGGED);
    stack_off();
}

static void reconnect(int how)
{
    usb_fallback_ended(how);
    stack_off();
    current_tick += HZ / 2;
}

/* the disk handed over, and a session's SCSI commands as the plain drive
 * answers them: INQUIRY, a TEST UNIT READY failed, READ CAPACITY(10),
 * reads */
static void disk_read(int reads)
{
    usb_fallback_disk();
    usb_fallback_scsi(0x12, true);
    usb_fallback_scsi(0x00, false);
    usb_fallback_capacity(2048);
    usb_fallback_scsi(0x25, true);
    for (int i = 0; i < reads; i++)
        usb_fallback_scsi(0x28, true);
    current_tick += HZ;
}

/* ---- the log ------------------------------------------------------------- */

#define LOG_FILE ROCKBOX_DIR "/accessory.log"
static char log_path[MAX_PATH * 2];

static bool log_exists(void)
{
    struct stat st;
    return stat(log_path, &st) == 0;
}

static const char *log_text(void)
{
    static char text[16384];
    text[0] = '\0';
    FILE *f = fopen(log_path, "r");
    if (!f)
        return text;
    const size_t n = fread(text, 1, sizeof(text) - 1, f);
    text[n] = '\0';
    fclose(f);
    return text;
}

static int count_of(const char *text, const char *what)
{
    int n = 0;
    for (const char *p = text; (p = strstr(p, what)); p += strlen(what))
        n++;
    return n;
}

/* the log as the next flush writes it, after the last case's */
static const char *flushed(void)
{
    remove(LOG_FILE);
    acclog_flush();
    const char *t = log_text();
    if (verbose || check_failed)
        fputs(t, stdout);
    return t;
}

/* "12.34" for a tick */
static const char *at(long tick)
{
    static char text[4][16];
    static int i;
    i = (i + 1) % 4;
    snprintf(text[i], sizeof(text[i]), "%ld.%02ld", tick / HZ,
             tick % HZ * 100 / HZ);
    return text[i];
}

/* ---- the cases ----------------------------------------------------------- */

/* A Mac on USB Drive: it reads, sends 0x40 and configures at once; the
 * clock stops for good, no fallback however long it stays, no file */
static void computer(void)
{
    fallbacks = 0;
    read_descriptors(true);
    CHECK(usb_fallback_wait() > 0);
    request(true, 0x40, 0x40, 0x6400, 0x6400, 0, false);
    configure(true, 1);
    CHECK_EQ(usb_fallback_wait(), TIMEOUT_BLOCK);
    disk_read(5);
    /* a bus reset after it, and the configuration again */
    usb_fallback_bus_reset();
    idle(HZ);
    configure(true, 1);
    idle(60 * HZ);
    CHECK_EQ(fallbacks, 0);
    CHECK(!usb_fallback_plain());
    unplug();
    flushed();
    CHECK(!log_exists());
}

/* A charger asks nothing: no clock at all */
static void charger(void)
{
    fallbacks = 0;
    CHECK_EQ(usb_fallback_wait(), TIMEOUT_BLOCK);
    idle(60 * HZ);
    CHECK_EQ(fallbacks, 0);
    unplug();
    flushed();
    CHECK(!log_exists());
}

/* Standard and iPhone Mode never fall back, configured or not: a car on
 * iAP's configuration plays the iPod there, marking the log as ever */
static void standard(void)
{
    fallbacks = 0;
    read_descriptors(false);
    CHECK_EQ(usb_fallback_wait(), TIMEOUT_BLOCK);
    idle(60 * HZ);
    CHECK_EQ(fallbacks, 0);
    CHECK(!usb_fallback_plain());
    unplug();
    flushed();
    CHECK(!log_exists());

    read_descriptors(false);
    configure(false, 2);
    CHECK_EQ(usb_fallback_wait(), TIMEOUT_BLOCK);
    idle(60 * HZ);
    CHECK_EQ(fallbacks, 0);
    CHECK(!usb_fallback_plain());
    unplug();
    const char *t = flushed();
    CHECK_EQ(count_of(t, "usb configuration 2 at high speed\n"), 1);
    CHECK_EQ(count_of(t, "usb drive:"), 0);
    CHECK_EQ(count_of(t, "plain drive"), 0);
}

/* What a host is told: two configurations in every Car value, Finder
 * checking them, but on the plain drive, the disk's alone; Car left USB
 * Drive, iAP's again before the plain drive's IDs are given up */
static void offer(void)
{
    fallbacks = 0;
    CHECK(usb_fallback_iap_offered(false));
    CHECK(usb_fallback_iap_offered(true));
    read_descriptors(true);
    configure(true, 1);
    CHECK(usb_fallback_iap_offered(true));
    unplug();
    read_descriptors(true);
    idle(USB_FALLBACK_AFTER);
    CHECK_EQ(fallbacks, 1);
    CHECK(usb_fallback_plain());
    CHECK(!usb_fallback_iap_offered(true));
    CHECK(usb_fallback_iap_offered(false));
    unplug();
    CHECK(usb_fallback_iap_offered(true));
    flushed();
}

/* A car that plays iPods, in USB Drive: it reads the descriptors and
 * chooses configuration 2, and is shown the plain drive at once, noted;
 * the plain drive's own session as after the clock's, once; the cable out
 * brings the iPod's IDs back, and a computer then configures 1 as ever */
static void car_config2(void)
{
    fallbacks = 0;
    const long first = current_tick;
    read_descriptors(true);
    const long chosen = current_tick;
    configure(true, 2);
    CHECK_EQ(fallbacks, 1);
    CHECK(fell_at - chosen <= 1);
    CHECK(usb_fallback_plain());
    CHECK_EQ(usb_fallback_wait(), TIMEOUT_BLOCK);

    read_descriptors(true);
    configure(true, 1);
    disk_read(4);
    /* never again in this plain drive, whatever it chooses */
    configure(true, 2);
    idle(60 * HZ);
    CHECK_EQ(fallbacks, 1);
    CHECK(usb_fallback_plain());
    unplug();
    CHECK(!usb_fallback_plain());

    read_descriptors(true);
    configure(true, 1);
    idle(60 * HZ);
    CHECK_EQ(fallbacks, 1);
    CHECK(!usb_fallback_plain());
    unplug();

    const char *t = flushed();
    char line[160];
    CHECK_EQ(count_of(t, "usb drive: configuration 2 chosen, a car with iPod"
                      " support: now the plain drive 0781:5567\n"), 1);
    snprintf(line, sizeof(line), "usb drive: chosen %s s after the first"
             " request, resets 1\n", at(chosen - first));
    CHECK_EQ(count_of(t, line), 1);
    CHECK_EQ(count_of(t, "usb fallback:"), 0);
    CHECK_EQ(count_of(t, "usb plain drive: unplugged; configuration "), 1);
}

/* Car changed with no reconnect of its own (settings loaded or reset)
 * during a connection: iAP goes by the connection's record of Car, as the
 * reconnect does (usb_iap_answers() = !usb_fallback_usb_drive()). Begun in
 * Standard, a car choosing configuration 2 after it is answered and never
 * reconnected; begun in USB Drive, it is refused and reconnected at once. */
static void car_changed_mid_connection(void)
{
    fallbacks = 0;
    read_descriptors(false);
    CHECK(!usb_fallback_usb_drive());
    /* Car now USB Drive: this connection's record stays Standard's */
    usb_fallback_bus_reset();
    configure(false, 2);
    CHECK(!usb_fallback_usb_drive());
    idle(60 * HZ);
    CHECK_EQ(fallbacks, 0);
    CHECK(!usb_fallback_plain());
    unplug();

    read_descriptors(true);
    CHECK(usb_fallback_usb_drive());
    /* Car now Standard: still USB Drive's connection, refused and
       reconnected together */
    usb_fallback_bus_reset();
    configure(true, 2);
    CHECK_EQ(fallbacks, 1);
    CHECK(usb_fallback_plain());
    unplug();
    CHECK(!usb_fallback_plain());
    flushed();
}

/* A host that takes configuration 1, then 2 a while later, as the Deck's
 * case 2: noted at configuration 2's time */
static void config1_then_2(void)
{
    fallbacks = 0;
    const long first = current_tick;
    read_descriptors(true);
    configure(true, 1);
    idle(5 * HZ);
    const long chosen = current_tick;
    configure(true, 2);
    CHECK_EQ(fallbacks, 1);
    unplug();
    const char *t = flushed();
    char line[128];
    snprintf(line, sizeof(line), "usb drive: chosen %s s after the first"
             " request, resets 1\n", at(chosen - first));
    CHECK_EQ(count_of(t, line), 1);
}

/* Configuration 2 chosen, the reconnect refused for now (usb.c: the disk
 * not let go yet): owed until taken, the thread woken for it; and Car
 * changed on the plain drive it gives brings the iPod's IDs back */
static void car_config2_refused(void)
{
    fallbacks = 0;
    read_descriptors(true);
    usb_fallback_configured(2);
    CHECK(usb_fallback_due());
    CHECK_EQ(usb_fallback_wait(), HZ / 10);
    CHECK(usb_fallback_due());
    CHECK_EQ(fallbacks, 0);
    idle(HZ / 10);
    CHECK_EQ(fallbacks, 1);
    CHECK(!usb_fallback_due());
    CHECK(usb_fallback_plain());
    read_descriptors(true);
    reconnect(USB_FALLBACK_CAR);
    CHECK(!usb_fallback_plain());
    read_descriptors(false);
    configure(false, 2);
    idle(60 * HZ);
    CHECK_EQ(fallbacks, 1);
    unplug();
    flushed();
}

/* The Sony: it reads the descriptors, asks for a BOS (refused) and goes
 * quiet. A reset and the descriptors read again at 1 and 2 s don't move the
 * clock: the fallback comes 3 s after the first request. Then it takes the
 * plain drive, its disk, and reads; the cable out brings the iPod's IDs
 * back, and its next connection has a clock again. */
static void stereo(void)
{
    fallbacks = 0;
    const long first = current_tick;
    read_descriptors(true);
    request(true, 0x80, 0x06, 0x0F00, 0, 5, true);
    request(true, 0x80, 0x06, 0x0F00, 0, 5, true);
    CHECK_EQ(usb_fallback_wait(), USB_FALLBACK_AFTER - (current_tick - first));
    idle(first + HZ - current_tick);
    usb_fallback_bus_reset();
    idle(HZ);
    read_descriptors(true);
    const long last = current_tick - 1;
    idle(first + USB_FALLBACK_AFTER - 1 - current_tick);
    CHECK_EQ(fallbacks, 0);
    CHECK(!usb_fallback_plain());
    idle(1);
    CHECK_EQ(fallbacks, 1);
    CHECK_EQ(fell_at, first + USB_FALLBACK_AFTER);
    CHECK(usb_fallback_plain());
    CHECK_EQ(usb_fallback_wait(), TIMEOUT_BLOCK);

    /* the plain drive: no clock, a BOS twice, configured, the disk read */
    read_descriptors(true);
    CHECK_EQ(usb_fallback_wait(), TIMEOUT_BLOCK);
    request(true, 0x80, 0x06, 0x0F00, 0, 5, true);
    request(true, 0x80, 0x06, 0x0F00, 0, 5, true);
    const long configured = current_tick;
    configure(true, 1);
    const long disk = current_tick;
    disk_read(10);
    idle(60 * HZ);
    CHECK_EQ(fallbacks, 1);
    CHECK(usb_fallback_plain());
    unplug();
    CHECK(!usb_fallback_plain());

    const char *t = flushed();
    char line[128];
    snprintf(line, sizeof(line), "%s usb fallback: no configuration 3.00 s"
             " after the first request, the last at %s\n",
             at(first + USB_FALLBACK_AFTER), at(last));
    CHECK_EQ(count_of(t, line), 1);
    CHECK_EQ(count_of(t, "usb fallback: asked device 4, config 4, strings 8,"
                         " other 2, address 2, resets 3\n"), 1);
    CHECK_EQ(count_of(t, "usb fallback: now the plain drive 0781:5567\n"), 1);
    /* the iPod's connection's own notes, written for the fallback, and the
       plain drive's, each with its repeats */
    CHECK_EQ(count_of(t, "usb setup 80 06 v=0f00 i=0000 l=5: STALL\n"), 2);
    CHECK_EQ(count_of(t, "usb setup 80 06 v=0f00 i=0000 l=5: STALL, 1 more"
                         " times"), 2);
    CHECK_EQ(count_of(t, "usb configuration 1 at high speed\n"), 1);
    snprintf(line, sizeof(line), "usb plain drive: unplugged; configuration 1"
             " at %s, the disk at %s, resets 1\n", at(configured), at(disk));
    CHECK_EQ(count_of(t, line), 1);
    CHECK_EQ(count_of(t, "usb plain drive: SCSI 12 answered, 1 failed (the"
                         " first 00), blocks of 2048 bytes\n"), 1);

    /* the iPod's IDs again: a computer next is the iPod, and has a clock */
    read_descriptors(true);
    CHECK(usb_fallback_wait() > 0);
    configure(true, 1);
    idle(10 * HZ);
    CHECK_EQ(fallbacks, 1);
    unplug();
    flushed();
    CHECK(!log_exists());
}

/* A host that keeps asking, a request every 100 ms, the thread never left
 * waiting for its clock, can't hold it off: the check after each event
 * takes the first past the deadline */
static void keeps_asking(void)
{
    fallbacks = 0;
    const long first = current_tick;
    read_descriptors(true);
    while (current_tick < first + 5 * HZ && !fallbacks)
    {
        current_tick += HZ / 10 - 1;
        request(true, 0x80, 0x00, 0, 0, 2, false);
    }
    CHECK_EQ(fallbacks, 1);
    CHECK(fell_at >= first + USB_FALLBACK_AFTER);
    CHECK(fell_at < first + USB_FALLBACK_AFTER + HZ / 10);
    unplug();
    CHECK(!usb_fallback_plain());
    flushed();
}

/* A configuration handled before the check, at the deadline: in time */
static void at_the_deadline(void)
{
    fallbacks = 0;
    const long first = current_tick;
    read_descriptors(true);
    current_tick = first + USB_FALLBACK_AFTER;
    configure(true, 1);
    CHECK_EQ(fallbacks, 0);
    idle(10 * HZ);
    CHECK_EQ(fallbacks, 0);
    unplug();
    flushed();
    CHECK(!log_exists());
}

/* The stereo quiet after the fallback too: the plain drive stays, no
 * second fallback, until the cable; and a cable pulled during the half
 * second off the bus */
static void quiet(void)
{
    fallbacks = 0;
    read_descriptors(true);
    idle(USB_FALLBACK_AFTER);
    CHECK_EQ(fallbacks, 1);
    idle(120 * HZ);
    CHECK_EQ(fallbacks, 1);
    CHECK(usb_fallback_plain());
    unplug();
    CHECK(!usb_fallback_plain());
    const char *t = flushed();
    CHECK_EQ(count_of(t, "usb plain drive: unplugged; no request from the"
                         " host\n"), 1);

    read_descriptors(true);
    idle(USB_FALLBACK_AFTER);
    CHECK_EQ(fallbacks, 2);
    unplug(); /* the half second not over */
    CHECK(!usb_fallback_plain());
    t = flushed();
    CHECK_EQ(count_of(t, "usb fallback: now the plain drive"), 1);
    CHECK_EQ(count_of(t, "usb plain drive: unplugged; no request from the"
                         " host\n"), 1);
}

/* Car changed while the iPod's IDs are read: the clock goes with the
 * connection, and Standard's next has none */
static void car_on_ipod_ids(void)
{
    fallbacks = 0;
    read_descriptors(true);
    idle(HZ);
    reconnect(USB_FALLBACK_CAR);
    CHECK_EQ(usb_fallback_wait(), TIMEOUT_BLOCK);
    read_descriptors(false);
    idle(60 * HZ);
    CHECK_EQ(fallbacks, 0);
    CHECK(!usb_fallback_plain());
    unplug();
    flushed();
    CHECK(!log_exists());
}

/* Car changed on the plain drive, its host quiet: the iPod's IDs again,
 * in Car's new mode, noted */
static void car_on_plain(void)
{
    fallbacks = 0;
    read_descriptors(true);
    idle(USB_FALLBACK_AFTER);
    CHECK_EQ(fallbacks, 1);
    read_descriptors(true);
    const long last = current_tick - 1;
    idle(10 * HZ);
    CHECK(usb_fallback_plain());
    reconnect(USB_FALLBACK_CAR);
    CHECK(!usb_fallback_plain());
    read_descriptors(false);
    CHECK_EQ(usb_fallback_wait(), TIMEOUT_BLOCK);
    idle(60 * HZ);
    CHECK_EQ(fallbacks, 1);
    unplug();
    const char *t = flushed();
    char line[128];
    snprintf(line, sizeof(line), "usb plain drive: Car changed; 8 requests to"
             " %s, no configuration, resets 1\n", at(last));
    CHECK_EQ(count_of(t, line), 1);
}

/* The plain drive's disk ejected and given back, a bus reset after its
 * configuration, Ask Every Time's Sync: the plain drive's IDs kept through
 * all, the clock never again, until the cable */
static void kept(void)
{
    fallbacks = 0;
    read_descriptors(true);
    idle(USB_FALLBACK_AFTER);
    CHECK_EQ(fallbacks, 1);
    read_descriptors(true);
    configure(true, 1);
    disk_read(3);
    usb_fallback_bus_reset();
    read_descriptors(true);
    configure(true, 1);
    CHECK_EQ(usb_fallback_wait(), TIMEOUT_BLOCK);
    reconnect(USB_FALLBACK_EJECTED);
    CHECK(usb_fallback_plain());
    /* charge-only after the eject: configured, Ask Every Time's Sync */
    read_descriptors(true);
    CHECK_EQ(usb_fallback_wait(), TIMEOUT_BLOCK);
    configure(true, 1);
    reconnect(USB_FALLBACK_SYNC);
    CHECK(usb_fallback_plain());
    read_descriptors(true);
    idle(60 * HZ);
    CHECK_EQ(fallbacks, 1);
    CHECK(usb_fallback_plain());
    unplug();
    CHECK(!usb_fallback_plain());
    const char *t = flushed();
    CHECK_EQ(count_of(t, "usb plain drive: ejected; configuration 1 at "), 1);
    CHECK_EQ(count_of(t, "usb plain drive: SCSI 5 answered, 1 failed (the"
                         " first 00), blocks of 2048 bytes\n"), 1);
    CHECK_EQ(count_of(t, ", no disk, resets 1\n"), 1);
    CHECK_EQ(count_of(t, "usb plain drive: Sync chosen; configuration 1 at "),
             1);
    CHECK_EQ(count_of(t, "usb plain drive: unplugged; 8 requests to "), 1);
    /* the SCSI commands of the iPod's IDs are not the plain drive's */
    read_descriptors(true);
    configure(true, 1);
    disk_read(3);
    unplug();
    flushed();
    CHECK(!log_exists());
}

/* Car = Standard by settings loaded (a .cfg, Reset Settings: car_mode_apply()
 * posts no reconnect) on a plain drive in Ask Every Time, then Sync
 * answered: that reconnect keeps the plain drive, but the connection after
 * it offers iAP, and its first request, before any answer, gives the plain
 * drive's IDs up */
static void car_by_settings(void)
{
    fallbacks = 0;
    read_descriptors(true);
    idle(USB_FALLBACK_AFTER);
    CHECK_EQ(fallbacks, 1);
    read_descriptors(true);
    configure(true, 1);
    /* Car changed here, nothing told */
    reconnect(USB_FALLBACK_SYNC);
    CHECK(usb_fallback_plain());
    request(false, 0x80, 0x06, 0x0100, 0, 64, false);
    CHECK(!usb_fallback_plain());
    CHECK_EQ(usb_fallback_wait(), TIMEOUT_BLOCK);
    read_descriptors(false);
    configure(false, 2);
    idle(60 * HZ);
    CHECK_EQ(fallbacks, 1);
    CHECK(!usb_fallback_plain());
    unplug();
    const char *t = flushed();
    CHECK_EQ(count_of(t, "usb plain drive: Sync chosen; configuration 1 at "),
             1);
    CHECK_EQ(count_of(t, "usb plain drive: given up, Car no longer USB"
                         " Drive\n"), 1);
    CHECK_EQ(count_of(t, "usb plain drive: unplugged"), 0);
}

/* Car changed on the plain drive's row with its disk handed over: usb.c
 * refuses Car's reconnect (SET_CONFIG came first), so nothing reaches the
 * fallback; the eject's hand-back keeps the plain drive, and the next
 * connection, iAP's, gives it up at its first event, SET_ADDRESS here */
static void car_refused(void)
{
    fallbacks = 0;
    read_descriptors(true);
    idle(USB_FALLBACK_AFTER);
    CHECK_EQ(fallbacks, 1);
    read_descriptors(true);
    configure(true, 1);
    disk_read(3);
    /* RECONNECT_CAR refused here */
    reconnect(USB_FALLBACK_EJECTED);
    CHECK(usb_fallback_plain());
    addressed(false);
    CHECK(!usb_fallback_plain());
    read_descriptors(false);
    CHECK_EQ(usb_fallback_wait(), TIMEOUT_BLOCK);
    idle(60 * HZ);
    CHECK_EQ(fallbacks, 1);
    unplug();
    const char *t = flushed();
    CHECK_EQ(count_of(t, "usb plain drive: ejected; configuration 1 at "), 1);
    CHECK_EQ(count_of(t, "usb plain drive: given up, Car no longer USB"
                         " Drive\n"), 1);
    /* and a USB Drive connection after it is the iPod's, with its clock */
    read_descriptors(true);
    CHECK(usb_fallback_wait() > 0);
    configure(true, 1);
    unplug();
    flushed();
}

/* n times the descriptors and the address, and a reset, all at once */
static void burst(int n)
{
    static const struct usb_ctrlrequest device = {0x80, 0x06, 0x0100, 0, 18};
    static const struct usb_ctrlrequest config = {0x80, 0x06, 0x0200, 0, 9};
    static const struct usb_ctrlrequest string = {0x80, 0x06, 0x0302, 0x0409,
                                                  255};
    for (int i = 0; i < n; i++)
    {
        for (int j = 0; j < 2; j++)
        {
            usb_fallback_request(&device);
            usb_fallback_request(&config);
            usb_fallback_request(&string);
            usb_fallback_request(&string);
        }
        usb_fallback_addressed();
        usb_fallback_bus_reset();
    }
}

/* Large counts and late times: the notes whole, not cut at acclog's 96 */
static void long_notes(void)
{
    fallbacks = 0;
    current_tick = 99000L * HZ;
    request(true, 0x80, 0x06, 0x0100, 0, 64, false);
    burst(99);
    for (int i = 0; i < 99; i++)
        usb_fallback_bus_reset();
    idle(USB_FALLBACK_AFTER);
    CHECK_EQ(fallbacks, 1);
    request(true, 0x80, 0x06, 0x0100, 0, 64, false);
    burst(99);
    configure(true, 1);
    disk_read(999999);
    for (int i = 0; i < 99; i++)
        usb_fallback_scsi(0x1a, false);
    reconnect(USB_FALLBACK_EJECTED);
    read_descriptors(true);
    reconnect(USB_FALLBACK_CAR);
    const char *t = flushed();
    CHECK_EQ(count_of(t, "usb fallback: asked device 199, config 198, strings"
                         " 396, other 0, address 99, resets 198\n"), 1);
    CHECK_EQ(count_of(t, "usb plain drive: SCSI 1000001 answered, 100 failed"
                         " (the first 00), blocks of 2048 bytes\n"), 1);
    CHECK_EQ(count_of(t, ", the disk at "), 1);
    CHECK_EQ(count_of(t, ", resets 99\n"), 1);
    CHECK_EQ(count_of(t, "usb plain drive: Car changed; 8 requests to "), 1);
    /* no line of the log longer than a note's 95 characters and its time */
    for (const char *p = t, *nl; (nl = strchr(p, '\n')); p = nl + 1)
        if (strncmp(p, "---", 3))
            CHECK(nl - p <= 95 + 10);
}

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "usage: %s <empty folder> [-v]\n", argv[0]);
        return 2;
    }
    verbose = argc > 2 && !strcmp(argv[2], "-v");
    check_time_limit(60);
    char p[MAX_PATH * 2];
    mkdir(argv[1], 0777);
    simfs_root(argv[1]);
    mkdir(simfs_path(ROCKBOX_DIR, p, sizeof(p)), 0777);
    simfs_path(LOG_FILE, log_path, sizeof(log_path));
    current_tick = 1000;

    static const struct
    {
        const char *name;
        void (*run)(void);
    } cases[] =
    {
        {"computer", computer},
        {"charger", charger},
        {"standard", standard},
        {"the offer", offer},
        {"a car on configuration 2", car_config2},
        {"configuration 2's reconnect refused", car_config2_refused},
        {"Car changed mid-connection", car_changed_mid_connection},
        {"configuration 1, then 2", config1_then_2},
        {"stereo", stereo},
        {"keeps asking", keeps_asking},
        {"at the deadline", at_the_deadline},
        {"quiet", quiet},
        {"Car on the iPod's IDs", car_on_ipod_ids},
        {"Car on the plain drive", car_on_plain},
        {"kept", kept},
        {"Car by settings, then Sync", car_by_settings},
        {"Car refused, then the hand-back", car_refused},
        {"long notes", long_notes},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        check_case = cases[i].name;
        cases[i].run();
        current_tick += 10 * HZ;
    }
    return check_done("usbfallback");
}
