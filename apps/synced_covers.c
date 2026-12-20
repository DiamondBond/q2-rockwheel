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
#include <string.h>
#include <ctype.h>
#include "system.h"
#include "file.h"
#include "dir.h"
#include "core_alloc.h"
#include "itunesdb.h"
#include "synced_covers.h"
#include "file_write.h"
#include "health_log.h"
#include "ipod_description.h"

#ifdef ITUNESDB_HAVE_ART

#define COVERS_DIR          "/iPod_Control/Artwork"
#define COVERS_DB           COVERS_DIR "/ArtworkDB"
/* The old artwork until a sync has made the new. Without its ArtworkDB,
   which goes first, it is no one's artwork and is only removed. */
#define ASIDE_DIR           SYNCED_COVERS_ASIDE_DIR
#define ASIDE_DB            ASIDE_DIR "/ArtworkDB"
#define ASIDE_FILES         64 /* more ithmb files than Finder makes */

#ifdef SYNCED_COVERS_DESCRIPTION
#define DESCRIPTION_DIR     "/iPod_Control/Device"
#define DESCRIPTION_FILE    DESCRIPTION_DIR "/SysInfoExtended"
/* as it was before the format was added; never read again */
#define DESCRIPTION_KEPT    DESCRIPTION_FILE ".original"
/* what USB gives of the file (usb_storage.c) */
#define DESCRIPTION_MAX     IPOD_DESCRIPTION_MAX

/* The file as it was is kept beside it, once; the new one takes its place
   once whole, the old one kept until then (FW_KEEP): nothing makes either
   again, the device's own description. A write() each, as it was. */
static bool description_write(const char *text, size_t len, const char *entry,
                              size_t entry_len, const char *at)
{
    struct fw w;
    if (!file_exists(DESCRIPTION_KEPT))
    {
        const bool ok = fw_open(&w, DESCRIPTION_KEPT, FW_KEEP, NULL, 0)
                        && fw_put(&w, text, len);
        if (!fw_close(&w, ok))
            return false;
    }
    const bool ok = fw_open(&w, DESCRIPTION_FILE, FW_KEEP, NULL, 0)
                    && fw_put(&w, text, at - text)
                    && fw_put(&w, entry, entry_len)
                    && fw_put(&w, at, text + len - at);
    return fw_close(&w, ok);
}

/* An older firmware wrote the new description in place as
   "SysInfoExtended.new", fw_recover()'s name for one whole: one it left cut
   short isn't raised. Whole, it is XML to its "</plist>", any space after
   it, as ipod_description_look() takes it. */
static bool description_whole(const char *new)
{
    char block[64];
    const int fd = open(new, O_RDONLY);
    if (fd < 0)
        return false;
    off_t end = ffilesize(fd);
    bool whole = end >= 16 && end <= DESCRIPTION_MAX
                 && read(fd, block, 5) == 5 && !strncmp(block, "<?xml", 5);
    /* back past the space at its end, a block at a time */
    bool space = whole;
    while (space && end > 8)
    {
        const off_t at = end > (off_t)sizeof(block) ? end - sizeof(block) : 0;
        if (lseek(fd, at, SEEK_SET) != at
            || read(fd, block, end - at) != end - at)
        {
            whole = space = false;
            break;
        }
        while (end > at && isspace((unsigned char)block[end - at - 1]))
            end--;
        space = end == at;
    }
    whole = whole && end >= 8 && lseek(fd, end - 8, SEEK_SET) == end - 8
            && read(fd, block, 8) == 8 && !strncmp(block, "</plist>", 8);
    close(fd);
    return whole;
}

enum synced_covers_description synced_covers_describe(void)
{
    enum synced_covers_description is = DESCRIPTION_UNKNOWN;
    int fd = open(DESCRIPTION_FILE, O_RDONLY);
    if (fd < 0)
        return DESCRIPTION_NONE;
    const off_t size = ffilesize(fd);
    int handle = 0;
    if (size > 0 && size <= DESCRIPTION_MAX)
        handle = core_alloc(size + 1);
    if (handle > 0)
    {
        core_pin(handle);
        char *text = core_get_data(handle);
        const char *entry = NULL, *at = NULL;
        size_t entry_len = 0;
        const bool whole = read(fd, text, size) == size;
        close(fd);
        fd = -1;
        text[size] = '\0';
        if (whole)
        {
            const enum ipod_description_shape shape =
                ipod_description_look(text, size, &entry, &entry_len, &at);
            is = shape == IPOD_DESCRIPTION_LISTS ? DESCRIPTION_READY
                 : shape == IPOD_DESCRIPTION_LACKS ? DESCRIPTION_CHANGED
                 : DESCRIPTION_UNKNOWN;
        }
        if (is == DESCRIPTION_CHANGED
            && !description_write(text, size, entry, entry_len, at))
            is = DESCRIPTION_UNKNOWN;
        core_unpin(handle);
        core_free(handle);
    }
    if (fd >= 0)
        close(fd);
    return is;
}
#elif defined(HAVE_SYNCED_MENU_COVERS)
/* the iPod photo's, as USB gives it, lists the format, unless a disk file
   hasn't the shape for it (usb_storage.c), when the made pictures cover the
   pane: nothing is read or written */
enum synced_covers_description synced_covers_describe(void)
{
    return DESCRIPTION_READY;
}
#endif /* SYNCED_COVERS_DESCRIPTION */

/* What goes from the folder set aside besides ArtworkDB:
   F<format>_<number>.ithmb, as Finder names the frames' files, and what a
   Mac leaves in a folder it was shown, "._" files and .DS_Store */
static bool removable_name(const char *name)
{
    const char *p = name;
    if (!strncmp(name, "._", 2) || !strcmp(name, ".DS_Store"))
        return true;
    if (*p++ != 'F' || !isdigit((unsigned char)*p))
        return false;
    while (isdigit((unsigned char)*p))
        p++;
    if (*p++ != '_' || !isdigit((unsigned char)*p))
        return false;
    while (isdigit((unsigned char)*p))
        p++;
    return !strcmp(p, ".ithmb");
}

/* The only removal: ArtworkDB, the frames' files and a Mac's own leavings
   in the folder set aside, by their names, and the folder if nothing else
   is in it. No folder is gone into. ArtworkDB first: cut short, what is
   left is known as to be removed, and isn't put back. */
static void aside_remove(void)
{
    if (file_exists(ASIDE_DB) && remove(ASIDE_DB) != 0)
        return;
    for (int i = 0; i < ASIDE_FILES; i++)
    {
        char path[sizeof(ASIDE_DIR) + 40];
        path[0] = '\0';
        DIR *dir = opendir(ASIDE_DIR);
        if (!dir)
            return;
        struct dirent *entry;
        while ((entry = readdir(dir)))
        {
            struct dirinfo info = dir_get_info(dir, entry);
            const size_t len = strlen(entry->d_name);
            if (!(info.attribute & ATTR_DIRECTORY) && len < 40
                && removable_name(entry->d_name))
            {
                memcpy(path, ASIDE_DIR "/", sizeof(ASIDE_DIR));
                memcpy(path + sizeof(ASIDE_DIR), entry->d_name, len + 1);
                break;
            }
        }
        closedir(dir);
        if (!path[0] || remove(path) != 0)
            break;
    }
    rmdir(ASIDE_DIR);
}

#ifdef HAVE_SYNCED_MENU_COVERS
bool synced_covers_aside(void)
{
    return file_exists(ASIDE_DB);
}

bool synced_covers_waiting(void)
{
    return file_exists(ASIDE_DB) && itunesdb_art_none();
}

bool synced_covers_present(void)
{
    return file_exists(COVERS_DB);
}

/* The new Artwork folder's ArtworkDB that lists no cover (itunesdb.c): to
   every sync app, whatever iTunesDB links, the iPod has none, and each
   writes every cover again; Finder does with none there too. */
static bool covers_dir_empty_db(void)
{
    const bool written = itunesdb_art_empty_write();
    if (!written)
        health_note("rebuild covers: the empty ArtworkDB not written");
    return written;
}

bool synced_covers_set_aside(void)
{
    if (file_exists(ASIDE_DB))
        return false;
    /* what a cut left of one removed */
    if (dir_exists(ASIDE_DIR))
    {
        aside_remove();
        if (dir_exists(ASIDE_DIR))
            return false;
    }
    /* what each song shows now, found by the import that follows */
    itunesdb_old_covers_begin();
    /* the index is of the folder about to move: cut before the import, the
       next boot's makes it of the folder set aside */
    itunesdb_art_due();
    if (rename(COVERS_DIR, ASIDE_DIR) != 0)
        return false;
    /* An Artwork folder in its place, for the computer to write the covers
       into: Finder makes one, but iTunes for Windows may write none where
       there's no folder. One not made is made at the next boot. */
    if (mkdir(COVERS_DIR) != 0)
        health_note("rebuild covers: the empty Artwork folder not made");
    else
        covers_dir_empty_db();
    /* and the songs whose covers the syncs after it don't write yet are
       waited for, not decoded here (itunesdb_song_waiting()) */
    itunesdb_covers_wait_begin();
    return true;
}

/* The Artwork folder holds no file but those of no artwork: the ArtworkDB
   the set-aside wrote, or one that lists no image as it does, what a cut
   left of its writing, and a Mac's leavings in a folder it was shown, "._"
   files and .DS_Store. Anything else in it is the computer's new artwork. */
static bool covers_dir_none(void)
{
    DIR *dir = opendir(COVERS_DIR);
    if (!dir)
        return true;
    bool none = true;
    struct dirent *entry;
    while (none && (entry = readdir(dir)))
    {
        const char *name = (const char *)entry->d_name;
        struct dirinfo info = dir_get_info(dir, entry);
        if (!strcmp(name, ".") || !strcmp(name, ".."))
            continue;
        none = !(info.attribute & ATTR_DIRECTORY)
               && (!strcmp(name, "ArtworkDB") || !strcmp(name, "ArtworkDB.tmp")
                   || !strncmp(name, "._", 2) || !strcmp(name, ".DS_Store"));
    }
    closedir(dir);
    return none;
}

/* What a Mac leaves in a folder it was shown, "._" files and .DS_Store, in
   the Artwork folder the set-aside made: removed by name, so that the
   folder can go. As many as ASIDE_FILES. */
static void covers_dir_tidy(void)
{
    for (int i = 0; i < ASIDE_FILES; i++)
    {
        char path[sizeof(COVERS_DIR) + 40];
        path[0] = '\0';
        DIR *dir = opendir(COVERS_DIR);
        if (!dir)
            return;
        struct dirent *entry;
        while ((entry = readdir(dir)))
        {
            struct dirinfo info = dir_get_info(dir, entry);
            const size_t len = strlen(entry->d_name);
            if (!(info.attribute & ATTR_DIRECTORY) && len < 40
                && (!strncmp(entry->d_name, "._", 2)
                    || !strcmp(entry->d_name, ".DS_Store")))
            {
                memcpy(path, COVERS_DIR "/", sizeof(COVERS_DIR));
                memcpy(path + sizeof(COVERS_DIR), entry->d_name, len + 1);
                break;
            }
        }
        closedir(dir);
        if (!path[0] || remove(path) != 0)
            break;
    }
}

bool synced_covers_put_back(void)
{
    if (!file_exists(ASIDE_DB))
        return false;
    /* a folder the computer made with nothing in it yet, or the one the
       set-aside made, with its ArtworkDB and maybe a Mac's leavings; one
       with other files is the new artwork, and stays. A cut between these
       leaves the folder set aside with none of the new: the next boot
       writes its ArtworkDB again (synced_covers_boot()). */
    if (dir_exists(COVERS_DIR))
    {
        if (!covers_dir_none())
            return false;
        covers_dir_tidy();
        if (!itunesdb_art_none_remove() || rmdir(COVERS_DIR) != 0)
            return false;
    }
    /* cut before the import: the next boot makes the covers' index */
    itunesdb_art_due();
    if (rename(ASIDE_DIR, COVERS_DIR) != 0)
        return false;
    itunesdb_art_back();
    /* nothing waits for a sync now */
    itunesdb_covers_wait_end();
    return true;
}

void synced_covers_aside_unused(void)
{
    if (dir_exists(ASIDE_DIR))
        aside_remove();
}
#endif /* HAVE_SYNCED_MENU_COVERS */

void synced_covers_boot(void)
{
#ifdef SYNCED_COVERS_DESCRIPTION
    /* as a cut left them (fw_recover()), before USB reads the description */
    static const char *const kept[] = { DESCRIPTION_FILE, DESCRIPTION_KEPT };
    fw_recover_files(DESCRIPTION_DIR, kept, ARRAYLEN(kept), description_whole);
    synced_covers_describe();
#endif
    if (dir_exists(ASIDE_DIR) && !file_exists(ASIDE_DB))
        aside_remove();
#ifdef HAVE_SYNCED_MENU_COVERS
    /* The old artwork set aside with no ArtworkDB in its place: as a cut
       left the set-aside or the put back, or an older firmware's set-aside,
       which wrote none. Written now, before USB gives the disk; and, with
       no index made since, one made of the folder set aside by this boot's
       import, which shows the old covers until the computer's new ones
       replace them. None written, as on a full disk, no import is asked
       for: one at every boot couldn't write its index either. */
    if (file_exists(ASIDE_DB) && !file_exists(COVERS_DB))
    {
        if (!dir_exists(COVERS_DIR) && mkdir(COVERS_DIR) != 0)
            health_note("rebuild covers: the empty Artwork folder not made");
        else if (covers_dir_empty_db() && !itunesdb_art_indexed())
            itunesdb_art_due();
    }
#endif
}

#else /* !ITUNESDB_HAVE_ART */
void synced_covers_boot(void) {}
#endif
