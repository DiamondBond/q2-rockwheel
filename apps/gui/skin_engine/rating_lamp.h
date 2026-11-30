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
#ifndef _RATING_LAMP_H_
#define _RATING_LAMP_H_

#include <stdbool.h>
#include "metadata.h"

/* Dieter's lamp of a half star, a lamp with a loose contact (the owner's
   pick, 2026-11-29): lit, and now and then, at a random 20 to 60 s, it goes
   out and flickers through Quake's light style "fluorescent flicker", a
   filament lagging at each change, then is lit again; only while it is
   drawn, with the backlight on. A skin asks for it with %rl (1 lit, 2 dim,
   3 out) in the branch of a half star alone; nothing else draws it, and
   between flickers nothing runs for it. */
enum { RATING_LAMP_LIT, RATING_LAMP_DIM, RATING_LAMP_OUT };

/* the lamp as it is now, for %rl */
int rating_lamp_state(void);

/* Now Playing's wait for a key: timeout, or less to wake for the lamp's next
   change, where Now Playing's skin has drawn %rl lately, the song's rating is
   a half and the screen is on and lit */
int rating_lamp_wait(const struct mp3entry *id3, int timeout);

/* the lamp's change is due: drawn alone before Now Playing's own update,
   which then finds it on the screen already */
bool rating_lamp_due(const struct mp3entry *id3);

#endif /* _RATING_LAMP_H_ */
