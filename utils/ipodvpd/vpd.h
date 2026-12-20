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
#ifndef IPODVPD_H
#define IPODVPD_H

#include <stddef.h>

/* An iPod describes itself in XML (SysInfoExtended), which a computer reads
 * as pages of vital product data: page 0xc0 lists the pages that hold it, in
 * order, and each holds the next part after a 4-byte header, its length in
 * the header's fourth byte. Nothing but SCSI INQUIRY with EVPD is sent. */

/* the allocation length of each INQUIRY, as ipodpatcher asks */
#define VPD_ALLOC 255
#define VPD_LIST_PAGE 0xc0
/* the most of the XML: 62 pages (0xc2-0xff) of at most 251 bytes */
#define VPD_XML_MAX (62 * (VPD_ALLOC - 4))

/* the 6-byte CDB of INQUIRY for a page of vital product data */
void vpd_cdb(unsigned char cdb[6], int page);

/* One INQUIRY of page into buf of VPD_ALLOC bytes, zeroed first by the
 * caller: the number of bytes the device sent, or -1 when the command
 * failed */
typedef int (*vpd_inquiry_fn)(void *ctx, int page, unsigned char *buf);

/* The XML read page after page into out (VPD_XML_MAX + 1 bytes, ended with
 * a 0): its length, or -1 with the reason in err. A page whose header
 * doesn't name it, fewer bytes sent than its header gives, a list with no
 * pages or more than fit, or a page past the room is an error; nothing is
 * guessed. */
int vpd_collect(vpd_inquiry_fn inquiry, void *ctx, char *out,
                char *err, size_t errlen);

/* What the description says, for a line each on the terminal: the keys
 * the template and Finder go by (FamilyID, DBVersion, ...), the cover
 * formats, and whether it looks whole. Into text of size. */
void vpd_summary(const char *xml, int len, char *text, size_t size);

#endif
