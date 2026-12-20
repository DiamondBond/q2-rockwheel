/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2026 Sergei Sarkisian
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
#ifndef TESTS_STUBS_H
#define TESTS_STUBS_H

/* what the stubbed firmware was asked to do (stubs.c, simfs.c) */
struct stubs {
    long yields;
    long reads;         /* sim_read()s */
    long read_bytes;
    int write_failed;   /* library_write_failed() */
    int no_room;        /* library_no_room() */
    int health_notes;
    int smart_notes;    /* smart playlists noted */
    /* a new file whose path has this in it isn't made, as on a full disk
       (simfs.c); NULL for none */
    const char *full_for;
    /* plugin_get_buffer()'s room, 0 for none */
    size_t plugin_buffer;
    /* audio_status()'s answer, and its answer once a pass of the songs has
       gone through them (music begun meanwhile) */
    int audio_status, audio_status_after_pass;
    /* the database's songs for tagcache_for_each_track*(): TAG_COUNT seeks
       each, every seek's string named; none if NULL */
    const int32_t *tracks;
    int n_tracks;
};
extern struct stubs stubs;
/* tagcache_is_in_ram()'s answer */
extern bool stub_ram_loaded;

/* The disk: a folder of the Mac's, whose paths are the iPod's under it */
void simfs_root(const char *dir);
/* the host's path of an iPod's one */
const char *simfs_path(const char *path, char *buf, size_t size);

#endif
