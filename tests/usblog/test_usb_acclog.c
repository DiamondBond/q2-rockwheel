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

/* A host's USB requests in the accessory log: firmware/usbstack/
 * usb_acclog.c and firmware/common/acclog.c, as they are, the log written
 * over simfs.c. The requests come as usb_core.c hands them over: each
 * between usb_acclog_request() and usb_acclog_handled(), its answer in
 * between. A computer's ordinary connection writes no file; a car's writes
 * its configuration, its requests and their answers, repeats counted and
 * the distinct ones bounded; the interrupt handler's refusals are noted
 * from the thread, later. */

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

/* ---- the host's side ----------------------------------------------------- */

enum { ACK, STALL, DATA, NONE };

static void request(uint8_t type, uint8_t req, uint16_t value, uint16_t index,
                    uint16_t length, int answer, const void *data, size_t n)
{
    const struct usb_ctrlrequest r = {type, req, value, index, length};
    usb_acclog_request(&r);
    if (answer == STALL)
        usb_acclog_answer(true, NULL, 0);
    else if (answer == ACK)
        usb_acclog_answer(false, NULL, 0);
    else if (answer == DATA)
        usb_acclog_answer(false, data, n);
    usb_acclog_handled();
    current_tick += 2;
}

/* What every host asks: the device, the configurations, the strings 0 to 3
 * (answered, so not kept), then the configuration it chooses */
static void enumerate(int config)
{
    static const uint8_t device[18] = {0x12, 0x01};
    request(0x80, 0x06, 0x0100, 0, 64, DATA, device, sizeof(device));
    request(0x00, 0x05, 3, 0, 0, ACK, NULL, 0);
    for (int i = 0; i < 4; i++)
        request(0x80, 0x06, 0x0300 | i, i ? 0x0409 : 0, 255, DATA, device, 4);
    request(0x80, 0x06, 0x0200, 0, 9, DATA, device, 9);
    usb_acclog_config(config, config == 2, true);
    request(0x00, 0x09, config, 0, 0, ACK, NULL, 0);
}

/* ---- the log ------------------------------------------------------------- */

/* the iPod's path, which file.h's remove() takes, and the host's */
#define LOG_FILE ROCKBOX_DIR "/accessory.log"
static char log_path[MAX_PATH * 2];

static bool log_exists(void)
{
    struct stat st;
    return stat(log_path, &st) == 0;
}

/* the file's text, "" if there is none */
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

/* ---- the cases ----------------------------------------------------------- */

/* A Mac syncing, or a Linux computer with apple-mfi-fastcharge: 0x40, the
 * strings 0 to 3, configuration 1. Its notes are dropped, no file. Windows
 * asks for the string 0xEE too, which is noted, and still marks nothing. */
static void computer(void)
{
    enumerate(1);
    for (int i = 0; i < 3; i++)
        request(0x40, 0x40, 0x6400, 0x6400, 0, ACK, NULL, 0);
    request(0x80, 0x06, 0x03EE, 0, 18, DATA, "\x0c\x03" "A\0p\0p\0l\0e\0",
            12);
    acclog_flush();
    CHECK(!log_exists());
    /* the cable out: the repeats noted, still nothing to write */
    usb_acclog_ended();
    acclog_flush();
    CHECK(!log_exists());
}

/* A car on configuration 2 in iPhone Mode: 0x53 three times, the
 * configuration's name, a BOS refused, then a role switch refused. All in
 * the file, each once, the repeats counted as the cable goes. */
static void car(void)
{
    static const uint8_t zeros[4];
    static const uint8_t name[] = {0x26, 0x03, 'i', 0, 'P', 0, 'o', 0, 'd', 0};
    enumerate(2);
    for (int i = 0; i < 3; i++)
        request(0xC0, 0x53, 0, 0, 4, DATA, zeros, 4);
    request(0x80, 0x06, 0x0304, 0x0409, 255, DATA, name, 38);
    request(0x80, 0x06, 0x0F00, 0, 5, STALL, NULL, 0);
    request(0x40, 0x51, 1, 0, 0, STALL, NULL, 0);
    usb_acclog_ended();
    acclog_flush();
    const char *t = log_text();
    CHECK(log_exists());
    CHECK_EQ(count_of(t, "usb configuration 2 at high speed"), 1);
    CHECK_EQ(count_of(t, "usb setup c0 53 v=0000 i=0000 l=4: 4 bytes 00 00 00 00\n"), 1);
    CHECK_EQ(count_of(t, "usb setup c0 53 v=0000 i=0000 l=4: 4 bytes, 2 more times, the last at "), 1);
    CHECK_EQ(count_of(t, "usb setup 80 06 v=0304 i=0409 l=255: 38 bytes 26 03 69 00 50 00 6f 00\n"), 1);
    CHECK_EQ(count_of(t, "usb setup 80 06 v=0f00 i=0000 l=5: STALL"), 1);
    CHECK_EQ(count_of(t, "usb setup 40 51 v=0001 i=0000 l=0: STALL"), 1);
    /* the strings 0 to 3 and the answered standard requests not at all */
    CHECK_EQ(count_of(t, "v=0303"), 0);
    CHECK_EQ(count_of(t, "usb setup 00 09"), 0);
    if (check_failed || verbose)
        fputs(t, stdout);
}

/* A car that asks for nothing but a vendor request other than 0x40, never
 * taking configuration 2: that marks the log too */
static void vendor_only(void)
{
    remove(LOG_FILE);
    enumerate(1);
    request(0xC0, 0x45, 0, 0, 2, STALL, NULL, 0);
    acclog_flush();
    CHECK(log_exists());
    CHECK_EQ(count_of(log_text(), "usb setup c0 45 v=0000 i=0000 l=2: STALL"), 1);
    usb_acclog_ended();
}

/* At most eight distinct requests noted a connection, the rest counted */
static void bounded(void)
{
    remove(LOG_FILE);
    enumerate(2);
    for (int i = 0; i < 12; i++)
        request(0xC0, 0x60 + i, 0, 0, 1, STALL, NULL, 0);
    usb_acclog_ended();
    acclog_flush();
    const char *t = log_text();
    CHECK_EQ(count_of(t, "usb setup c0 6"), 8);
    CHECK_EQ(count_of(t, "usb setup: 4 more requests, not noted"), 1);
}

/* A SET_REPORT too long for the stack, refused in the interrupt handler:
 * counted there and marked, noted by the USB thread at its next event; a
 * flush between them takes the mark, and the note marks the log again */
static void too_long(void)
{
    remove(LOG_FILE);
    enumerate(2);
    acclog_flush();
    remove(LOG_FILE);
    const struct usb_ctrlrequest r = {0x21, 0x09, 0x0215, 2, 257};
    usb_acclog_too_long(&r);
    usb_acclog_too_long(&r);
    usb_acclog_too_long(&r);
    acclog_flush();
    CHECK(log_exists());
    CHECK_EQ(count_of(log_text(), "too long"), 0);
    remove(LOG_FILE);
    usb_acclog_catch_up();
    usb_acclog_too_long(&r);
    usb_acclog_ended();
    acclog_flush();
    const char *t = log_text();
    CHECK_EQ(count_of(t, "usb setup 21 09 v=0215 i=0002 l=257: too long, STALL\n"), 1);
    CHECK_EQ(count_of(t, "usb setup 21 09 v=0215 i=0002 l=257: too long, STALL, 3 more times, the last at "), 1);
    if (check_failed || verbose)
        fputs(t, stdout);
}

/* A car that marked the log, then took the disk: the flush at the
 * handover writes and takes the mark; what the car asks after it marks the
 * log again, and is written at the next flush */
static void after_handover(void)
{
    remove(LOG_FILE);
    enumerate(1);
    request(0xC0, 0x45, 0, 0, 2, STALL, NULL, 0);
    acclog_flush();
    CHECK(log_exists());
    remove(LOG_FILE);
    request(0x80, 0x06, 0x0F00, 0, 5, STALL, NULL, 0);
    usb_acclog_config(1, false, true);
    acclog_flush();
    const char *t = log_text();
    CHECK_EQ(count_of(t, "usb setup 80 06 v=0f00 i=0000 l=5: STALL"), 1);
    CHECK_EQ(count_of(t, "usb configuration 1"), 1);
    usb_acclog_ended();
    if (check_failed || verbose)
        fputs(t, stdout);
}

/* A computer after a car, the cable out between: the car's log is written
 * at the computer's connection, the computer's notes with it, and the next
 * computer's alone are not */
static void computer_after_car(void)
{
    remove(LOG_FILE);
    enumerate(2);
    request(0xC0, 0x53, 0, 0, 4, DATA, "\0\0\0\0", 4);
    usb_acclog_ended();
    enumerate(1);
    request(0x40, 0x40, 0x6400, 0x6400, 0, ACK, NULL, 0);
    acclog_flush();
    const char *t = log_text();
    CHECK_EQ(count_of(t, "usb configuration 2"), 1);
    CHECK_EQ(count_of(t, "usb configuration 1"), 1);
    usb_acclog_ended();
    remove(LOG_FILE);
    computer();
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

    check_case = "computer";
    computer();
    check_case = "car";
    car();
    check_case = "vendor request only";
    vendor_only();
    check_case = "bounded";
    bounded();
    check_case = "too long";
    too_long();
    check_case = "after a handover";
    after_handover();
    check_case = "computer after car";
    computer_after_car();

    return check_done("usblog");
}
