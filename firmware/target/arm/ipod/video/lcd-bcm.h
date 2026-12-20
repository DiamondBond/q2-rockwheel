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
/* The Video's BCM host port, for lcd-video.c and lcd-as-video.S */
#ifndef _LCD_BCM_H_
#define _LCD_BCM_H_

/* A wait at the port, at most, in microseconds: twice the update's
   BCM_UPDATE_TIMEOUT (lcd-video.c), after which the driver already takes
   an update for stalled */
#define BCM_PORT_WAIT_US 100000

#ifndef __ASSEMBLER__
#include <stdbool.h>

/* Two lines of YUV 4:2:0 converted and written at bcmaddr: false, and
   stopped, if the BCM didn't take an address in BCM_PORT_WAIT_US */
bool lcd_write_yuv420_lines(unsigned char const * const src[3],
                            unsigned bcmaddr, int width, int stride);
#endif

#endif /* _LCD_BCM_H_ */
