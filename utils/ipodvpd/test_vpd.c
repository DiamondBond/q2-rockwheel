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

/* ipodvpd's reading, against the iPod classic's description as RockWheel
 * gives it: usb_storage.c's own code (extract_identity.py), built for the
 * classic over a made-up SysCfg, its pages read through vpd_collect(); and
 * against a device that answers wrongly. Built twice: with the tree's
 * provisional ipod_sysinfo_6g.h, which gives no identity, and with one that
 * tools/ipod_sysinfo_template.py --classic made from a dump, which does. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include "vpd.h"

/* usb_storage.c's surroundings, for the classic */
#define IPOD_6G
#define MEMORYSIZE 64
#define DIRECT_ACCESS_DEVICE 0
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#include "norboot-target.h"

static unsigned char nor[0x18 + 20 * 12];
static int irq_level;
static int disable_irq_save(void) { return irq_level++; }
static void restore_irq(int level) { irq_level = level; }
/* as norboot-s5l8702.c's, over the made-up NOR */
ssize_t syscfg_read(struct SysCfg *syscfg)
{
    if (irq_level != 1) {
        printf("FAIL: the SysCfg read with interrupts on\n");
        exit(1);
    }
    memcpy(&syscfg->header, nor, sizeof(syscfg->header));
    if (syscfg->header.magic != SYSCFG_MAGIC)
        return -1;
    const size_t size = sizeof(struct SysCfgHeader)
                        + sizeof(struct SysCfgEntry)
                        * syscfg->header.num_entries;
    if (syscfg->header.size != size)
        return size;
    memcpy(&syscfg->entries, nor + sizeof(struct SysCfgHeader),
           MIN(syscfg->header.num_entries, SYSCFG_MAX_ENTRIES)
           * sizeof(struct SysCfgEntry));
    return 0;
}

/* no SysInfoExtended on the disk */
#define O_RDONLY 0
static int open(const char *path, int flags)
{
    (void)path; (void)flags;
    return -1;
}
static ssize_t read(int fd, void *buf, size_t n)
{
    (void)fd; (void)buf; (void)n;
    return -1;
}
static int close(int fd)
{
    (void)fd;
    return 0;
}

static bool plain;
static bool usb_fallback_plain(void)
{
    return plain;
}
static unsigned char transfer[512];
static struct { unsigned char *transfer_buffer; } tb = { transfer };

#define IPOD_XML_FILE       "/iPod_Control/Device/SysInfoExtended"
#define IPOD_XML_PAGE       0xf8
#define IPOD_XML_FIRST_PAGE 0xc2
#define IPOD_XML_PAGES      (0x100 - IPOD_XML_FIRST_PAGE)
static char ipod_xml[IPOD_XML_PAGE * IPOD_XML_PAGES + 1];
static int ipod_xml_size;
static char ipod_revision[5] = "1.62";
bool usb_storage_ipod_syscfg_text(const char *tag, char *text, size_t size);
bool usb_storage_ipod_serial(char *serial);
bool usb_storage_ipod_identity(void);
bool usb_storage_load_ipod_xml(void);
static int fill_ipod_vpd(int page);
#include "identity_part.c"

/* whether a SysCfg with a GUID and a serial number gives the identity */
#ifdef IPOD_SYSINFO_PROVISIONAL
#define IDENTITY false
#else
#define IDENTITY true
#endif

static int fails;
static void check(bool ok, const char *what)
{
    printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    fails += !ok;
}

/* a SysCfg of made-up values: SrNm, FwId with the GUID's words at 4 and 8,
   Mod#, as the classic's flash keeps them */
static void make_nor(uint32_t entries)
{
    memset(nor, 0, sizeof(nor));
    const uint32_t hdr[6] = { SYSCFG_MAGIC, 0x18 + 20 * entries, 0x200,
                              0x10001, 0, entries };
    memcpy(nor, hdr, sizeof(hdr));
    unsigned char *e = nor + 0x18;
    const uint32_t srnm = SYSCFG_TAG_SRNM, fwid = SYSCFG_TAG_FWID,
                   modn = SYSCFG_TAG_MODN;
    memcpy(e, &srnm, 4);
    memcpy(e + 4, "XX000TEST00", 11);
    memcpy(e + 20, &fwid, 4);
    const uint32_t fw[4] = { 0x11223344, 0x1234ABCD, 0x000A2700, 0 };
    memcpy(e + 24, fw, sizeof(fw));
    memcpy(e + 40, &modn, 4);
    memcpy(e + 44, "MA000", 5);
    read_once = false;
}

/* the iPod's side of one INQUIRY: fill_ipod_vpd() into the transfer
   buffer, the bytes it gives a host asking for VPD_ALLOC */
static int rockwheel_inquiry(void *ctx, int page, unsigned char *buf)
{
    (void)ctx;
    memset(transfer, 0xee, sizeof(transfer));
    const int n = fill_ipod_vpd(page);
    if (n < 0)
        return -1; /* CHECK CONDITION, as usb_storage.c answers */
    memcpy(buf, transfer, MIN(n, VPD_ALLOC));
    return MIN(n, VPD_ALLOC);
}

/* a device that answers wrongly, by how */
enum { BAD_PAGE, BAD_LENGTH, BAD_FAIL, BAD_EMPTY_LIST, BAD_TOO_MANY,
       BAD_SHORT, BAD_SHORT_LIST };
static int bad_inquiry(void *ctx, int page, unsigned char *buf)
{
    const int how = *(int *)ctx;
    if (page == VPD_LIST_PAGE) {
        buf[1] = VPD_LIST_PAGE;
        buf[3] = how == BAD_EMPTY_LIST ? 0 : how == BAD_TOO_MANY ? 100 : 2;
        for (int i = 0; i < buf[3]; i++)
            buf[4 + i] = 0xc2 + (i % 62);
        /* the header and the first of the two pages it lists */
        return how == BAD_SHORT_LIST ? 5 : 4 + MIN(buf[3], VPD_ALLOC - 4);
    }
    if (how == BAD_FAIL && page == 0xc3)
        return -1;
    buf[1] = how == BAD_PAGE && page == 0xc3 ? 0xc4 : page;
    buf[3] = how == BAD_LENGTH ? 0xfc : how == BAD_TOO_MANY ? 0xfb : 0x10;
    /* the second page's header, and half of what it gives */
    const int sent = how == BAD_SHORT && page == 0xc3 ? 4 + buf[3] / 2
                     : 4 + MIN(buf[3], VPD_ALLOC - 4);
    memset(buf + 4, 'x', sent - 4);
    return sent;
}

int main(void)
{
    static char xml[VPD_XML_MAX + 1];
    char err[256], summary[2048];

    unsigned char cdb[6];
    vpd_cdb(cdb, 0xc5);
    static const unsigned char want_cdb[6] = { 0x12, 1, 0xc5, 0, 0xff, 0 };
    check(!memcmp(cdb, want_cdb, 6), "the only command: INQUIRY with EVPD");

    make_nor(9);
    check(usb_storage_ipod_identity() == IDENTITY,
          IDENTITY ? "a SysCfg with a GUID and a serial number: identity"
                   : "the provisional template: no identity, the plain "
                     "drive");
    check(usb_storage_load_ipod_xml(), "the classic's description made");
    int len = vpd_collect(rockwheel_inquiry, NULL, xml, err, sizeof(err));
    check(len == ipod_xml_size && !memcmp(xml, ipod_xml, len),
          "read through the pages, byte for byte");
    check(strstr(xml, "<string>000A27001234ABCD</string>")
          && strstr(xml, "<string>XX000TEST00</string>")
          && !strchr(xml, '@'), "this iPod's GUID and serial number in it");
    vpd_summary(xml, len, summary, sizeof(summary));
    printf("%s", summary);
    /* the covers' formats in the order a real classic gives them
       (ipod_sysinfo_6g.h, f4ae397ab9) */
    check(strstr(summary, "whole (") && strstr(summary, "FamilyID: 11\n")
          && strstr(summary, "DBVersion: 3\n")
          && strstr(summary, "AlbumArt formats: 1055 1068 1060 1061\n")
          && strstr(summary, "FireWireGUID: present\n")
          && !strstr(summary, "1234ABCD"), "the summary, the GUID not shown");

    /* the plain drive lists no description */
    plain = true;
    len = vpd_collect(rockwheel_inquiry, NULL, xml, err, sizeof(err));
    check(len < 0, "the plain drive: no description");
    printf("  (%s)\n", err);
    plain = false;

    /* no GUID: no description to give */
    make_nor(9);
    memset(nor + 0x18 + 24, 0, 16);
    check(!usb_storage_ipod_identity() && !usb_storage_load_ipod_xml(),
          "a SysCfg with no GUID: no identity");
    make_nor(9);
    nor[0x18 + 24 + 10] = 0x0b; /* the GUID under 000B27, not Apple's */
    check(!usb_storage_ipod_identity(), "a GUID not Apple's: no identity");
    make_nor(12);
    char text[17];
    check(usb_storage_ipod_serial(text)
          && usb_storage_ipod_identity() == IDENTITY
          && ipod_syscfg_copy.header.num_entries == SYSCFG_MAX_ENTRIES,
          "more entries than the copy holds: the first, clamped");

    static const char *const names[] = { "a page under another's number",
        "a page longer than asked", "a failed INQUIRY", "an empty list",
        "more than fits", "a page shorter than its header",
        "a list shorter than its header" };
    for (int how = BAD_PAGE; how <= BAD_SHORT_LIST; how++) {
        len = vpd_collect(bad_inquiry, &how, xml, err, sizeof(err));
        check(len < 0, names[how]);
        printf("  (%s)\n", err);
    }
    printf("%s\n", fails ? "FAILED" : "all passed");
    return fails != 0;
}
