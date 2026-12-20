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

#ifndef _SMART_EDITOR_H_
#define _SMART_EDITOR_H_

#include <stddef.h>

/* The iPod's own smart playlists made and edited on it, as Settings is laid
   out: a row each of Genre, Artist, Years, Date Added, Rating, Plays and
   Limit with its value at the right, Selected By under a limit, Show in
   Smart Mixes, switched in place, and Done; over them a bar with the songs
   they choose now and their length. Each other row opens a list of its
   values: On and Off for any of several, "Any …"
   first; a check mark for one. Through the plugin buffer while it's open. */

/* New Smart Playlist, from its row in Unsynced or a folder of it, dir: the
   editor, then a name with the letter ring, one made of the conditions to
   start from, and the file written with its songs. 1 if made, its path into
   made; 0 if given up; -1 for USB */
int smart_editor_new(const char *dir, char *made, size_t size);
/* Edit Conditions of one of them: 1 if written again, 0 if not, -1 for USB */
int smart_editor_edit(const char *file);

#endif /* _SMART_EDITOR_H_ */
