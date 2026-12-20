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
#ifndef CODEC_COP_H
#define CODEC_COP_H

#include "config.h"
#include <stdbool.h>
#include <stddef.h>

/* A codec's run on the second core: its codec_run() goes on a thread of the
   COP, while the thread that called codec_cop_run() hosts it on the CPU,
   doing what the codec asks of playback (codec_cop.c) */
#if NUM_CORES > 1 && (CONFIG_PLATFORM & PLATFORM_NATIVE) \
    && !defined(BOOTLOADER)
#define HAVE_CODEC_COP

struct codec_api;

/* codec_cop_run()'s status when the codec didn't start on the COP */
#define CODEC_COP_NOT_RUN (-100)

struct codec_cop_result
{
    const char *why;     /* why it didn't run there, or NULL */
    bool commanded;      /* a command or a seek's end reached the codec */
    bool made_pcm;       /* it gave PCM */
    bool at_end;         /* it had read the file to its end */
    bool bounce_iram;    /* the CPU's bounce buffer was in the codec's IRAM */
    size_t stack_used;   /* the most of its stack the run used, in bytes */
};

/* Runs the loaded codec on the COP, with host's functions done on the CPU
   by this thread; stereo_mode and depth as the codec configured them at its
   load. msg_waiting, if any, tells when a message waits for the codec, which
   then gets its get_command() from host; NULL asks host at every one.
   Returns the codec's status, or CODEC_COP_NOT_RUN with nothing done. */
int codec_cop_run(struct codec_api *host, int stereo_mode, int depth,
                  bool (*msg_waiting)(void), struct codec_cop_result *res);

/* A message for the hosting thread, about to be queued: wakes it if a run
   goes on */
void codec_cop_kick(void);

/* The switch: formats that run on the COP; the others stay on the CPU. For
   MP3, after codec_cop_dsp_arm(), whether its DSP is worth the move there */
bool codec_cop_wanted(int afmt);

struct dsp_config;
struct mp3entry;

/* What the audio DSP made on the COP: count frames of 16-bit stereo, of the
   codec's samples (from_input) or of what the DSP held */
typedef void (*codec_cop_out_fn)(const void *pcm, int count, bool from_input);

/* The next run is playback's, of the track of id3: the audio DSP's
   processing may go to the COP in it while the UI is busy, what comes out
   of it there going to out. Taken by that run of codec_cop_run(), or by
   none, until this is called again: NULL for none */
void codec_cop_dsp_arm(codec_cop_out_fn out, const struct mp3entry *id3);

/* Before the DSP's state is used or changed on the CPU (DSP_HOME,
   rbcodecconfig.h): the audio DSP's processing comes back from the COP, if
   it's there, once the piece it does is done: from a thread, with the
   interrupts on, as it may wait for that piece, which waits for nothing */
void codec_cop_dsp_home(struct dsp_config *dsp);

/* The host's look at where the DSP should be, at most once a tick, in a
   playback run (codec_cop_dsp_arm()): from its loop, and from the codec
   thread's waits for room in the PCM buffer, where a pause leaves it with
   the buffer full. It may take the DSP back there: the COP holds the DSP
   only through a piece, in which it waits for nothing the host does */
void codec_cop_dsp_steer(void);

/* A track's way, for the health log: on the COP, or on the CPU and why */
void codec_cop_count(int afmt, bool on_cop, const char *why);
/* a run there that the codec's error ended after sound began or a seek,
   of the song at path, named in the health log while it has room for it;
   path NULL for one that gave no sound, only counted */
void codec_cop_note_ended(int afmt, const char *path);
/* the counts since the last time, as a line of the health log */
void codec_cop_note_counts(void);
#endif /* NUM_CORES > 1 && PLATFORM_NATIVE */

#endif /* CODEC_COP_H */
