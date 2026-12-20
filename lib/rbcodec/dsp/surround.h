/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2014 by Chiwen Chang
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
#ifndef SURROUND_H
#define SURROUND_H

/* Surround's levels, the values of its setting (settings_list.c) */
enum surround_level
{
    SURROUND_OFF,
    SURROUND_LIGHT,
    SURROUND_MEDIUM,
    SURROUND_STRONG,
    SURROUND_NUM_LEVELS
};

void dsp_surround_enable(int level);
/* The level's precut, in tenths of a dB, for the analog volume to make up */
int dsp_surround_precut(void);

#endif /* SURROUND_H */
