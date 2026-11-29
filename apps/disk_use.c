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

/* What About's capacity bar divides the used space by: the bytes of audio
   files, by their names as the database takes them, anywhere but in a
   hidden folder (.rockbox, a Mac's .Trashes); and of every file in /Photos,
   where Finder syncs photos, their database and thumbnails. The rest of the
   used space is Other, the free space the file system's own count
   (free_space.c). A computer adds and removes such files, so the walk that
   adds them up is made after each USB session and kept in a file of its
   own; a session that the iPod didn't see end, as one in Apple's disk mode,
   leaves no file, and the next boot counts again. The iPod itself removes
   only episodes (tagcache_delete_track()), whose sizes it takes off. */

#include "config.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "string-extra.h"
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "dir.h"
#include "rbpaths.h"
#include "pathfuncs.h"
#include "metadata.h"
#include "health_log.h"
#include "disk_use.h"

#define USE_FILE    ROCKBOX_DIR "/disk_use.dat"
#define USE_MAGIC   0x44555345  /* "DUSE" */
#define PHOTOS_DIR  "Photos"    /* at the volume's root */
/* folders in folders from the root, as many open at once: deeper ones are
   Other, as are those whose path is too long */
#define MAX_DEPTH   8

struct use_file
{
    uint32_t magic;
    uint32_t unused;
    uint64_t audio;
    uint64_t photos;
};

static bool looked;     /* the file read, at the first call */
static bool have;       /* audio and photos hold */
static bool owed;
static uint64_t audio, photos;

/* the walk's */
static char path[MAX_PATH];
static bool (*keep_going)(void);
static bool stopped;
static long next_look;
static unsigned long files, unopened;
static uint64_t walk_audio, walk_photos;

static uint64_t removing;   /* the size of an audio file being removed */

static void look(void)
{
    if (looked)
        return;
    looked = true;
    struct use_file f;
    const int fd = open(USE_FILE, O_RDONLY);
    have = fd >= 0 && read(fd, &f, sizeof(f)) == sizeof(f)
           && f.magic == USE_MAGIC;
    if (fd >= 0)
        close(fd);
    if (have)
    {
        audio = f.audio;
        photos = f.photos;
    }
    else
        owed = true;
}

/* the count kept for a boot after this one, or none if it can't be */
static void keep(void)
{
    const struct use_file f = { USE_MAGIC, 0, audio, photos };
    const int fd = open(USE_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0)
    {
        const bool whole = write(fd, &f, sizeof(f)) == sizeof(f);
        if (close(fd) != 0 || !whole)
            remove(USE_FILE); /* counted again at the next boot */
    }
}

void disk_use_usb_connected(void)
{
    look();
    have = false;
    remove(USE_FILE);
}

void disk_use_usb_ended(void)
{
    look();
    have = false;
    owed = true;
}

/* the other threads a moment, and the caller's say, every twentieth of a
   second */
static void now_and_then(void)
{
    if (!TIME_AFTER(current_tick, next_look))
        return;
    yield();
    if (keep_going && !keep_going())
        stopped = true;
    next_look = current_tick + HZ / 20;
}

/* the folder at path, depth folders down from the root */
static void walk(int depth, bool in_photos)
{
    DIR *dir = opendir(path);
    if (!dir)
    {
        unopened++;
        return;
    }
    const size_t len = strlen(path);
    struct dirent *entry;
    while (!stopped && (entry = readdir(dir)) != NULL)
    {
        const char *name = entry->d_name;
        const struct dirinfo info = dir_get_info(dir, entry);
        now_and_then();
        /* ".", "..", hidden folders and the Mac's "._" files beside the
           songs, and another volume's mount point: Other */
        if (name[0] == '.'
            || (info.attribute & (ATTR_VOLUME | ATTR_VOLUME_ID | ATTR_LINK)))
            continue;
        if (info.attribute & ATTR_DIRECTORY)
        {
            const size_t name_len = strlen(name);
            if (depth >= MAX_DEPTH || len + 1 + name_len >= sizeof(path))
                continue;
            if (len > 1)
                path[len] = '/';
            memcpy(path + len + (len > 1), name, name_len + 1);
            walk(depth + 1, in_photos
                            || (depth == 0 && !strcasecmp(name, PHOTOS_DIR)));
            path[len] = '\0';
            continue;
        }
        files++;
        if (in_photos)
            walk_photos += info.size;
        else if (probe_file_format(name) != AFMT_UNKNOWN)
            walk_audio += info.size;
    }
    closedir(dir);
}

bool disk_use_count(bool (*go_on)(void))
{
    look();
    if (!owed)
        return true;
    if (go_on && !go_on())
        return false;

    const long start = current_tick;
    keep_going = go_on;
    stopped = false;
    next_look = current_tick + HZ / 20;
    files = unopened = 0;
    walk_audio = walk_photos = 0;
    strcpy(path, "/");
    cpu_boost(true);
    walk(0, false);
    cpu_boost(false);
    if (stopped)
        return false; /* owed still: from the start the next time */

    owed = false;
    audio = walk_audio;
    photos = walk_photos;
    have = true;
    keep();
    /* in units of 1000, as About's */
    health_note("disk use counted: audio %lu MB, photos %lu MB, %lu files"
                " in %ld ms, %lu folders not opened",
                (unsigned long)(audio / 1000000),
                (unsigned long)(photos / 1000000), files,
                (current_tick - start) * 1000 / HZ, unopened);
    return true;
}

/* whether the walk counts the file at path as audio: no folder on its way
   hidden or too deep, not in /Photos, an audio file's name */
static bool counted_as_audio(const char *path)
{
    const char *p = path;
#ifdef HAVE_MULTIVOLUME
    path_strip_volume(path, &p, false);
#endif
    int depth = 0;
    const char *name = NULL;
    while (*p == '/')
    {
        name = ++p;
        if (*name == '.' || (depth == 0 && !strncasecmp(name, PHOTOS_DIR "/",
                                                        sizeof(PHOTOS_DIR))))
            return false;
        while (*p && *p != '/')
            p++;
        if (*p && ++depth > MAX_DEPTH)
            return false;
    }
    return name && probe_file_format(name) != AFMT_UNKNOWN;
}

void disk_use_removing(const char *path)
{
    removing = 0;
    if (!counted_as_audio(path))
        return;
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
        return;
    const off_t bytes = ffilesize(fd);
    close(fd);
    if (bytes > 0)
        removing = bytes;
}

void disk_use_removed(void)
{
    look();
    if (have && removing)
    {
        audio -= MIN(audio, removing);
        keep();
    }
    removing = 0;
}

bool disk_use_get(uint64_t *audio_bytes, uint64_t *photo_bytes)
{
    look();
    if (!have)
        return false;
    *audio_bytes = audio;
    *photo_bytes = photos;
    return true;
}
