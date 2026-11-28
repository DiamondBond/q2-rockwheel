/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2025 by Sho Tanimoto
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
#include <stdint.h>
#include <string.h>

#include "config.h"
#include "system.h"

#include "buffer.h"
#include "libiap/constants.h"
#include "macros.h"

/* libiap's buffers: a packet being put together from its reports and one
 * held back while a long response goes out, HID_BUFFER_SIZE each, and the
 * response's, SEND_BUFFER_SIZE */
#define ARENA_CACHED (2 * HID_BUFFER_SIZE + ALIGN_UP(SEND_BUFFER_SIZE, 4))
/* the report being sent, its ID and the largest input report at high speed
 * (libiap/hid.c), which the USB controller reads by DMA */
#define ARENA_UNCACHED 0x300

/* Memory the USB controller reads by DMA: in uncached memory on the
 * PortalPlayer iPods, so no cache maintenance is needed for it */
#if defined(CPU_PP)
#define DMA_ATTR      NOCACHEBSS_ATTR __attribute__((aligned(32)))
#define DMA_PTR(p)    (p)
#else
#define DMA_ATTR      __attribute__((aligned(32)))
#if defined(UNCACHED_ADDR) && CONFIG_CPU != AS3525
#define DMA_PTR(p)    UNCACHED_ADDR(p)
#else
#define DMA_PTR(p)    (p)
#endif
#endif

static uint8_t arena_cached[ARENA_CACHED] __attribute__((aligned(4)));
static uint8_t arena_uncached[ARENA_UNCACHED] DMA_ATTR;
static uint8_t silent[AS_PACKET_SIZE] DMA_ATTR;
static size_t  cached_used;
static size_t  uncached_used;

void iap_arena_reset(void) {
    cached_used   = 0;
    uncached_used = 0;
}

void* iap_arena_alloc(size_t size, bool uncached) {
    if(uncached) {
        const size_t at = ALIGN_UP(uncached_used, 32);
        check_act(at + size <= sizeof(arena_uncached), return NULL, "%u", (unsigned)size);
        uncached_used = at + size;
        return DMA_PTR(&arena_uncached[at]);
    }
    const size_t at = ALIGN_UP(cached_used, 4);
    check_act(at + size <= sizeof(arena_cached), return NULL, "%u", (unsigned)size);
    cached_used = at + size;
    return &arena_cached[at];
}

void* iap_silent_packet(void) {
    uint8_t* p = DMA_PTR(silent);
    memset(p, 0, AS_PACKET_SIZE);
    return p;
}
