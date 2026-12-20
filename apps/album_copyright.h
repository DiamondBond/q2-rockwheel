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
#ifndef _ALBUM_COPYRIGHT_H_
#define _ALBUM_COPYRIGHT_H_

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/* The copyright of each song that has one, "(P) 2009 Label", for the line
   under an album's songs (album_header.c), by the hash of the song's path
   (itunesdb_path_hash()). Made at Updating Library, read as an album opens,
   nothing kept in memory:
   - Finder's songs, from iTunesDB (mhod 39), written whole by each import
     as it reads the tracks; of the iTunesDB of its stamp only, so none is
     found between a sync and its import;
   - the others, from their tags (TCOP, cprt, COPYRIGHT, the ASF header's),
     as the scan reads them: noted as each song's are read, then merged into
     the file of all of them at the scan's end. Each by the time its file
     had then, and found only while the database's entry has that time: a
     file changed since, or another at its path, has none until the scan
     reads its tags. */

/* a song's at most, with its end; the line shows 3 lines at most */
#define ALBUM_COPYRIGHT_MAX 512

/* Finder's, by an import: begun with the stamp of the iTunesDB read, each
   track's text as it's read (the place of the text in the file, 0 for none:
   the same text as one of the last few given has its place), then each
   track that has one, in the order of their hashes, then ended, ok if all
   of iTunesDB was read; else the file before stays */
void album_copyright_finder_begin(uint32_t db_size, uint32_t db_mtime);
uint32_t album_copyright_finder_text(const char *text);
void album_copyright_finder_song(uint64_t hash, uint32_t text);
void album_copyright_finder_end(bool ok);

/* the others', by the scan, as it reads a song's tags (text NULL or "" for
   none now), on the database's thread; then merged into their file, as
   the scan ends, nothing allocated while music plays: 1 merged, or none to
   merge; 0 put off, the notes kept for the next scan's end; -1 notes lost,
   whose songs no scan reads again until they change: the caller has every
   song's tags read again once */
void album_copyright_scan_song(uint64_t hash, uint32_t mtime, const char *text);
void album_copyright_scan_close(void);
int album_copyright_scan_merge(void);

/* the copyright of a song, by the hash of its path, into buf: one of
   Finder's folder by iTunesDB's, another only while its file has mtime;
   false for none. Reads the disk, a few short reads; any thread */
bool album_copyright_find(uint64_t hash, bool finder, uint32_t mtime,
                          char *buf, size_t size);

#endif /* _ALBUM_COPYRIGHT_H_ */
