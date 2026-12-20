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
#include "config.h"
#include <stdbool.h>
#include <string.h>
#include <ctype.h>
#include "ipod_description.h"

#ifdef HAVE_IPOD_DESCRIPTION
#define KEY_SPECS   "<key>ImageSpecifications</key>"
#define KEY_COVERS  "<key>AlbumArt</key>"
#define KEY_FORMAT  "<key>1024</key>"
#define ID_FORMAT   "<integer>1024</integer>"

/* where s is in [from, to), the only one there, or NULL */
static const char *only(const char *from, const char *to, const char *s)
{
    const char *at = strstr(from, s);
    if (!at || at + strlen(s) > to)
        return NULL;
    const char *next = strstr(at + 1, s);
    return next && next + strlen(s) <= to ? NULL : at;
}

static const char *past_space(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    return p;
}

/* The list after a key: from past its <array> to its </array>, with no
   list inside it; false for any other shape */
static bool list_after(const char *text, const char *end, const char *key,
                       const char **from, const char **to)
{
    const char *p = only(text, end, key);
    if (!p)
        return false;
    p = past_space(p + strlen(key));
    if (strncmp(p, "<array>", 7))
        return false;
    p += 7;
    const char *close = strstr(p, "</array>");
    const char *inner = strstr(p, "<array");
    if (!close || (inner && inner < close))
        return false;
    *from = p;
    *to = close;
    return true;
}

/* The one change Finder takes: the model's own photo format 1024 (320x240),
   as ImageSpecifications has it, byte for byte, at the end of the AlbumArt
   list. A format the model hasn't, or another size of one it has, and
   Finder refuses the iPod. */
enum ipod_description_shape
ipod_description_look(const char *text, size_t len, const char **entry,
                      size_t *entry_len, const char **at)
{
    const char *end = text + len;
    const char *from, *to;
    /* XML and whole, within the pages USB gives; a binary list has zeros */
    if (len < 16 || len > IPOD_DESCRIPTION_MAX || strlen(text) != len
        || strncmp(text, "<?xml", 5))
        return IPOD_DESCRIPTION_OTHER;
    /* nothing that can hold the look of a list's end */
    if (strstr(text, "<!--") || strstr(text, "<![CDATA["))
        return IPOD_DESCRIPTION_OTHER;
    const char *last = end;
    while (last > text && isspace((unsigned char)last[-1]))
        last--;
    if (last - text < 8 || strncmp(last - 8, "</plist>", 8))
        return IPOD_DESCRIPTION_OTHER;
    if (!list_after(text, end, KEY_COVERS, &from, &to))
        return IPOD_DESCRIPTION_OTHER;
    /* a list of formats by their keys, the last one closed right before
       the list's end */
    const char *tail = to;
    while (tail > from && isspace((unsigned char)tail[-1]))
        tail--;
    if (strncmp(past_space(from), "<key>", 5)
        || tail - from < 7 || strncmp(tail - 7, "</dict>", 7))
        return IPOD_DESCRIPTION_OTHER;
    const char *has = strstr(from, KEY_FORMAT);
    const char *id = strstr(from, ID_FORMAT);
    if ((has && has < to) || (id && id < to))
        return IPOD_DESCRIPTION_LISTS;
    *at = to;

    if (!list_after(text, end, KEY_SPECS, &from, &to))
        return IPOD_DESCRIPTION_OTHER;
    const char *key = only(from, to, KEY_FORMAT);
    if (!key)
        return IPOD_DESCRIPTION_OTHER;
    const char *p = past_space(key + strlen(KEY_FORMAT));
    if (strncmp(p, "<dict>", 6))
        return IPOD_DESCRIPTION_OTHER;
    p += 6;
    const char *close = strstr(p, "</dict>");
    const char *inner = strstr(p, "<dict");
    if (!close || close > to || (inner && inner < close))
        return IPOD_DESCRIPTION_OTHER;
    /* the frames the firmware reads: 320x240 of this format */
    id = strstr(p, ID_FORMAT);
    const char *width = strstr(p, "<integer>320</integer>");
    const char *height = strstr(p, "<integer>240</integer>");
    if (!id || id > close || !width || width > close
        || !height || height > close)
        return IPOD_DESCRIPTION_OTHER;
    /* with the space after it, up to the next entry or the list's end */
    close = past_space(close + 7);
    if (close > to)
        return IPOD_DESCRIPTION_OTHER;
    *entry = key;
    *entry_len = close - key;
    if (len + *entry_len > IPOD_DESCRIPTION_MAX)
        return IPOD_DESCRIPTION_OTHER;
    return IPOD_DESCRIPTION_LACKS;
}
#endif /* HAVE_IPOD_DESCRIPTION */
