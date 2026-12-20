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

/* A codec's run on the second core.
 *
 * The codec's codec_run() goes on a thread of the COP, unchanged, through a
 * view of the codec API of its own (ci_cop). The thread that started the run
 * hosts it on the CPU: what the codec asks of playback is done there, by the
 * host's own functions, as they would be for a run on the CPU.
 *
 * - PCM, and what goes with it in order (set_elapsed, set_offset, configure),
 *   goes into a ring the COP fills and the host empties, without either
 *   waiting for the other but for room.
 * - Input comes in windows: the host lends the COP a stretch of its buffer,
 *   which the COP copies into one of its own, so that the codec reads cached
 *   memory. request_buffer, advance_buffer, read_filebuf and seek_buffer are
 *   served from it; only a refill or a seek out of it asks the host. The
 *   emulators, which play a whole file in place, get a window that holds it.
 * - The few fields of id3 a codec sets itself (length, frequency, bitrate,
 *   tail_trim) are set on the COP's copy and go to the host's in the ring.
 * - get_command asks the host only when a message waits for the codec, and
 *   is then answered by the host's own get_command: the codec stops where it
 *   would on the CPU, and the host can't reach its buffer meanwhile.
 *
 * What each core touches:
 * - Uncached (SHAREDBSS): the control below and the codec's view of the API,
 *   each word written by one core; the ring, through its uncached alias.
 * - The COP's, cached: the codec's code, statics and heap, the window, the id3
 *   copy and the stack. The CPU writes them only before the run (the codec's
 *   load, the setup here), then writes its cache back; the COP drops its own
 *   at the run's start and writes it back at its end, and the CPU then drops
 *   its own.
 * - The CPU's: the bounce buffer the DSP works in, in place, in the codec's
 *   IRAM where it leaves room, else cached.
 *
 * Everything is taken at the start of a run from the top of the codec's own
 * buffer, or for the bounce buffer from its unused IRAM, never from a heap; a
 * run that can't have it stays on the CPU.
 *
 * In playback's runs (codec_cop_dsp_arm()) the audio DSP's processing goes
 * to the COP too while the UI is busy, which leaves the CPU to the UI: with
 * an EQ of seven bands the DSP took a third of the CPU's 80 MHz there. The
 * DSP is on one core at a time, and goes from one to the other only between
 * whole pieces of samples, each processed as one insert:
 * - The COP asks for it between two of the codec's inserts as the host's
 *   policy wants it there (REQ_GRANT), which the host serves once it has
 *   done all the raw samples before them; it gives it (dsp_cop_grant()) if
 *   nothing waits for a pass of the DSP on the CPU (dsp_format_settled()),
 *   so that the stages' format handlers run there only.
 * - It comes back (dsp_cop_reclaim()) as the host's policy says, and before
 *   anything on the CPU changes it (DSP_HOME, rbcodecconfig.h): a codec's
 *   configure, a seek's flush, a setting. No grant completes while a thread
 *   other than the host takes it back (codec_cop_dsp_home()), whatever the
 *   threads' priorities. The COP holds dsp_busy only while a piece goes
 *   through the DSP, and waits for nothing of the CPU's meanwhile: it only
 *   yields to its own other threads.
 * - The core that gives it writes its cache back, the one that takes it
 *   drops its own. The DSP's state is in IRAM, uncached, but for what its
 *   setters write, which the COP only reads, and the EQ's crossfade (eq.c),
 *   in cache lines of its own, and Tape's state and delay line (tape.c),
 *   which its processing writes, in cache lines of their own too. The
 *   stages whose processing writes anything else (PBE, AFR, Surround, the
 *   compressor, timestretch at another speed) keep the DSP on the CPU while
 *   they run.
 * The COP writes what comes out into the ring, 16-bit stereo (REC_OUT), and
 * the host copies it into the PCM buffer as the CPU's DSP would have written
 * it there: the same samples as the CPU's DSP makes of the same pieces. */

#include "config.h"
#include "codec_cop.h"

#ifdef HAVE_CODEC_COP
#include <stdio.h>
#include <string.h>
#include "system.h"
#include "kernel.h"
#include "thread.h"
#include "codecs.h"
#include "metadata.h"
#include "dsp_core.h"
#include "dsp_sample_io.h"
#include "dsp_proc_entry.h"
#include "dsp_misc.h"
#include "eq.h"
#include "tape.h"
#include "health_log.h"
#include "panic.h"
#include "button.h"
#include "lcd.h"
#include "pcm_mixer.h"
#include "pcmbuf.h"
#include "playback.h"
#include "settings.h"
#include "usb.h"

/* the thread's stack, as the codec thread's */
#define COP_STACK_SIZE   CACHEALIGN_UP(DEFAULT_STACK_SIZE + 0x2000)
/* the input window, but an emulator's (whole_file()); 32 KB of it are kept
   ahead of the codec at each request_buffer() */
#define COP_WIN_SIZE     (64*1024)
#define COP_WIN_LEAST    (32*1024)
/* zeros after the file's end in the window, as libmad's guard wants them; on
   the CPU a codec reading on past the end reads whatever the buffer has */
#define COP_WIN_GUARD    16
/* the PCM ring: two 4096-sample frames of 32-bit stereo */
#define COP_RING_SIZE    (64*1024)
/* a piece of PCM, a buffer of it at most half of this when there are two */
#define COP_BOUNCE_SIZE  (16*1024)
/* the least left to the codec's own heap */
#define COP_MIN_HEAP     (32*1024)
/* a piece of the codec's samples through the DSP on the COP, at most: what
   holds a setting on the CPU back; the most of what comes out of one, and
   the room over it that a record has, far more than the resampler's ratio
   ever leaves out */
#define COP_DSP_PIECE    1024
#define COP_DSP_OUT_MOST 2048
#define COP_DSP_SLACK    256

#define REC_ALIGN 16
enum
{
    REC_PCM = 1,    /* a: samples, b: bytes of each buffer, c: buffers */
    REC_ELAPSED,    /* a: value */
    REC_OFFSET,     /* a: value */
    REC_CONFIGURE,  /* a: setting, b: value; c: 1 with the value after the
                       record (cop_configure) */
    REC_WRAP,       /* the rest to the end of the ring */
    REC_ID3,        /* a: the fields (ID3_*) of the struct cop_id3 after the
                       record that changed */
    REC_OUT,        /* a: frames of 16-bit stereo, the DSP's on the COP, b:
                       the codec's samples they came of */
};

/* the fields of id3 that codecs set (shorten, vgm, asap), as the CPU's
   playback reads them */
enum
{
    ID3_LENGTH    = 0x1,
    ID3_FREQUENCY = 0x2,
    ID3_BITRATE   = 0x4,
    ID3_TAIL_TRIM = 0x8,
};

struct cop_id3
{
    unsigned long length, frequency;
    unsigned int bitrate;
    int tail_trim;
};

struct rec
{
    int32_t type, size;
    intptr_t a, b, c;
    int32_t pad[3]; /* to REC_ALIGN */
};

enum
{
    REQ_REFILL = 1,      /* a: position, b: most bytes, c: the window's start */
    REQ_SEEK,            /* a: position */
    REQ_GET_COMMAND,
    REQ_SEEK_COMPLETE,
    REQ_LOOP_TRACK,
    REQ_STRIP_FILESIZE,  /* a: size */
    REQ_SYNC,            /* nothing but what came before it */
    REQ_GRANT,           /* the DSP, after what came before it */
};

static struct
{
    /* the COP's */
    volatile unsigned int req_seq;
    volatile int req;
    volatile intptr_t arg[3];
    volatile unsigned long head;
    volatile bool ended;
    volatile int status;
    volatile unsigned long out_made; /* the frames of the REC_OUT records,
                                        each counted before it's published */
    volatile bool room_wait;         /* waiting for room in the ring */
    /* the host's */
    volatile unsigned int rep_seq;
    volatile intptr_t reply[2];
    volatile unsigned long tail;
    volatile bool cmd_pending;
    /* this run's, set before it starts */
    unsigned char *ring;    /* uncached */
    unsigned char *win;     /* the COP's */
    size_t win_size;
    bool whole;             /* the codec reads the whole file at once */
    void *heap;
    size_t heap_size;
    struct mp3entry *id3;   /* the COP's copy */
    int stereo_mode, depth;
    /* the COP's own state of the run */
    off_t win_pos;          /* the file's position of win[0] */
    size_t win_len;
    bool win_eof;
    bool commanded;         /* a command or a seek's end was asked */
    bool made_pcm;
    struct cop_id3 id3_sent; /* the copy's fields as the host has them */
} sh SHAREDBSS_ATTR;

static struct semaphore host_sem SHAREDBSS_ATTR; /* the host has something */
static struct semaphore cop_sem SHAREDBSS_ATTR;  /* room, or a reply */
static struct codec_api ci_cop SHAREDBSS_ATTR;   /* the codec's view */

/* the DSP's place (see above): written by the host but cop_fresh, the
   COP's; state only holding dsp_busy, and only by the CPU */
enum { DSP_ON_CPU = 0, DSP_ON_COP };
static struct
{
    volatile bool armed;     /* this run may give the COP the DSP */
    volatile bool want;      /* the host's policy wants it on the COP */
    volatile int state;      /* where it is */
    volatile bool cop_fresh; /* the COP dropped its cache since it got it */
    volatile uint32_t ratio; /* frames out of one in, 16.16, rounded up */
} dsh SHAREDBSS_ATTR;
static struct semaphore dsp_busy SHAREDBSS_ATTR; /* a piece goes through it */

/* the CPU's (the host thread's) */
static struct codec_api *host;
static bool host_running;
static bool host_kicked;    /* a message comes, maybe not queued yet */
static volatile unsigned int host_kicks; /* their count */

/** --- On the COP --- **/

static struct rec *ring_room(size_t size);
static void ring_publish(struct rec *r, int type, size_t size,
                         intptr_t a, intptr_t b, intptr_t c);

/* The fields of id3 the codec has set on the COP's copy since they last
   went, to the host's before anything that follows them, as the CPU's
   playback would have seen them set by the codec */
static void id3_sync(void)
{
    const struct mp3entry *id3 = sh.id3;
    struct cop_id3 *sent = &sh.id3_sent;
    unsigned int which = 0;

    if (id3->length != sent->length)
        which |= ID3_LENGTH;
    if (id3->frequency != sent->frequency)
        which |= ID3_FREQUENCY;
    if (id3->bitrate != sent->bitrate)
        which |= ID3_BITRATE;
    if (id3->tail_trim != sent->tail_trim)
        which |= ID3_TAIL_TRIM;
    if (!which)
        return;

    sent->length = id3->length;
    sent->frequency = id3->frequency;
    sent->bitrate = id3->bitrate;
    sent->tail_trim = id3->tail_trim;

    const size_t size = sizeof(struct rec) +
                        ALIGN_UP(sizeof(struct cop_id3), REC_ALIGN);
    struct rec *r = ring_room(size);
    memcpy(r + 1, sent, sizeof(*sent));
    ring_publish(r, REC_ID3, size, which, 0, 0);
}

/* Another request of the host, and its answer */
static intptr_t cop_call(int req, intptr_t a, intptr_t b, intptr_t c)
{
    id3_sync();
    sh.arg[0] = a;
    sh.arg[1] = b;
    sh.arg[2] = c;
    sh.req = req;
    const unsigned int seq = sh.req_seq + 1;
    sh.req_seq = seq; /* the request is whole now */
    semaphore_release(&host_sem);
    while (sh.rep_seq != seq)
        semaphore_wait(&cop_sem, TIMEOUT_BLOCK);
    return sh.reply[0];
}

/* Room for a record of size bytes in the ring, as it is to be written */
static struct rec *ring_room(size_t size)
{
    while (1)
    {
        const unsigned long head = sh.head;
        const size_t free = COP_RING_SIZE - (head - sh.tail);
        const size_t off = head % COP_RING_SIZE;
        const size_t to_end = COP_RING_SIZE - off;
        struct rec *r = (struct rec *)(sh.ring + off);

        if (to_end < size)
        {
            /* the rest of the ring skipped, as the record must be whole */
            if (free >= to_end)
            {
                r->type = REC_WRAP;
                r->size = to_end;
                sh.head = head + to_end;
                semaphore_release(&host_sem);
                continue;
            }
        }
        else if (free >= size)
        {
            sh.room_wait = false;
            return r;
        }

        /* the ring full: the host's policy sees the COP ahead of it */
        sh.room_wait = true;
        semaphore_wait(&cop_sem, TIMEOUT_BLOCK);
    }
}

/* The record written: the host may have it */
static void ring_publish(struct rec *r, int type, size_t size,
                         intptr_t a, intptr_t b, intptr_t c)
{
    r->type = type;
    r->size = size;
    r->a = a;
    r->b = b;
    r->c = c;
    sh.head += size;
    semaphore_release(&host_sem);
}

static void ring_event(int type, intptr_t a, intptr_t b)
{
    id3_sync();
    struct rec *r = ring_room(sizeof(struct rec));
    ring_publish(r, type, sizeof(struct rec), a, b, 0);
}

static void * cop_get_buffer(size_t *size)
{
    *size = sh.heap_size;
    return sh.heap;
}

/* The DSP is here, or the host gives it now: it does the raw samples sent
   before first, as this waits, and no others go meanwhile */
static bool cop_dsp_here(void)
{
    if (dsh.state == DSP_ON_COP)
        return true;
    if (!dsh.want || sh.cmd_pending)
        return false;
    return cop_call(REQ_GRANT, 0, 0, 0);
}

/* n of the codec's samples through the DSP here, as the CPU's codec thread
   takes an insert: dsp_process() again until they are all in and nothing
   more comes out, into a record with room for all that can (the ratio from
   the grant, as only the resampler makes more or fewer, and no change of
   rate comes while the DSP is here). False if the DSP has gone back to the
   CPU, which then takes them as they came */
static bool cop_dsp_piece(const void *ch1, const void *ch2, int n)
{
    const int room = (int)(((uint64_t)n * dsh.ratio) >> 16) + COP_DSP_SLACK;
    const size_t size = sizeof(struct rec) +
                        ALIGN_UP(room * 2 * sizeof(int16_t), REC_ALIGN);
    /* before the DSP is taken: a wait for room never holds it */
    struct rec *r = ring_room(size);

    semaphore_wait(&dsp_busy, TIMEOUT_BLOCK);
    if (dsh.state != DSP_ON_COP)
    {
        semaphore_release(&dsp_busy);
        return false;
    }
    if (!dsh.cop_fresh)
    {
        /* what the CPU's DSP left, fresh for the COP */
        commit_discard_dcache();
        dsh.cop_fresh = true;
    }

    struct dsp_buffer src, dst;
    src.remcount = n;
    src.pin[0] = ch1;
    src.pin[1] = ch2;
    src.proc_mask = 0;
    dst.remcount = 0;
    dst.bufcount = room;
    dst.p16out = (int16_t *)(r + 1);
    while (dst.bufcount > 0)
    {
        const int made = dst.remcount;
        dsp_process(ci_cop.dsp, &src, &dst, true);
        if (dst.remcount == made && src.remcount <= 0)
            break; /* all in, and purged */
    }

    /* for the CPU as it takes the DSP back */
    commit_dcache();
    semaphore_release(&dsp_busy);

    /* before the host can take them, so that it never counts more taken
       than made */
    sh.out_made += dst.remcount;
    ring_publish(r, REC_OUT, sizeof(struct rec) +
                 ALIGN_UP(dst.remcount * 2 * sizeof(int16_t), REC_ALIGN),
                 dst.remcount, n, 0);
    return true;
}

static void cop_pcmbuf_insert(const void *ch1, const void *ch2, int count)
{
    const int mode = sh.stereo_mode;
    const size_t bytes_sample = (sh.depth > NATIVE_DEPTH ? 4 : 2) *
                                (mode == STEREO_INTERLEAVED ? 2 : 1);
    const int buffers = (mode == STEREO_NONINTERLEAVED && ch2) ? 2 : 1;
    const int most = COP_BOUNCE_SIZE / buffers / bytes_sample;
    const unsigned char *p1 = ch1, *p2 = ch2;

    if (count > 0)
        sh.made_pcm = true;
    id3_sync();

    do
    {
        if (dsh.armed && cop_dsp_here())
        {
            /* as many as the record's room holds what comes of */
            const int n = MIN(MAX(count, 0),
                              MIN(COP_DSP_PIECE, (int)(((uint64_t)
                                  COP_DSP_OUT_MOST << 16) / dsh.ratio)));
            if (cop_dsp_piece(p1, buffers == 2 ? p2 : p1, n))
            {
                p1 += n * bytes_sample;
                if (buffers == 2)
                    p2 += n * bytes_sample;
                count -= n;
                continue;
            }
        }

        /* even none goes as is: the DSP lets out what it held */
        const int n = MIN(MAX(count, 0), most);
        const size_t bytes = n * bytes_sample;
        const size_t size = sizeof(struct rec) +
                            ALIGN_UP(bytes * buffers, REC_ALIGN);
        struct rec *r = ring_room(size);

        memcpy(r + 1, p1, bytes);
        if (buffers == 2)
            memcpy((unsigned char *)(r + 1) + bytes, p2, bytes);
        ring_publish(r, REC_PCM, size, n, bytes, buffers);

        p1 += bytes;
        if (buffers == 2)
            p2 += bytes;
        count -= n;
    }
    while (count > 0);
}

static void cop_set_elapsed(unsigned long value)
{
    sh.id3->elapsed = value;
    ring_event(REC_ELAPSED, value, 0);
}

static void cop_set_offset(size_t value)
{
    sh.id3->offset = value;
    ring_event(REC_OFFSET, value, 0);
}

static void cop_configure(int setting, intptr_t value)
{
    if (setting == DSP_SET_STEREO_MODE)
        sh.stereo_mode = value;
    else if (setting == DSP_SET_SAMPLE_DEPTH)
        sh.depth = value;
    if (setting == REPLAYGAIN_SET_GAINS && value)
    {
        /* the one setting a codec gives by pointer, to a struct on the COP's
           stack and in its cache, gone by the time the host applies it: the
           gains go in the ring by value, and the host gives the DSP a copy */
        id3_sync();
        const size_t size = sizeof(struct rec) +
                            ALIGN_UP(sizeof(struct dsp_replay_gains), REC_ALIGN);
        struct rec *r = ring_room(size);
        memcpy(r + 1, (const void *)value, sizeof(struct dsp_replay_gains));
        ring_publish(r, REC_CONFIGURE, size, setting, 0, 1);
    }
    else
        ring_event(REC_CONFIGURE, setting, value);

    /* where the DSP may come here: done on the CPU before the samples after
       it, which taking the DSP back there (dsp_configure()) makes sure of;
       nor does the DSP come back here before a pass there */
    if (dsh.armed)
        cop_call(REQ_SYNC, 0, 0, 0);
}

/* The bytes of the window from where the codec is, at least need of them if
   the file has them: what's left moved to the window's start, and as much as
   fits asked for after it, again while a refill brings less than needed (a
   need over what the host's buffer promises, at its ring's end) */
static size_t win_fill(size_t need)
{
    const size_t off = ci_cop.curpos - sh.win_pos;
    const size_t have = sh.win_len - off;

    if (have >= need || sh.win_eof)
        return have;

    /* where the window began: the host keeps it buffered (host_serve) */
    const off_t keep = sh.win_pos;
    memmove(sh.win, sh.win + off, have);
    sh.win_pos = ci_cop.curpos;
    sh.win_len = have;

    size_t got;
    do
    {
        /* the host's buffer from the end of what is here */
        const size_t most = sh.win_size - sh.win_len;
        const unsigned char *src = (const unsigned char *)
            cop_call(REQ_REFILL, sh.win_pos + sh.win_len, most, keep);
        got = src ? MIN((size_t)sh.reply[1], most) : 0;

        if (got)
            memcpy(sh.win + sh.win_len, src, got);
        sh.win_len += got;
        /* only the file's end: a refill that brought nothing before it (its
           wait abandoned for a seek or a stop, the command then coming at
           the codec's next get_command; or a read that failed, as on the
           CPU) is only nothing this time */
        if (sh.win_pos + (off_t)sh.win_len >= ci_cop.filesize)
            sh.win_eof = true;
    }
    while (got && sh.win_len < need && sh.win_len < sh.win_size &&
           !sh.win_eof);

    if (sh.win_eof)
        memset(sh.win + sh.win_len, 0, COP_WIN_GUARD);
    return sh.win_len;
}

static void * cop_request_buffer(size_t *realsize, size_t reqsize)
{
    /* 32 KB from here, if the file has them, whatever is asked: on the CPU
       the buffer runs on past what a request gives, at least as far as its
       32 KB guard, and a codec may read on into it (libmad and FAAD read a
       few bytes past a frame). An emulator asks for the whole file
       and plays it from there: all of it, as the CPU's buffer has it */
    const size_t have = win_fill(sh.whole ? MIN(reqsize, sh.win_size)
                                          : COP_WIN_LEAST);
    *realsize = MIN(have, reqsize);
    return *realsize ? sh.win + (ci_cop.curpos - sh.win_pos) : NULL;
}

/* The window moved to newpos out of it: the host's buffer seeks there */
static bool win_seek(size_t newpos)
{
    if (!cop_call(REQ_SEEK, newpos, 0, 0))
        return false;
    ci_cop.curpos = newpos;
    sh.win_pos = newpos;
    sh.win_len = 0;
    sh.win_eof = false;
    return true;
}

static void cop_advance_buffer(size_t amount)
{
    /* the amount may be a step back, as bufadvance() takes it */
    const off_t newpos = ci_cop.curpos + (off_t)amount;

    if (newpos >= sh.win_pos && newpos <= sh.win_pos + (off_t)sh.win_len)
        ci_cop.curpos = newpos;
    else if (newpos < 0 || newpos > ci_cop.filesize || !win_seek(newpos))
    {
        /* out of the file, as bufadvance() fails: at the end, no offset */
        win_seek(ci_cop.filesize);
        return;
    }

    cop_set_offset(ci_cop.curpos);
}

static size_t cop_read_filebuf(void *ptr, size_t size)
{
    size_t done = 0;

    while (done < size)
    {
        const size_t have = win_fill(1);
        const size_t n = MIN(have, size - done);
        if (n == 0)
            break;
        memcpy((unsigned char *)ptr + done,
               sh.win + (ci_cop.curpos - sh.win_pos), n);
        ci_cop.curpos += n;
        done += n;
    }

    return done;
}

static bool cop_seek_buffer(size_t newpos)
{
    /* in the window: nothing to ask */
    if ((off_t)newpos >= sh.win_pos &&
        (off_t)newpos <= sh.win_pos + (off_t)sh.win_len)
    {
        ci_cop.curpos = newpos;
        return true;
    }
    return win_seek(newpos);
}

static void cop_seek_complete(void)
{
    sh.commanded = true;
    /* the offset at a seek's end is where the codec is, as on the CPU */
    sh.id3->offset = ci_cop.curpos;
    cop_call(REQ_SEEK_COMPLETE, ci_cop.curpos, 0, 0);
}

static long cop_get_command(intptr_t *param)
{
    if (!sh.cmd_pending)
    {
        yield();
        return CODEC_ACTION_NULL;
    }

    const long action = cop_call(REQ_GET_COMMAND, 0, 0, 0);
    if (action != CODEC_ACTION_NULL)
    {
        sh.commanded = true;
        if (param)
            *param = sh.reply[1];
    }
    return action;
}

static bool cop_loop_track(void)
{
    return cop_call(REQ_LOOP_TRACK, 0, 0, 0);
}

static void cop_strip_filesize(off_t size)
{
    if (!cop_call(REQ_STRIP_FILESIZE, size, 0, 0))
        return;

    /* what the window holds past the new end isn't the file's now (MP3's
       ID3v1 or APE tag, whose bytes the decoder must not see) */
    ci_cop.filesize = size;
    if (sh.win_pos + (off_t)sh.win_len >= size)
    {
        sh.win_len = size > sh.win_pos ? (size_t)(size - sh.win_pos) : 0;
        sh.win_eof = true;
        memset(sh.win + sh.win_len, 0, COP_WIN_GUARD);
    }
}

#if defined(DEBUG) || defined(SIMULATOR) || defined(ROCKBOX_HAS_LOGF)
/* their buffers are the CPU's */
static void cop_no_log(const char *fmt, ...)
{
    (void)fmt;
}
#endif

static void codec_cop_thread(void)
{
    /* the codec as the CPU loaded it, and this run as it was set up */
    commit_discard_idcache();

    sh.status = codec_run_proc();

    /* what it set of id3 at the end, before the end */
    id3_sync();
    commit_dcache();
    sh.ended = true;
    semaphore_release(&host_sem);
}

/** --- On the CPU, the host --- **/

/* this run's, and the next's (codec_cop_dsp_arm()) */
static codec_cop_out_fn host_out, armed_out;
static const struct mp3entry *armed_id3;
/* the frames of the REC_OUT records taken (sh.out_made) */
static unsigned long host_out_taken;
static bool (*host_waiting)(void);
static bool dsp_busy_made;  /* dsp_busy is set up, once */
/* the policy's back-offs (dsp_back_off()): one came since the run's start,
   its last seek or the last change of what the DSP does, or one for the run
   holds; one is for the run, the DSP on the CPU for the rest of it or until
   what it does changes; the last one's tick, and what the DSP did then
   (dsp_work()); their count in the run since that changed; the most PCM of
   the DSP's stay on the COP */
static bool dsp_backed, dsp_pinned;
static long dsp_backed_tick;
static uint32_t dsp_backed_work;
static unsigned int dsp_backoffs;
static unsigned int dsp_stay_most;
static bool dsp_boosted;    /* the CPU boosted as the UI is busy */
static long dsp_steered;    /* the tick of the policy's last look */
static unsigned int host_thread; /* the host's, the codec thread */
/* threads other than the host's in codec_cop_dsp_home(): from before their
   take-back to after their release of dsp_busy, only on the CPU */
static volatile int dsp_homing;

/* the UI is busy for this long after an input */
#define DSP_COP_BUSY      (2*HZ)
/* PCM to be heard, in ticks: the least the COP gets the DSP with, and the
   least it keeps it with, below which the DSP backs off (dsp_back_off()). The
   first is a little over the second, and under 1.6 s, below which the codec
   on the CPU has a priority above the UI's (boost_codec_thread()): a buffer
   that a seek or a switch of Analog Effect's kind emptied gets there sooner
   than to 2 s, where the two take turns and which it may not reach while a
   list is scrolled with Analog Effect's DSP on the CPU. Given the DSP at 2 s
   or more in J82T8 on the Video, the COP kept the PCM at 1.99 s or more with
   ALAC and Cassette, Worn or Vinyl, and with ALAC or AAC and no effect; it
   fell to 1.83 s with Reel, and to 1.77 s with MP3 and no effect, whose
   decoding the estimate puts the furthest under its measure. The second
   is the PCM alone, as the host sees it, but where the COP waits for room
   in a ring whose output makes it that much (dsp_host_behind()) */
#define DSP_COP_PCM_GO    (HZ*5/4)
#define DSP_COP_PCM_LOW   (1*HZ)
/* After a back-off: the PCM the COP gets the DSP with again, and the least
   time from the back-off to then. With ALAC in J83 on the Video, the least
   PCM with the DSP on the COP was 0.99 to 1.11 s with Analog Effect Off,
   Cassette or Vinyl, whose grants came at 1.25 s and up. Cassette's one
   grant, at 1.25 to 1.5 s, ended in a back-off at 0.99 s with the COP idle
   40 % of its 0.76 s there, and with the DSP back on the CPU the PCM was
   under 1 s again at 62 of the policy's looks: falls that the COP's load
   didn't make, and that a grant at 2 s rides out, as all of J82T8's did
   with ALAC. Back on the CPU with the UI busy, the PCM was at 2 s or more
   at 28 to 65 % of the looks. A stay on the COP that reached 2 s and still
   fell under DSP_COP_PCM_LOW finds the COP short of time for that music
   and DSP, as MP3 at 320 kbps with an EQ was in Now Playing: the DSP stays
   on the CPU then */
#define DSP_COP_PCM_AGAIN   (2*HZ)
#define DSP_COP_AGAIN_AFTER (2*HZ)
/* the back-offs in a run, its seeks between them, after which the DSP stays
   on the CPU until what it does changes */
#define DSP_COP_BACKOFFS    3
/* of the COP's 80 MHz, in 0.1 MHz: the most a run's estimate may take */
#define DSP_COP_MOST      720
/* a pass's own work, in 0.1 MHz at 44.1 kHz: before the resampler, and
   after it (dsp_cost()) */
#define DSP_PASS_PRE      20
#define DSP_PASS_POST     18
/* the least of the DSP's stages, beyond a pass's own work, that takes MP3 to
   the COP, whose decoding's own thread there leaves the CPU less to do than
   a run there: about an EQ's worth. Before J83, 60 of a whole DSP whose pass
   was put at 19 */
#define DSP_COP_MP3_LEAST 41
/* the longest the DSP may take to come back from the COP: a piece through
   it, and the turns of the COP's other threads as it yields, take
   milliseconds; longer is a hang, which the panic names */
#define DSP_COP_RECLAIM_MOST (2*HZ)

/* The COP's decoding of a track, in 0.1 MHz, from what it took of 16-bit
   stereo at 44.1 kHz on the Video: by the rate, and more for 24 bits where
   the decoder does more of them. 0 for the formats it has no figure for,
   or none that leaves room for the DSP (APE, the emulators) */
static unsigned int decode_cost(const struct mp3entry *id3)
{
    unsigned int cost;
    switch (id3->codectype)
    {
    case AFMT_MPA_L1:
    case AFMT_MPA_L2:
    case AFMT_MPA_L3:
        cost = 376;
        break;
    case AFMT_MP4_AAC:
        cost = 310;
        break;
    case AFMT_MP4_AAC_HE:
        cost = 270;
        break;
    case AFMT_MP4_ALAC:
        cost = 220;
        break;
    case AFMT_FLAC:
        cost = 115;
        break;
    case AFMT_OGG_VORBIS:
        cost = 286;
        break;
    case AFMT_WMA:
        cost = 282;
        break;
    case AFMT_MPC_SV7:
    case AFMT_MPC_SV8:
        cost = 269;
        break;
    case AFMT_WAVPACK:
        cost = 340;
        break;
    case AFMT_OPUS:
        cost = 441;
        break;
    case AFMT_PCM_WAV:
    case AFMT_AIFF:
    case AFMT_AU:
    case AFMT_WAVE64:
        cost = 25;
        break;
    default:
        return 0;
    }

    const unsigned long freq = id3->frequency ? id3->frequency : 44100;
    cost = cost * freq / 44100;
    if (id3->bits_per_sample > 16)
        cost = cost * (id3->codectype == AFMT_MP4_ALAC ? 11 : 13) / 10;
    return cost;
}

/* The audio DSP's, in 0.1 MHz, by the stages that run: before the
   resampler at the rate in, the rest at the rate out. A pass's own work,
   PGA, Crossfeed, the EQ's bands and Tape as J82T8 measured them on the
   iPod Video's CPU, with an EQ of five peaks and two shelves: 1.1 times
   each covers the COP's figure too (cop_load_fits()). The others as
   before. Now (now true), the EQ's bands and Tape that have faded into their
   rest while Cover Flow is open (dsp_effects_rest()) leave it; for a run's
   core, which outlasts Cover Flow, and for what the DSP does (dsp_work()),
   they count as set */
static unsigned int dsp_cost(struct dsp_config *dsp, unsigned long in,
                             unsigned long out, bool now)
{
    unsigned int pre = DSP_PASS_PRE, post = DSP_PASS_POST;
    if (dsp_proc_running(dsp, DSP_PROC_PGA))
        pre += 12;
    if (in != out)
        post += 40;
    if (dsp_proc_running(dsp, DSP_PROC_CROSSFEED))
        post += 22;
    if (dsp_proc_running(dsp, DSP_PROC_EQUALIZER)
        && !(now && dsp_eq_rested()))
    {
        /* the bands it filters, those with a gain: the seven's sum shared
           between a peak and a shelf as a model of the ARM code has them,
           24.5 to 36 */
        for (int i = 0; i < EQ_NUM_BANDS; i++)
        {
            const struct eq_band_setting *band =
                &global_settings.eq_band_settings[i];
            if (band->gain != 0)
                post += band->type == EQ_FILTER_PEAK ? 26 : 38;
        }
    }
#ifdef HAVE_SW_TONE_CONTROLS
    if (dsp_proc_running(dsp, DSP_PROC_TONE_CONTROLS))
        post += 40;
#endif
    if (dsp_proc_running(dsp, DSP_PROC_CHANNEL_MODE))
        post += 10;
    if (global_settings.dithering_enabled)
        post += 24;
    /* Tape as J82T8 measured it on the iPod Video, its passes for ARM
       (tape_arm.S): a tape kind's 126 to 138 on either core, the record's
       142 on the CPU and 147 on the COP; 1.1 times 140 and 145 covers the
       most of any call measured, 146 and 148 */
    if (dsp_proc_running(dsp, DSP_PROC_TAPE) && !(now && dsp_tape_rested()))
        post += dsp_tape_kind() == TAPE_VINYL ? 145 : 140;
    return (pre * in + post * out) / 44100;
}

/* What the COP would take with the DSP there leaves it room, what the DSP's
   stages take beyond a pass's own work in *stages: the DSP at 1.1 times
   what it takes on the CPU, which is what the COP's figures were found at
   against the CPU's. The DSP as it is now, or as set (dsp_cost()) */
static bool cop_load_fits_as(const struct mp3entry *id3, unsigned int *stages,
                             bool now)
{
    struct dsp_config *dsp = dsp_get_config(CODEC_IDX_AUDIO);
    const unsigned long freq = id3->frequency ? id3->frequency : 44100;
    const unsigned long in = (uint64_t)freq * dsp_get_pitch() / PITCH_SPEED_100;
    const unsigned long out = dsp_get_output_frequency(dsp);
    const unsigned int decode = decode_cost(id3);
    const unsigned int part = dsp_cost(dsp, in, out, now);
    if (stages)
        *stages = part - (DSP_PASS_PRE * in + DSP_PASS_POST * out) / 44100;
    return decode && decode + part * 11 / 10 <= DSP_COP_MOST;
}

static bool cop_load_fits(const struct mp3entry *id3, unsigned int *stages)
{
    return cop_load_fits_as(id3, stages, true);
}

/* What the DSP does, as far as the COP's keeping up with it goes: the
   estimate (dsp_cost()) of its stages as set, so that the effects' rest, as
   in Cover Flow, is no change of it; Analog Effect's kind, whose tapes the
   estimate puts at the same; and the EQ's settings */
static uint32_t dsp_work(void)
{
    struct dsp_config *dsp = dsp_get_config(CODEC_IDX_AUDIO);
    const struct mp3entry *id3 = host->id3;
    const unsigned long freq = id3->frequency ? id3->frequency : 44100;
    const unsigned long in = (uint64_t)freq * dsp_get_pitch() / PITCH_SPEED_100;
    const unsigned long out = dsp_get_output_frequency(dsp);
    uint32_t work = dsp_cost(dsp, in, out, false) * TAPE_NUM_KINDS
                    + dsp_tape_kind();
    work = work * 31 + global_settings.eq_enabled;
    work = work * 31 + global_settings.eq_precut;
    for (int i = 0; i < EQ_NUM_BANDS; i++)
    {
        const struct eq_band_setting *band =
            &global_settings.eq_band_settings[i];
        work = work * 31 + band->type;
        work = work * 31 + band->cutoff;
        work = work * 31 + band->q;
        work = work * 31 + band->gain;
    }
    return work;
}

/* Nothing keeps the DSP on the CPU: the stages whose processing writes what
   is neither in IRAM nor in cache lines of its own (PBE, AFR, Surround, the
   compressor, timestretch at another speed); low latency (the EQ editor, the sound menus); USB audio's DSP */
static bool dsp_may_go(struct dsp_config *dsp)
{
    if (pcmbuf_low_latency())
        return false;
#ifdef HAVE_PITCHCONTROL
    if (dsp_proc_running(dsp, DSP_PROC_TIMESTRETCH))
        return false;
#endif
    if (dsp_proc_running(dsp, DSP_PROC_PBE) ||
        dsp_proc_running(dsp, DSP_PROC_AFR) ||
        dsp_proc_running(dsp, DSP_PROC_SURROUND) ||
        dsp_proc_running(dsp, DSP_PROC_COMPRESSOR))
        return false;
#ifdef USB_ENABLE_AUDIO
    if (usb_audio_get_active())
        return false;
#endif
    return true;
}

/* The UI is busy: its user works it, the screen on, as the music plays */
static bool ui_busy(void)
{
    if (!TIME_BEFORE(current_tick, button_input_tick() + DSP_COP_BUSY))
        return false;
#if defined(HAVE_LCD_ENABLE) || defined(HAVE_LCD_SLEEP)
    if (!lcd_active())
        return false;
#endif
    return mixer_channel_status(PCM_MIXER_CHAN_PLAYBACK) == CHANNEL_PLAYING;
}

/* A back-off holds the DSP on the CPU: for the run, or for a while after
   it (DSP_COP_AGAIN_AFTER) */
static bool dsp_held_back(void)
{
    return dsp_pinned || (dsp_backed &&
           TIME_BEFORE(current_tick, dsp_backed_tick + DSP_COP_AGAIN_AFTER));
}

/* The DSP should be on the COP now: to go there, or to stay. Not as covers
   roll (pcmbuf_ui_held()), when the CPU's DSP goes light as before. To go,
   not while a back-off holds it here, and with more PCM after one */
static bool dsp_cop_due(bool go)
{
    struct dsp_config *dsp = dsp_get_config(CODEC_IDX_AUDIO);
    if (!ui_busy() || pcmbuf_ui_held() || !dsp_may_go(dsp))
        return false;
    if (go && (dsp_held_back() || (host_waiting && host_waiting()) ||
               audio_pcmbuf_skip_pending() ||
               pcmbuf_unheard_ticks() < (dsp_backed ? DSP_COP_PCM_AGAIN
                                                    : DSP_COP_PCM_GO)))
        return false;
    return cop_load_fits(host->id3, NULL);
}

/* The CPU at its fastest while the DSP is on the COP and the UI busy: the
   two share the clock, and the COP's load would otherwise have its PCM run
   low, and the UI go slower than with the DSP on the CPU */
static void dsp_boost(bool on)
{
#ifdef HAVE_ADJUSTABLE_CPU_FREQ
    if (on != dsp_boosted)
    {
        dsp_boosted = on;
        cpu_boost(on);
    }
#else
    (void)on;
#endif
}

/* The COP asks for the DSP between two of the codec's inserts, all it sent
   of the samples before them done here (host_serve()). Given if it's due
   there, nothing waits for a pass here (dsp_format_settled()), it isn't
   light, and no thread other than the host's is taking it back: refused for
   one of the last three, the COP asks again on its next piece, and for
   anything else it stops asking until the policy wants it there again. The
   CPU's cache written back for the COP, which drops its own as it starts */
static bool dsp_cop_grant(void)
{
    struct dsp_config *dsp = dsp_get_config(CODEC_IDX_AUDIO);
    if (!dsh.want || !dsp_cop_due(true))
    {
        dsh.want = false;
        return false;
    }
    /* after a pass here of the insert the COP now sends as it is */
    if (!dsp_format_settled(dsp) || dsp_get_light())
        return false;

    const unsigned long in = dsp_get_input_frequency(dsp);
    const unsigned long out = dsp_get_output_frequency(dsp);
    if (!in || !out)
    {
        dsh.want = false;
        return false;
    }

    semaphore_wait(&dsp_busy, TIMEOUT_BLOCK);
    /* Not while another thread takes it back: the wait above may have
       ended at that thread's release, before it wrote what it takes it back
       for (codec_cop_dsp_home()). Nor with a change noted since the look
       above. Asked again on the COP's next piece */
    if (dsp_homing || !dsp_format_settled(dsp))
    {
        semaphore_release(&dsp_busy);
        return false;
    }
    commit_dcache();
    dsh.ratio = (uint32_t)(((uint64_t)out << 16) / in) + 1;
    dsh.cop_fresh = false;
    dsh.state = DSP_ON_COP;
    semaphore_release(&dsp_busy);
    dsp_stay_most = pcmbuf_unheard_ticks();
    dsp_boost(ui_busy());
    return true;
}

/* The DSP back on the CPU, once the piece the COP may be doing is done: the
   COP wrote its cache back after it, the CPU drops its own */
static void dsp_cop_reclaim(void)
{
    /* it may wait */
    if (!is_thread_context() || !ints_enabled())
        panicf("DSP taken back with interrupts off");

    if (semaphore_wait(&dsp_busy, DSP_COP_RECLAIM_MOST) != OBJ_WAIT_SUCCEEDED)
        panicf("DSP not back from the COP in %d s",
               DSP_COP_RECLAIM_MOST / HZ);
    if (dsh.state == DSP_ON_COP)
    {
        dsh.state = DSP_ON_CPU;
        commit_discard_dcache();
    }
    semaphore_release(&dsp_busy);
}

/* The COP's output in the ring, in ticks of PCM */
static unsigned int ring_out_ticks(void)
{
    const long frames = (long)(sh.out_made - host_out_taken);
    const unsigned long hz =
        dsp_get_output_frequency(dsp_get_config(CODEC_IDX_AUDIO));
    if (frames <= 0 || !hz)
        return 0;
    return (unsigned long)frames * HZ / hz;
}

/* The PCM's fall is the host's, not the COP's: the COP waits for room in
   the ring, whose output makes pcm DSP_COP_PCM_LOW or more. The host copies
   that into the PCM buffer as it goes on from this look (host_take()),
   save what it drops while a seek, pause or stop waits; the UI's thread had
   only kept the host from running, drawing for longer than the ring plays
   (Now Playing's two redraws at a Select, half a second on the Video). A
   back-off would give that host the DSP's work as well, and the ring would
   hold half as much music where the codec's samples are of 32 bits, as
   MP3's, AAC's and ALAC's are */
static bool dsp_host_behind(unsigned int pcm)
{
    return sh.room_wait && pcm + ring_out_ticks() >= DSP_COP_PCM_LOW;
}

/* PCM gone low with the DSP on the COP, and not for the host
   (dsp_host_behind()): the COP isn't keeping up, and the DSP goes back to
   the CPU (dsp_steer()), to go again after a while with
   more PCM (dsp_cop_due()). For the rest of the run, or until what it does
   changes, if this stay had reached DSP_COP_PCM_AGAIN, if a back-off came
   before it since the run's start or its last seek, or if it is the run's
   DSP_COP_BACKOFFS-th */
static void dsp_back_off(void)
{
    dsp_backoffs++;
    if (dsp_backed || dsp_stay_most >= DSP_COP_PCM_AGAIN ||
        dsp_backoffs >= DSP_COP_BACKOFFS)
        dsp_pinned = true;
    dsp_backed = true;
    dsp_backed_tick = current_tick;
    dsp_backed_work = dsp_work();
}

/* Afresh after a back-off: at a change of what the DSP does (work), or at a
   seek, which keeps one for the run and the run's count */
static void dsp_afresh(bool work)
{
    if (work)
    {
        dsp_pinned = false;
        dsp_backoffs = 0;
    }
    if (!dsp_pinned)
        dsp_backed = false;
}

/* The host's policy, at most once a tick: what it wants of the DSP's place,
   and the DSP back if it's on the COP and shouldn't be, or backs off */
static void dsp_steer(void)
{
    if (dsh.state == DSP_ON_COP)
    {
        const unsigned int pcm = pcmbuf_unheard_ticks();
        dsp_stay_most = MAX(dsp_stay_most, pcm);
        const bool low = pcm < DSP_COP_PCM_LOW && !dsp_host_behind(pcm);
        if (low)
            dsp_back_off();
        if (low || !dsp_cop_due(false))
        {
            dsh.want = false;
            dsp_cop_reclaim();
        }
    }
    else
    {
        if (dsp_backoffs && dsp_work() != dsp_backed_work)
            dsp_afresh(true);
        dsh.want = dsp_cop_due(true);
    }

    dsp_boost(dsh.state == DSP_ON_COP && ui_busy());
}

void codec_cop_dsp_arm(codec_cop_out_fn out, const struct mp3entry *id3)
{
    armed_out = out;
    armed_id3 = out ? id3 : NULL;
}

/* A setter's take-back on a thread other than the host's (the UI's, a
   PRIORITY_SYSTEM thread's) is counted until its release of dsp_busy has
   returned. That release may switch to the host waiting in a grant, which
   is refused (dsp_cop_grant()), as is any other grant before the setter is
   back from it; back, the setter writes before the host runs again. With
   the DSP on the CPU there is nothing to take back, and nothing to count:
   the setter writes before the host runs, and the change it noted holds a
   grant off until a pass here (dsp_changing()) */
void codec_cop_dsp_home(struct dsp_config *dsp)
{
    if (LIKELY(dsh.state != DSP_ON_COP) || CURRENT_CORE != CPU ||
        dsp_get_id(dsp) != CODEC_IDX_AUDIO)
        return;
    const bool other = thread_self() != host_thread;
    if (other)
        dsp_homing++;
    dsp_cop_reclaim();
    if (other)
        dsp_homing--;
}

void codec_cop_dsp_steer(void)
{
    if (dsh.armed && current_tick != dsp_steered)
    {
        dsp_steered = current_tick;
        dsp_steer();
    }
}

/* MP3, whose decoding has a thread of its own on the COP when it runs on
   the CPU, runs there itself only for a DSP worth taking there too, and
   that may go: the next run being playback's */
static bool mp3_on_cop(void)
{
    if (!armed_out || !armed_id3)
        return false;
    unsigned int stages;
    /* the whole track's: the effects as set, though Cover Flow rests them
       as it starts */
    const bool fits = cop_load_fits_as(armed_id3, &stages, false);
    return fits && stages >= DSP_COP_MP3_LEAST &&
           dsp_may_go(dsp_get_config(CODEC_IDX_AUDIO));
}

/* One record of the ring done, as the run on the CPU would have: false if
   there's none */
static bool host_take(unsigned char *bounce)
{
    const unsigned long tail = sh.tail;
    if (tail == sh.head)
        return false;

    const struct rec *r = (const struct rec *)(sh.ring + tail % COP_RING_SIZE);
    const int type = r->type;
    const size_t size = r->size;

    switch (type)
    {
    case REC_PCM:
    {
        const int count = r->a;
        const size_t bytes = r->b;
        const int buffers = r->c;
        void *ch2 = NULL;

        /* the DSP works in place: on a copy of the CPU's own, never on the
           ring, where lines of its cache could later be written back */
        memcpy(bounce, r + 1, bytes);
        if (buffers == 2)
        {
            ch2 = bounce + COP_BOUNCE_SIZE / 2;
            memcpy(ch2, (const unsigned char *)(r + 1) + bytes, bytes);
        }
        host->pcmbuf_insert(bounce, buffers == 2 ? ch2 : bounce, count);
        break;
    }
    case REC_ELAPSED:
        host->set_elapsed(r->a);
        break;
    case REC_OFFSET:
        host->set_offset(r->a);
        break;
    case REC_CONFIGURE:
        if (r->c)
        {
            /* the gains (cop_configure), copied out for the DSP to read */
            struct dsp_replay_gains gains;
            memcpy(&gains, r + 1, sizeof(gains));
            host->configure(r->a, (intptr_t)&gains);
        }
        else
            host->configure(r->a, r->b);
        break;
    case REC_OUT:
        /* counted as taken, before they go to the PCM buffer: a look of the
           policy while that waits for room there (codec_cop_out_callback())
           leaves the rest of them out of the ring's count, short of it */
        host_out_taken += r->a;
        host_out(r + 1, r->a, r->b > 0);
        break;
    case REC_ID3:
    {
        struct cop_id3 v;
        struct mp3entry *id3 = host->id3;
        memcpy(&v, r + 1, sizeof(v));
        if (r->a & ID3_LENGTH)
            id3->length = v.length;
        if (r->a & ID3_FREQUENCY)
            id3->frequency = v.frequency;
        if (r->a & ID3_BITRATE)
            id3->bitrate = v.bitrate;
        if (r->a & ID3_TAIL_TRIM)
            id3->tail_trim = v.tail_trim;
        break;
    }
    }

    sh.tail = tail + size;
    semaphore_release(&cop_sem);
    return true;
}

static void host_serve(unsigned char *bounce)
{
    const int req = sh.req;
    intptr_t reply = 0, reply2 = 0;

    switch (req)
    {
    case REQ_REFILL:
    {
        /* the buffer from pos, up to the window's room. It is asked for from
           the window's start (c), the bytes the COP has already not copied
           again, so that buffering's read position stays there while this
           waits: the data behind it can be freed then, and the codec may yet
           seek back into the window (FLAC's frame copy), which on the CPU it
           does without yielding. Where the buffer's contiguous run from
           there ends too soon after pos (its end), from pos itself, as
           before, the read position then at pos. Never from before where
           the read position is (host->curpos, after such a refill): what is
           behind it may be gone, and a seek there would rebuffer */
        const size_t pos = sh.arg[0];
        size_t from = sh.arg[2];
        if (host->curpos > (off_t)from && host->curpos <= (off_t)pos)
            from = host->curpos;
        const size_t ahead = pos - from;
        size_t got = 0;
        unsigned char *p = NULL;
        if (host->curpos == (off_t)from || host->seek_buffer(from))
            p = host->request_buffer(&got, ahead + sh.arg[1]);
        /* taken only with what request_buffer() promises past pos, or with
           the rest of the file: at the ring's end bufgetdata() cuts a
           request at the guard, measured from where it starts */
        if (p && got > ahead &&
            (got - ahead >= COP_WIN_LEAST ||
             (off_t)(from + got) >= host->filesize))
        {
            p += ahead;
            got -= ahead;
        }
        else if (p)
        {
            p = NULL;
            got = 0;
            if (host->seek_buffer(pos))
                p = host->request_buffer(&got, sh.arg[1]);
        }
        /* the wrap's copy into the guard was made in the CPU's cache */
        commit_dcache();
        reply = p ? (intptr_t)UNCACHED_ADDR(p) : 0;
        reply2 = p ? got : 0;
        break;
    }
    case REQ_SEEK:
        reply = host->seek_buffer(sh.arg[0]);
        break;
    default:
        /* the others after everything that came before them */
        while (host_take(bounce));
        switch (req)
        {
        case REQ_GET_COMMAND:
            reply = host->get_command(&reply2);
            break;
        case REQ_SEEK_COMPLETE:
        {
            /* the offset it sets from curpos is the codec's position, not
               where the host's last refill left it; only this thread reads
               curpos */
            const off_t pos = host->curpos;
            host->curpos = sh.arg[0];
            host->seek_complete();
            host->curpos = pos;
            dsp_afresh(false);
            break;
        }
        case REQ_LOOP_TRACK:
            reply = host->loop_track();
            break;
        case REQ_STRIP_FILESIZE:
            host->strip_filesize(sh.arg[0]);
            reply = host->filesize == sh.arg[0];
            break;
        case REQ_SYNC:
            break;
        case REQ_GRANT:
            reply = dsp_cop_grant();
            break;
        }
    }

    sh.reply[0] = reply;
    sh.reply[1] = reply2;
    sh.rep_seq = sh.req_seq;
    semaphore_release(&cop_sem);
}

void codec_cop_kick(void)
{
    if (host_running)
    {
        host_kicks++;
        host_kicked = true;
        semaphore_release(&host_sem);
    }
}

/* The formats whose codec asks for the whole file at once and plays it from
   there, in place (the emulators) */
static bool whole_file(int afmt)
{
    switch (afmt)
    {
    case AFMT_SID:
    case AFMT_NSF:
    case AFMT_MOD:
    case AFMT_SAP:
    case AFMT_CMC:
    case AFMT_CM3:
    case AFMT_CMR:
    case AFMT_CMS:
    case AFMT_DMC:
    case AFMT_DLT:
    case AFMT_MPT:
    case AFMT_MPD:
    case AFMT_RMT:
    case AFMT_TMC:
    case AFMT_TM8:
    case AFMT_TM2:
    case AFMT_AY:
#ifdef HAVE_FPU
    case AFMT_VTX:
#endif
    case AFMT_GBS:
    case AFMT_HES:
    case AFMT_SGC:
    case AFMT_VGM:
    case AFMT_KSS:
        return true;
    default:
        return false;
    }
}

/* sizes of the parts taken from the codec's buffer, in bytes, each a whole
   number of cache lines; the window's is the run's, and the bounce buffer's
   only where the codec's IRAM has no room for it */
#define COP_ID3_SIZE CACHEALIGN_UP(sizeof(struct mp3entry))
#define COP_TAKEN    (COP_STACK_SIZE + COP_ID3_SIZE + COP_RING_SIZE + \
                      CACHEALIGN_UP(COP_WIN_GUARD) + CACHEALIGN_SIZE)

int codec_cop_run(struct codec_api *api, int stereo_mode, int depth,
                  bool (*msg_waiting)(void), struct codec_cop_result *res)
{
    /* the DSP may go to the COP in this run only if it's the one armed */
    const codec_cop_out_fn out = armed_out;
    armed_out = NULL;
    armed_id3 = NULL;

    res->why = NULL;
    res->commanded = false;
    res->made_pcm = false;
    res->at_end = false;
    res->bounce_iram = false;
    res->stack_used = 0;

    /* the codec's buffer, its top taken here */
    size_t size;
    unsigned char *buf = api->codec_get_buffer(&size);

    /* the window: an emulator's holds the whole file, as it plays it from
       the one request it makes (one larger than the buffer can't fit) */
    const bool whole = whole_file(api->id3->codectype);
    size_t win_size = COP_WIN_SIZE;
    if (whole && api->filesize > COP_WIN_SIZE)
        win_size = api->filesize > (off_t)size ? size :
                   CACHEALIGN_UP((size_t)api->filesize);

    /* the CPU's bounce buffer, which the DSP reads and works on in place:
       in the codec's IRAM where the codec leaves room for it, as no one else
       uses that while it plays (a plugin with IRAM stops playback first) */
    size_t iram_size;
    unsigned char *iram = codec_iram_free(&iram_size);
    unsigned char *bounce = NULL;
    if (iram)
    {
        unsigned char *aligned = (unsigned char *)ALIGN_UP((uintptr_t)iram, 16);
        if (iram_size >= (size_t)(aligned - iram) + COP_BOUNCE_SIZE)
            bounce = aligned;
    }
    const size_t taken = COP_TAKEN + win_size + (bounce ? 0 : COP_BOUNCE_SIZE);

    if (!buf || size < taken + COP_MIN_HEAP)
    {
        res->why = "no room";
        return CODEC_COP_NOT_RUN;
    }
    unsigned char *top = (unsigned char *)
        ((uintptr_t)(buf + size) & ~(CACHEALIGN_SIZE - 1));
    unsigned char *stack  = top - COP_STACK_SIZE;
    unsigned char *id3    = stack - COP_ID3_SIZE;
    unsigned char *win    = id3 - CACHEALIGN_UP(win_size + COP_WIN_GUARD);
    unsigned char *ring   = win - COP_RING_SIZE;
    unsigned char *heap_end = ring;
    res->bounce_iram = bounce != NULL;
    if (!bounce)
        heap_end = bounce = ring - COP_BOUNCE_SIZE;

    host = api;
    ci_cop = *api;
    ci_cop.id3 = (struct mp3entry *)id3;
    memcpy(id3, api->id3, sizeof(struct mp3entry));
    ci_cop.codec_get_buffer = cop_get_buffer;
    ci_cop.pcmbuf_insert = cop_pcmbuf_insert;
    ci_cop.set_elapsed = cop_set_elapsed;
    ci_cop.read_filebuf = cop_read_filebuf;
    ci_cop.request_buffer = cop_request_buffer;
    ci_cop.advance_buffer = cop_advance_buffer;
    ci_cop.seek_buffer = cop_seek_buffer;
    ci_cop.seek_complete = cop_seek_complete;
    ci_cop.set_offset = cop_set_offset;
    ci_cop.configure = cop_configure;
    ci_cop.get_command = cop_get_command;
    ci_cop.loop_track = cop_loop_track;
    ci_cop.strip_filesize = cop_strip_filesize;
#if defined(DEBUG) || defined(SIMULATOR)
    ci_cop.debugf = cop_no_log;
#endif
#ifdef ROCKBOX_HAS_LOGF
    ci_cop.logf = cop_no_log;
#endif

    memset((void *)&sh, 0, sizeof(sh));
    sh.ring = UNCACHED_ADDR(ring);
    sh.win = win;
    sh.win_size = win_size;
    sh.whole = whole;
    sh.heap = buf;
    sh.heap_size = heap_end - buf;
    sh.id3 = (struct mp3entry *)id3;
    sh.id3_sent.length = api->id3->length;
    sh.id3_sent.frequency = api->id3->frequency;
    sh.id3_sent.bitrate = api->id3->bitrate;
    sh.id3_sent.tail_trim = api->id3->tail_trim;
    sh.stereo_mode = stereo_mode;
    sh.depth = depth;
    sh.win_pos = api->curpos;
    sh.cmd_pending = true;
    semaphore_init(&host_sem, 1, 0);
    semaphore_init(&cop_sem, 1, 0);

    /* the DSP on the CPU, as between runs */
    if (!dsp_busy_made)
    {
        semaphore_init(&dsp_busy, 1, 1);
        dsp_busy_made = true;
    }
    host_out = out;
    host_out_taken = 0;
    host_waiting = msg_waiting;
    host_thread = thread_self();
    dsp_backed = dsp_pinned = false;
    dsp_backoffs = 0;
    dsp_steered = current_tick - 1;
    dsh.want = false;
    dsh.cop_fresh = false;
    dsh.armed = out != NULL;

    /* the codec at its view; the CPU's cache of the codec, the id3 copy and
       the rest written back for the COP to read */
    struct codec_api *loaded = codec_set_api(&ci_cop);
    commit_dcache();

    const unsigned int id = create_thread(codec_cop_thread, stack, COP_STACK_SIZE,
                                          0, "codec cop"
                                          IF_PRIO(, PRIORITY_PLAYBACK)
                                          IF_COP(, COP));
    if (id == 0)
    {
        dsh.armed = false;
        codec_set_api(loaded);
        res->why = "no thread";
        return CODEC_COP_NOT_RUN;
    }

    host_kicked = false;
    host_running = true;
    while (1)
    {
        const bool waiting = msg_waiting ? msg_waiting() : true;
        if (waiting)
            host_kicked = false;
        sh.cmd_pending = waiting;
        codec_cop_dsp_steer();
        if (sh.rep_seq != sh.req_seq)
        {
            const unsigned int kicks = host_kicks;
            host_serve(bounce);
            /* the message a kick told of may have been taken in there (by
               get_command, or by a seek's end taking the RUN message): with
               none waiting now and no kick since, none is coming */
            if (host_kicks == kicks && !(msg_waiting ? msg_waiting() : true))
                host_kicked = false;
        }
        else if (host_take(bounce))
            ;
        else if (sh.ended)
        {
            while (host_take(bounce));
            break;
        }
        else
            /* kicked by a sender this thread runs above (its priority
               raised as PCM ran low), the message isn't in the queue yet:
               the sender queues it when this waits, seen at the next tick */
            semaphore_wait(&host_sem, host_kicked ? 1 : HZ/10);
    }
    host_running = false;

    /* the DSP back here, as between runs */
    dsh.want = false;
    if (dsh.state == DSP_ON_COP)
        dsp_cop_reclaim();
    dsh.armed = false;
    dsp_boost(false);

    thread_wait(id);
    /* what the COP changed of the codec, fresh for the CPU */
    commit_discard_dcache();
    codec_set_api(loaded);

    /* how deep its stack went: create_thread() filled it */
    const uint32_t *word = (const uint32_t *)stack;
    while ((const unsigned char *)word < top && *word == 0xdeadbeefu)
        word++;
    res->stack_used = top - (const unsigned char *)word;

    res->commanded = sh.commanded;
    res->made_pcm = sh.made_pcm;
    res->at_end = ci_cop.curpos >= ci_cop.filesize;
    return sh.status;
}

/** --- The switch, and the log --- **/

bool codec_cop_wanted(int afmt)
{
    switch (afmt)
    {
    case AFMT_MPA_L1:
    case AFMT_MPA_L2:
    case AFMT_MPA_L3:
#if CODEC_COP_MP3
        return true;
#else
        return mp3_on_cop();
#endif
    case AFMT_MP4_AAC:
    case AFMT_MP4_AAC_HE:
    case AFMT_MP4_ALAC:
    case AFMT_FLAC:
    case AFMT_OGG_VORBIS:
    case AFMT_OPUS:
    case AFMT_SPEEX:
    case AFMT_WAVPACK:
    case AFMT_APE:
    case AFMT_MPC_SV7:
    case AFMT_MPC_SV8:
    case AFMT_WMA:
    case AFMT_WMAPRO:
    case AFMT_A52:
    case AFMT_RM_AC3:
    case AFMT_RM_COOK:
    case AFMT_RM_ATRAC3:
    case AFMT_OMA_ATRAC3:
    case AFMT_RM_AAC:
    case AFMT_AAC_BSF:
    case AFMT_TTA:
    case AFMT_SHN:
    case AFMT_PCM_WAV:
    case AFMT_AIFF:
    case AFMT_AU:
    case AFMT_WAVE64:
    case AFMT_VOX:
    case AFMT_SMAF:
    case AFMT_ADX:
    case AFMT_DSD:
    /* the emulators */
    case AFMT_SID:
    case AFMT_NSF:
    case AFMT_MOD:
    case AFMT_SAP:
    case AFMT_CMC:
    case AFMT_CM3:
    case AFMT_CMR:
    case AFMT_CMS:
    case AFMT_DMC:
    case AFMT_DLT:
    case AFMT_MPT:
    case AFMT_MPD:
    case AFMT_RMT:
    case AFMT_TMC:
    case AFMT_TM8:
    case AFMT_TM2:
    case AFMT_AY:
    case AFMT_GBS:
    case AFMT_HES:
    case AFMT_SGC:
        return true;
    /* SPC decodes on the COP by a thread of its own, as MP3 does for a run
       on the CPU. KSS's and VGM's emulators take so
       much of the codec's buffer (435 and 343 of 512 KB) that what a run
       there needs is never left. WMA Voice has no metadata parser, so it
       never plays; VTX is built only with an FPU */
    default:
        return false;
    }
}

static unsigned short on_cop[AFMT_NUM_CODECS], on_cpu[AFMT_NUM_CODECS];
static unsigned short fell_back, ended_on_error;
static bool ended_said[AFMT_NUM_CODECS];

void codec_cop_count(int afmt, bool cop, const char *why)
{
    if ((unsigned)afmt >= AFMT_NUM_CODECS)
        return;
    if (cop)
        on_cop[afmt]++;
    else
        on_cpu[afmt]++;

    /* a track that was to run on the COP and didn't, with why: given only
       for one (run_codec_on_cop()) */
    if (!cop && why)
    {
        fell_back++;
        health_note("codec: %s on the CPU: %s", get_codec_string(afmt), why);
    }
}

/* A run on the COP that the codec's own error ended after sound began or a
   seek, as it ends on the CPU (run_codec_on_cop()): counted, and the song
   named, as many as health_note_song() lets; past them said once a format
   until the next counts line, so that a playlist of such files doesn't
   fill the RAM log and lose the counts line itself. Without a path, one
   that gave no sound, only counted: run_codec() names it */
void codec_cop_note_ended(int afmt, const char *path)
{
    if ((unsigned)afmt >= AFMT_NUM_CODECS)
        return;
    ended_on_error++;
    if (!path || health_note_song(path, "codec: %s ended on an error on the"
                                  " COP after sound began or a seek",
                                  get_codec_string(afmt)))
        return;
    if (ended_said[afmt])
        return;
    ended_said[afmt] = true;
    health_note("codec: %s ended on an error on the COP after sound began "
                "or a seek", get_codec_string(afmt));
}

void codec_cop_note_counts(void)
{
    char line[200];
    int len = 0;
    for (int pass = 0; pass < 2; pass++)
    {
        const unsigned short *n = pass ? on_cpu : on_cop;
        bool any = false;
        for (int i = 0; i < AFMT_NUM_CODECS; i++)
        {
            if (!n[i])
                continue;
            if (len < (int)sizeof(line))
                len += snprintf(line + len, sizeof(line) - len, "%s%s %u",
                                any ? ", " : (len ? "; on the CPU " :
                                (pass ? "on the CPU " : "on the COP ")),
                                get_codec_string(i), n[i]);
            any = true;
        }
    }
    if (len)
        health_note("codec runs since the last line: %s; fell back %u; ended "
                    "on an error %u", line, fell_back, ended_on_error);
    memset(on_cop, 0, sizeof(on_cop));
    memset(on_cpu, 0, sizeof(on_cpu));
    memset(ended_said, 0, sizeof(ended_said));
    fell_back = 0;
    ended_on_error = 0;
}
#endif /* HAVE_CODEC_COP */
