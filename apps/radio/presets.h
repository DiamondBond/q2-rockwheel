/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2010 Bertrik Sikken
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

/* The favourites: the stations marked on the dial, kept in a .fmr file of
 * Rockbox's presets (FMPRESET_PATH/Favorites.fmr unless Settings names
 * another), in the order of their frequencies. Their memory is taken as the
 * radio screen opens, with the music stopped, and kept; a .fmr opened in the
 * file browser takes it there, as before. */

void presets_load(void);
bool presets_have_changed(void);
/* written as the radio screen is left, never while it plays */
void presets_save(void);
void preset_list_clear(void);

/* the frequency tuned into the favourites or out of them: 1 added, 0
   removed, -1 without room */
int  preset_toggle(void);
/* the next favourite up the dial (1) or down it (-1), round its ends, tuned;
   false without any */
bool preset_next(int direction);
void preset_set_current(int preset);
int  preset_find(int freq);
