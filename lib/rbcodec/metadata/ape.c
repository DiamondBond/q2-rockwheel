/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2005 Dave Chapman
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
#include <stdlib.h>
#include <ctype.h>
#include <inttypes.h>

#include "metadata.h"
#include "metadata_common.h"
#include "metadata_parsers.h"

#define APETAG_HEADER_LENGTH        32
/* an item's type, of its flags' bits 1-2 (bit 0 is read-only): 0 is text */
#define APETAG_ITEM_TYPE(flags)     (((flags) >> 1) & 3)

struct apetag_header 
{
    char id[8];
    uint32_t version;
    uint32_t length;
    uint32_t item_count;
    uint32_t flags;
    char reserved[8];
};

struct apetag_item_header 
{
    int32_t length;
    uint32_t flags;
};

/* Read the items in an APEV2 tag. Only looks for a tag at the end of a 
 * file. Returns true if a tag was found and fully read, false otherwise.
 */
bool read_ape_tags(int fd, struct mp3entry* id3)
{
    struct apetag_header header;
    /* bytes after the tag: 0, or 128 for an ID3v1 tag after it */
    int after = 0;

    while (true)
    {
        if (lseek(fd, -APETAG_HEADER_LENGTH - after, SEEK_END) < 0)
            return false;

        if (read(fd, &header, sizeof(header)) != APETAG_HEADER_LENGTH)
            return false;

        if (!memcmp(header.id, "APETAGEX", sizeof(header.id)))
            break;

        /* if the file ends in an ID3v1 tag, look again before it */
        if (after != 0)
            return false;
        after = 128;
        if (lseek(fd, -after, SEEK_END) < 0
            || read(fd, header.id, 3) != 3
            || memcmp(header.id, "TAG", 3))
            return false;
    }

    /* APE tag is little endian - convert to native byte order if needed */
    if (IS_BIG_ENDIAN)
    {
        header.version = swap32(header.version);
        header.length = swap32(header.length);
        header.item_count = swap32(header.item_count);
        header.flags = swap32(header.flags);
    }

    if ((header.version == 2000) && (header.item_count > 0)
        && (header.length > APETAG_HEADER_LENGTH)) 
    {
        char *buf = id3->id3v2buf;
        unsigned int buf_remaining = sizeof(id3->id3v2buf) 
            + sizeof(id3->id3v1buf);
        unsigned int tag_remaining = header.length - APETAG_HEADER_LENGTH;
        unsigned int i;
        int lyrics_rank = LYRICS_TAG_NONE; /* of the lyrics kept */
        /* each item is at least its header, so the tag's own length caps
           the count whatever the (file-given) item_count claims */
        unsigned int item_count = MIN(header.item_count,
                                      tag_remaining / sizeof(struct apetag_item_header));

        if (lseek(fd, -((int)header.length) - after, SEEK_END) < 0)
        {
            return false;
        }

        for (i = 0; i < item_count; i++)
        {
            struct apetag_item_header item;
            char name[TAG_NAME_LENGTH];
            char value[TAG_VALUE_LENGTH];
            long r;

            if (tag_remaining < sizeof(item))
            {
                break;
            }

            if (read(fd, &item, sizeof(item)) != sizeof(item))
                return false;

            if (IS_BIG_ENDIAN)
            {
                item.length = swap32(item.length);
                item.flags = swap32(item.flags);
            }

            tag_remaining -= sizeof(item);
            r = read_string(fd, name, sizeof(name), 0, tag_remaining);
            
            if (r == -1)
            {
                return false;
            }

            /* an item longer than the tag's own bytes left (r, read for the
               name, is <= tag_remaining) would wrap tag_remaining and
               unbound the loop: the items before it are kept, the rest
               not read; a negative (file-given) length is huge here, so it
               ends the items too */
            if ((uint32_t)item.length > tag_remaining - (unsigned int)r)
            {
                break;
            }

            tag_remaining -= r + item.length;

            const int lyrics = APETAG_ITEM_TYPE(item.flags) == 0 ?
                               lyrics_tag(name) : LYRICS_TAG_NONE;
            if (lyrics != LYRICS_TAG_NONE)
            {
                /* read from the file when shown: only its start now, to
                   tell synced from plain */
                const off_t start = lseek(fd, 0, SEEK_CUR);
                const long head = MIN(item.length, (long)sizeof(value) - 1);
                if (start < 0 || read(fd, value, head) != head
                    || lseek(fd, start + item.length, SEEK_SET) < 0)
                {
                    return false;
                }
                value[head] = '\0';

                /* synced, else LYRICS, else UNSYNCED; ties to the first */
                const int rank = lyrics_tag_rank(lyrics, value);
                if (item.length > 0 && rank > lyrics_rank)
                {
                    lyrics_rank = rank;
                    id3->has_embedded_lyrics = true;
                    id3->embedded_lyrics.pos = start;
                    id3->embedded_lyrics.size = item.length;
                    id3->embedded_lyrics.encoding = CHAR_ENC_UTF_8;
                }
            }
            else if (APETAG_ITEM_TYPE(item.flags) == 0)
            {
                long len;

                if (read_string(fd, value, sizeof(value), -1, item.length) 
                    != item.length)
                {
                    return false;
                }

                if (strcasecmp(name, "cuesheet") == 0)
                {
                    id3->has_embedded_cuesheet = true;
                    id3->embedded_cuesheet.pos = lseek(fd, 0, SEEK_CUR)-item.length;
                    id3->embedded_cuesheet.size = item.length;
                    id3->embedded_cuesheet.encoding = CHAR_ENC_UTF_8;
                }
                else
                {
                    /* the Comment whole, read when Album Notes shows it; in
                       id3->comment too, as before */
                    if (strcasecmp(name, "comment") == 0 && item.length > 0
                        && id3->embedded_comment.size == 0)
                    {
                        id3->embedded_comment.pos =
                            lseek(fd, 0, SEEK_CUR) - item.length;
                        id3->embedded_comment.size = item.length;
                        id3->embedded_comment.encoding = CHAR_ENC_UTF_8;
                    }
                    len = parse_tag(name, value, id3, buf, buf_remaining,
                    TAGTYPE_APE);
                    buf += len;
                    buf_remaining -= len;
                    /* an item's values are 0-separated: a genre's after the
                       first too (METADATA_ALL_GENRES), each whole, in what
                       value holds */
                    if (id3->read_all_genres && !strcasecmp(name, "genre"))
                    {
                        const long got = MIN(item.length,
                                             (long)sizeof(value) - 1);
                        const char *v = value + strlen(value) + 1;
                        while (v < value + got)
                        {
                            const size_t n = strlen(v);
                            if (v + n == value + got && item.length > got)
                                break;  /* cut short */
                            len = add_genre(id3, v, n, buf, buf_remaining);
                            buf += len;
                            buf_remaining -= len;
                            v += n + 1;
                        }
                    }
                }
            }
            else
            {
#ifdef HAVE_ALBUMART
                if (strcasecmp(name, "cover art (front)") == 0)
                {
                    /* where the item's value starts */
                    off_t start = lseek(fd, 0, SEEK_CUR);

                    /* Skip any file name, then read the magic number. */
                    r = read_string(fd, value, sizeof(value), 0,
                                    item.length);
                    if (r < 0)
                    {
                        return false;
                    }
                    value[0] = '\0';
                    if (item.length - r >= 4 && read(fd, value, 4) != 4)
                    {
                        return false;
                    }

                    /* Gather the album art format from the magic number of the embedded binary. */
                    id3->albumart.type = AA_TYPE_UNKNOWN;
                    if (memcmp(value, "\xFF\xD8\xFF", 3) == 0)
                    {
                        id3->albumart.type = AA_TYPE_JPG;
                    }
                    else if (memcmp(value, "\x42\x4D", 2) == 0)
                    {
                        id3->albumart.type = AA_TYPE_BMP;
                    }
                    else if (memcmp(value, "\x89\x50\x4E\x47", 4) == 0)
                    {
                        id3->albumart.type = AA_TYPE_PNG;
                    }

                    /* Set the album art size and position. */
                    if (id3->albumart.type != AA_TYPE_UNKNOWN)
                    {
                        id3->albumart.pos  = start + r;
                        id3->albumart.size = item.length - r;
                        id3->has_embedded_albumart = true;
                    }

                    /* Seek back to this APE items begin. */
                    if (lseek(fd, start, SEEK_SET) < 0)
                    {
                        return false;
                    }
                }
#endif
                /* Seek to the next APE item. */
                if (lseek(fd, item.length, SEEK_CUR) < 0)
                {
                    return false;
                }
            }
        }
    }

    return true;
}
