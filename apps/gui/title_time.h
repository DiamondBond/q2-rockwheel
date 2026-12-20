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
#ifndef _TITLE_TIME_H_
#define _TITLE_TIME_H_

#include <stdbool.h>
#include "icon.h"

/* Time in Title (Settings > Appearance), as a stock iPod classic times it: a
   screen's name shows 2 s, then the time in its place. A skin reads it with
   %?LK<the time|the name>; a theme that shows the time otherwise reads the
   setting (%St). */

/* whether the title bar shows the time now */
bool title_time_shown(void);
/* the status bar's title set, each time a screen draws it: a new name, or a
   new screen (NULL for Now Playing's), brings the name back */
void title_time_title(const char *title, enum themable_icons icon);
/* a key read by a screen: a press brings the name back, as a wheel step
   does after 1.6 s without one */
void title_time_key(int button);
/* the setting changed: the name first */
void title_time_changed(void);

#endif /* _TITLE_TIME_H_ */
