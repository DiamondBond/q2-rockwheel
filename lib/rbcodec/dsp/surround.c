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
#include "rbcodecconfig.h"
#include "fixedpoint.h"
#include "dsp_misc.h"
#include "fracmul.h"
#include "dsp_proc_entry.h"
#include "surround.h"
#include "pga.h"
#include "replaygain.h"
#include <string.h>

/**
 * Surround: the Haas effect on the side of the stereo alone. With
 * S = (L - R)/2 and e a late copy of S, low-passed,
 *     L' = L + e,  R' = R - e
 * that is, the middle M = (L + R)/2 as it was and the side S + e. What is in
 * the middle, a voice or the bass (L = R, S = 0), passes unchanged; what is
 * spread across the stereo gets an echo too close to be heard as one, which
 * makes it sound wider and further away.
 *
 * Rockbox's own was a multi-tap delay of everything, in five lines.
 *
 * The copy's low-pass, as a wall's reflection, takes the edge off the comb
 * the echo makes with the side. In one step with the copy's gain g:
 *     e[n] = p*e[n-1] + (1 - p)*g*S[n - delay],  p = fs/(fs + SURROUND_LP_W)
 *
 * The side's gain goes over 1 at the comb's peaks: a full-scale sine panned
 * hard to one side comes out 1 + g/2 times as loud. So while it is on, the
 * pre-gain amp cuts everything by at least that much (PGA_SURROUND_PRECUT),
 * and the analog volume makes it up (dsp_surround_precut(), sound.h's
 * sound_set_dsp_makeup()). Anti-phase sound at full scale, rarer, can
 * still go over: by 1 + g against the precut.
 */

/* the low-pass's -3 dB at about 5 kHz, at 44.1 and 48 kHz */
#define SURROUND_LP_W 45800

/* Each level's delay, gain and precut */
static const struct
{
    int delay_ms;
    int32_t gain;   /* s0.31 */
    /* in hundredths of a dB: 20*log10(1 + gain/2), 1.41, 1.94 and 2.61 dB,
       rounded up to a whole dB, as the codecs' volume steps are, so that the
       analog volume makes it up exactly */
    int precut;
} surround_levels[SURROUND_NUM_LEVELS] =
{
    [SURROUND_LIGHT]  = { 10, 0x2ccccccd, 200 }, /* 0.35, -9.1 dB */
    [SURROUND_MEDIUM] = { 15, 0x40000000, 200 }, /* 0.5, -6 dB */
    [SURROUND_STRONG] = { 20, 0x5999999a, 300 }, /* 0.7, -3.1 dB */
};

/* The longest delay, at the highest rate the DSP puts out */
#define SURROUND_DELAY_MAX_MS 20
#define SURROUND_LINE_MAX \
    (SURROUND_DELAY_MAX_MS * DSP_OUT_MAX_HZ / 1000)

/* The side's last samples, as many as the level's delay, in 16 bits: 1.9 KB
   at the Video's 48 kHz, 1.7 KB at the photo's 44.1. Taken for good, whether
   Surround is on or not, so that it comes on and goes off at once as music
   plays: the owner's exception (2026-12-02) to RockWheel's rule of memory
   taken as a feature is turned on, not reserved for everyone. 16 bits, 15
   of fraction, as the iPod's output, whatever the codec's samples have: a
   side over full scale, which only a boost before could make, is held at it
   in the copy alone. */
static int16_t surround_line[SURROUND_LINE_MAX];

static struct surround_state
{
    int32_t a;          /* p, s0.31 */
    int32_t b;          /* (1 - p)*g, s0.31 */
    int32_t e;          /* the copy last added, as the samples */
    int pos;            /* where the oldest side is in the line */
    int len;            /* the line's length in use, the level's delay */
} surround_state;

static int surround_level = SURROUND_OFF;

/* Discard the sample histories */
static void surround_flush(struct surround_state *state)
{
    state->e = 0;
    state->pos = 0;
    memset(surround_line, 0, sizeof (surround_line));
}

static void surround_update_filter(struct surround_state *state,
                                   unsigned int fout)
{
    const long den = (long)fout + SURROUND_LP_W;
    state->a = fp_div(fout, den, 31);
    state->b = FRACMUL(fp_div(SURROUND_LP_W, den, 31),
                       surround_levels[surround_level].gain);

    int len = surround_levels[surround_level].delay_ms * (long)fout / 1000;
    if (len > SURROUND_LINE_MAX)
        len = SURROUND_LINE_MAX;
    else if (len < 1)
        len = 1;

    if (len != state->len)
    {
        /* the line's samples are of another delay */
        state->len = len;
        surround_flush(state);
    }
}

/** DSP interface **/

/* Set the level of surround: SURROUND_OFF for none */
void dsp_surround_enable(int level)
{
    dsp_changing(NULL);
    if (level < SURROUND_OFF || level >= SURROUND_NUM_LEVELS)
        level = SURROUND_OFF;

    if (level == surround_level)
        return; /* No change */

    surround_level = level;

    pga_set_gain(PGA_SURROUND_PRECUT,
                 get_replaygain_int(-surround_levels[level].precut));
    pga_enable_gain(PGA_SURROUND_PRECUT, level != SURROUND_OFF);

    /* Already enabled, this sends DSP_PROC_INIT again: the new level's
       delay and gain */
    struct dsp_config *dsp = dsp_get_config(CODEC_IDX_AUDIO);
    dsp_proc_enable(dsp, DSP_PROC_SURROUND, level != SURROUND_OFF);
}

/* The precut of the level set, in tenths of a dB, rounded */
int dsp_surround_precut(void)
{
    return (surround_levels[surround_level].precut + 5) / 10;
}

static void surround_process(struct dsp_proc_entry *this,
                             struct dsp_buffer **buf_p)
{
    struct surround_state *state = (void *)this->data;
    struct dsp_buffer *buf = *buf_p;
    int32_t *left = buf->p32[0];
    int32_t *right = buf->p32[1];
    int16_t * const line = surround_line;
    const int32_t a = state->a;
    const int32_t b = state->b;
    const int len = state->len;
    int32_t e = state->e;
    int pos = state->pos;
    int count = buf->remcount;
    /* the samples' bits of fraction over the line's 15: the source's, 22 to
       31 (MIDI 22, Vorbis 24, 16-bit 27, MP3/FLAC/ALAC 28, AAC 29, WMA
       Voice 31) */
    const int shift = buf->format.frac_bits - 15;
    const int32_t half = 1 << (shift - 1);

    for (int i = 0; i < count; i++)
    {
        int32_t l = left[i];
        int32_t r = right[i];
        /* the side back in the samples' bits of fraction */
        int32_t late = (int32_t)line[pos] << shift;
        /* halves first: no overflow, and exactly 0 for L = R; rounded to 15
           bits of fraction and held at full scale */
        int32_t side = (((l >> 1) - (r >> 1)) + half) >> shift;
        if (side > INT16_MAX)
            side = INT16_MAX;
        else if (side < INT16_MIN)
            side = INT16_MIN;
        line[pos] = side;
        if (++pos >= len)
            pos = 0;
        /* rounded: after the sound, e settles within an LSB or so of 0,
           far below what the output keeps */
        e = (int32_t)(((int64_t)a * e + (int64_t)b * late + (1 << 30)) >> 31);
        left[i] = l + e;
        right[i] = r - e;
    }

    state->e = e;
    state->pos = pos;
}

/* Handle format changes and verify the format compatibility */
static intptr_t surround_new_format(struct dsp_proc_entry *this,
                                    struct dsp_config *dsp,
                                    struct sample_format *format)
{
    DSP_PRINT_FORMAT(DSP_PROC_SURROUND, *format);

    /* Stereo mode only */
    bool was_active = dsp_proc_active(dsp, DSP_PROC_SURROUND);
    bool now_active = format->num_channels > 1;
    dsp_proc_activate(dsp, DSP_PROC_SURROUND, now_active);

    if (now_active)
    {
        if (!was_active)
            surround_flush(&surround_state); /* Going online */

        return PROC_NEW_FORMAT_OK;
    }

    /* Can't do this. Sleep until next change. */
    DEBUGF("  DSP_PROC_SURROUND- deactivated\n");
    return PROC_NEW_FORMAT_DEACTIVATED;
    (void)this;
}

/* DSP message hook */
static intptr_t surround_configure(struct dsp_proc_entry *this,
                                   struct dsp_config *dsp,
                                   unsigned int setting,
                                   intptr_t value)
{
    intptr_t retval = 0;
    struct surround_state *state = &surround_state;

    switch (setting)
    {
    case DSP_PROC_INIT:
        if (value == 0)
        {
            /* Coming online; was disabled */
            this->data = (intptr_t)state;
            this->process = surround_process;
            state->len = 0; /* flushed by the update */
        }
        /* Fallthrough */

    case DSP_SET_OUT_FREQUENCY:
        surround_update_filter(state, dsp_get_output_frequency(dsp));
        break;

    case DSP_FLUSH:
        /* Discontinuity; clear filters */
        surround_flush(state);
        break;

    case DSP_PROC_NEW_FORMAT:
        /* Source buffer format is changing (also sent when first enabled) */
        retval = surround_new_format(this, dsp, (struct sample_format *)value);
        break;
    }

    return retval;
}

/* Database entry */
DSP_PROC_DB_ENTRY(
    SURROUND,
    surround_configure);
