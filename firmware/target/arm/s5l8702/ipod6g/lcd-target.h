/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2009 by Dave Chapman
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
#ifndef __LCD_TARGET_H__
#define __LCD_TARGET_H__

// #include "config.h"

/* define this to add support for LCDs with 16-bit command set */
#define S5L_LCD_WITH_CMDSET16

/* define this to include support for LCD read ID command */
// #define S5L_LCD_WITH_READID

// struct lcd_info_rec* lcd_target_get_info(void);

#ifdef HAVE_LCD_TE_SYNC
/* The panel's TE line, high while its scan is between frames, then low while
   it reads its 240 rows top down; read on GPIO 6.7 in the pin's LCD function,
   as Apple's firmware takes its rise on every panel type. Times in us, of a
   type 1 panel; the push's is a whole screen's DMA at the boosted clock */
#define LCD_TE_GPIO       0x37
#define LCD_TE_PERIOD_US  15040
#define LCD_TE_HIGH_US    1099
#define LCD_TE_PUSH_US    23470
/* A whole screen's start after the rise: the blanking, the first row's read
   and 7 rows to spare. It ends before the next scan reaches its last row
   with its DMA up to 21 % slower */
#define LCD_TE_START_US   1600
#endif


#endif /* __LCD_TARGET_H__ */
