/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2026 RockWheel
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
#ifndef TAPE_H
#define TAPE_H

/* Tape's kinds, the values of its setting, Analog Effect (settings_list.c),
   in the setting's order: three tapes and a record */
enum tape_kind
{
    TAPE_OFF,
    TAPE_CASSETTE,
    TAPE_REEL,
    TAPE_WORN,
    TAPE_VINYL,
    TAPE_NUM_KINDS
};

void dsp_tape_enable(int kind);
/* At rest, the music passing as it comes, its precut kept, or as set again:
   into it and out of it without a break (tape.c). Called outside the
   processing, as a setting is (dsp_effects_rest()) */
void dsp_tape_rest(bool rest);
/* At rest and there, past the glide and the fade: as the processing last
   wrote it, read on the CPU while that may run on the COP (codec_cop.c).
   As the rest is asked the DSP comes home (dsp_changing()), and from there
   the phase only goes towards it, so a stale value keeps Tape counted
   until the DSP is next back on the CPU, never less */
bool dsp_tape_rested(void);
/* The kind's precut, in tenths of a dB, for the analog volume to make up */
int dsp_tape_precut(void);
/* The kind set, TAPE_OFF for none */
int dsp_tape_kind(void);

#endif /* TAPE_H */
