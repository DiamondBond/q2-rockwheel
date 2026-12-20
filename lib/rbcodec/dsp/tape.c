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
#include "rbcodecconfig.h"
#include "platform.h"
#include "fixedpoint.h"
#include "gcc_extensions.h"
#include "dsp_proc_entry.h"
#include "dsp_filter.h"
#include "dsp_misc.h"
#include "tape.h"
#include "pga.h"
#include "replaygain.h"
#include <stddef.h>
#include <string.h>

/**
 * Tape: the sound of music played from a tape or a record, of a kind (enum
 * tape_kind; the setting is Analog Effect). Each kind is a set of the
 * parts' parameters; nothing of the dry sound is mixed back in, as the
 * moving delay would comb with it into a flanger. The parts, in the order
 * the sound goes through them:
 *
 * 1. The head bump: a resonant high-pass, a biquad as the EQ's, which lifts
 *    the low bass a little above its corner and rolls off what is below.
 *    Its b coefficients carry the kind's trim, the level into the tape. A
 *    record's is the phono stage's rumble filter instead, with no lift: a
 *    one-pole high-pass (tape_rumble()).
 * 2. Wow and flutter: the sound read from a delay line at a time that moves,
 *    a few tenths of a ms to a few ms back, interpolated linearly between
 *    the two frames around it: a slow sine (wow), a faster one (flutter)
 *    and a slow random glide (the speed's drift), worked out every
 *    TAPE_STEP frames and followed linearly in between. Both channels move
 *    together, as on a tape. A record's wow is its turn, 0.56 Hz at
 *    33 1/3 rpm, off centre. The linear read is a little duller than a
 *    cubic one in the top octave, under the loss that follows.
 * 3. Hiss: noise, high-passed, of each channel its own. A record's surface
 *    noise is the same noise and high-pass, then the RIAA playback's
 *    de-emphasis, one pole at 2122 Hz, over it and over the ticks: sparse,
 *    soft, at random times (tape_tick()), each in both channels, of a size
 *    between two set and mostly soft. They are made in the groove, so
 *    unlike the music they go through the de-emphasis, which rounds them.
 * 3a. A record's side, (L - R)/2: its crosstalk, the side lower, and the
 *    cut's mono bass (a one-pole high-pass): the mid passes as it is
 *    (tape_side()).
 * 4. The playback loss: a low-pass biquad, its coefficients to 15 bits;
 *    for a record, the cartridge's and the inner grooves' gentle top.
 * 5. The saturation: tanh above a knee, the samples below it untouched,
 *    never past the kind's ceiling, and with no input it gives 0: no DC.
 *
 * The music plays on without a break: the line is read at a delay that
 * only ever glides, and nothing in the stage mutes or fades it. A tick
 * adds to the sound and takes nothing from it.
 *
 * The curve is last, so the output is never over the ceiling, whatever
 * comes in. On a tape the loss comes after the saturation; here a low-pass
 * after it would ring past the ceiling at a loud edge, Reel's by up to a
 * third, near the top of the band.
 *
 * Level: the pre-gain amp cuts everything by the kind's precut while Tape
 * is on (PGA_TAPE_PRECUT), and the analog volume makes it up
 * (dsp_tape_precut()), as for Surround. The precut so sets how hard the
 * music drives the curve: the less it is, the more loud passages
 * saturate, quiet ones passing as before. It may be less than the head
 * bump's peak, the bass then driving the curve a little harder: the line
 * holds twice full scale and the curve brings any of it under the
 * ceiling. An EQ after Tape gets no more than full scale, and its precut
 * keeps its boosts from clipping as it did.
 *
 * After a flush (a skip, a seek, a stop and so the start after it, a new
 * output rate, the stage coming on or a new kind) the input rises over
 * TAPE_RAMP frames, so that the line and the filters start from silence
 * without a step. A track following another on its own, gapless or
 * crossfaded, is no flush: the stage goes on from the last, as the other
 * stages do.
 *
 * The rest (dsp_tape_rest(), while Cover Flow is open): the stage leaves the
 * music as it comes, at the cost of a test a pass, its precut and the
 * analog volume's makeup kept, so that the level never moves and nothing
 * waits for the seconds in the PCM buffer to be heard. Into it the delay
 * glides to none first, at most TAPE_GLIDE a frame, the speed off by 0.2%
 * as in a slow wow; at no delay the tape and the music as it came are in
 * step, and a crossfade of TAPE_FADE frames, 46 ms, goes from the one to
 * the other, the hiss and the ticks fading with it. Out of it, the filters
 * as if they had let the music through (tape_wake(), as the EQ's
 * eq_warm()), the crossfade back at no delay, and the delay's glide up to
 * the wobble's, which it follows from there. Asked the other way meanwhile,
 * it turns round where it is. A flush while it rests leaves it resting:
 * the music after it comes as it is, from its start.
 *
 * The work, for ARM7's few registers: up to TAPE_CHUNK frames at a time,
 * the control steps planned first (tape_plan()), and a record's tick if one
 * falls in them, then each channel's own pass through the line
 * (tape_read()) and the hiss or the surface noise (tape_hiss(),
 * tape_surface()), a record's pass over the side (tape_side()), the loss
 * over both (tape_loss()), and each channel's pass through the curve
 * (tape_shape()), each pass with its state in registers. On ARM each pass
 * is tape_arm.S's, the same to the bit as its C here.
 *
 * Memory: the line is static, 2 KB, taken for good as Surround's is, so
 * that Tape comes on and changes as music plays with nothing allocated
 * (the owner's exception of 2026-12-02, extended to Tape). Its state is in
 * one struct and the line in a buffer of its own, both on cache lines of
 * their own, so that the stage could run on the other core with the rest
 * of the DSP. A record's parts need no more than their values and states
 * in that struct.
 */

#define TAPE_LINE_BITS  8
#define TAPE_LINE       (1 << TAPE_LINE_BITS) /* frames, 5.3 ms at 48 kHz */
#define TAPE_STEP_BITS  5
#define TAPE_STEP       (1 << TAPE_STEP_BITS) /* frames a control step */
#define TAPE_RAMP_BITS  8
#define TAPE_RAMP       (1 << TAPE_RAMP_BITS) /* frames, 5.8 ms at 44.1 */
#define TAPE_CHUNK      128                   /* frames planned at once */
#define TAPE_FADE_SHIFT 11
#define TAPE_FADE       (1 << TAPE_FADE_SHIFT) /* frames of the rest's
                                                  crossfade, 46 ms at 44.1 */
/* the delay's most a frame under the rest's glide, Q16: the speed off by
   0.2%, about twice a cassette's wow */
#define TAPE_GLIDE      ((1 << 16) / 500)

/* Where the stage is with the rest (dsp_tape_rest()) */
enum tape_phase
{
    TAPE_PLAYS,  /* the tape as set */
    TAPE_GLIDES, /* the tape, its delay gliding: to none as the rest is
                    asked, up to the wobble's as it ends (tape_glide()) */
    TAPE_FADES,  /* at no delay, the crossfade with the music as it came,
                   one way or the other (tape_crossfade()) */
    TAPE_RESTS,  /* the music as it came */
};

/* Q28: 1.0 is full scale. The line holds up to twice that */
#define TAPE_ONE        (1 << 28)
#define TAPE_LIMIT      (2 * TAPE_ONE - 1)

/* Each kind's parts. Rates and times are in Hz and ms, worked out for the
   output rate as it is set (tape_update()) */
static const struct tape_kind_params
{
    int precut;      /* hundredths of a dB, a whole dB: the less, the
                        harder the music drives the curve */
    int trim;        /* hundredths of a dB, the level into the tape */
    int bump_hz;     /* the head bump's high-pass: corner */
    int bump_q;      /* and Q, hundredths; 0 for one pole, a record's
                        rumble filter, without the lift and the trim */
    int loss_hz;     /* the playback loss's low-pass: corner */
    int loss_q;      /* and Q, hundredths */
    int ceiling;     /* the curve's, thousandths of full scale */
    int knee;        /* its linear part, thousandths of the ceiling */
    int wow_ppm;     /* wow: the speed's peak deviation, millionths */
    int wow_chz;     /* and its rate, hundredths of a Hz */
    int flutter_ppm; /* flutter: the same */
    int flutter_chz;
    int drift_us;    /* drift: the delay's peak excursion, us, 0 for none */
    int drift_ms;    /* the glide's time constant, never 0, and the mean */
    int drift_hold_ms; /* time between its random targets */
    int hiss_db;     /* hiss: RMS into the loss, which takes 2 to 9 dB of
                        it, hundredths of a dB of full scale after the
                        makeup */
    int hiss_hz;     /* its high-pass's corner */
    /* a record's, 0 for a tape's: */
    int surface_hz;  /* the de-emphasis over the hiss's noise, which makes
                        it the surface noise, and over the ticks */
    int tick_ms;     /* the ticks: the mean time between them, 0 for none */
    int tick_db;     /* the loudest's peak and the softest's, after the */
    int tick_soft_db;/* de-emphasis, hundredths of a dB as hiss_db */
    int side_lo_hz;  /* the side's high-pass corner, the cut's mono bass;
                        0: the stereo passes as it came */
    int side_level;  /* and its level, thousandths, under 1000 */
} tape_kinds[TAPE_NUM_KINDS] =
{
    /* design.md section 2 gives each value's reason, but for the hiss and
       a record's surface noise. Reel's hiss and the surface noise are
       each 3 dB under their level there: the owner's choice (2026-12-10),
       as an EQ that lifts the highs lifts them too, the way an
       amplifier's does a deck's hiss. Then he asked (2026-12-11) for
       Worn's hiss to be what Cassette's was and for Cassette's to be a
       little above Reel's. As heard, A-weighted out of the loss, Worn's
       is now -65.4 dBFS, Cassette's -76.2 and Reel's -78.2. Their hiss_db,
       the levels into the loss, differ more than that: Worn's loss takes
       more of its hiss than Cassette's, and Cassette's more than Reel's,
       whose hiss reaches the highs, where the ear hears less. And a
       record's rumble filter is one pole at 14 Hz, its side without the
       crosstalk's low-pass: they cost less, and he heard no difference
       (2026-12-10).
       A kind's character is in 2 to 10 kHz and in the bass, where it is
       heard at once; the speed's wobble is slow and small, never a
       stutter */
    [TAPE_CASSETTE] =
    {
        .precut = 200, .trim = 0,
        .bump_hz = 40, .bump_q = 120,
        .loss_hz = 9500, .loss_q = 55,
        .ceiling = 950, .knee = 250,
        .wow_ppm = 1000, .wow_chz = 70,
        .flutter_ppm = 400, .flutter_chz = 650,
        .drift_us = 100, .drift_ms = 800, .drift_hold_ms = 2000,
        .hiss_db = -7080, .hiss_hz = 1500,
    },
    [TAPE_REEL] =
    {
        .precut = 200, .trim = 0,
        .bump_hz = 52, .bump_q = 140,
        .loss_hz = 15000, .loss_q = 65,
        .ceiling = 960, .knee = 300,
        .wow_ppm = 300, .wow_chz = 55,
        .flutter_ppm = 150, .flutter_chz = 950,
        .drift_us = 30, .drift_ms = 800, .drift_hold_ms = 2000,
        .hiss_db = -7500, .hiss_hz = 1000,
    },
    [TAPE_WORN] =
    {
        .precut = 100, .trim = 0,
        .bump_hz = 50, .bump_q = 100,
        .loss_hz = 6000, .loss_q = 50,
        .ceiling = 920, .knee = 80,
        .wow_ppm = 1200, .wow_chz = 45,
        .flutter_ppm = 300, .flutter_chz = 700,
        .drift_us = 0, .drift_ms = 800, .drift_hold_ms = 2000,
        .hiss_db = -5740, .hiss_hz = 1500,
    },
    /* a good record on a good turntable: its character is the surface
       noise and the ticks on quiet music, and on any a narrower stereo
       with the bass in the middle and a gentle top (design.md section 10) */
    [TAPE_VINYL] =
    {
        .precut = 200, .trim = 0,
        .bump_hz = 14, .bump_q = 0,
        .loss_hz = 12500, .loss_q = 60,
        .ceiling = 960, .knee = 350,
        .wow_ppm = 700, .wow_chz = 56,
        .flutter_ppm = 0, .flutter_chz = 100,
        .drift_us = 0, .drift_ms = 800, .drift_hold_ms = 2000,
        .hiss_db = -6100, .hiss_hz = 250,
        .surface_hz = 2122,
        .tick_ms = 700, .tick_db = -3800, .tick_soft_db = -5400,
        .side_lo_hz = 80, .side_level = 820,
    },
};

/* tanh(v) at v = 0, 1/64, ... 4, and 4 again so that a read at 4 needs no
   test, Q24 (ref/gen_table.py); tape_arm.S reads it too */
const int32_t tape_curve[258] =
{
    0, 262123, 524117, 785857, 1047213, 1308060, 1568272, 1827726,
    2086297, 2343866, 2600313, 2855521, 3109375, 3361763, 3612577, 3861708,
    4109053, 4354513, 4597990, 4839392, 5078627, 5315609, 5550257, 5782492,
    6012239, 6239428, 6463992, 6685869, 6905000, 7121330, 7334811, 7545394,
    7753039, 7957707, 8159364, 8357980, 8553528, 8745985, 8935332, 9121554,
    9304639, 9484579, 9661368, 9835004, 10005488, 10172825, 10337020, 10498085,
    10656031, 10810873, 10962629, 11111317, 11256960, 11399580, 11539205, 11675860,
    11809576, 11940383, 12068313, 12193399, 12315676, 12435181, 12551949, 12666019,
    12777430, 12886220, 12992430, 13096101, 13197274, 13295990, 13392291, 13486220,
    13577819, 13667130, 13754197, 13839061, 13921766, 14002354, 14080867, 14157348,
    14231838, 14304380, 14375014, 14443782, 14510725, 14575883, 14639296, 14701002,
    14761043, 14819454, 14876276, 14931545, 14985298, 15037571, 15088400, 15137821,
    15185868, 15232575, 15277975, 15322101, 15364986, 15406661, 15447157, 15486505,
    15524733, 15561873, 15597951, 15632996, 15667035, 15700095, 15732202, 15763383,
    15793661, 15823061, 15851608, 15879323, 15906232, 15932354, 15957713, 15982329,
    16006223, 16029416, 16051926, 16073773, 16094975, 16115552, 16135520, 16154897,
    16173699, 16191943, 16209646, 16226822, 16243486, 16259654, 16275339, 16290557,
    16305319, 16319640, 16333532, 16347007, 16360079, 16372758, 16385057, 16396985,
    16408555, 16419777, 16430661, 16441216, 16451454, 16461382, 16471010, 16480348,
    16489403, 16498185, 16506700, 16514958, 16522966, 16530731, 16538261, 16545562,
    16552641, 16559506, 16566162, 16572616, 16578873, 16584941, 16590824, 16596527,
    16602058, 16607419, 16612618, 16617658, 16622544, 16627282, 16631875, 16636328,
    16640645, 16644830, 16648888, 16652821, 16656635, 16660332, 16663916, 16667390,
    16670758, 16674024, 16677189, 16680258, 16683232, 16686116, 16688912, 16691622,
    16694249, 16696795, 16699264, 16701657, 16703976, 16706225, 16708404, 16710517,
    16712566, 16714551, 16716475, 16718341, 16720149, 16721902, 16723601, 16725248,
    16726845, 16728392, 16729892, 16731346, 16732756, 16734122, 16735446, 16736730,
    16737974, 16739180, 16740349, 16741482, 16742580, 16743645, 16744677, 16745677,
    16746646, 16747586, 16748497, 16749380, 16750235, 16751065, 16751869, 16752648,
    16753403, 16754136, 16754845, 16755533, 16756200, 16756846, 16757472, 16758079,
    16758668, 16759238, 16759791, 16760327, 16760846, 16761350, 16761838, 16762311,
    16762769, 16763213, 16763644, 16764061, 16764466, 16764858, 16765238, 16765606,
    16765964, 16765964,
};

/* The last frames that came in, after the head bump, each channel's: Q26,
   so that the read's sums fit */
static int32_t tape_line[2][TAPE_LINE] CACHEALIGN_ATTR;

/* A run of frames in one control step: the delay (Q16 frames) before its
   first frame, and its step a frame */
struct tape_run
{
    int32_t delay, ddelay;
    int frames;
};

/* The stage's state: all of it here, and the line, so that it could be
   moved whole to the other core (CACHEALIGN: its size a multiple of the
   line) */
struct tape_state
{
    struct dsp_filter bump;     /* head bump, in the samples' format, or a
                                   record's rumble filter */
    struct dsp_filter loss;     /* playback loss, Q28: its states */
    int32_t loss_k[3];          /* and its b0, a1, a2, Q15 */
    /* the curve, Q28: the knee, the width above it, 2^54/width, in a row
       for tape_arm.S */
    int32_t knee, width, inv_width;
    /* the delay, Q16 frames: as now, its step a frame, the centre */
    int32_t delay, ddelay, centre;
    int32_t wow_amp, flutter_amp, drift_amp; /* Q16 frames at full swing */
    uint32_t wow_phase, wow_inc, flutter_phase, flutter_inc;
    int32_t drift1, drift2, drift_target, drift_a; /* Q28, a Q15 */
    int drift_left, drift_hold;  /* control steps */
    int step_left;               /* frames to the next control step */
    unsigned int wpos;           /* where the next frame goes in the line */
    uint32_t rng;                /* the drift's */
    /* hiss: each channel's noise, its generator and the high-pass's last
       output and input, and a record's surface noise's de-emphasis' last
       output (Q28); the high-pass's coefficient, the level and the
       de-emphasis' coefficient (Q31), in a row for tape_arm.S */
    struct tape_noise
    {
        uint32_t rng;
        int32_t h, n, l;
    } noise[2];
    int32_t hiss_a, hiss_amp, surface_b;
    /* a record's: whether it has the surface noise, the side and the rumble
       filter; the ticks: their generator, the frames to the next from this
       chunk's start, their mean apart (0 for none), where in this chunk
       one is (-1 for none) and its step to the de-emphasis' state in each
       channel, the softest's and the span to the loudest's (Q28); the
       side's high-pass coefficient, and it times the side's level (Q31),
       its last input and output (Q28) */
    bool surface, side, rumble;
    uint32_t tick_rng;
    int tick_left, tick_hold, tick_at;
    int32_t tick[2], tick_soft, tick_span;
    int32_t side_ha, side_hg;
    int32_t side_x, side_hp;
    struct tape_run runs[TAPE_CHUNK / TAPE_STEP + 2]; /* tape_plan()'s */
    int ramp;                   /* frames of the ramp done */
    unsigned int fout;          /* the output rate the values are for */
    unsigned int channels;      /* the last format's, 0 before one */
    /* the rest: enum tape_phase, the crossfade's part of the tape (of
       TAPE_FADE) and the chunk of the music as it came, which it mixes
       with */
    int phase;
    int wet;
    int32_t dry[2][TAPE_CHUNK];
} CACHEALIGN_ATTR;

static struct tape_state tape_state;

#if defined(CPU_ARM) && !defined(CPU_ARM_MICRO)
#define TAPE_ARM
/* tape_arm.S: each pass the same to the bit as its C here */
void tape_bump_arm(struct dsp_filter *f, int32_t * const buf[], int count,
                   unsigned int channels);
unsigned int tape_read_arm(int32_t *x, int32_t *line,
                           const struct tape_run *runs, int nruns,
                           unsigned int w, int sh);
void tape_hiss_arm(int32_t *x, int32_t *end, struct tape_noise *nz,
                   const int32_t *k);
void tape_surface_arm(int32_t *x, int32_t *end, struct tape_noise *nz,
                      const int32_t *k);
void tape_side_arm(int32_t *l, int32_t *r, int n, int32_t *k);
void tape_rumble_arm(struct dsp_filter *f, int32_t * const buf[], int count,
                     unsigned int channels);
void tape_loss_arm(struct dsp_filter *f, int32_t * const buf[], int count,
                   unsigned int channels, const int32_t *k);
void tape_shape_arm(int32_t *x, int32_t *end, const int32_t *k, int sh);
/* what tape_arm.S takes as in a row */
_Static_assert(offsetof(struct tape_state, hiss_amp) ==
               offsetof(struct tape_state, hiss_a) + 4, "tape_arm.S");
_Static_assert(offsetof(struct tape_state, surface_b) ==
               offsetof(struct tape_state, hiss_a) + 8, "tape_arm.S");
_Static_assert(offsetof(struct tape_noise, l) == 12, "tape_arm.S");
_Static_assert(offsetof(struct tape_state, side_hp) ==
               offsetof(struct tape_state, side_ha) + 12, "tape_arm.S");
_Static_assert(offsetof(struct tape_state, inv_width) ==
               offsetof(struct tape_state, knee) + 8, "tape_arm.S");
_Static_assert(offsetof(struct dsp_filter, history) == 0x14, "tape_arm.S");
_Static_assert(offsetof(struct dsp_filter, frac) == 0x38, "tape_arm.S");
#endif

/* The head bump's high-pass over count frames of buf: filter_process(), or
   on ARM the same sums on fewer multiplies, which its coefficients allow
   (tape_biquad()) */
static inline void tape_bump(struct dsp_filter *f, int32_t * const buf[],
                             int count, unsigned int channels)
{
#ifdef TAPE_ARM
    tape_bump_arm(f, buf, count, channels);
#else
    filter_process(f, buf, count, channels);
#endif
}

/* A record's rumble filter over count frames of buf, in the samples'
   format: the one-pole high-pass y = a*(y + x - xp), a in coefs[0] (Q30),
   each channel's last input and output in its history[0] and [2] */
static inline void tape_rumble(struct dsp_filter *f, int32_t * const buf[],
                               int count, unsigned int channels)
{
#ifdef TAPE_ARM
    tape_rumble_arm(f, buf, count, channels);
#else
    const int64_t a = f->coefs[0];
    for (unsigned int ch = 0; ch < channels; ch++)
    {
        int32_t xp = f->history[ch][0], y = f->history[ch][2];
        int32_t *x = buf[ch];
        for (int i = 0; i < count; i++)
        {
            const int32_t x0 = x[i];
            y = (int32_t)((((int64_t)y + x0 - xp) * a) >> 30);
            xp = x0;
            x[i] = y;
        }
        f->history[ch][0] = xp;
        f->history[ch][2] = y;
    }
#endif
}

static int tape_kind = TAPE_OFF;
/* the rest asked (dsp_tape_rest()), which the processing follows */
static bool tape_rest;

/* xorshift32: the next of *rng */
static inline uint32_t tape_rand(uint32_t *rng)
{
    uint32_t x = *rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *rng = x;
    return x;
}

/* sin(2*pi*phase/2^32), Q15: a parabola corrected once, within 0.1% */
static int32_t tape_sin(uint32_t phase)
{
    int32_t x = (int32_t)phase >> 16;           /* -1..1, Q15 */
    int32_t ax = x < 0 ? -x : x;
    int32_t y = (x * (32768 - ax)) >> 13;       /* 4x(1 - |x|) */
    int32_t ay = y < 0 ? -y : y;
    return y + ((((y * ay) >> 15) - y) * 7373 >> 15); /* + 0.225(y|y| - y) */
}

/* exp(-x) for 0 <= x, both Q16, to well within what the values need */
static int32_t tape_exp_neg(int32_t x)
{
    return fp16_exp(-x);
}

/* A biquad's coefficients c as the EQ's (s3.28, a's negated, for a shift of
   4), from the bilinear transform with the cutoff prewarped: a low-pass or a
   high-pass of this Q (hundredths) at hz, its b's times gain (Q24). The
   cutoff at most 0.45 of the rate, so that one above it at a low rate
   stays a filter (a 22 kHz podcast's) */
static void tape_biquad(int32_t *c, bool high, unsigned int hz,
                        unsigned int q, int32_t gain, unsigned int fout)
{
    hz = MIN(hz, fout * 45 / 100);
    long cs;
    /* sin and cos of w0 = 2*pi*hz/fout, s0.31 */
    const long sn = fp_sincos(fp_div(hz, fout, 32), &cs);
    const int64_t alpha = ((int64_t)sn * 100) / (2 * q);  /* s0.31 */
    const int64_t a0 = (1ll << 31) + alpha;               /* s1.31 */
    /* (1 -+ cos)/2 */
    const int64_t bh = high ? ((1ll << 31) + cs) / 2 : ((1ll << 31) - cs) / 2;
    /* b0 = bh/a0, as s3.28, times gain */
    const int64_t b0 = ((bh << 28) / a0) * gain >> 24;
    c[0] = b0;
    c[1] = high ? -2 * b0 : 2 * b0;
    c[2] = b0;
    c[3] = ((int64_t)cs << 29) / a0;                      /* 2 cos/a0 */
    c[4] = -((((1ll << 31) - alpha) << 28) / a0);         /* -(1-alpha)/a0 */
}

/* The kind's values for the output rate */
static void tape_update(struct tape_state *st, unsigned int fout)
{
    const struct tape_kind_params *k = &tape_kinds[tape_kind];
    const int64_t fs = fout;

    st->fout = fout;
    if (tape_kind == TAPE_OFF)
        return; /* none of the values, the stage being off */

    st->rumble = k->bump_q == 0;
    if (st->rumble)
        /* exp(-2*pi*f/fs), Q30 */
        st->bump.coefs[0] = tape_exp_neg(((int64_t)k->bump_hz << 16) * 6283 /
                                         (1000 * fs)) << 14;
    else
        tape_biquad(st->bump.coefs, true, k->bump_hz, k->bump_q,
                    get_replaygain_int(k->trim), fout);
    st->bump.shift = 4;
    st->bump.peak = 0;
    /* the loss to 15 bits, rounded: its corner and Q as they were to well
       under a hundredth of a dB in the band (tape_loss()) */
    tape_biquad(st->loss.coefs, false, k->loss_hz, k->loss_q, 1 << 24, fout);
    for (int i = 0; i < 3; i++)
        st->loss_k[i] = (st->loss.coefs[i ? i + 2 : 0] + (1 << 12)) >> 13;

    /* the curve */
    const int32_t ceiling = (int64_t)TAPE_ONE * k->ceiling / 1000;
    st->knee = (int64_t)ceiling * k->knee / 1000;
    st->width = ceiling - st->knee;
    st->inv_width = (1ll << 54) / st->width;


    /* the delay: peak excursions in frames, Q16 */
    st->wow_amp = (int64_t)k->wow_ppm * fs * 6553600 / (6283185ll * k->wow_chz);
    st->flutter_amp = (int64_t)k->flutter_ppm * fs * 6553600 /
                      (6283185ll * k->flutter_chz);
    st->drift_amp = (int64_t)k->drift_us * fs * 65536 / 1000000;
    st->centre = st->wow_amp + st->flutter_amp + st->drift_amp + (4 << 16);
    st->wow_inc = ((uint64_t)k->wow_chz << (32 + TAPE_STEP_BITS)) / (100 * fs);
    st->flutter_inc = ((uint64_t)k->flutter_chz << (32 + TAPE_STEP_BITS)) /
                      (100 * fs);
    /* the glide's coefficient a step, 1 - exp(-T/tau), Q15 */
    st->drift_a = 32768 - (tape_exp_neg((TAPE_STEP * 65536000ll) /
                                        (k->drift_ms * fs)) >> 1);
    st->drift_hold = (int64_t)k->drift_hold_ms * fs / (1000 * TAPE_STEP);

    /* hiss: white noise of RMS 2^26/sqrt(3) (Q28) through the high-pass,
       whose noise gain is a*sqrt(2/(1 + a)); its level into the loss is
       of the sound after the makeup, so cut by the precut here.
       get_replaygain_int() holds -48..17 dB, and 48.16 dB is 2^8 */
    const int32_t a = tape_exp_neg(((int64_t)k->hiss_hz << 16) * 6283 /
                                   (1000 * fs));         /* Q16 */
    st->hiss_a = (int64_t)a << 15;                       /* Q31 */
    const int32_t gain = ((int64_t)a *
                          fp_sqrt((2ll << 32) / (65536 + a), 16)) >> 16;
    const int64_t level = (int64_t)get_replaygain_int(k->hiss_db + 4816) *
                          get_replaygain_int(-k->precut) >> 24; /* Q32 */
    /* Q31 of level/(RMS*gain), as 2^28 is full scale: 2*sqrt(3)/gain */
    st->hiss_amp = level * 227023 / gain;

    /* a record's surface noise: the de-emphasis' coefficient,
       1 - exp(-2*pi*f/fs) */
    st->surface = k->surface_hz != 0;
    st->surface_b = st->surface ?
        (65536 - tape_exp_neg(((int64_t)k->surface_hz << 16) * 6283 /
                              (1000 * fs))) << 15 : 0;
    /* its ticks: at least four chunks apart, so that a chunk has one at
       most; their peaks after the de-emphasis, as the hiss's level, so
       its state's step before the tick's frame 1/(1 - b) of them */
    st->tick_hold = 0;
    if (st->surface && k->tick_ms)
    {
        st->tick_hold = MAX((int64_t)k->tick_ms * fs / 1000, 4 * TAPE_CHUNK);
        const int64_t loud = (int64_t)get_replaygain_int(k->tick_db + 4816) *
                             get_replaygain_int(-k->precut) >> 24; /* Q32 */
        const int64_t soft = (int64_t)get_replaygain_int(k->tick_soft_db +
                                                         4816) *
                             get_replaygain_int(-k->precut) >> 24;
        const int64_t one_b = (1ll << 31) - st->surface_b;
        st->tick_soft = ((soft >> 4) << 31) / one_b;          /* Q28 */
        st->tick_span = (((loud - soft) >> 4) << 31) / one_b;
    }

    /* a record's side: the high-pass' exp(-2*pi*f/fs); the level */
    st->side = k->side_lo_hz != 0;
    if (st->side)
    {
        st->side_ha = (int64_t)tape_exp_neg(((int64_t)k->side_lo_hz << 16) *
                                            6283 / (1000 * fs)) << 15;
        /* the high-pass' coefficient times the level, so that the
           high-pass gives the side at its level at once */
        st->side_hg = (int64_t)st->side_ha * k->side_level / 1000;
    }
}

/* The frames from a record's tick to the next: a quarter to one and three
   quarters of their mean, so at least four chunks */
static int tape_tick_gap(struct tape_state *st)
{
    return st->tick_hold / 4 +
        (int)(((uint64_t)(tape_rand(&st->tick_rng) >> 16) *
               (st->tick_hold * 3 / 2 + 1)) >> 16);
}

/* A record's tick, now: its step to the de-emphasis' state in each
   channel, and the time to the next. Its size is the softest's and the
   span to the loudest's times u^3 for u even in 0..1, so most are soft;
   either way, as a speck pushes the stylus; in both channels, the other
   at 0.3 to 1 of the louder, either one, so that it sits anywhere across
   the stereo */
static void tape_tick(struct tape_state *st)
{
    const uint32_t r1 = tape_rand(&st->tick_rng);
    const uint32_t r2 = tape_rand(&st->tick_rng);
    const uint32_t u = r1 >> 16;                         /* Q16 */
    const uint32_t u3 = (((u * u) >> 16) * u) >> 16;
    int32_t a = st->tick_soft +
                (int32_t)(((int64_t)st->tick_span * u3) >> 16);
    if (r2 & 0x80000000)
        a = -a;
    const int32_t k = 9830 + (int32_t)((((r2 >> 16) & 0x3fff) * 22938) >> 14);
    const int32_t b = ((int64_t)a * k) >> 15;              /* k Q15 */
    const bool left = r2 & 0x40000000;
    st->tick[0] = left ? a : b;
    st->tick[1] = left ? b : a;
    st->tick_left += tape_tick_gap(st);
}

/* Discard the sample histories: the line and the filters from silence, and
   the input to rise again; or at rest, while it's asked: the music after the
   flush as it comes */
static void tape_flush(struct tape_state *st)
{
    filter_flush(&st->bump);
    filter_flush(&st->loss);
    memset(tape_line, 0, sizeof (tape_line));
    for (int ch = 0; ch < 2; ch++)
        st->noise[ch].h = st->noise[ch].n = st->noise[ch].l = 0;
    st->side_x = st->side_hp = 0;
    st->delay = st->centre;
    st->ddelay = 0;
    st->drift1 = st->drift2 = st->drift_target = 0;
    st->drift_left = 0;
    st->wow_phase = st->flutter_phase = 0;
    st->step_left = 0;
    st->wpos = 0;
    st->ramp = 0;
    /* the noise and the drift the same from every flush:
       the same input gives the same output (ref/tape_model.py) */
    st->rng = 0x12345678;
    st->noise[0].rng = 0x2545f491;
    st->noise[1].rng = 0x9e3779b9;
    st->tick_rng = 0x6a09e667;
    st->tick_left = st->tick_hold ? tape_tick_gap(st) : 0;
    st->tick_at = -1;
    st->phase = tape_rest ? TAPE_RESTS : TAPE_PLAYS;
    st->wet = tape_rest ? 0 : TAPE_FADE;
}

/* Mono, then stereo with no flush between (a track that follows on its
   own): the right channel goes on from the left's state, the sound both
   sides played, rather than from what it held before the mono */
static void tape_mono_to_stereo(struct tape_state *st)
{
    memcpy(st->bump.history[1], st->bump.history[0],
           sizeof (st->bump.history[0]));
    st->bump.frac[1] = st->bump.frac[0];
    memcpy(st->loss.history[1], st->loss.history[0],
           sizeof (st->loss.history[0]));
    st->loss.frac[1] = st->loss.frac[0];
    memcpy(tape_line[1], tape_line[0], sizeof (tape_line[0]));
    st->noise[1].h = st->noise[0].h;
    st->noise[1].n = st->noise[0].n;
    st->noise[1].l = st->noise[0].l;
    /* mono has no side */
    st->side_x = st->side_hp = 0;
}

/* The delay's step a frame under the rest's glide, given the wobble's
   target: at most TAPE_GLIDE, towards none while the rest is asked, where it
   stays, under TAPE_STEP of Q16 (tape_rest_pass() takes it from there);
   else towards the target, which the steps follow as ever from the one that
   reaches it. Rounded towards none, so never past either, nor under none */
static int32_t tape_glide(struct tape_state *st, int32_t target)
{
    const int32_t d = (tape_rest ? 0 : target) - st->delay;
    if (d > (TAPE_GLIDE << TAPE_STEP_BITS))
        return TAPE_GLIDE;
    if (d < -(TAPE_GLIDE << TAPE_STEP_BITS))
        return -TAPE_GLIDE;
    if (!tape_rest)
        st->phase = TAPE_PLAYS;
    return d >= 0 ? d >> TAPE_STEP_BITS : -(-d >> TAPE_STEP_BITS);
}

/* The next control step: where the delay goes over the next TAPE_STEP
   frames */
static void tape_control(struct tape_state *st)
{
    st->wow_phase += st->wow_inc;
    st->flutter_phase += st->flutter_inc;

    if (--st->drift_left <= 0)
    {
        /* a new target, -1..1, held half to one and a half times the mean */
        st->drift_target = (int32_t)tape_rand(&st->rng) >> 3;
        st->drift_left = st->drift_hold / 2 +
            (int)(((uint64_t)(tape_rand(&st->rng) >> 16) *
                   (st->drift_hold + 1)) >> 16);
    }
    st->drift1 += (int32_t)(((int64_t)(st->drift_target - st->drift1) *
                             st->drift_a) >> 15);
    st->drift2 += (int32_t)(((int64_t)(st->drift1 - st->drift2) *
                             st->drift_a) >> 15);

    const int32_t target = st->centre
        + (int32_t)(((int64_t)st->wow_amp * tape_sin(st->wow_phase)) >> 15)
        + (int32_t)(((int64_t)st->flutter_amp * tape_sin(st->flutter_phase)) >> 15)
        + (int32_t)(((int64_t)st->drift_amp * st->drift2) >> 28);
    if (UNLIKELY(st->phase == TAPE_GLIDES))
        st->ddelay = tape_glide(st, target);
    else
        st->ddelay = (target - st->delay) >> TAPE_STEP_BITS;
}

/* The input rising from silence after a flush */
static void tape_ramp(struct tape_state *st, struct dsp_buffer *buf,
                      unsigned int channels)
{
    const int n = MIN(buf->remcount, TAPE_RAMP - st->ramp);
    for (unsigned int ch = 0; ch < channels; ch++)
    {
        int32_t *x = buf->p32[ch];
        for (int i = 0; i < n; i++)
            x[i] = ((int64_t)x[i] * (st->ramp + i)) >> TAPE_RAMP_BITS;
    }
    st->ramp += n;
}

/* The next n frames' control steps, as runs in st->runs: their number */
static int tape_plan(struct tape_state *st, int n)
{
    int k = 0;
    while (n > 0)
    {
        if (st->step_left == 0)
        {
            tape_control(st);
            st->step_left = TAPE_STEP;
        }
        const int m = MIN(n, st->step_left);
        struct tape_run *r = &st->runs[k++];
        r->delay = st->delay;
        r->ddelay = st->ddelay;
        r->frames = m;
        st->delay += m * st->ddelay;
        st->step_left -= m;
        n -= m;
    }
    return k;
}

/* One channel's frames into the line and read back from it at the delay:
   the runs' frames of x in place, from the samples' format (sh bits of
   fraction over Q28's) to Q28. Returns where the line goes on. Inlined
   twice, with sh 0 (MP3, FLAC, WAV, ALAC) and any, for the registers; the
   hiss or the surface noise a pass of its own, for the same reason */
static FORCE_INLINE unsigned int tape_read(struct tape_state *st, int ch,
                                           int32_t *x, int nruns, int sh)
{
    int32_t * const line = tape_line[ch];
    unsigned int w = st->wpos;

    for (int k = 0; k < nruns; k++)
    {
        const struct tape_run *r = &st->runs[k];
        /* where the first frame reads: w less the delay at that frame, Q16;
           a frame on less the delay's step each frame after */
        uint32_t pos = (w << 16) - r->delay - r->ddelay;
        const uint32_t step = (1 << 16) - r->ddelay;

        for (int i = r->frames; i > 0; i--)
        {
            int32_t v = *x;
            /* to Q28, at most twice full scale */
            if (sh >= 0)
                v >>= sh;
            else if (v > (TAPE_LIMIT >> -sh))
                v = TAPE_LIMIT;
            else if (v < -(TAPE_LIMIT >> -sh))
                v = -TAPE_LIMIT;
            else
                v <<= -sh;
            if (v > TAPE_LIMIT)
                v = TAPE_LIMIT;
            else if (v < -TAPE_LIMIT)
                v = -TAPE_LIMIT;
            line[w] = v >> 2;
            w = (w + 1) & (TAPE_LINE - 1);

            /* 4 frames back at least, down to the one just put in as the
               rest's glide takes the delay to none; linear, i1 to i1 + 1 */
            const uint32_t p = pos & ((TAPE_LINE << 16) - 1);
            pos += step;
            const unsigned int i1 = p >> 16;
            const int32_t t = p & 0xffff;                /* Q16 */
            const int32_t y1 = line[i1];
            const int32_t y2 = line[(i1 + 1) & (TAPE_LINE - 1)];
            v = y1 + (int32_t)(((int64_t)(y2 - y1) * t) >> 16);
            *x++ = v << 2;
        }
    }

    return w;
}

/* A tape's hiss into one channel's n frames of x, Q28: white noise,
   high-passed by one pole */
static void tape_hiss(struct tape_state *st, int ch, int32_t *x, int n)
{
#ifdef TAPE_ARM
    tape_hiss_arm(x, x + n, &st->noise[ch], &st->hiss_a);
#else
    struct tape_noise *nz = &st->noise[ch];
    uint32_t rng = nz->rng;
    int32_t h = nz->h, np = nz->n;
    const int32_t ha = st->hiss_a, amp = st->hiss_amp;
    for (int32_t * const end = x + n; x < end; x++)
    {
        const int32_t e = (int32_t)tape_rand(&rng) >> 5;
        h = ((int64_t)(h + e - np) * ha) >> 31;
        np = e;
        *x += (int32_t)(((int64_t)h * amp) >> 31);
    }
    nz->rng = rng;
    nz->h = h;
    nz->n = np;
#endif
}

/* A record's surface noise into one channel's frames of x up to end, Q28:
   the hiss's noise and high-pass at its level, through the de-emphasis'
   pole */
static void tape_surface_run(struct tape_state *st, int ch, int32_t *x,
                             int32_t * const end)
{
#ifdef TAPE_ARM
    tape_surface_arm(x, end, &st->noise[ch], &st->hiss_a);
#else
    struct tape_noise *nz = &st->noise[ch];
    uint32_t rng = nz->rng;
    int32_t h = nz->h, np = nz->n;
    int32_t l = nz->l;
    const int32_t ha = st->hiss_a, amp = st->hiss_amp, b = st->surface_b;
    for (; x < end; x++)
    {
        const int32_t e = (int32_t)tape_rand(&rng) >> 5;
        h = ((int64_t)(h + e - np) * ha) >> 31;
        np = e;
        const int32_t v = ((int64_t)h * amp) >> 31;
        l += (int32_t)(((int64_t)(v - l) * b) >> 31);
        *x += l;
    }
    nz->rng = rng;
    nz->h = h;
    nz->n = np;
    nz->l = l;
#endif
}

/* The same over one channel's n frames, with this chunk's tick if it has
   one: the de-emphasis' state raised by the tick's step just before its
   frame, so that its output there rises by the tick's peak and falls away
   from it by the pole */
static void tape_surface(struct tape_state *st, int ch, int32_t *x, int n)
{
    if (st->tick_at >= 0)
    {
        tape_surface_run(st, ch, x, x + st->tick_at);
        st->noise[ch].l += st->tick[ch];
        x += st->tick_at;
        n -= st->tick_at;
    }
    tape_surface_run(st, ch, x, x + n);
}

/* A record's side over n frames of both channels, Q28: the side, half the
   difference, through the mono bass's high-pass, the mid, half the sum, as
   it is. The high-pass takes the side's step a frame, and its second
   coefficient carries the side's level. Whatever comes in, at most 2.5
   full scale from the line's read, the high-pass gives at most twice the
   side and the sums stay in range */
static void tape_side(struct tape_state *st, int32_t *l, int32_t *r, int n)
{
#ifdef TAPE_ARM
    tape_side_arm(l, r, n, &st->side_ha);
#else
    int32_t x = st->side_x, hp = st->side_hp;
    const int32_t ha = st->side_ha, hg = st->side_hg;
    for (int32_t * const end = l + n; l < end; l++, r++)
    {
        const int32_t a = *l >> 1, c = *r >> 1;
        const int32_t d = a - c - x;
        x = a - c;
        hp = (int32_t)(((int64_t)hp * ha) >> 31) +
             (int32_t)(((int64_t)d * hg) >> 31);
        *l = a + c + hp;
        *r = a + c - hp;
    }
    st->side_x = x;
    st->side_hp = hp;
#endif
}

/* The loss over n frames of each channel's buf, Q28: tape_biquad()'s
   low-pass, its b1 = 2*b0 and b2 = b0 exactly, on the 15-bit coefficients
   of loss_k[], its states and the bits below each output in st->loss */
static void tape_loss(struct tape_state *st, int32_t * const buf[], int n,
                      unsigned int channels)
{
#ifdef TAPE_ARM
    tape_loss_arm(&st->loss, buf, n, channels, st->loss_k);
#else
    const int64_t b0 = st->loss_k[0], a1 = st->loss_k[1], a2 = st->loss_k[2];
    for (unsigned int ch = 0; ch < channels; ch++)
    {
        int32_t *h = st->loss.history[ch];
        int32_t x1 = h[0], x2 = h[1], y1 = h[2], y2 = h[3];
        uint32_t frac = st->loss.frac[ch];
        int32_t *x = buf[ch];
        for (int i = 0; i < n; i++)
        {
            const int32_t x0 = x[i];
            const int64_t acc = b0 * ((int64_t)x0 + 2 * (int64_t)x1 + x2) +
                                a1 * y1 + a2 * y2;
            /* the output Q28, the bits below it added up into a carry */
            int32_t y = (int32_t)(acc >> 15);
            const uint32_t f = frac + ((uint32_t)acc << 17);
            y += f < frac;
            frac = f;
            x2 = x1; x1 = x0; y2 = y1; y1 = y;
            x[i] = y;
        }
        h[0] = x1; h[1] = x2; h[2] = y1; h[3] = y2;
        st->loss.frac[ch] = frac;
    }
#endif
}

/* One channel's n frames through the curve: x in place, from Q28 back to
   the samples' format. Inlined as tape_read() */
static FORCE_INLINE void tape_shape(struct tape_state *st, int32_t *x, int n,
                                    int sh)
{
#ifdef TAPE_ARM
    if (sh == 0 || sh == 1)
    {
        tape_shape_arm(x, x + n, &st->knee, sh);
        return;
    }
#endif
    const int32_t knee = st->knee, width = st->width;
    const int32_t inv_width = st->inv_width;

    for (int i = n; i > 0; i--)
    {
        const int32_t u = *x;
        int32_t a = u < 0 ? -u : u;
        if (a > knee)
        {
            /* (a - knee)/width, Q22, at most 4. Unsigned and clamped, so
               that it reads within the table whatever the knee and the
               width hold: a defence only, as no kind is set while this
               runs */
            uint32_t v = ((int64_t)(a - knee) * inv_width) >> 32;
            if (v > (4u << 22))
                v = 4u << 22;
            const int j = v >> 16;
            const int32_t f = (v & 0xffff) >> 3;       /* Q13 */
            const int32_t c = tape_curve[j] +          /* Q24 */
                (((tape_curve[j + 1] - tape_curve[j]) * f) >> 13);
            a = knee + (int32_t)(((int64_t)width * c) >> 24);
        }
        const int32_t y = u < 0 ? -a : a;
        *x++ = sh >= 0 ? y << sh : y >> -sh;
    }
}

/* n frames of each channel's x, after the head bump: into the line and read
   back at the runs' delays (nruns of st->runs, tape_plan()'s or
   tape_still()'s), the hiss or a record's surface noise and its tick, a
   record's side, the loss and the curve. Inlined as tape_read(), in the
   tape's own pass and in the rest's */
static FORCE_INLINE void tape_chunk(struct tape_state *st, int32_t * const x[],
                                    int n, unsigned int channels, int sh,
                                    int nruns)
{
    unsigned int w = st->wpos;

    /* a record's tick, if one falls in these frames */
    st->tick_at = -1;
    if (st->tick_hold)
    {
        if (st->tick_left < n)
        {
            st->tick_at = st->tick_left;
            tape_tick(st);
        }
        st->tick_left -= n;
    }

    for (unsigned int ch = 0; ch < channels; ch++)
    {
#ifdef TAPE_ARM
        if (sh == 0 || sh == 1)
            w = tape_read_arm(x[ch], tape_line[ch], st->runs, nruns,
                              st->wpos, sh);
        else
#else
        if (sh == 0)
            w = tape_read(st, ch, x[ch], nruns, 0);
        else
#endif
            w = tape_read(st, ch, x[ch], nruns, sh);
        if (st->surface)
            tape_surface(st, ch, x[ch], n);
        else
            tape_hiss(st, ch, x[ch], n);
    }
    st->wpos = w;

    if (st->side && channels == 2)
        tape_side(st, x[0], x[1], n);

    tape_loss(st, x, n, channels);

    for (unsigned int ch = 0; ch < channels; ch++)
    {
        if (sh == 0)
            tape_shape(st, x[ch], n, 0);
        else
            tape_shape(st, x[ch], n, sh);
    }
}

/* A sample to Q28, as tape_read() takes it into the line */
static int32_t tape_q28(int32_t v, int sh)
{
    if (sh >= 0)
        v >>= sh;
    else if (v > (TAPE_LIMIT >> -sh))
        v = TAPE_LIMIT;
    else if (v < -(TAPE_LIMIT >> -sh))
        v = -TAPE_LIMIT;
    else
        v <<= -sh;
    return MAX(-TAPE_LIMIT, MIN(v, TAPE_LIMIT));
}

/* Out of the rest: the filters, the line and a record's side as if they had
   let the music through as it comes, from its first frame here, so that
   only what they change comes in under the crossfade, at their own pace, as
   the EQ's do (eq_warm()); from silence, a tape's head bump thumped. At no
   delay, the control steps from now; no ramp, the music playing on. The
   noise goes on from where it was */
static void tape_wake(struct tape_state *st, struct dsp_buffer *buf)
{
    const unsigned int channels = buf->format.num_channels;
    const int sh = buf->format.frac_bits - 28;
    int32_t q[2] = { 0, 0 };

    for (unsigned int ch = 0; ch < channels && ch < 2; ch++)
    {
        const int32_t v = buf->remcount > 0 ? buf->p32[ch][0] : 0;
        q[ch] = tape_q28(v, sh);
        for (int i = 0; i < 4; i++)
        {
            st->bump.history[ch][i] = v;     /* the samples' format */
            st->loss.history[ch][i] = q[ch]; /* Q28 */
        }
        st->bump.frac[ch] = st->loss.frac[ch] = 0;
        for (int i = 0; i < TAPE_LINE; i++)
            tape_line[ch][i] = q[ch] >> 2;   /* Q26 */
    }
    st->side_x = st->side_hp = 0;
    if (st->side && channels == 2)
    {
        st->side_x = (q[0] >> 1) - (q[1] >> 1);
        st->side_hp = (int64_t)st->side_x *
                      tape_kinds[tape_kind].side_level / 1000;
    }
    st->delay = st->ddelay = 0;
    st->step_left = 0;
    st->ramp = TAPE_RAMP;
    st->wet = 0;
    st->phase = TAPE_FADES;
}

/* The next n frames at the delay as it is, held still under the crossfade:
   their run in st->runs, the control steps left where they were */
static int tape_still(struct tape_state *st, int n)
{
    st->runs[0].delay = st->delay;
    st->runs[0].ddelay = 0;
    st->runs[0].frames = n;
    return 1;
}

/* n frames of the crossfade over each channel's x, the tape, with st->dry,
   the music as it came: a frame of TAPE_FADE further each, to the music
   while the rest is asked, else to the tape, as far as it goes; there, at
   rest, or the tape's own again, its delay gliding up */
static void tape_crossfade(struct tape_state *st, int32_t * const x[], int n,
                           unsigned int channels)
{
    const int step = tape_rest ? -1 : 1;
    const int goal = tape_rest ? 0 : TAPE_FADE;
    int wet = st->wet;

    for (unsigned int ch = 0; ch < channels; ch++)
    {
        int32_t *d = x[ch];
        const int32_t *dry = st->dry[ch];
        wet = st->wet;
        for (int i = 0; i < n; i++)
        {
            if (wet != goal)
                wet += step;
            d[i] = dry[i] + (int32_t)((((int64_t)d[i] - dry[i]) * wet)
                                      >> TAPE_FADE_SHIFT);
        }
    }
    st->wet = wet;
    if (wet == 0)
        st->phase = TAPE_RESTS;
    else if (wet == TAPE_FADE)
        st->phase = TAPE_GLIDES;
}

/* The pass in the crossfade (TAPE_FADES), and on from its end in the same
   pass: a chunk at a time, the head bump with it, each chunk of the
   crossfade mixed with the music as it came. Done once at rest, what's left
   as it came */
static void tape_transition(struct tape_state *st, struct dsp_buffer *buf)
{
    const int count = buf->remcount;
    const unsigned int channels = buf->format.num_channels;
    const int sh = buf->format.frac_bits - 28;

    if (st->ramp < TAPE_RAMP)
        tape_ramp(st, buf, channels);

    for (int done = 0; done < count && st->phase != TAPE_RESTS; )
    {
        const int n = MIN(count - done, TAPE_CHUNK);
        const bool fading = st->phase == TAPE_FADES;
        int32_t *x[2];

        for (unsigned int ch = 0; ch < channels; ch++)
        {
            x[ch] = buf->p32[ch] + done;
            if (fading)
                memcpy(st->dry[ch], x[ch], n * sizeof (int32_t));
        }

        if (st->rumble)
            tape_rumble(&st->bump, x, n, channels);
        else
            tape_bump(&st->bump, x, n, channels);

        tape_chunk(st, x, n, channels, sh,
                   fading ? tape_still(st, n) : tape_plan(st, n));

        if (fading)
            tape_crossfade(st, x, n, channels);

        done += n;
    }
}

/* With the rest asked, or on its way in or out: true if the pass is done
   here, false for the tape's own, its delay maybe gliding (tape_glide()) */
static bool tape_rest_pass(struct tape_state *st, struct dsp_buffer *buf)
{
    switch (st->phase)
    {
    case TAPE_PLAYS:
        /* asked: the delay to none first */
        st->phase = TAPE_GLIDES;
        return false;
    case TAPE_GLIDES:
        /* there once it's under TAPE_STEP of Q16, where it then stays: held
           still for the crossfade, the next control step from none */
        if (!tape_rest || st->delay >= TAPE_STEP)
            return false;
        st->phase = TAPE_FADES;
        st->ddelay = 0;
        st->step_left = 0;
        break;
    case TAPE_RESTS:
        if (tape_rest)
            return true; /* the music as it came */
        tape_wake(st, buf);
        break;
    }
    tape_transition(st, buf);
    return true;
}

static void tape_process(struct dsp_proc_entry *this,
                         struct dsp_buffer **buf_p)
{
    struct tape_state *st = (void *)this->data;
    struct dsp_buffer *buf = *buf_p;

    if (UNLIKELY(tape_rest || st->phase != TAPE_PLAYS)
        && tape_rest_pass(st, buf))
        return;

    const int count = buf->remcount;
    const unsigned int channels = buf->format.num_channels;
    /* the samples' bits of fraction over Q28's: -6 (MIDI) to 3 (WMA
       Voice) */
    const int sh = buf->format.frac_bits - 28;

    if (st->ramp < TAPE_RAMP)
        tape_ramp(st, buf, channels);

    if (st->rumble)
        tape_rumble(&st->bump, buf->p32, count, channels);
    else
        tape_bump(&st->bump, buf->p32, count, channels);

    for (int done = 0; done < count; )
    {
        const int n = MIN(count - done, TAPE_CHUNK);
        const int nruns = tape_plan(st, n);
        int32_t *x[2];

        for (unsigned int ch = 0; ch < channels; ch++)
            x[ch] = buf->p32[ch] + done;
        tape_chunk(st, x, n, channels, sh, nruns);

        done += n;
    }
}

/** DSP interface **/

/* Set Tape's kind: TAPE_OFF for none */
void dsp_tape_enable(int kind)
{
    dsp_changing(NULL);
    if (kind < TAPE_OFF || kind >= TAPE_NUM_KINDS)
        kind = TAPE_OFF;

    if (kind == tape_kind)
        return; /* No change */

    tape_kind = kind;

    pga_set_gain(PGA_TAPE_PRECUT,
                 get_replaygain_int(-tape_kinds[kind].precut));
    pga_enable_gain(PGA_TAPE_PRECUT, kind != TAPE_OFF);

    /* Already enabled, this sends DSP_PROC_INIT again: the new kind's
       values, from silence */
    struct dsp_config *dsp = dsp_get_config(CODEC_IDX_AUDIO);
    dsp_proc_enable(dsp, DSP_PROC_TAPE, kind != TAPE_OFF);
}

/* At rest, the music as it comes, or as set again (dsp_effects_rest()) */
void dsp_tape_rest(bool rest)
{
    dsp_changing(NULL);
    tape_rest = rest;
}

bool dsp_tape_rested(void)
{
    return tape_rest && tape_state.phase == TAPE_RESTS;
}

/* The precut of the kind set, in tenths of a dB */
int dsp_tape_precut(void)
{
    return tape_kinds[tape_kind].precut / 10;
}

/* The kind set, TAPE_OFF for none */
int dsp_tape_kind(void)
{
    return tape_kind;
}

/* DSP message hook */
static intptr_t tape_configure(struct dsp_proc_entry *this,
                               struct dsp_config *dsp,
                               unsigned int setting,
                               intptr_t value)
{
    struct tape_state *st = &tape_state;

    switch (setting)
    {
    case DSP_PROC_INIT:
        if (value == 0)
        {
            /* Coming online; was disabled */
            this->data = (intptr_t)st;
            this->process = tape_process;
            dsp_proc_activate(dsp, DSP_PROC_TAPE, true);
        }
        /* Fallthrough */

    case DSP_SET_OUT_FREQUENCY:
        tape_update(st, dsp_get_output_frequency(dsp));
        tape_flush(st);
        break;

    case DSP_FLUSH:
        /* Discontinuity; clear filters */
        tape_flush(st);
        break;

    case DSP_PROC_NEW_FORMAT:
    {
        const struct sample_format *format = (void *)value;
        DSP_PRINT_FORMAT(DSP_PROC_TAPE, *format);
        /* the stage runs after the resampler, at the output rate, which
           DSP_SET_OUT_FREQUENCY gave it */
        if (st->fout != dsp_get_output_frequency(dsp))
        {
            tape_update(st, dsp_get_output_frequency(dsp));
            tape_flush(st);
        }
        else if (st->channels == 1 && format->num_channels == 2)
            tape_mono_to_stereo(st);
        st->channels = format->num_channels;
        break;
    }
    }

    return 0;
}

/* Database entry */
DSP_PROC_DB_ENTRY(
    TAPE,
    tape_configure);
