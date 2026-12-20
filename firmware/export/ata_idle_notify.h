/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2006 Jonathan Gordon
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
#ifndef __ATACALLBACK_H__
#define __ATACALLBACK_H__


#include <stdbool.h>
#include "config.h"
#include "events.h"

/*
        NOTE: storage_idle_notify usage notes..

1) The callbacks are called in the ata thread, not main/your thread.
2) Asynchronous callbacks (like the buffer refill) should be avoided.
    If you must use an async callback, remember to check storage_is_active() before
    accessing the disk, and do not call any functions between that check and the
    disk access which may cause a yield (lcd_update() does this!).
3) Do not call any yielding functions in the callback.
4) Do not call storage_sleep in the callbacks.
5) Don't Panic!

*/

enum {
    DISK_EVENT_SPINUP = (EVENT_CLASS_DISK|1),
};

/* Enable storage callbacks everywhere except for bootloaders. Both
 * hosted and native targets need this.
 */
#if !defined(BOOTLOADER) && !defined(APPLICATION) && !defined(__PCTOOL__)
#define USING_STORAGE_CALLBACK
#endif

extern void register_storage_idle_func(void (*function)(void));
#ifdef USING_STORAGE_CALLBACK
extern void unregister_storage_idle_func(void (*function)(void), bool run);
extern bool call_storage_idle_notifys(bool force);
#else
#define unregister_storage_idle_func(f,r)
#define call_storage_idle_notifys(f)
#define storage_idle_notify_init(s)
#endif
#if defined(USING_STORAGE_CALLBACK) && (CONFIG_PLATFORM & PLATFORM_NATIVE)
/* As register_storage_idle_func(), and run in a second or two rather than at
   the disk's idle where it's flash or spinning already, as for a setting
   changed. A disk asleep is spun up for it some 10 s later if wanted(),
   called on the storage thread then, says the write is still worth it; else
   it waits for the idle. One function; each call puts it off again, but for
   that wait. */
extern void register_storage_idle_func_soon(void (*function)(void),
                                            bool (*wanted)(void));
/* Held through a flush's writes: the storage thread runs neither the soon
   function nor the idle's meanwhile, which would write the settings before
   the flush's changes. A flush holds from its start to its own
   call_storage_idle_notifys(true), a power-off from its status_save(true)
   to shutdown_hw(); counted, as system_flush() holds within a power-off's.
   On a critical battery a power-off skips system_flush() and its forced
   call, so what was put off may run during shutdown_hw(). */
extern void storage_hold_soon(bool hold);
#else
#define register_storage_idle_func_soon(f, w) \
    ((void)(w), register_storage_idle_func(f))
#define storage_hold_soon(hold) ((void)(hold))
#endif

#endif /* __ATACALLBACK_H__ */
