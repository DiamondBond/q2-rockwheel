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

#ifndef _IPOD_PLAYLISTS_H_
#define _IPOD_PLAYLISTS_H_

#include <stdbool.h>

/* Playlists made on the iPod, and those put in Playlists by hand, beside the
   ones synced from Finder: the synced ones the import writes again after
   each sync, and the others are the iPod's own, to change on it. */

/* Which of the files and folders in Playlists are the import's, as its list
   has them, and by their mark where the list may not have them all: read at
   the end of Updating Library, so after each import, which alone changes
   them, and at boot without it if USB or a switch off cut that screen short,
   maybe before the import (root_menu()). Its room is taken then, none while
   music plays. */
void ip_synced_load(void);
/* read since the boot, or tried */
bool ip_synced_loaded(void);
/* a playlist or a folder of the import's, by its path; false if unknown */
bool ip_is_synced(const char *path);
/* one of Finder's smart playlists, as the import's list marks them: none
   from a list a version before 1.4.1 wrote, until the next sync's import */
bool ip_is_smart(const char *path);
/* At Updating Library, after ip_synced_load(): the iPod's own playlists and
   folders found in the folders synced from the computer, as 1.4.0 made them
   or USB put them there, moved to the top of the catalogue, Unsynced,
   with "Name 2" for a name taken there. What the import wrote stays; their
   indexes, the playlist playing from and the catalogue's last go with them */
void ip_gather_own(void);

/* a playlist of Playlists the iPod may change: not the import's */
bool ip_editable(const char *path);
/* a folder of Playlists the iPod may rename or delete: not the import's, nor
   with one of its playlists in it */
bool ip_folder_editable(const char *path);

/* A playlist the firmware writes, by its path with its extension: in On This
   iPod, the catalogue's top or one of its own folders, not in a folder synced
   from the computer nor elsewhere, where it goes to the top by its name; and
   not over a playlist the computer synced, where it gets "Name 2" */
void ip_own_place(char *path, size_t size);

/* These ask a name with the letter ring, or what to do, and do it: 1 if
   done, 0 if not, -1 for USB. What's made, renamed or moved goes to buf. */
int ip_new_playlist(const char *dir, char *made, size_t size);
int ip_new_folder(const char *dir, char *made, size_t size);
/* the name of a smart one new in dir, start offered: its path into made,
   the file not made yet (smart_own_write()) */
int ip_new_smart_name(const char *dir, const char *start, char *made,
                      size_t size);
int ip_rename(const char *path, char *renamed, size_t size);
int ip_move(const char *path, const char *to_dir, char *moved_to, size_t size);
/* a playlist, or a folder with the playlists in it; title is its name */
int ip_delete(const char *path, const char *title);

/* A song, a playlist's songs, or those of the song, album, artist or the
   like selected in a list of Music, at the end of a playlist made on the
   iPod, its index and the queue, if it plays, with them */
bool ip_add_file(const char *target, const char *path);
bool ip_add_playlist(const char *target, const char *playlist);
bool ip_add_selection(const char *target);
/* One of the catalogue's made on the iPod, or a new one, picked: 1, 0 if
   none was, also as USB leaves the picker, -1 for the main menu by Menu held
   or USB on the screen of a new one's name */
int ip_pick_playlist(char *picked, size_t size);
/* The folder of Unsynced something new goes in, picked in the browser of its
   folders by Create Here (BROWSE_PICK_PLACE), opened at the folder at, or at
   Unsynced's top if at isn't below it: 1 with the folder in dir, as the
   browser gives it, without a separator at its end (at and dir may be the
   same), 0 if none was, also as USB leaves the browser, -1 for the main menu
   by Menu held */
int ip_pick_place(const char *at, char *dir, size_t size);
/* A path as the browser gives it, past the volume it starts with on an iPod
   below a folder entered ("/<HDD0>/Playlists//Sub", ft_assemble_path()),
   which the catalogue's top hasn't; one without a volume as it is. For
   comparing the two, and for the room of a new name, counted with the root's
   real path put back in front: what's made keeps the browser's own path */
const char *ip_past_volume(const char *path);

#endif /* _IPOD_PLAYLISTS_H_ */
