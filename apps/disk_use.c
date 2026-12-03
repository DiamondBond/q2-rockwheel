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

/* What About's capacity bar divides the used space by.
   - Audio: the files the database's scan would take by their names, with
     its exclusions: none of the Mac's own names (is_macos_name(): the "._"
     files beside songs, .Trashes, .Spotlight-V100...) nor in /.rockbox,
     though other names with a dot first are music as any; none in
     Windows's Recycle Bin, in iPod_Control but Finder's Music, or in a
     folder a database.ignore leaves out, as the scan looks for it: not in
     Finder's folders below /iPod_Control/Music, which take what it and the
     folders above it say; and none of the names Rockbox plays that are as
     often a video or a disk image (.wmv, .asf, .rm, .rmvb, .iso). Videos
     Rockbox doesn't play, as .m4v and .mov, aren't Audio either.
     An .mp4 in Finder's folder is taken for a video, as Finder copies the
     AAC music it makes as .m4a, .m4b or .m4p, and an .mp4 it copies as it
     was is more often a film than a song; elsewhere it is music put there
     for Rockbox to play. iTunesDB's media type would tell them apart for
     certain, but only after the next sync's import had kept the videos'
     paths for the walk to look each up in, which an import of today
     doesn't: the rule may take an .mp4 of sound alone in Finder's folder
     for Other.
   - Photos: every file in /Photos, where Finder syncs the photos, their
     database and thumbnails.
   The rest of the used space is Other, and the free space is the file
   system's own count (free_space.c). Sizes are the files' lengths, so their
   clusters' slack is Other; a file of 2 GB or more reads as 0, as dir.c
   gives it, and is Other too.

   A computer adds and removes such files, so the walk that adds them up is
   made after each USB session and kept in a file of its own, which USB
   removes as it connects: a session the iPod didn't see end, as one in
   Apple's disk mode by way of RockWheel, leaves no file, and the next boot
   counts again. A change made without RockWheel, as a sync in Apple's disk
   mode entered with the buttons, is seen at the next boot by iTunesDB's
   and the Photo Database's sizes and times, kept with the count, and by
   the boot's check of the library, which finds songs added or removed
   (root_menu.c). A change that neither of those sees, as an audio file
   replaced by another of the same name in a card reader, leaves the count
   as it was until the next USB session: it is only what About shows. The
   iPod itself removes only episodes (tagcache_delete_track()), whose sizes
   are taken off. */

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
#ifdef HAVE_TAGCACHE
#include "itunesdb.h"
#endif
#include "disk_use.h"

#define USE_FILE    ROCKBOX_DIR "/disk_use.dat"
#define USE_MAGIC   0x32535544  /* "DUS2" */
#define PHOTOS_DIR  "Photos"    /* at the volume's root */
#define PHOTO_DB    "Photo Database"
/* folders in folders from the root: deeper ones are Other, as are those
   whose path is too long. With the root, one more is open at once */
#define MAX_DEPTH   8

struct use_file
{
    uint32_t magic;
    uint32_t unused;
    uint64_t audio;
    uint64_t photos;
    /* as they were at the count: another at boot, and it's made again */
    uint32_t stamp[4];  /* iTunesDB's size and time, the Photo Database's */
};

static bool looked;     /* the file read, at the first call */
static bool have;       /* audio and photos hold */
static bool owed;
static bool dirty;      /* a removal taken off, not written yet */
static uint64_t audio, photos;

/* where in the disk a folder is: its files' kind goes by it */
enum place { ANYWHERE, IN_PHOTOS, IN_IPOD_CONTROL, IN_FINDER };

/* the walk's */
static char path[MAX_PATH];
static bool (*keep_going)(void);
static bool stopped;
static long next_look;
static long cluster[MAX_DEPTH + 1]; /* the folders it is in, by first cluster */
static unsigned long files, unopened, loops;
static uint64_t walk_audio, walk_photos;

static uint64_t removing;   /* the size of an audio file being removed */

/* The Photo Database's size and time, as Photos' panel takes them */
static void photo_db_stamp(uint32_t *size, uint32_t *mtime)
{
    *size = *mtime = 0;
    DIR *dir = opendir("/" PHOTOS_DIR);
    if (!dir)
        return;
    struct dirent *entry;
    while ((entry = readdir(dir)))
    {
        if (strcasecmp(entry->d_name, PHOTO_DB))
            continue;
        const struct dirinfo info = dir_get_info(dir, entry);
        *size = info.size;
        *mtime = info.mtime;
        break;
    }
    closedir(dir);
}

static void stamp_now(uint32_t stamp[4])
{
    stamp[0] = stamp[1] = 0;
#ifdef HAVE_TAGCACHE
    if (!itunesdb_stamp(&stamp[0], &stamp[1]))
        stamp[0] = stamp[1] = 0;
#endif
    photo_db_stamp(&stamp[2], &stamp[3]);
}

static void look(void)
{
    if (looked)
        return;
    looked = true;
    struct use_file f;
    uint32_t now[4];
    const int fd = open(USE_FILE, O_RDONLY);
    have = fd >= 0 && read(fd, &f, sizeof(f)) == sizeof(f)
           && f.magic == USE_MAGIC;
    if (fd >= 0)
        close(fd);
    if (have)
    {
        stamp_now(now);
        have = !memcmp(now, f.stamp, sizeof(now));
    }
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
    struct use_file f = { USE_MAGIC, 0, audio, photos, { 0, 0, 0, 0 } };
    stamp_now(f.stamp);
    dirty = false;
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
    have = dirty = false;
    remove(USE_FILE);
}

void disk_use_usb_ended(void)
{
    look();
    have = false;
    owed = true;
}

void disk_use_library_changed(void)
{
    look();
    have = false;
    owed = true;
}

bool disk_use_due(void)
{
    look();
    return owed;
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

/* What the database's scan passes over, files and folders: "." and "..",
   the Mac's own names, and RockWheel's own folder at the root */
static bool passed_over(int depth, const char *name)
{
    return is_dotdir_name(name) || is_macos_name(name)
           || (depth == 0 && !strcasecmp(name, ROCKBOX_DIR + 1));
}

/* Windows's Recycle Bin at the root, as the database's scan has it:
   $RECYCLE.BIN, or RECYCLED in capitals */
static bool windows_bin(const char *name)
{
    return !strcasecmp(name, "$RECYCLE.BIN") || !strcmp(name, "RECYCLED");
}

/* an audio file's name, in Finder's folder or not */
static bool audio_name(const char *name, bool finder)
{
    static const char *const not_audio[] = { "wmv", "asf", "rm", "rmvb", "iso" };
    if (probe_file_format(name) == AFMT_UNKNOWN)
        return false;
    const char *ext = strrchr(name, '.') + 1; /* probe_file_format() found one */
    for (size_t i = 0; i < ARRAYLEN(not_audio); i++)
    {
        if (!strcasecmp(ext, not_audio[i]))
            return false;
    }
    return !finder || strcasecmp(ext, "mp4");
}

/* the place of a folder, by its name and that of the one it's in */
static enum place place_of(enum place outer, int depth, const char *name)
{
    if (depth == 0 && !strcasecmp(name, PHOTOS_DIR))
        return IN_PHOTOS;
    if (depth == 0 && !strcasecmp(name, "iPod_Control"))
        return IN_IPOD_CONTROL;
    if (depth == 1 && outer == IN_IPOD_CONTROL && !strcasecmp(name, "Music"))
        return IN_FINDER;
    return outer;
}

/* whether the folder at path has a file of that name */
static bool has_file(size_t len, const char *name)
{
    if (len + 1 + strlen(name) >= sizeof(path))
        return false;
    strlcpy(path + len, len > 1 ? "/" : "", sizeof(path) - len);
    strlcat(path, name, sizeof(path));
    const bool found = file_exists(path);
    path[len] = '\0';
    return found;
}

/* the folder at path, depth folders down from the root, its files counted
   as audio if counted is */
static void walk(int depth, enum place place, bool counted)
{
    DIR *dir = opendir(path);
    if (!dir)
    {
        unopened++;
        return;
    }
    const size_t len = strlen(path);
    if (depth == 0)
        cluster[0] = dir_get_info(dir, NULL).firstcluster;
    /* database.ignore leaves this folder's files out, and those of the
       folders in it, which a database.unignore takes in again. Looked for
       as the database's scan does: in /iPod_Control and /iPod_Control/Music
       too, not in the folders of Finder's below them, which inherit it */
    if (place == ANYWHERE || place == IN_IPOD_CONTROL
        || (place == IN_FINDER && depth == 2))
    {
        const bool ignore = has_file(len, "database.ignore");
        if (ignore != has_file(len, "database.unignore"))
            counted = !ignore;
    }
    struct dirent *entry;
    while (!stopped && (entry = readdir(dir)) != NULL)
    {
        const char *name = entry->d_name;
        const struct dirinfo info = dir_get_info(dir, entry);
        now_and_then();
        /* as the database's scan, and another volume's mount point */
        if (passed_over(depth, name)
            || (info.attribute & (ATTR_VOLUME | ATTR_VOLUME_ID | ATTR_LINK)))
            continue;
        if (info.attribute & ATTR_DIRECTORY)
        {
            const size_t name_len = strlen(name);
            if (depth >= MAX_DEPTH || len + 1 + name_len >= sizeof(path)
                || (depth == 0 && windows_bin(name)))
                continue;
            /* a damaged FAT can link a folder back to one it is in: its
               files would be counted again, as many times as it's deep */
            bool loop = false;
            for (int i = 0; info.firstcluster && i <= depth; i++)
                loop |= cluster[i] == info.firstcluster;
            if (loop)
            {
                loops++;
                continue;
            }
            cluster[depth + 1] = info.firstcluster;
            if (len > 1)
                path[len] = '/';
            memcpy(path + len + (len > 1), name, name_len + 1);
            walk(depth + 1, place_of(place, depth, name), counted);
            path[len] = '\0';
            continue;
        }
        files++;
        if (place == IN_PHOTOS)
            walk_photos += info.size;
        else if (counted && place != IN_IPOD_CONTROL
                 && audio_name(name, place == IN_FINDER))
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
    files = unopened = loops = 0;
    walk_audio = walk_photos = 0;
    strcpy(path, "/");
    cpu_boost(true);
    walk(0, ANYWHERE, true);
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
                " in %ld ms, %lu folders not opened, %lu loops",
                (unsigned long)(audio / 1000000),
                (unsigned long)(photos / 1000000), files,
                (current_tick - start) * 1000 / HZ, unopened, loops);
    return true;
}

/* Whether the walk counts the file at path as audio, by its path: as the
   walk goes, but for database.ignore, which leaves no episode in the
   database to be deleted */
static bool counted_as_audio(const char *path)
{
    const char *p = path;
#ifdef HAVE_MULTIVOLUME
    path_strip_volume(path, &p, false);
#endif
    enum place place = ANYWHERE;
    int depth = 0;
    const char *name = NULL;
    while (*p == '/')
    {
        name = ++p;
        const char *end = name;
        while (*end && *end != '/')
            end++;
        char folder[MAX_PATH];
        strmemccpy(folder, name, MIN((size_t)(end - name) + 1, sizeof(folder)));
        if (passed_over(depth, folder))
            return false;
        if (!*end)
            break; /* the file's own name */
        if (depth >= MAX_DEPTH || (depth == 0 && windows_bin(folder)))
            return false;
        place = place_of(place, depth, folder);
        depth++;
        p = end;
    }
    return name && *name && (place == ANYWHERE || place == IN_FINDER)
           && audio_name(name, place == IN_FINDER);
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
        dirty = true;
    }
    removing = 0;
}

void disk_use_flush(void)
{
    if (have && dirty)
        keep();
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
