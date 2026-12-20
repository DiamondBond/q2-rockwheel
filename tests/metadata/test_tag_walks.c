/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2026 Sergei Sarkisian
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

/* The tag parsers' walks over a file's atoms, chunks, objects and frames,
 * on make_tag_walks.py's files, with the iPod's lseek() (device_lseek()).
 * Each file is read in a process of its own, which a stack overflow (ASan)
 * or a walk that doesn't end (check_time_limit()) ends; what it read is
 * printed, for the Makefile to compare with what was read before, and
 * checked against cases.txt: read, refused, or read as another file is,
 * but for the places in the file ("@" lines). For a parser whose strings are
 * in id3v2buf alone, the id3v1buf after it is poisoned (ASan) while it reads,
 * so that a string kept past id3v2buf's end ends the file's process.
 *
 *     test_tag_walks <make_tag_walks.py's folder> <what they read, to write>
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sanitizer/asan_interface.h>

#include "metadata.h"
#include "metadata_parsers.h"
#include <codecs/librm/rm.h>
#include "stubs.h"

#include "check.h"

/* the CPU time a file may take: the files are read in milliseconds */
#define TIME_LIMIT 10
#define MAX_CASES 1024

/* misc.c's, which the parsers call and the tests don't link */
int string_option(const char *option, const char *const oplist[],
                  bool ignore_case)
{
    for (int i = 0; oplist[i] != NULL; i++)
        if ((ignore_case ? strcasecmp : strcmp)(oplist[i], option) == 0)
            return i;
    return -1;
}

/* The parsers' lseek() (the Makefile's -Dsim_lseek=device_lseek): as the
 * iPod's, whose off_t is 32 bits, an offset counts by its low 32 bits,
 * signed; and a place before the start or past the end is refused with
 * EINVAL, as firmware/common/file.c refuses it. The place returned is the
 * caller's own 64-bit sum, whose low 32 bits are the iPod's answer, so
 * that the caller's comparisons with it go as on the iPod. */
off_t device_lseek(int fd, off_t offset, int whence)
{
    struct stat st;
    off_t base;

    if (fstat(fd, &st) != 0)
        return -1;
    switch (whence)
    {
    case SEEK_SET:
        base = 0;
        break;
    case SEEK_CUR:
        base = lseek(fd, 0, SEEK_CUR);
        break;
    case SEEK_END:
        base = st.st_size;
        break;
    default:
        errno = EINVAL;
        return -1;
    }
    const off_t pos = base + (int32_t)offset;
    if (pos < 0 || pos > st.st_size)
    {
        errno = EINVAL;
        return -1;
    }
    lseek(fd, pos, SEEK_SET);
    return base + offset;
}

static const struct parser {
    const char *name;
    bool (*parse)(int fd, struct mp3entry *id3);
    unsigned int afmt;
    bool v2buf_only;    /* its strings in id3v2buf alone, not id3v1buf */
} parsers[] = {
    { "mp4",  get_mp4_metadata,  AFMT_MP4_AAC },
    { "mp3",  get_mp3_metadata,  AFMT_MPA_L3 },
    { "aiff", get_aiff_metadata, AFMT_AIFF },
    { "nsf",  get_nsf_metadata,  AFMT_NSF, true },
    { "ay",   get_ay_metadata,   AFMT_AY, true },
    { "rm",   get_rm_metadata,   AFMT_RM_COOK },
    { "smaf", get_smaf_metadata, AFMT_SMAF },
    { "asf",  get_asf_metadata,  AFMT_WMA },
    { "wave", get_wave_metadata, AFMT_PCM_WAV },
    { "wave64", get_wave64_metadata, AFMT_WAVE64 },
};

/* what a file read: a line for each field that isn't 0 or NULL */
struct dump {
    char text[32768];
    size_t len;
};

static void put(struct dump *d, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
static void put(struct dump *d, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(d->text + d->len, sizeof(d->text) - d->len,
                            fmt, ap);
    va_end(ap);
    if (n > 0)
        d->len = MIN(d->len + n, sizeof(d->text) - 1);
}

static void put_text(struct dump *d, const char *key, const char *s)
{
    if (!s)
        return;
    put(d, "%s=\"", key);
    for (; *s; s++)
        put(d, (unsigned char)*s < 0x20 || *s == '"' || *s == '\\'
               ? "\\x%02x" : "%c", (unsigned char)*s);
    put(d, "\"\n");
}

#define NUM(d, key, v) \
    do { if (v) put(d, "%s=%lld\n", key, (long long)(v)); } while (0)

static void chapter(void *ctx, unsigned long ms, const char *title)
{
    struct dump *d = ctx;
    put(d, "chapter %lu ", ms);
    put_text(d, "title", title);
}

static void dump_entry(struct dump *d, int fd, const struct mp3entry *id3)
{
    put_text(d, "title", id3->title);
    put_text(d, "artist", id3->artist);
    put_text(d, "album", id3->album);
    put_text(d, "albumartist", id3->albumartist);
    put_text(d, "composer", id3->composer);
    put_text(d, "grouping", id3->grouping);
    put_text(d, "comment", id3->comment);
    put_text(d, "genre", id3->genre_string);
    put_text(d, "disc", id3->disc_string);
    put_text(d, "track", id3->track_string);
    put_text(d, "year_string", id3->year_string);
    put_text(d, "mb_track_id", id3->mb_track_id);
    put_text(d, "artist_sort", id3->artist_sort);
    put_text(d, "albumartist_sort", id3->albumartist_sort);
    put_text(d, "album_sort", id3->album_sort);
    put_text(d, "title_sort", id3->title_sort);
    put_text(d, "composer_sort", id3->composer_sort);
    put_text(d, "copyright", id3->copyright);
    NUM(d, "discnum", id3->discnum);
    NUM(d, "tracknum", id3->tracknum);
    NUM(d, "year", id3->year);
    NUM(d, "layer", id3->layer);
    NUM(d, "id3version", id3->id3version);
    NUM(d, "id3v1len", id3->id3v1len);
    NUM(d, "id3v2len", id3->id3v2len);
    NUM(d, "codectype", id3->codectype);
    NUM(d, "bits_per_sample", id3->bits_per_sample);
    NUM(d, "bitrate", id3->bitrate);
    NUM(d, "frequency", id3->frequency);
    NUM(d, "length", id3->length);
    NUM(d, "samples", id3->samples);
    NUM(d, "lead_trim", id3->lead_trim);
    NUM(d, "tail_trim", id3->tail_trim);
    NUM(d, "frame_count", id3->frame_count);
    NUM(d, "bytesperframe", id3->bytesperframe);
    NUM(d, "vbr", id3->vbr);
    NUM(d, "has_toc", id3->has_toc);
    NUM(d, "needs_upsampling_correction", id3->needs_upsampling_correction);
    NUM(d, "track_level", id3->track_level);
    NUM(d, "album_level", id3->album_level);
    NUM(d, "track_gain", id3->track_gain);
    NUM(d, "album_gain", id3->album_gain);
    NUM(d, "track_peak", id3->track_peak);
    NUM(d, "album_peak", id3->album_peak);
    NUM(d, "compilation", id3->compilation);
    NUM(d, "advisory", id3->advisory);
    NUM(d, "is_asf_stream", id3->is_asf_stream);
    NUM(d, "@filesize", id3->filesize);
    NUM(d, "@first_frame_offset", id3->first_frame_offset);
#ifdef HAVE_ALBUMART
    if (id3->has_embedded_albumart)
    {
        put(d, "albumart type=%d size=%d\n", (int)id3->albumart.type,
            id3->albumart.size);
        NUM(d, "@albumart.pos", id3->albumart.pos);
    }
#endif
    if (id3->has_embedded_cuesheet)
    {
        put(d, "cuesheet size=%d encoding=%d\n", id3->embedded_cuesheet.size,
            (int)id3->embedded_cuesheet.encoding);
        NUM(d, "@cuesheet.pos", id3->embedded_cuesheet.pos);
    }
    if (id3->has_embedded_lyrics)
    {
        put(d, "lyrics size=%d encoding=%d\n", id3->embedded_lyrics.size,
            (int)id3->embedded_lyrics.encoding);
        NUM(d, "@lyrics.pos", id3->embedded_lyrics.pos);
    }
    if (id3->synced_lyrics.size)
    {
        put(d, "synced_lyrics size=%d unsync=%d\n", id3->synced_lyrics.size,
            id3->synced_lyrics.unsync);
        NUM(d, "@synced_lyrics.pos", id3->synced_lyrics.pos);
    }
    if (id3->embedded_comment.size)
    {
        put(d, "comment_text size=%d encoding=%d\n",
            id3->embedded_comment.size, (int)id3->embedded_comment.encoding);
        NUM(d, "@comment_text.pos", id3->embedded_comment.pos);
    }

    const struct embedded_chapters *e = &id3->embedded_chapters;
    if (e->source)
    {
        put(d, "chapters source=%d\n", e->source);
        NUM(d, "@chapters.size", e->size);
        NUM(d, "@chapters.pos", e->pos);
        /* as apps/chapters.c reads them */
        if (device_lseek(fd, e->pos, SEEK_SET) >= 0)
        {
            if (e->source == CHAPTERS_ID3V23 || e->source == CHAPTERS_ID3V24)
                id3_read_chapters(fd, e->size, e->source == CHAPTERS_ID3V24,
                                  chapter, d);
            else
                mp4_read_chapters(fd, e->size, e->source == CHAPTERS_MP4_CHPL,
                                  chapter, d);
        }
    }
}

/* what rm.c leaves the RealMedia codecs, in id3v2buf as get_rm_metadata()
   places it: a lost DATA object shows as its packets and place gone */
static void dump_rm_context(struct dump *d, const struct mp3entry *id3)
{
    const RMContext *rmctx =
        (const RMContext *)(((intptr_t)id3->id3v2buf + 3) & ~3);
    put(d, "rm codec_type=%d nb_packets=%lu duration=%lu bit_rate=%lu "
           "flags=0x%x\n", (int)rmctx->codec_type,
        (unsigned long)rmctx->nb_packets, (unsigned long)rmctx->duration,
        (unsigned long)rmctx->bit_rate, rmctx->flags);
    put(d, "rm sample_rate=%u nb_channels=%u sub_packet_h=%u "
           "block_align=%u sub_packet_size=%u extradata_size=%lu\n",
        rmctx->sample_rate, rmctx->nb_channels, rmctx->sub_packet_h,
        rmctx->block_align, rmctx->sub_packet_size,
        (unsigned long)rmctx->extradata_size);
    NUM(d, "@rm.data_offset", rmctx->data_offset);
}

/* the file read as get_metadata_afmt() reads it, with flags */
static bool read_file(const char *name, const struct parser *p, int flags,
                      struct dump *d)
{
    static struct mp3entry id3;
    const int fd = open(name, O_RDONLY);
    if (fd < 0)
    {
        perror(name);
        exit(2);
    }
    memset(&id3, 0, sizeof(id3));
    id3.codectype = p->afmt;
    id3.read_sort_fields = flags & METADATA_SORT_FIELDS;
    id3.read_copyright = flags & METADATA_COPYRIGHT;
    id3.read_all_genres = flags & METADATA_ALL_GENRES;
    id3.tracknum = -1;

    if (p->v2buf_only)
        ASAN_POISON_MEMORY_REGION(id3.id3v1buf, sizeof(id3.id3v1buf));
    const bool ok = p->parse(fd, &id3);
    ASAN_UNPOISON_MEMORY_REGION(id3.id3v1buf, sizeof(id3.id3v1buf));
    d->len = 0;
    d->text[0] = 0;
    if (ok)
    {
        dump_entry(d, fd, &id3);
        if (!strcmp(p->name, "mp4") && mp4_protected(fd))
            put(d, "protected\n");
        if (!strcmp(p->name, "rm"))
            dump_rm_context(d, &id3);
    }
    close(fd);
    return ok;
}

static bool has_line(const char *text, const char *line, size_t len)
{
    for (const char *s = text; *s; )
    {
        const char *end = strchr(s, '\n');
        const size_t n = end ? (size_t)(end - s) : strlen(s);
        if (n == len && !memcmp(s, line, len))
            return true;
        s += n + (end != NULL);
    }
    return false;
}

/* the lines of a not in b, each after mark */
static void put_missing(struct dump *out, const char *a, const char *b,
                        char mark)
{
    for (const char *s = a; *s; )
    {
        const char *end = strchr(s, '\n');
        const size_t n = end ? (size_t)(end - s) : strlen(s);
        if (!has_line(b, s, n))
            put(out, "  %c %.*s\n", mark, (int)n, s);
        s += n + (end != NULL);
    }
}

/* The child: the file read without the flags and with them all, written
 * to out: "read" or "refused", the fields indented, then those the flags
 * add ("+") or take away ("-") */
static void read_case(const char *name, const struct parser *p, FILE *out)
{
    static struct dump plain, flagged, all;
    const int flags = METADATA_SORT_FIELDS | METADATA_COPYRIGHT
                      | METADATA_ALL_GENRES;

    check_failed = 0;
    check_time_limit(TIME_LIMIT);
    const bool ok = read_file(name, p, 0, &plain);
    const bool ok_flagged = read_file(name, p, flags, &flagged);

    all.len = 0;
    all.text[0] = 0;
    put(&all, "%s\n", ok ? "read" : "refused");
    for (const char *s = plain.text; *s; )
    {
        const char *end = strchr(s, '\n');
        const size_t n = end ? (size_t)(end - s) : strlen(s);
        put(&all, "  %.*s\n", (int)n, s);
        s += n + (end != NULL);
    }
    if (ok_flagged != ok)
        put(&all, "  with the flags: %s\n", ok_flagged ? "read" : "refused");
    put_missing(&all, flagged.text, plain.text, '+');
    put_missing(&all, plain.text, flagged.text, '-');
    fputs(all.text, out);
}

struct result {
    char name[128];
    char *text;     /* what the child wrote, or why it ended */
};

/* the file read in a child, whose end is reported where it isn't its own */
static char *run_case(const char *name, const struct parser *p)
{
    int fds[2];
    if (pipe(fds) != 0)
    {
        perror("pipe");
        exit(2);
    }
    fflush(NULL);
    const pid_t pid = fork();
    if (pid < 0)
    {
        perror("fork");
        exit(2);
    }
    if (pid == 0)
    {
        /* for ASan's report of a stack overflow: a child of fork() on macOS
           has no signal stack of its own, and the overflow ends it with
           SIGILL, unreported */
        static char signal_stack[1 << 16];
        const stack_t ss = { .ss_sp = signal_stack,
                             .ss_size = sizeof(signal_stack) };
        sigaltstack(&ss, NULL);
        close(fds[0]);
        FILE *out = fdopen(fds[1], "w");
        read_case(name, p, out);
        fclose(out);
        _exit(0);
    }
    close(fds[1]);

    size_t size = 4096, len = 0;
    char *text = malloc(size);
    ssize_t n;
    while ((n = read(fds[0], text + len, size - len - 1)) > 0)
    {
        len += n;
        if (size - len < 256)
            text = realloc(text, size *= 2);
    }
    close(fds[0]);
    text[len] = 0;

    int status;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
        return text;
    free(text);
    char why[128];
    if (WIFSIGNALED(status))
        snprintf(why, sizeof(why), "ended by signal %d (%s)\n",
                 WTERMSIG(status), strsignal(WTERMSIG(status)));
    else if (WEXITSTATUS(status) == CHECK_TIMED_OUT)
        snprintf(why, sizeof(why), "still reading after %d s\n", TIME_LIMIT);
    else
        snprintf(why, sizeof(why), "ended with %d (a sanitizer's report)\n",
                 WEXITSTATUS(status));
    return strdup(why);
}

/* the text without its "@" lines, the places in the file */
static void without_places(const char *text, struct dump *out)
{
    out->len = 0;
    out->text[0] = 0;
    for (const char *s = text; *s; )
    {
        const char *end = strchr(s, '\n');
        const size_t n = end ? (size_t)(end - s) : strlen(s);
        if (!memchr(s, '@', n))
            put(out, "%.*s\n", (int)n, s);
        s += n + (end != NULL);
    }
}

int main(int argc, char **argv)
{
    static struct result results[MAX_CASES];
    int count = 0;
    char path[1024], line[512];

    if (argc != 3)
    {
        fprintf(stderr, "test_tag_walks <make_tag_walks.py's folder> "
                        "<what they read, to write>\n");
        return 2;
    }
    FILE *out = fopen(argv[2], "w");
    if (!out)
    {
        perror(argv[2]);
        return 2;
    }
    simfs_root(argv[1]);
    snprintf(path, sizeof(path), "%s/cases.txt", argv[1]);
    FILE *cases = fopen(path, "r");
    if (!cases)
    {
        perror(path);
        return 2;
    }

    while (fgets(line, sizeof(line), cases) && count < MAX_CASES)
    {
        char name[128], parser[16], expect[16], ref[128] = "";
        if (sscanf(line, "%127s %15s %15s %127s", name, parser, expect,
                   ref) < 3)
            continue;
        const struct parser *p = NULL;
        for (size_t i = 0; i < ARRAYLEN(parsers); i++)
            if (!strcmp(parsers[i].name, parser))
                p = &parsers[i];
        if (!p)
        {
            fprintf(stderr, "%s: no parser %s\n", name, parser);
            return 2;
        }

        struct result *r = &results[count++];
        snprintf(r->name, sizeof(r->name), "%s", name);
        snprintf(path, sizeof(path), "/%s", name);
        r->text = run_case(path, p);
        fprintf(out, "%s: %s", name, r->text);
        fflush(out);

        check_case = name;
        if (!strcmp(expect, "refused"))
            CHECK(!strcmp(r->text, "refused\n"));
        else
            CHECK(!strncmp(r->text, "read\n", 5));
        if (!strcmp(expect, "as"))
        {
            const struct result *other = NULL;
            for (int i = 0; i < count - 1; i++)
                if (!strcmp(results[i].name, ref))
                    other = &results[i];
            CHECK(other != NULL);
            if (other)
            {
                static struct dump a, b;
                without_places(r->text, &a);
                without_places(other->text, &b);
                CHECK(!strcmp(a.text, b.text));
            }
        }
        check_case = NULL;
    }
    fclose(cases);
    fclose(out);
    return check_done("tagwalks");
}
