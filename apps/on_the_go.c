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
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include "file.h"
#include "pathfuncs.h"
#include "misc.h"
#include "plugin.h"
#include "string-extra.h"
#include "playlist.h"
#include "on_the_go.h"
#include "line_reader.h"
#include "file_write.h"
#ifdef HAVE_TAGCACHE
#include "tagtree.h"
#include "library_playlists.h"
#endif

/* Whether On-The-Go is empty, as last found: the catalogue asks at each of
   its loads, and the file was opened and closed each time. Kept while no
   file is written, made, removed or renamed (file_change_count(), which
   counts On-The-Go's file as it does the other playlists in ROCKBOX_DIR,
   though not the firmware's own files there), and until USB ends, as the
   computer may have changed it. -1: not known. */
static int otg_known_empty = -1;
static unsigned int otg_known_changes;

static void otg_know(bool empty)
{
    otg_known_empty = empty;
    otg_known_changes = file_change_count();
}

void otg_forget(void)
{
    otg_known_empty = -1;
}

bool otg_add_file(const char *path)
{
    return playlist_file_append(OTG_FILE, path);
}

/* A file whose last line has no end, as one put there by hand may: its end
   first, or the first line added would join it. One whose last byte can't
   be read is taken as not ended: an empty line is nothing lost. */
static void end_last_line(const char *target)
{
    int fd = open(target, O_RDONLY);
    if (fd < 0)
        return;
    char last = '\n';
    if (lseek(fd, -1, SEEK_END) >= 0 && read(fd, &last, 1) != 1)
        last = '\0';
    close(fd);
    if (last == '\n')
        return;
    fd = open(target, O_WRONLY | O_APPEND);
    if (fd >= 0)
    {
        write(fd, "\n", 1);
        close(fd);
    }
}

bool playlist_file_append(const char *target, const char *path)
{
    end_last_line(target);
    int fd = open(target, O_CREAT|O_WRONLY|O_APPEND, 0666);
    if (fd < 0)
        return false;
    bool ok = fdprintf(fd, "%s\n", path) > 0;
    if (close(fd) < 0)
        ok = false;
    if (ok && !strcasecmp(target, OTG_FILE))
        otg_know(false);
    return ok;
}

/* A playlist's songs, from the plugin buffer's first half, read a block at a
   time, into its second, written a block at a time: a read and a write a song
   took long on the iPod. Its notes and a Mac's "._" lines left out, its paths
   made whole as Playlists takes them (lp_song_path(): a relative one from
   its folder, else from the root if a song of the database is there);
   without the database, from its folder. */
bool playlist_file_append_playlist(const char *target, const char *playlist)
{
    /* not into itself, whose path the browser gives with the volume on the
       iPod and a separator doubled after the catalogue's folder
       ("/<HDD0>/Playlists//X"), the picker's at the catalogue's top without
       either ("/Playlists/X"); below it both have the volume and only the
       doubled '/' differs */
#ifdef HAVE_TAGCACHE
    if (lp_same_file(playlist, target))
#else
    if (!strcasecmp(playlist, target))
#endif
        return false;
    end_last_line(target);
#ifdef HAVE_TAGCACHE
    /* a smart one as its screen has it */
    lp_sync(playlist);
#endif
    size_t size;
    char *buf = plugin_get_buffer(&size);
    const size_t half = size / 2;
    if (!buf || half < 2 * MAX_PATH)
        return false;
    char *in = buf, *out = buf + half;
    size_t used = 0;

#ifdef HAVE_TAGCACHE
    char dir[MAX_PATH];
    const bool m3u = lp_playlist_dir(playlist, dir, sizeof(dir));
#endif
    int fd = open_utf8(playlist, O_RDONLY);
    if (fd < 0)
        return false;
    int otg = open(target, O_CREAT|O_WRONLY|O_APPEND, 0666);
    if (otg < 0)
    {
        close(fd);
        return false;
    }

#ifndef HAVE_TAGCACHE
    size_t dirlen = 0;
    const char *slash = strrchr(playlist, '/');
    if (slash)
        dirlen = slash + 1 - playlist;
#endif

    bool ok = true;
    struct line_reader lines;
    line_reader_init(&lines, fd, in, half);
    while (line_read(&lines))
    {
        if (lines.failed)
        {
            ok = false;
            break;
        }
        char *line;
        size_t len;
        while ((line = line_next(&lines, &len)))
        {
            if (!len || line[0] == '#' || playlist_line_appledouble(line))
                continue;
#ifdef HAVE_TAGCACHE
            char resolved[MAX_PATH];
            const char *song = lp_song_path(line, dir, m3u, resolved,
                                            sizeof(resolved), NULL);
            if (!song)
                continue;
            const size_t head = 0, song_len = strlen(song);
#else
            const char *song = line;
            const size_t head = line[0] == '/' ? 0 : dirlen, song_len = len;
#endif
            if (head + song_len >= MAX_PATH)
                continue;
            if (used + head + song_len + 1 > half)
            {
                ok = ok && write(otg, out, used) == (ssize_t)used;
                used = 0;
            }
            memcpy(out + used, playlist, head);
            used += head;
            memcpy(out + used, song, song_len);
            used += song_len;
            out[used++] = '\n';
        }
    }
    if (used)
        ok = ok && write(otg, out, used) == (ssize_t)used;
    if (close(otg) < 0)
        ok = false;
    close(fd);
    return ok;
}

bool playlist_file_append_selection(const char *target)
{
#ifdef HAVE_TAGCACHE
    end_last_line(target);
    return tagtree_add_to_file(target);
#else
    (void)target;
    return false;
#endif
}

void otg_clear(void)
{
    if (remove(OTG_FILE) == 0 || errno == ENOENT)
        otg_know(true);
}

/* On-The-Go's file to its end, through buf: none is nothing to lose */
static bool otg_readable(char *buf, size_t size)
{
    errno = 0;
    const int fd = open(OTG_FILE, O_RDONLY);
    if (fd < 0)
        return errno == ENOENT;
    ssize_t n;
    while ((n = read(fd, buf, size)) > 0)
        ;
    close(fd);
    return n == 0;
}

/* On-The-Go as its screen left it, songs removed: written a block at a time
   to a file of its own, which takes its place once whole, the old one kept
   until then (FW_KEEP). A playlist's own saving stops the iPod with a panic
   if the disk can't take it. Not over a file that can't be read to its end:
   the queue was loaded from it by playlist.c, which takes a failed read for
   the end, and holds only what came before it. */
bool otg_save(struct playlist_info *playlist)
{
    char buf[1024];
    if (!otg_readable(buf, sizeof(buf)))
        return false;
    const int n = playlist_amount_ex(playlist);
    if (n <= 0)
    {
        otg_clear();
        return true;
    }
    struct fw w;
    bool ok = fw_open(&w, OTG_FILE, FW_KEEP, buf, sizeof(buf));
    struct playlist_track_info info;
    for (int i = 0; ok && i < n; i++)
    {
        if (playlist_get_track_info(playlist, i, &info) < 0)
        {
            ok = false;
            break;
        }
        const size_t len = strlen(info.filename);
        if (len + 1 <= sizeof(buf))
            ok = fw_put(&w, info.filename, len) && fw_put(&w, "\n", 1);
    }
    return fw_close(&w, ok);
}

bool otg_empty(void)
{
    /* the count before the look: a change during it is looked at again */
    const unsigned int changes = file_change_count();
    if (otg_known_empty >= 0 && otg_known_changes == changes)
        return otg_known_empty;
    errno = 0;
    int fd = open(OTG_FILE, O_RDONLY);
    if (fd < 0)
    {
        /* known only if it isn't there, not if it couldn't be read */
        if (errno == ENOENT)
        {
            otg_known_empty = true;
            otg_known_changes = changes;
        }
        return true;
    }
    const off_t size = ffilesize(fd);
    close(fd);
    otg_known_empty = size <= 0;
    otg_known_changes = changes;
    return size <= 0;
}
