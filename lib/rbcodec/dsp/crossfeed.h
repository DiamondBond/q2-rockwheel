/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2006 Thom Johansen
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
#ifndef CROSSFEED_H
#define CROSSFEED_H

/* Stereo Crossfeed's levels, the values of its setting (settings_list.c) */
enum crossfeed_type
{
    CROSSFEED_TYPE_NONE,
    CROSSFEED_TYPE_LIGHT,   /* Jan Meier's circuit, the setting's old "meier" */
    CROSSFEED_TYPE_MEDIUM,
    CROSSFEED_TYPE_STRONG,
    CROSSFEED_NUM_TYPES
};

void dsp_set_crossfeed_type(int type);
/* Crossfeed Delay at the settings' level with a precut in tenths of a dB,
   or off at CROSSFEED_TYPE_NONE */
void dsp_set_crossfeed_delay(int level, int precut);
/* Its precut as set, in tenths of a dB, for the analog volume to make up */
int dsp_crossfeed_precut(void);
/* a level's own precut, in tenths of a dB: the most the delay needs alone */
int dsp_crossfeed_delay_own_precut(int level);
/* the delay's worst gain at a frequency in Hz, for a full-scale sine on each
   side at the worst phase between them: hundredths of a dB over full scale */
int dsp_crossfeed_delay_gain(int level, int hz);

#endif /* CROSSFEED_H */
