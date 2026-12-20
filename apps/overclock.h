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
/* Settings > Overclock (HAVE_CPU_OVERCLOCK, the iPod Video): the setting,
 * its warning, its checks, and what a fault's mark does at the boot. The
 * clock itself is the firmware's (turbo.h). */
#ifndef OVERCLOCK_H
#define OVERCLOCK_H

#include "config.h"
#include <stdbool.h>

#ifdef HAVE_CPU_OVERCLOCK
/* the row shows: while it's offered at all (OC_OFFERED), a PP5022 or PP5021
   of speed grade 0 or 1, with the fault mark's place kept by a reset
   (turbo_mark_available()) */
bool overclock_offered(void);
/* the setting's callback, changed in place or by an apply shortcut: On is
   the warning's Select and the check passed, the setting Off until then;
   Off at once. Nothing for a .cfg's line as it's read (its loader's) */
void overclock_changed(bool on);
/* settings_apply()'s: Off holds the clock at 80 MHz; On that no check of
   this boot nor the boot's config.cfg made is Off again */
void overclock_apply(void);
/* init()'s, right after crash_log_boot(), before anything needs the memory
   or raises the clock: a fault's mark turns the setting Off, saved; On, the
   boot's check, in memory free now; passed, the clock may be raised */
void overclock_boot(void);
/* root_menu()'s, before the first screen: a fault's mark said once */
void overclock_boot_tell(void);
#endif

#endif /* OVERCLOCK_H */
