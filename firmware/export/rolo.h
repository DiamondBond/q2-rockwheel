/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 Randy D. Wood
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
#ifndef __ROLO_H__
#define __ROLO_H__

#if (CONFIG_PLATFORM & PLATFORM_NATIVE) || defined(BOOTFILE)
#define HAVE_ROLO
#endif

int rolo_load(const char* file);
#if (CONFIG_PLATFORM & PLATFORM_NATIVE)
/* rolo_load() with nothing drawn unless the file can't be started: what the
   screen shows stays until the new firmware draws its own. Its error is in
   the system font, as the caller's fonts may have their files closed */
int rolo_load_quiet(const char* file);
#else
/* the hosted rolo_load() (target/hosted/rolo.c) always shows its lines */
#define rolo_load_quiet(file) rolo_load(file)
#endif

#ifdef CPU_PP
void rolo_restart_cop(void);
#endif

#endif
