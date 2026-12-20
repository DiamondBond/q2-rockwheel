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
#ifndef _HISTORY_SCREEN_H_
#define _HISTORY_SCREEN_H_

/* Music > Listening History: the report of what was played, made of the
   history's caches (history_cache.h), a screen of its own in Music as
   Search is. Opened anew from Music, it asks for the report first and
   shows its making (history_build.h); opened again from Now Playing's
   Menu, it is where it was left, as it was. The screen to go to. */
int history_screen(void);
/* the next opening is a new one, at its first page */
void history_screen_new(void);

#endif /* _HISTORY_SCREEN_H_ */
