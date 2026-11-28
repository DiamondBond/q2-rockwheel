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
#pragma once
#include <stdbool.h>
#include <stddef.h>

/* The USB iAP's memory for a session, all of it static (buffer.c): nothing
 * is allocated as a car or dock connects, which it may do while music
 * plays. libiap's buffers come from here through iap_platform_malloc(),
 * taken back whole as the next session begins. */
void  iap_arena_reset(void);
/* size bytes, or NULL past the arena; uncached for the USB controller to
 * read by DMA, 32-byte aligned */
void* iap_arena_alloc(size_t size, bool uncached);
/* a packet of silence for the audio stream, AS_PACKET_SIZE bytes, uncached */
void* iap_silent_packet(void);
