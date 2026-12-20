/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2006 Thom Johansen
 * Copyright (C) 2010 Bertrik Sikken
 * Copyright (C) 2012 Michael Sevakis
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
#include "dsp_proc_entry.h"
#include "crossfeed.h"
#include "pga.h"
#include "replaygain.h"
#include <string.h>

/**
 * Stereo crossfeed: a little of each channel, low-passed, in the other, as
 * from speakers in front of the listener; hard-panned old stereo is then
 * less split between the ears on headphones.
 *
 * Jan Meier's passive circuit, as Rockbox's "meier" ran it, and bs2b's: with
 * D = L - R and a one-pole low-pass LP,
 *     L' = L - g*LP(D),  R' = R + g*LP(D).
 * What a channel loses the other gains, so the two paths add up to 1 at every
 * frequency: centred sound (L = R, D = 0) passes unchanged, with no comb. The
 * low-pass delays the fed sound by 1/wp at low frequencies, and the direct
 * path's shelf leads by a little more: the ears' delay for speakers at +-30
 * degrees, 1/(wp - k2) here, 0.32-0.36 ms.
 *
 * The low-pass is the bilinear transform of the analog one, without
 * prewarping (wp/fs is small): its gain falls to 0 at Nyquist, so that a
 * full-scale sine comes out no louder than it went in, panned or not.
 * Rockbox's forward-Euler form went up to 0.4 dB over at high frequencies.
 * With K = wp/(2*fs):
 *     LP(z) = K/(1+K) * (1 + z^-1) / (1 - (1-K)/(1+K) z^-1)
 * and g*K/(1+K) = k2/(2*fs + wp).
 *
 * Crossfeed Delay, a setting of its own, makes the fed sound later still, by
 * CROSSFEED_DELAY_US, as Rockbox's custom crossfeed did:
 *     L' = L - y(t - T),  R' = R + y(t - T),  y = g*LP(D).
 * Centred sound still passes unchanged, but what is panned meets its own
 * late copy in the direct path: a mild comb, a gain over 1 at some
 * frequencies. A full-scale sine on each side, at the worst phase between
 * them, comes out up to 1.97, 2.52 and 2.98 dB over full scale at the
 * levels; hard-panned, up to 0.98, 1.28 and 1.53 dB. So while it is on, the
 * pre-gain amp cuts everything by the level's precut (PGA_CROSSFEED_PRECUT),
 * and the analog volume makes it up (dsp_crossfeed_precut()), as for
 * Surround. With the EQ on, whose precut is there already, the delay's is
 * only what that leaves of the peak of the two together, the EQ's and its own
 * no less: the comb's gain, a hump from about 0.1 to 12 kHz, adds to the EQ's
 * boosts only where they meet (dsp_crossfeed_delay_gain(),
 * crossfeed_delay_precut() in settings_list.c).
 */

/* Rockbox's was 0.3 ms: at 0.27 and over, Strong's worst gain goes over its
   3 dB, Light's over 2 at 0.275 */
#define CROSSFEED_DELAY_US 265
/* The most whole samples of the delay, at the highest rate the DSP puts out */
#define CROSSFEED_LINE_MAX \
    (CROSSFEED_DELAY_US * DSP_OUT_MAX_HZ / 1000000)

/* Each level's circuit, in rad/s: wp = 1/(R*C) of the low-pass, k2 = g*wp
   the feed. Feed level is the direct over the fed sound at low frequencies,
   20*log10((wp - k2)/k2). */
static const struct
{
    int wp, k2;
    /* Crossfeed Delay's, in hundredths of a dB: its worst gain above,
       rounded up to a whole dB, as the codecs' volume steps are, so that
       the analog volume makes it up exactly */
    int precut;
} crossfeed_levels[CROSSFEED_NUM_TYPES] =
{
    [CROSSFEED_TYPE_LIGHT]  = { 4128, 1000, 200 }, /* Meier's: 657 Hz, 9.9 dB */
    [CROSSFEED_TYPE_MEDIUM] = { 4398, 1358, 300 }, /* 700 Hz, 7.0 dB */
    [CROSSFEED_TYPE_STRONG] = { 4398, 1642, 300 }, /* 700 Hz, 4.5 dB, bs2b's default */
};

static struct crossfeed_state
{
    int32_t b;      /* g*K/(1+K), s0.31 */
    int32_t a;      /* (1-K)/(1+K), s0.31 */
    int32_t y;      /* g*LP(D) last out, as the samples */
    int64_t bd1;    /* b * D[n-1], s.31 more fraction bits than the samples */
} crossfeed_state IBSS_ATTR;

/* Crossfeed Delay's: y of the last samples, as many as the delay's whole
   samples N, and the fraction f of a sample left over, between y[n-N] and
   y[n-N-1] */
static struct crossfeed_delay
{
    int32_t w0;     /* 1 - f, s1.30 */
    int32_t w1;     /* f, s1.30 */
    int32_t late1;  /* y[n-N-1] */
    int pos;        /* where y[n-N] is in the line */
    int len;        /* N */
    int32_t line[CROSSFEED_LINE_MAX];
} crossfeed_delay IBSS_ATTR;

static int crossfeed_type = CROSSFEED_TYPE_NONE;
/* the level the settings have with Crossfeed Delay, CROSSFEED_TYPE_NONE
   without it */
static int crossfeed_delay_level = CROSSFEED_TYPE_NONE;
/* and its precut, tenths of a dB */
static int crossfeed_delay_cut;

/* Crossfeed Delay's line from silence */
static void crossfeed_delay_flush(void)
{
    crossfeed_delay.late1 = 0;
    crossfeed_delay.pos = 0;
    memset(crossfeed_delay.line, 0, sizeof (crossfeed_delay.line));
}

/* Discard the sample histories */
static void crossfeed_flush(struct dsp_proc_entry *this)
{
    struct crossfeed_state *state = (void *)this->data;
    state->y = 0;
    state->bd1 = 0;
    crossfeed_delay_flush();
}

static void crossfeed_update_filter(struct crossfeed_state *state,
                                    unsigned int fout)
{
    const int wp = crossfeed_levels[crossfeed_type].wp;
    const long den = 2 * (long)fout + wp;
    state->b = fp_div(crossfeed_levels[crossfeed_type].k2, den, 31);
    state->a = fp_div(2 * (long)fout - wp, den, 31);

    /* Crossfeed Delay's whole samples and fraction: the same time at every
       rate */
    const unsigned long d = (unsigned long)fout * CROSSFEED_DELAY_US;
    int len = d / 1000000;
    int32_t f = fp_div(d % 1000000, 1000000, 30);
    if (len > CROSSFEED_LINE_MAX || len < 1)
    {
        len = len < 1 ? 1 : CROSSFEED_LINE_MAX;
        f = 0;
    }

    crossfeed_delay.len = len;
    crossfeed_delay.w0 = (1 << 30) - f;
    crossfeed_delay.w1 = f;
    /* the line's samples are of another rate, or none yet */
    crossfeed_delay_flush();
}

/** DSP interface **/

/* Set the level of crossfeed: CROSSFEED_TYPE_NONE for none */
void dsp_set_crossfeed_type(int type)
{
    dsp_changing(NULL);
    if (type < CROSSFEED_TYPE_NONE || type >= CROSSFEED_NUM_TYPES)
        type = CROSSFEED_TYPE_NONE;

    if (type == crossfeed_type)
        return; /* No change */

    crossfeed_type = type;

    /* Already enabled, this sends DSP_PROC_INIT again: the new level's
       coefficients */
    struct dsp_config *dsp = dsp_get_config(CODEC_IDX_AUDIO);
    dsp_proc_enable(dsp, DSP_PROC_CROSSFEED, type != CROSSFEED_TYPE_NONE);
}

/* A level's own precut for Crossfeed Delay, in tenths of a dB, rounded; 0
   for none */
int dsp_crossfeed_delay_own_precut(int level)
{
    if (level <= CROSSFEED_TYPE_NONE || level >= CROSSFEED_NUM_TYPES)
        return 0;
    return (crossfeed_levels[level].precut + 5) / 10;
}

/* Crossfeed Delay on at the settings' level 'level' with a precut of
   'precut' tenths of a dB, no more than the level's own, or off at
   CROSSFEED_TYPE_NONE. The precut stays whatever the crossfeed runs at, so
   that a plugin turning the crossfeed off (mpegplayer) keeps the loudness
   the analog volume makes up for */
void dsp_set_crossfeed_delay(int level, int precut)
{
    dsp_changing(NULL);
    if (level < CROSSFEED_TYPE_NONE || level >= CROSSFEED_NUM_TYPES)
        level = CROSSFEED_TYPE_NONE;
    const int own = dsp_crossfeed_delay_own_precut(level);
    precut = precut < 0 ? 0 : precut > own ? own : precut;

    if (level == crossfeed_delay_level && precut == crossfeed_delay_cut)
        return; /* No change */

    const bool was_on = crossfeed_delay_level != CROSSFEED_TYPE_NONE;
    const bool on = level != CROSSFEED_TYPE_NONE;
    crossfeed_delay_level = level;
    crossfeed_delay_cut = precut;

    pga_set_gain(PGA_CROSSFEED_PRECUT, get_replaygain_int(-precut * 10));
    pga_enable_gain(PGA_CROSSFEED_PRECUT, on);

    /* Running, this sends DSP_PROC_INIT again: the process with the line or
       without */
    if (on != was_on && crossfeed_type != CROSSFEED_TYPE_NONE)
        dsp_proc_enable(dsp_get_config(CODEC_IDX_AUDIO), DSP_PROC_CROSSFEED,
                        true);
}

/* Crossfeed Delay's precut as set, in tenths of a dB; 0 while it is off */
int dsp_crossfeed_precut(void)
{
    return crossfeed_delay_cut;
}

/* Crossfeed Delay's worst gain at a level, at 'hz', for 44.1 kHz as the EQ's
   curve has it (apps/eq_curve.c): how far over full scale a full-scale sine
   on each side, at the worst phase between them, comes out, in hundredths of
   a dB, 0 where it doesn't. With G the fed sound's response, L' = (1 - G) L
   + G R, so that the worst, the two terms in step, is |1 - G| + |G|: a hump
   over most of the band, highest near 0.9 kHz at the 1.97, 2.52 and 2.98 dB
   above. Fixed point, as the line runs:
       H = b ((1 - a)(1 + cos w) - j sin w (1 + a)) / (1 - 2 a cos w + a^2)
       G = H (w0 e^-jNw + w1 e^-j(N+1)w) */
int dsp_crossfeed_delay_gain(int level, int hz)
{
    const long fs = 44100;
    if (level <= CROSSFEED_TYPE_NONE || level >= CROSSFEED_NUM_TYPES
        || hz <= 0 || hz >= fs / 2)
        return 0;

    const int64_t one = 1 << 30;
    const int wp = crossfeed_levels[level].wp;
    const long den = 2 * fs + wp;
    /* as crossfeed_update_filter() has them, s.30 */
    const int64_t b = fp_div(crossfeed_levels[level].k2, den, 31) >> 1;
    const int64_t a = fp_div(2 * fs - wp, den, 31) >> 1;
    const unsigned long d = (unsigned long)fs * CROSSFEED_DELAY_US;
    const unsigned long len = d / 1000000;
    const int64_t w1 = fp_div(d % 1000000, 1000000, 30);
    const int64_t w0 = one - w1;

    /* the turn as 2^32, wrapping */
    const uint32_t phase = ((uint64_t)hz << 32) / fs;
    long c;
    const int64_t sw = fp_sincos(phase, &c) >> 1;
    const int64_t cw = c >> 1;
    const int64_t h2 = one - 2 * ((a * cw) >> 30) + ((a * a) >> 30);
    const int64_t hr = b * (((one - a) * (one + cw)) >> 30) / h2;
    const int64_t hi = -b * ((sw * (one + a)) >> 30) / h2;

    long c0, c1;
    const int64_t s0 = fp_sincos((uint32_t)(phase * len), &c0) >> 1;
    const int64_t s1 = fp_sincos((uint32_t)(phase * (len + 1)), &c1) >> 1;
    const int64_t dr = (w0 * (c0 >> 1) + w1 * (c1 >> 1)) >> 30;
    const int64_t di = -((w0 * s0 + w1 * s1) >> 30);

    const int64_t gr = (hr * dr - hi * di) >> 30;
    const int64_t gi = (hr * di + hi * dr) >> 30;
    /* |G|^2, under 1, and |1 - G|^2, under 4: their roots at 30 and 28 bits
       of fraction, as |G| falls to a few thousandths high up, then summed at
       16 */
    const int64_t g2 = ((gr * gr) >> 30) + ((gi * gi) >> 30);
    const int64_t e2 = (((one - gr) * (one - gr)) >> 30) + ((gi * gi) >> 30);
    const long m = (fp_sqrt((long)g2, 30) >> 14) + (fp_sqrt((long)(e2 >> 2), 28) >> 12);
    if (m <= 65536)
        return 0;
    /* 20 log10(x) = 8.6859 ln(x); 55590 / 2^22 is 8.6859 / 65536 * 100 */
    return ((int64_t)fp16_log((int)m) * 55590 + (1 << 21)) >> 22;
}

/* As crossfeed_process(), with Crossfeed Delay: the fed sound from the line,
   between its two samples. D in 64 bits, for anti-phase full scale at 31
   fraction bits */
static void crossfeed_delay_process(struct dsp_proc_entry *this,
                                    struct dsp_buffer **buf_p)
{
    struct crossfeed_state *state = (void *)this->data;
    struct crossfeed_delay *dl = &crossfeed_delay;
    struct dsp_buffer *buf = *buf_p;
    int32_t *left = buf->p32[0];
    int32_t *right = buf->p32[1];
    const int32_t b = state->b;
    const int32_t a = state->a;
    const int32_t w0 = dl->w0;
    const int32_t w1 = dl->w1;
    const int len = dl->len;
    int32_t y = state->y;
    int64_t bd1 = state->bd1;
    int32_t late1 = dl->late1;
    int pos = dl->pos;
    int count = buf->remcount;

    for (int i = 0; i < count; i++)
    {
        int64_t bd = (int64_t)b * left[i] - (int64_t)b * right[i];
        y = (int32_t)((bd + bd1 + (int64_t)a * y + (1 << 30)) >> 31);
        bd1 = bd;

        const int32_t late = dl->line[pos]; /* y[n-N] */
        dl->line[pos] = y;
        if (++pos >= len)
            pos = 0;

        const int32_t yd = (int32_t)(((int64_t)w0 * late
                                      + (int64_t)w1 * late1
                                      + (1 << 29)) >> 30);
        late1 = late;
        left[i] -= yd;
        right[i] += yd;
    }

    state->y = y;
    state->bd1 = bd1;
    dl->late1 = late1;
    dl->pos = pos;
}

/* Apply the crossfeed to the buffer in place */
static void crossfeed_process(struct dsp_proc_entry *this,
                              struct dsp_buffer **buf_p)
{
    struct crossfeed_state *state = (void *)this->data;
    struct dsp_buffer *buf = *buf_p;
    int32_t *left = buf->p32[0];
    int32_t *right = buf->p32[1];
    const int32_t b = state->b;
    const int32_t a = state->a;
    int32_t y = state->y;
    int64_t bd1 = state->bd1;
    int count = buf->remcount;

    for (int i = 0; i < count; i++)
    {
        /* b*(D[n] + D[n-1]) as two 64-bit products: the sum of two
           differences could overflow 32 bits on loud input */
        int64_t bd = (int64_t)b * (left[i] - right[i]);
        /* rounded: after the sound, y settles within a few LSBs of 0, far
           below what the output keeps */
        y = (int32_t)((bd + bd1 + (int64_t)a * y + (1 << 30)) >> 31);
        bd1 = bd;
        left[i] -= y;
        right[i] += y;
    }

    state->y = y;
    state->bd1 = bd1;
}

/* Crossfeed boot/format change function */
static intptr_t crossfeed_new_format(struct dsp_proc_entry *this,
                                     struct dsp_config *dsp,
                                     struct sample_format *format)
{
    DSP_PRINT_FORMAT(DSP_PROC_CROSSFEED, *format);

    bool was_active = dsp_proc_active(dsp, DSP_PROC_CROSSFEED);
    bool active = format->num_channels >= 2;
    dsp_proc_activate(dsp, DSP_PROC_CROSSFEED, active);

    if (active)
    {
        if (!was_active)
            crossfeed_flush(this); /* Going online */

        return PROC_NEW_FORMAT_OK;
    }

    /* Can't do this. Sleep until next change */
    DEBUGF("  DSP_PROC_CROSSFEED- deactivated\n");
    return PROC_NEW_FORMAT_DEACTIVATED;
}

/* DSP message hook */
static intptr_t crossfeed_configure(struct dsp_proc_entry *this,
                                    struct dsp_config *dsp,
                                    unsigned int setting,
                                    intptr_t value)
{
    intptr_t retval = 0;

    switch (setting)
    {
    case DSP_PROC_INIT:
        if (value == 0)
        {
            /* Coming online */
            this->data = (intptr_t)&crossfeed_state;
            crossfeed_flush(this);
        }
        /* with Crossfeed Delay's line or without; the line from silence
           below */
        this->process =
            crossfeed_delay_level != CROSSFEED_TYPE_NONE ?
                crossfeed_delay_process : crossfeed_process;
        /* Fallthrough */

    case DSP_SET_OUT_FREQUENCY:
        crossfeed_update_filter((void *)this->data,
                                dsp_get_output_frequency(dsp));
        break;

    case DSP_FLUSH:
        crossfeed_flush(this);
        break;

    case DSP_PROC_NEW_FORMAT:
        retval = crossfeed_new_format(this, dsp,
                                      (struct sample_format *)value);
        break;
    }

    return retval;
}

/* Database entry */
DSP_PROC_DB_ENTRY(
    CROSSFEED,
    crossfeed_configure);
