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
#ifndef SYNCED_COVERS_H
#define SYNCED_COVERS_H

#include <stdbool.h>
#include <stddef.h>
#include "config.h"
#include "itunesdb.h"

/* The covers the computer puts on the iPod at a sync, made again by it: the
   iPod's description lists the format the main menu's cover is read from,
   and the artwork is set aside, an ArtworkDB that lists none in its place,
   so that the next sync writes every cover anew, with that frame too. The
   old covers show from the folder set aside until new ones replace them
   (itunesdb.c, each song's as it showed then, by its dbid); songs whose
   covers that sync leaves out wait for the next one
   (itunesdb_covers_waiting()), and are made on the iPod after one that
   brings none of them. Nothing is kept of this but what is on the disk. */
#define SYNCED_COVERS_ASIDE_DIR "/iPod_Control/Artwork.set-aside"

/* The iPod Video and the iPod photo, whose main menus have the pane. */
#if defined(ITUNESDB_HAVE_ART) && (defined(IPOD_VIDEO) || defined(IPOD_COLOR))
#define HAVE_SYNCED_MENU_COVERS
#endif
/* The Video's description on the disk is edited to list its photo format
   1024 (320x240), where it has Apple's shape (ipod_description.h); USB gives
   it only when it is this iPod's and lists the format, else the firmware's
   own, which does. The photo's lists its format 1013, built in, or added in
   memory to one read from the disk that has the shape for it (usb_storage.c);
   a file without it is left as it is, and then the made pictures cover the
   pane. Its file is never written, and synced_covers_describe() says it is
   ready. */
#if defined(HAVE_SYNCED_MENU_COVERS) && defined(IPOD_VIDEO)
#define SYNCED_COVERS_DESCRIPTION
#endif

enum synced_covers_description
{
    DESCRIPTION_NONE,       /* no file: the firmware's own is given, which
                               lists the format */
    DESCRIPTION_READY,      /* lists the format */
    DESCRIPTION_CHANGED,    /* did not, and does now */
    DESCRIPTION_UNKNOWN,    /* not of the shape this changes, or not written:
                               as it was */
};

#ifdef HAVE_SYNCED_MENU_COVERS
/* Has the description list the format: at boot, before USB can read it, and
   from the action. Not under music: on the Video it takes memory for the
   file. */
enum synced_covers_description synced_covers_describe(void);

/* the old artwork is set aside */
bool synced_covers_aside(void);
/* and the computer has written no cover in its place yet: ArtworkDB there
   lists none (itunesdb_art_none()) */
bool synced_covers_waiting(void);
/* there is artwork to set aside */
bool synced_covers_present(void);
bool synced_covers_set_aside(void);
/* false if the computer has begun the new artwork, or with none aside */
bool synced_covers_put_back(void);
/* no cover shown is of the folder set aside any more: it goes */
void synced_covers_aside_unused(void);
#endif

/* At boot, before USB: the description, what a cut left of a folder being
   removed, and the ArtworkDB that lists none beside a folder set aside */
void synced_covers_boot(void);

#endif /* SYNCED_COVERS_H */
