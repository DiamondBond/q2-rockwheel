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
#include <stdio.h>
#include <string.h>
#include "vpd.h"

void vpd_cdb(unsigned char cdb[6], int page)
{
    memset(cdb, 0, 6);
    cdb[0] = 0x12;          /* INQUIRY */
    cdb[1] = 1;             /* EVPD: a page of vital product data */
    cdb[2] = page;
    cdb[4] = VPD_ALLOC;     /* allocation length */
}

int vpd_collect(vpd_inquiry_fn inquiry, void *ctx, char *out,
                char *err, size_t errlen)
{
    unsigned char list[VPD_ALLOC], buf[VPD_ALLOC];
    int len = 0;

    memset(list, 0, sizeof(list));
    int sent = inquiry(ctx, VPD_LIST_PAGE, list);
    if (sent < 0) {
        snprintf(err, errlen, "INQUIRY of page 0x%02x failed", VPD_LIST_PAGE);
        return -1;
    }
    const int pages = list[3];
    if (list[1] != VPD_LIST_PAGE || pages == 0 || pages > VPD_ALLOC - 4) {
        snprintf(err, errlen, "page 0x%02x lists no pages (header %02x %02x "
                 "%02x %02x)", VPD_LIST_PAGE, list[0], list[1], list[2],
                 list[3]);
        return -1;
    }
    if (sent < 4 + pages) {
        snprintf(err, errlen, "page 0x%02x: %d bytes sent of the %d its "
                 "header gives", VPD_LIST_PAGE, sent, 4 + pages);
        return -1;
    }
    for (int i = 0; i < pages; i++) {
        const int page = list[4 + i];
        memset(buf, 0, sizeof(buf));
        sent = inquiry(ctx, page, buf);
        if (sent < 0) {
            snprintf(err, errlen, "INQUIRY of page 0x%02x failed", page);
            return -1;
        }
        const int n = buf[3];
        if (buf[1] != page || n > VPD_ALLOC - 4) {
            snprintf(err, errlen, "page 0x%02x came back as 0x%02x, %d bytes",
                     page, buf[1], n);
            return -1;
        }
        /* the rest of the buffer is the zeros it was given, not the page */
        if (sent < 4 + n) {
            snprintf(err, errlen, "page 0x%02x: %d bytes sent of the %d its "
                     "header gives", page, sent, 4 + n);
            return -1;
        }
        if (len + n > VPD_XML_MAX) {
            snprintf(err, errlen, "more than %d bytes of XML", VPD_XML_MAX);
            return -1;
        }
        memcpy(out + len, buf + 4, n);
        len += n;
    }
    out[len] = '\0';
    return len;
}

/* the text after <key>key</key> and its value's opening tag, up to the
   next '<', into value; 0 if there's no such key */
static int key_value(const char *xml, const char *key, char *value,
                     size_t size)
{
    char k[64];
    snprintf(k, sizeof(k), "<key>%s</key>", key);
    const char *p = strstr(xml, k);
    if (!p)
        return 0;
    p += strlen(k);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    if (*p != '<')
        return 0;
    const char *gt = strchr(p, '>');
    if (!gt)
        return 0;
    /* <true/> and <false/> are their own values */
    if (gt[-1] == '/') {
        snprintf(value, size, "%.*s", (int)(gt - p - 2), p + 1);
        return 1;
    }
    const char *end = strchr(gt + 1, '<');
    if (!end)
        return 0;
    snprintf(value, size, "%.*s", (int)(end - gt - 1), gt + 1);
    return 1;
}

/* the format numbers listed in the array after <key>key</key> */
static void formats(const char *xml, const char *key, char *text,
                    size_t size)
{
    char k[64];
    snprintf(k, sizeof(k), "<key>%s</key>", key);
    const char *p = strstr(xml, k);
    text[0] = '\0';
    if (!p)
        return;
    const char *end = strstr(p, "</array>");
    size_t n = 0;
    while ((p = strstr(p, "<key>FormatId</key>")) != NULL
           && (!end || p < end)) {
        char v[16];
        if (key_value(p, "FormatId", v, sizeof(v)) && n + strlen(v) + 2 < size)
            n += snprintf(text + n, size - n, "%s%s", n ? " " : "", v);
        p += 19;
    }
}

void vpd_summary(const char *xml, int len, char *text, size_t size)
{
    static const char *const keys[] = {
        "FamilyID", "UpdaterFamilyID", "DBVersion", "BuildID",
        "VisibleBuildID", "FireWireVersion", "MinITunesVersion", "RAM",
        "SupportsSparseArtwork", "VolumeFormat",
    };
    size_t n = 0;
    char v[64];
    n += snprintf(text + n, size - n, "XML: %d bytes, %s\n", len,
                  !strncmp(xml, "<?xml", 5) && strstr(xml, "</plist>")
                  ? "whole (<?xml ... </plist>)" : "NOT whole");
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]) && n < size; i++)
        n += snprintf(text + n, size - n, "%s: %s\n", keys[i],
                      key_value(xml, keys[i], v, sizeof(v)) ? v : "-");
    /* the iPod's own: told present, not shown */
    if (n < size)
        n += snprintf(text + n, size - n, "FireWireGUID: %s\nSerialNumber: %s\n",
                      key_value(xml, "FireWireGUID", v, sizeof(v))
                      ? "present" : "-",
                      key_value(xml, "SerialNumber", v, sizeof(v))
                      ? "present" : "-");
    char f[256];
    formats(xml, "AlbumArt", f, sizeof(f));
    if (n < size)
        n += snprintf(text + n, size - n, "AlbumArt formats: %s\n",
                      f[0] ? f : "-");
    formats(xml, "ImageSpecifications", f, sizeof(f));
    if (n < size)
        snprintf(text + n, size - n, "ImageSpecifications formats: %s\n",
                 f[0] ? f : "-");
}
