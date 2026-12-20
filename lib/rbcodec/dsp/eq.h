/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2006-2007 Thom Johansen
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
#ifndef _EQ_H
#define _EQ_H

/* => support from 3 to 32 bands */
#define EQ_NUM_BANDS 10

enum eq_filter_type
{
    EQ_FILTER_LOW_SHELF = 0,
    EQ_FILTER_PEAK,
    EQ_FILTER_HIGH_SHELF,
};

struct eq_band_setting
{
    enum eq_filter_type type;
    int cutoff; /* Hz */
    int q;
    int gain;   /* +/- dB */
};

/** DSP interface **/
void dsp_set_eq_precut(int precut);
void dsp_set_eq_coefs(int band, const struct eq_band_setting *setting);
void dsp_eq_enable(bool enable);
/* without the bands in what's decoded from now, or with them again: as the UI
   animates, which the codec thread asks before each pass of the DSP */
void dsp_eq_set_light(bool light);
/* the same for the EQ editor's compare, which the UI's animations leave alone */
void dsp_eq_set_bypass(bool bypass);
/* and for the rest while Cover Flow is open (dsp_effects_rest()) */
void dsp_eq_set_rest(bool rest);
/* At rest and faded into it, the bands left out: as the processing last
   wrote it, read on the CPU while that may run on the COP (codec_cop.c).
   As the rest is asked the DSP comes home (dsp_changing()), and from there
   the fade only goes towards it, so a stale value keeps the bands counted
   until the DSP is next back on the CPU, never less */
bool dsp_eq_rested(void);

#endif /* _EQ_H */
