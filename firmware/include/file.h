/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 by Björn Stenberg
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
#ifndef _FILE_H_
#define _FILE_H_

#include <sys/types.h>
#include <stdbool.h>
#include <stdint.h>
#include <fcntl.h>
#ifdef WIN32
/* this has SEEK_SET et al */
#include <stdio.h>
#endif
#include "config.h"
#include "fs_defines.h"
#include "gcc_extensions.h"

enum relate_result
{
                          /* < 0 == failure */
    RELATE_DIFFERENT = 0, /* the two paths are different objects */
    RELATE_SAME,          /* the two paths are the same object */
    RELATE_PREFIX,        /* the path2 contains path1 as a prefix */
};

#if (CONFIG_PLATFORM & PLATFORM_GAME_CONSOLE) && !defined(SIMULATOR)
#include "filesystem-console.h"
#elif defined(APPLICATION) || defined(CHECKWPS)
#include "filesystem-app.h"
#elif defined(SIMULATOR) || defined(DBTOOL)
#include "../../uisimulator/common/filesystem-sim.h"
#else
#include "filesystem-native.h"
#endif

#ifndef O_HIDDEN
#define O_HIDDEN 0 /* a host's file system: no FAT attribute to give */
#endif

#ifndef FILEFUNCTIONS_DECLARED
int fdprintf(int fildes, const char *fmt, ...) ATTRIBUTE_PRINTF(2, 3);
#endif /* FILEFUNCTIONS_DECLARED */

/* The descriptors since boot, for health.log: closes and reads of a number
   of the table that no stream had (EBADF: a close twice, or a number kept
   after its close, another file's by then; not a stream whose file USB took
   away), opens refused with all of them taken, the most open at once, and
   how many there are */
struct file_counters
{
    unsigned int bad_closes, bad_reads, refused, most_open, slots;
};
void file_get_counters(struct file_counters *c);
/* One descriptor's reads watched, as the library's check reads a song's
   tags (tagcache.c): whether one failed since, a read cut short by the
   file's end aside, which is the file's own; and where the bytes read lie.
   -1 for none. The iPod's file layer and the simulator's tell of each read
   of it (file_watch_read(), file_watch.c). */
void file_watch_reads(int fildes);
bool file_watched_reads_failed(void);
/* The bytes read since, as at most FILE_WATCH_RANGES ranges [start, end),
   in order and apart, every byte read in one: past that many places read,
   the two nearest are joined with the bytes between them. Put in ranges;
   their number, 0 for none read. */
#define FILE_WATCH_RANGES 8
struct file_range
{
    uint32_t start, end;
};
int file_watched_ranges(struct file_range *ranges);
/* for the file layers: whether fildes is the one watched, and a read of it
   at the offset at that returned rc, < 0 for one that failed */
bool file_watching(int fildes);
#ifdef BOOTLOADER
/* a bootloader has no library to check, so nothing is watched there:
   file_watch.c is left out of it (SOURCES) */
static inline void file_watch_read(int fildes, uint64_t at, ssize_t rc)
{
    (void)fildes;
    (void)at;
    (void)rc;
}
#else
void file_watch_read(int fildes, uint64_t at, ssize_t rc);
#endif

#ifndef FILEFUNCTIONS_DEFINED
#ifndef open
#define open            FS_PREFIX(open)
#endif
#ifndef creat
#define creat           FS_PREFIX(creat)
#endif
#ifndef close
#define close           FS_PREFIX(close)
#endif
#ifndef ftruncate
#define ftruncate       FS_PREFIX(ftruncate)
#endif
#ifndef fsync
#define fsync           FS_PREFIX(fsync)
#endif
#ifndef lseek
#define lseek           FS_PREFIX(lseek)
#endif
#ifndef read
#define read            FS_PREFIX(read)
#endif
#ifndef write
#define write           FS_PREFIX(write)
#endif
#ifndef remove
#define remove          FS_PREFIX(remove)
#endif
#ifndef rename
#define rename          FS_PREFIX(rename)
#endif
#ifndef modtime
#define modtime         FS_PREFIX(modtime)
#endif
#ifndef ffilesize
#define ffilesize       FS_PREFIX(ffilesize)
#endif
#ifndef fsamefile
#define fsamefile       FS_PREFIX(fsamefile)
#endif
#ifndef file_exists
#define file_exists     FS_PREFIX(file_exists)
#endif
#ifndef relate
#define relate          FS_PREFIX(relate)
#endif
#ifndef readlink
#define readlink        FS_PREFIX(readlink)
#endif
#endif /* FILEFUNCTIONS_DEFINED */

#endif /* _FILE_H_ */
