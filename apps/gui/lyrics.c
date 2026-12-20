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
#include <stdio.h>
#include <string.h>
#include <limits.h>
#include "string-extra.h"
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "dir.h"
#include "font.h"
#include "lcd.h"
#include "misc.h"
#include "settings.h"
#include "rbunicode.h"
#include "lyrics.h"
#include "line.h"
#include "itunesdb.h"
#include "tagtree.h"
#include "skin_engine/cover_palette.h"
#include "ui_theme.h"
#include "audio.h"
#include "playback.h"
#include "splash.h"
#include "lang.h"
#include "debug.h"

/* as read from the file, and as UTF-8 which can take up to twice as much */
#define LYRICS_RAW_SIZE  8192
#define LYRICS_TEXT_SIZE (2 * LYRICS_RAW_SIZE)
#define LYRICS_MAX_LINES 512
#define LYRICS_MAX_TIMES 512
/* .lrc files for tracks whose own names say nothing, as Finder's */
#define LYRICS_DIR       "/Lyrics"
/* the view stays where the wheel left it this long, then follows again */
#define LYRICS_HOLD      (4*HZ)
/* Synced lyrics' view moves on to a line with words' times in time to read
   it (times_lead()), in ms: LYRICS_LEAD before it is first heard, at its
   first word's time, or its own for text before that word, but not before
   the line before is seen to end, nor after the line is first heard. To a
   line without words' times, an empty one too, it moves on at the line's
   own time, which is often ahead of the singing already, as it does to one
   first heard no earlier than the next line's time. Lines of one time come
   together, all but the last passed over as before, as the one of them with
   words' times heard first would: a translation without them comes with its
   line. A line keeps the view at least as long as it did at the lines' own
   times, or LYRICS_SHOWN_MIN if that is less, where that does not keep the
   next line from the view as it is first heard: in very fast short lines
   the lead shrinks so that each line keeps its old time */
#define LYRICS_LEAD       300
#define LYRICS_SHOWN_MIN  500

/* aligned for words[], which it holds once the file read into it is
   decoded into text and parsed */
static unsigned char raw[LYRICS_RAW_SIZE] __attribute__((aligned(4)));
static char text[LYRICS_TEXT_SIZE];
/* the text in text[] is the start of a longer one, which the read cut at
   LYRICS_RAW_SIZE, or the import at ITUNESDB_NOTES_MAX (text_cut_mark()) */
static bool text_cut;
static struct {
    unsigned short start, len; /* in text */
    short time;                /* the timed line it shows, or -1 */
    signed char form;          /* of the ideographs of its whole line */
} lines[LYRICS_MAX_LINES];
static int line_count;
static int top_line;           /* of the header's lines and the text's */
static int rows_shown = 1;
/* the lines a theme's header takes before the text, scrolling away with it
   (lyrics_load()'s head) */
static int head_lines;

/* Synced lyrics, as LRC has them and a SYLT frame is read into
   (read_sylt()): when each line is sung, in ms, in that order; none for
   plain text */
static struct timed_line {
    long ms;
    unsigned short start, len; /* in text */
    short line;                /* its first line in lines[] */
    short lead;                /* the view on it this long before ms, after
                                  it where less than 0 */
} times[LYRICS_MAX_TIMES];
static int time_count;
/* the line sung now, as the view has it: from as the view moves on to it,
   a moment before it is first heard (times_lead()), its words still lit at
   their own times; -1 before the first */
static int current = -1;
static long hold_until;

/* An enhanced LRC times each word too, <mm:ss.xx> before it: where each
   starts in text and when, in ms after its line's first time, so that a
   line sung again (a chorus timed more than once) has its words sung again
   with it; a SYLT frame's entries in a line are its words. In raw[],
   which holds the file only until it is parsed: no memory of their own.
   In text order, as the lines are packed there */
struct lyrics_word {
    unsigned short at;         /* its first byte in text */
    unsigned short ms;         /* after its line's first time; with
                                  WORD_END, at the line's end, when the
                                  line's last word ends */
};
#define WORD_END   0x8000
#define WORD_MS(w) ((long)((w).ms & 0x7fff))
#define LYRICS_MAX_WORDS ((int)(LYRICS_RAW_SIZE / sizeof(struct lyrics_word)))
static struct lyrics_word *const words = (struct lyrics_word *)raw;
static int word_count;

/* The large view (Large Lyrics): synced lyrics in a font of their own, far
   larger than the lists', within margins of a 25th of the width; from the
   line at its top (big_anchor), the line sung now unless the wheel moved
   it, each line's rows a font's height apart and half of that between
   lines, as many rows as fit whole; the line sung now lit word by word,
   those to come faint, those sung gone. Not for plain lyrics, nor for those
   with a letter of an alphabet the font lacks or more characters than its
   cache holds (big_alphabet()) */
#if LCD_HEIGHT >= 240
#define LARGE_FONT   FONT_DIR "/37-Inter-Bold-Lyrics.fnt"
#else
#define LARGE_FONT   FONT_DIR "/28-Inter-Bold-Lyrics.fnt"
#endif
/* the glyphs its cache is made for, of which it holds 126: all of a song's
   lyrics, read as they are loaded (big_glyphs_read()), the disk busy for
   them anyway, so that the font's own glyphs aren't read as they are drawn;
   a song in one alphabet has 55 to 80, one in Latin and Cyrillic both about
   110 (big_alphabet()). A sign past the font's last, U+266B, comes from the
   fallback font, Unifont, as it does in today's view */
#define LARGE_GLYPHS 128
static int large_font = -1;    /* loaded (lyrics_large_apply()), or -1 */
static bool large_due;         /* to be loaded at the next start from stopped:
                                  turned on from another thread, or while
                                  recording */
static bool large_started;     /* by the skins' first load */
static unsigned int large_thread; /* that loads it: the one of the skins */

static bool big;               /* the lyrics loaded are in the large view */
static int big_anchor = -1;    /* the timed line at its top, -1 the first */
/* The sweep: the word being sung lit across from its start to its end, a
   soft edge of a third of the font's height ahead of what is lit, its
   columns each drawn alone in its own mix of the two colours, so that it
   takes no memory; its frame every LYRICS_SWEEP_TICKS while a word is
   sung, only the rows whose light moved drawn again and pushed, each
   alone. sweep_at: the song's time for it (sweep_time()) */
#define LYRICS_SWEEP_TICKS 3
#define BIG_ROWS 16            /* of a line, lit; a longer one's rest faint */
static long sweep_at;
/* how a row of the line sung now is lit: to sung in its colour, from there
   to edge in the soft edge, whose front is at front (0 with no edge), the
   rest still to be sung; in pixels of the row */
struct row_lit {
    short sung, edge, front;
};
/* the rows of the line sung now as drawn, of the timed line big_live */
static int big_live = -1;
static int big_rows;
static short big_row_y[BIG_ROWS];   /* each one's top in the viewport, or -1 */
static struct row_lit big_lit[BIG_ROWS];
/* a line taller than the view at its top: its rows passed over, so that
   the one being sung shows (big_skip_at()); big_fit: the rows it holds */
static int big_skip;
static int big_fit = BIG_ROWS;
/* A long pause, as Apple Music shows one: three round dots in the place of
   the line sung now, the lines to come below them, lit one after another so
   that they count down to the next line. Where the view is at a pause, an
   empty timed line, or before the first line, and the next line comes on
   LYRICS_DOTS_MIN or more after the pause starts (big_pause()); a shorter
   one, a breath between lines as most of lrclib's of 2 to 4 s are, stays as
   it was, the next line at the top, faint. All three are lit
   LYRICS_DOTS_LAST before that line comes (dots_lit()). big_dots: those lit
   as drawn, 0 for none; big_dots_y: their row's top in the viewport */
#define LYRICS_DOTS_MIN   4000
#define LYRICS_DOTS_LAST  1000
static int big_dots;
static int big_dots_y;

/* what the lines are of, also when the track has none: of which page
   (enum lyrics_page), as both are read into the same buffer. For that
   track and layout, each page as it was found, and where it was when the
   other took the buffer: a page without text isn't looked for again, one
   with text is read again and shown where it was left */
static struct {
    char path[MAX_PATH];
    int width, font, height, head, large, page;
    bool found;
    struct {
        signed char seen;      /* 1 text, -1 none, 0 not looked for yet */
        int top, anchor;       /* top_line, big_anchor */
        long hold;             /* hold_until */
    } pages[LYRICS_PAGE_NOTES + 1];
} loaded;

/* The codepage of an .lrc that isn't UTF-8: the one set for tags, unless
   that is UTF-8 too, as it is by default; then Cyrillic when a third of
   the letters are high bytes, as in an old Russian file, else Western */
static int legacy_codepage(int n)
{
    if (global_settings.default_codepage != UTF_8)
        return -1;
    int high = 0, letters = 0;
    for (int i = 0; i < n; i++)
    {
        unsigned char c = raw[i];
        if (c >= 0xc0)
            high++;
        if (c >= 0xc0 || (unsigned)((c | 0x20) - 'a') < 26)
            letters++;
    }
    return high * 3 > letters ? WIN_1251 : WIN_1252;
}

/* n less a UTF-8 character cut at its end, as the 8 KB read cuts a
   longer text */
static int utf8_whole(int n)
{
    int i = n;
    while (i > 0 && n - i < 3 && (raw[i - 1] & 0xc0) == 0x80)
        i--;
    if (i == 0)
        return n;
    unsigned char c = raw[i - 1];
    int len = (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 :
              (c & 0xf8) == 0xf0 ? 4 : 1;
    return n - (i - 1) < len ? i - 1 : n;
}

/* the text from raw[] as UTF-8, at text + at, within text[] */
static void decode_at(size_t at, int n, enum character_encoding encoding)
{
    unsigned char *end = (unsigned char *)text + at;
    const int room = sizeof(text) - 1 - at;
    switch (encoding)
    {
        case CHAR_ENC_UTF_16_LE:
        case CHAR_ENC_UTF_16_BE:
            end = utf16decode(raw, end, n / 2, room,
                              encoding == CHAR_ENC_UTF_16_LE);
            break;
        case CHAR_ENC_ISO_8859_1:
            /* -1: the codepage set for tags */
            end = iso_decode_ex(raw, end, -1, n, room);
            break;
        default:
            n = MIN(utf8_whole(n), room);
            memcpy(end, raw, n);
            end += n;
            break;
    }
    *end = '\0'; /* a nil in the text ends it there too */
}

/* the text from raw[] as UTF-8, in text[] */
static void decode(int n, enum character_encoding encoding)
{
    decode_at(0, n, encoding);
}

static bool read_embedded(const struct mp3entry *id3)
{
    const struct embedded_lyrics *lyrics = &id3->embedded_lyrics;
    int fd = open(id3->path, O_RDONLY);
    if (fd < 0)
        return false;
    /* an Ogg track's across its pages: none if they aren't all there */
    int n = embedded_lyrics_read(fd, id3, raw,
                                 MIN(lyrics->size, LYRICS_RAW_SIZE));
    close(fd);
    text_cut = lyrics->size > LYRICS_RAW_SIZE;
    /* without the mark of a .lrc put in as it was */
    if (lyrics->encoding == CHAR_ENC_UTF_8 && n >= 3
        && raw[0] == 0xef && raw[1] == 0xbb && raw[2] == 0xbf)
    {
        n -= 3;
        memmove(raw, raw + 3, n);
    }
    if (n <= 0)
        return false;
    decode(n, lyrics->encoding);
    return true;
}

/* whole: the n bytes aren't cut by a read, a character at their end as well */
static bool valid_utf8(const unsigned char *s, int n, bool whole)
{
    for (int i = 0; i < n; i++)
    {
        int extra = s[i] < 0x80 ? 0 : (s[i] & 0xe0) == 0xc0 ? 1 :
                    (s[i] & 0xf0) == 0xe0 ? 2 : (s[i] & 0xf8) == 0xf0 ? 3 : -1;
        if (extra < 0)
            return false;
        if (i + extra >= n)
            return !whole; /* cut by the read, as a long file is */
        for (; extra > 0; extra--)
            if ((s[++i] & 0xc0) != 0x80)
                return false;
    }
    return true;
}

static bool read_file(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return false;
    int n = read(fd, raw, LYRICS_RAW_SIZE);
    const bool cut = n == LYRICS_RAW_SIZE && ffilesize(fd) > LYRICS_RAW_SIZE;
    close(fd);
    /* an empty one leaves the mark of the text read before it */
    if (n <= 0)
        return false;
    text_cut = cut;

    /* UTF-8 with or without its mark, UTF-16 by its mark, else a
       codepage of one byte a letter, as the old players' files are */
    if (n >= 3 && raw[0] == 0xef && raw[1] == 0xbb && raw[2] == 0xbf)
    {
        memmove(raw, raw + 3, n - 3);
        decode(n - 3, CHAR_ENC_UTF_8);
    }
    else if (n >= 2 && (raw[0] == 0xff || raw[0] == 0xfe)
             && (raw[1] ^ raw[0]) == 0x01)
    {
        bool le = raw[0] == 0xff;
        memmove(raw, raw + 2, n - 2);
        decode(n - 2, le ? CHAR_ENC_UTF_16_LE : CHAR_ENC_UTF_16_BE);
    }
    else if (valid_utf8(raw, n, false))
        decode(n, CHAR_ENC_UTF_8);
    else
        *iso_decode_ex(raw, (unsigned char *)text, legacy_codepage(n), n,
                       sizeof(text) - 1) = '\0';
    return true;
}

/* An .lrc file for the track: of the same name beside it, else in /Lyrics
   by "artist - title" or by the title, as Finder's own file names are
   random */
static bool read_lrc(const struct mp3entry *id3)
{
    char path[MAX_PATH];
    strlcpy(path, id3->path, sizeof(path));
    char *dot = strrchr(path, '.');
    char *slash = strrchr(path, '/');
    if (dot && dot > slash && (size_t)(dot - path) + 5 <= sizeof(path))
    {
        strcpy(dot, ".lrc");
        if (file_exists(path) && read_file(path))
            return true;
    }

    if (!id3->title || !dir_exists(LYRICS_DIR))
        return false;
    for (int pass = 0; pass < 2; pass++)
    {
        int len;
        if (pass == 0)
        {
            if (!id3->artist)
                continue;
            len = snprintf(path, sizeof(path), LYRICS_DIR "/%s - %s",
                           id3->artist, id3->title);
        }
        else
            len = snprintf(path, sizeof(path), LYRICS_DIR "/%s", id3->title);
        if (len + 5 > (int)sizeof(path))
            continue;
        int dir = sizeof(LYRICS_DIR);
        fix_path_part(path, dir, len - dir);
        strcpy(path + len, ".lrc");
        if (file_exists(path) && read_file(path))
            return true;
    }
    return false;
}

/* [mm:ss], [mm:ss.x] to [mm:ss.xxx] or [mm:ss:xx] at p, or the same in <>
   as an enhanced file times each word: its length, 0 if it is none */
static int parse_time(const char *p, char open, char close, long *ms)
{
    const char *s = p;
    long min = 0, frac = 0;
    int digits = 0;
    if (*s++ != open)
        return 0;
    while (*s >= '0' && *s <= '9' && digits < 4)
    {
        min = min * 10 + (*s++ - '0');
        digits++;
    }
    if (!digits || *s++ != ':'
        || !(s[0] >= '0' && s[0] <= '5') || !(s[1] >= '0' && s[1] <= '9'))
        return 0;
    long sec = (s[0] - '0') * 10 + (s[1] - '0');
    s += 2;
    if (*s == '.' || *s == ':')
    {
        int n = 0;
        for (s++; *s >= '0' && *s <= '9'; s++)
        {
            if (n < 3)
            {
                frac = frac * 10 + (*s - '0');
                n++;
            }
        }
        if (!n)
            return 0;
        for (; n < 3; n++)
            frac *= 10;
    }
    if (*s++ != close)
        return 0;
    *ms = (min * 60 + sec) * 1000 + frac;
    return s - p;
}

static const char *skip_spaces(const char *p)
{
    while (*p == ' ' || *p == '\t')
        p++;
    return p;
}

static const char *line_end(const char *s)
{
    return s + strcspn(s, "\r\n");
}

static const char *next_line(const char *s)
{
    if (*s == '\r')
        s++;
    if (*s == '\n')
        s++;
    return s;
}

/* The parts of a timed line, for LRC's and a SYLT frame's alike: its text
   packed at the end of text so far, out, from start; its words' times in
   words[] from first_word on. */

/* A word starting at out, after ms past its line's first time: a time
   right after another, as an end before the next start, moves that one */
static void word_add(int first_word, const char *out, long after)
{
    const unsigned short ms = MAX(0, MIN(after, 0x7fff));
    if (word_count > first_word && words[word_count - 1].at == out - text)
        words[word_count - 1].ms = ms;
    else if (word_count < LYRICS_MAX_WORDS)
    {
        words[word_count].at = out - text;
        words[word_count].ms = ms;
        word_count++;
    }
}

/* The line's end, its spaces at the end left out; where it ends: a time
   after the last word starts none, and is kept at the line's end, as its
   last word ends then */
static char *line_close(char *start, char *out, int first_word)
{
    while (out > start && out[-1] == ' ')
        out--;
    long end = -1;
    while (word_count > first_word && words[word_count - 1].at >= out - text)
        end = words[--word_count].ms;
    if (end >= 0 && word_count > first_word && word_count < LYRICS_MAX_WORDS)
    {
        words[word_count].at = out - text;
        words[word_count].ms = end | WORD_END;
        word_count++;
    }
    return out;
}

/* the line from start to out, sung at ms */
static void line_time_add(long ms, const char *start, const char *out)
{
    if (time_count < LYRICS_MAX_TIMES)
    {
        times[time_count].ms = ms;
        times[time_count].start = start - text;
        times[time_count].len = out - start;
        time_count++;
    }
}

static void times_reverse(struct timed_line *a, struct timed_line *b)
{
    while (a < --b)
    {
        const struct timed_line t = *a;
        *a++ = *b;
        *b = t;
    }
}

/* Two runs in the order they are sung, [a, m) and [m, b), as one in place,
   lines of the same time in the order they came: the longer run's middle
   line and the place it goes in the other found, the lines between them
   swapped round, and each side so again */
static void times_merge(struct timed_line *a, struct timed_line *m,
                        struct timed_line *b)
{
    if (a == m || m == b || m[-1].ms <= m->ms)
        return;
    struct timed_line *cut1, *cut2;
    if (m - a >= b - m)
    {
        /* before it, the other run's sung sooner */
        cut1 = a + (m - a) / 2;
        cut2 = m;
        for (int n = b - m; n > 0; )
        {
            const int half = n / 2;
            if (cut2[half].ms < cut1->ms)
            {
                cut2 += half + 1;
                n -= half + 1;
            }
            else
                n = half;
        }
    }
    else
    {
        /* after it, the other run's sung later */
        cut2 = m + (b - m) / 2;
        cut1 = a;
        for (int n = m - a; n > 0; )
        {
            const int half = n / 2;
            if (cut1[half].ms <= cut2->ms)
            {
                cut1 += half + 1;
                n -= half + 1;
            }
            else
                n = half;
        }
    }
    times_reverse(cut1, m);
    times_reverse(m, cut2);
    times_reverse(cut1, cut2);
    struct timed_line *const middle = cut1 + (cut2 - m);
    times_merge(a, cut1, middle);
    times_merge(middle, cut2, b);
}

/* in the order they are sung, the same line where a chorus repeats; a
   positive offset shows the lines sooner. Runs of 1, 2, 4... merged, which
   keeps lines of the same time in the order they came */
static void times_sort(long offset)
{
    for (int i = 0; i < time_count; i++)
        times[i].ms = MAX(0, times[i].ms - offset);
    for (int width = 1; width < time_count; width *= 2)
        for (int i = 0; i + width < time_count; i += 2 * width)
            times_merge(times + i, times + i + width,
                        times + MIN(i + 2 * width, time_count));
}

/* Lyrics in LRC, two lines or more starting with a time: the lines in
   times[], sorted, their words packed at the start of text without the
   times. Lines without one, as [ar:] and the like, are left out, and
   [offset:] applies. Plain text is left as it is. */
static void parse_synced(void)
{
    long ms;
    int timed = 0;
    time_count = 0;
    word_count = 0;
    for (const char *s = text; *s && timed < 2; s = next_line(line_end(s)))
        if (parse_time(skip_spaces(s), '[', ']', &ms))
            timed++;
    if (timed < 2)
        return;

    /* the words go back over what was read, never ahead of it */
    char *out = text;
    long offset = 0;
    for (const char *s = text; *s; )
    {
        const char *eol = line_end(s);
        const char *p = skip_spaces(s);
        long at[8];
        int n = 0, len;
        while ((len = parse_time(p, '[', ']', &ms)) > 0)
        {
            if (n < 8)
                at[n++] = ms;
            p += len;
        }
        if (n == 0)
        {
            if (!strncmp(p, "[offset:", 8))
            {
                const char *q = p + 8;
                bool neg = *q == '-';
                if (*q == '-' || *q == '+')
                    q++;
                for (offset = 0; *q >= '0' && *q <= '9'; q++)
                    offset = offset * 10 + (*q - '0');
                if (neg)
                    offset = -offset;
            }
        }
        else
        {
            char *start = out;
            const int first_word = word_count;
            p = skip_spaces(p);
            while (p < eol)
            {
                long word;
                if ((len = parse_time(p, '<', '>', &word)) > 0)
                {
                    /* the word after it starts then */
                    p += len;
                    word_add(first_word, out, word - at[0]);
                    continue;
                }
                *out++ = *p++;
            }
            out = line_close(start, out, first_word);
            for (int i = 0; i < n; i++)
                line_time_add(at[i], start, out);
        }
        s = next_line(eol);
    }
    times_sort(offset);
}

/* A SYLT frame's body, the synced lyrics of an ID3 tag (ID3v2.3 4.10,
   ID3v2.4 4.9), as read into raw[]: its text encoding, its language, the
   format of its times, the kind of its text and a description; then its
   entries, each a text ended by a nil, two in UTF-16, and the time it is
   sung, 4 bytes from the most significant. */
struct sylt {
    const unsigned char *p;   /* the next string */
    const unsigned char *end; /* of what was read */
    int encoding;             /* the frame's: 0 Latin-1, 1 UTF-16 with a
                                 byte order mark, 2 UTF-16BE, 3 UTF-8 */
    int unit;                 /* its bytes a character, at least */
    int le;                   /* UTF-16 little-endian, 0 big, -1 not known */
};

/* the times past the latest an LRC can give, [9999:59.999], taken as it */
#define LYRICS_LAST_MS 599999999L

static int sylt_char(const struct sylt *y, const unsigned char *u)
{
    if (y->unit == 1)
        return *u;
    return y->le ? u[0] | u[1] << 8 : u[0] << 8 | u[1];
}

static bool line_break(int c)
{
    return c == '\n' || c == '\r';
}

/* The string at y->p, from *s to *e, its nil left out; after a byte order
   mark, which sets UTF-16's from there on; y->p after its nil. None
   without a nil before the end */
static bool sylt_string(struct sylt *y, const unsigned char **s,
                        const unsigned char **e)
{
    const unsigned char *p = y->p;
    if (y->unit == 2 && y->end - p >= 2
        && ((p[0] == 0xff && p[1] == 0xfe) || (p[0] == 0xfe && p[1] == 0xff)))
    {
        y->le = p[0] == 0xff;
        p += 2;
    }
    else if (y->encoding == 3 && y->end - p >= 3
             && p[0] == 0xef && p[1] == 0xbb && p[2] == 0xbf)
        p += 3;
    *s = p;
    while (y->end - p >= y->unit && (p[0] || (y->unit == 2 && p[1])))
        p += y->unit;
    if (y->end - p < y->unit)
        return false;
    *e = p;
    y->p = p + y->unit;
    return true;
}

/* An entry whole, its text as sylt_string() gives it, its time in *stamp */
static bool sylt_entry(struct sylt *y, const unsigned char **s,
                       const unsigned char **e, unsigned long *stamp)
{
    if (!sylt_string(y, s, e) || y->end - y->p < 4)
        return false;
    const unsigned char *t = y->p;
    *stamp = (unsigned long)t[0] << 24 | t[1] << 16 | t[2] << 8 | t[3];
    y->p += 4;
    return true;
}

/* UTF-16's byte order where no mark gives it before a string: that of the
   first mark after, else, as utf16_has_bom() guesses, by the first
   character with one byte nil, as Latin letters, spaces and line breaks
   are; else little-endian */
static int sylt_order(struct sylt y)
{
    const unsigned char *s, *e;
    unsigned long stamp;
    while (sylt_entry(&y, &s, &e, &stamp))
    {
        if (y.le >= 0)
            return y.le;
        for (; s < e; s += 2)
        {
            if (!s[0] != !s[1])
                return !s[1];
        }
    }
    return 1;
}

/* Whether the entries say where lines break, as ID3 has it: a line break
   that starts an entry but the first starts a line, one that ends an
   entry but the last ends one. Else each entry is a line, as many tools
   write them */
static bool sylt_breaks(struct sylt y)
{
    const unsigned char *s, *e;
    unsigned long stamp;
    bool after = false;
    for (int i = 0; sylt_entry(&y, &s, &e, &stamp); i++)
    {
        if (i > 0 && (after || (s < e && line_break(sylt_char(&y, s)))))
            return true;
        after = s < e && line_break(sylt_char(&y, e - y.unit));
    }
    return false;
}

/* an MPEG audio frame's samples, for times in frames; 0 if the track
   isn't MPEG audio of a known rate */
static int mpeg_frame_samples(const struct mp3entry *id3)
{
    if (id3->frequency == 0)
        return 0;
    switch (id3->codectype)
    {
        case AFMT_MPA_L1:
            return 384;
        case AFMT_MPA_L2:
            return 1152;
        case AFMT_MPA_L3: /* MPEG-2 and 2.5's half */
            return id3->frequency >= 32000 ? 1152 : 576;
        default:
            return 0;
    }
}

/* A line of the frame's ended: one of a single entry timed as a line, as
   an LRC line without words' times */
static char *sylt_line_close(char *start, char *out, int first_word,
                             int entries, long ms)
{
    if (entries == 1)
        word_count = first_word;
    out = line_close(start, out, first_word);
    line_time_add(ms, start, out);
    return out;
}

/* The track's SYLT frame into the lines and words LRC's are parsed into,
   packed at the start of text, sorted as LRC's are: a line from each entry
   with a line break before it, the entries of a line its words, its time
   the first's; where no entry breaks a line, a line from each. An entry
   timed before the one before it in its line is held at that one's time.
   Its times in ms, or in MPEG frames, which an MPEG track's rate turns
   into ms; another format, or frames in another track, is refused. Up to
   the last whole entry that raw[] and text hold. False, with text perhaps
   written over, if none has text. */
static bool read_sylt(const struct mp3entry *id3)
{
    text_cut = false; /* synced: its lines' times stay as they are */
    int fd = open(id3->path, O_RDONLY);
    if (fd < 0)
        return false;
    const int n = id3_read_synced_lyrics(fd, id3, raw, sizeof(raw));
    close(fd);
    /* its encoding, language, times' format: 1 MPEG frames, 2 ms; and the
       kind of its text, which read_frames() chose it by */
    if (n < 6 || raw[0] > 3)
        return false;
    const int samples = raw[4] == 1 ? mpeg_frame_samples(id3) : 0;
    if (raw[4] != 2 && samples == 0)
        return false;
    struct sylt y = {
        .p = raw + 6, .end = raw + n, .encoding = raw[0],
        .unit = raw[0] == 1 || raw[0] == 2 ? 2 : 1, .le = raw[0] == 1 ? -1 : 0,
    };
    const unsigned char *s, *e;
    unsigned long stamp;
    if (!sylt_string(&y, &s, &e)) /* the description */
        return false;
    if (y.le < 0)
        y.le = sylt_order(y);
    const bool breaks = sylt_breaks(y);
    const bool cp_utf8 = global_settings.default_codepage == UTF_8;

    /* the words go into raw[] behind the entries read: an entry takes 5
       bytes at least, after a header of 7, a word 4, and an entry gives
       one at most */
    char *out = text, *start = text;
    char *const limit = text + sizeof(text) - 1;
    long line_ms = 0, held = 0;
    int first_word = 0, entries = 0; /* of the line open, 0 for none */
    bool after = false;
    time_count = word_count = 0;
    while (sylt_entry(&y, &s, &e, &stamp))
    {
        bool before = !breaks || after;
        after = false;
        while (s < e && line_break(sylt_char(&y, s)))
        {
            s += y.unit;
            before = true;
        }
        while (e > s && line_break(sylt_char(&y, e - y.unit)))
        {
            e -= y.unit;
            after = true;
        }
        /* all of it in text, decoded: UTF-8 as it is, UTF-16 up to 3
           bytes a character, a codepage's as many a byte */
        const int len = e - s;
        if ((y.encoding == 3 ? len : y.unit == 2 ? len / 2 * 3 : len * 3)
            > limit - out)
            break;

        long ms = MIN(stamp, (unsigned long)LYRICS_LAST_MS);
        if (samples)
            ms = MIN((uint64_t)stamp * samples * 1000 / id3->frequency,
                     (uint64_t)LYRICS_LAST_MS);
        if (entries == 0 || before)
        {
            if (entries > 0)
                out = sylt_line_close(start, out, first_word, entries,
                                      line_ms);
            entries = 0;
            if (time_count >= LYRICS_MAX_TIMES)
                break;
            start = out;
            first_word = word_count;
            line_ms = ms;
            held = 0;
        }

        char *w = out;
        if (y.unit == 2)
            out = (char *)utf16decode(s, (unsigned char *)out, len / 2,
                                      limit - out, y.le);
        else if (y.encoding == 3
                 || (y.encoding == 0 && cp_utf8 && valid_utf8(s, len, true)))
        {
            /* Latin-1 by the frame, UTF-8 by its bytes, as many tools
               write it, and as the other tags are read with the codepage
               set to UTF-8 */
            memcpy(out, s, len);
            out += len;
        }
        else /* the codepage set for tags, Latin-1 itself for UTF-8 */
            out = (char *)iso_decode_ex(s, (unsigned char *)out,
                                        cp_utf8 ? ISO_8859_1 : -1, len,
                                        limit - out);
        for (char *c = w; c < out; c++)
        {
            if (line_break(*c))
                *c = ' ';
        }
        /* the spaces before a word part it from the one before, and a line
           starts without them */
        char *word = w;
        while (word < out && (*word == ' ' || *word == '\t'))
            word++;
        if (w == start)
        {
            memmove(w, word, out - word);
            out -= word - w;
            word = w;
        }
        held = MAX(held, ms - line_ms);
        if ((word_count + 1) * (int)sizeof(struct lyrics_word) <= y.p - raw)
            word_add(first_word, word, held);
        entries++;
    }
    if (entries > 0)
        out = sylt_line_close(start, out, first_word, entries, line_ms);
    *out = '\0';
    times_sort(0);

    for (int i = 0; i < time_count; i++)
    {
        if (times[i].len > 0)
            return true;
    }
    time_count = word_count = 0;
    return false;
}

static void add_line(const char *start, int len, int time, int form)
{
    if (line_count < LYRICS_MAX_LINES)
    {
        lines[line_count].start = start - text;
        lines[line_count].len = len;
        lines[line_count].time = time;
        lines[line_count].form = form;
        line_count++;
    }
}

/* One line of the text, p to pend, into lines that fit width: at spaces,
   or anywhere in a word too long for a line; with dashes, after a hyphen
   of it first, as a large font comes to such words often */
static void wrap_span(const char *p, const char *pend, int time,
                      int width, int font, bool dashes)
{
    const int form = font_text_form((const unsigned char *)p, pend - p);
    if (p == pend)
        add_line(p, 0, time, form);
    font_set_text_form(form);
    while (p < pend && line_count < LYRICS_MAX_LINES)
    {
        /* what fits, measured once: measuring the line again for each
           letter took the iPod most of the time the view took to show */
        const char *q = p + font_measurestring((const unsigned char *)p,
                                               pend - p, width,
                                               NULL, NULL, font);
        const char *space = NULL, *e, *next;
        if (q < pend && *q == ' ')
            space = q; /* all before it fits */
        else if (q < pend)
        {
            for (const char *c = q; c > p; c--)
            {
                if (c[-1] == ' ')
                {
                    space = c - 1;
                    break;
                }
            }
        }

        const char *dash = NULL;
        if (dashes && q < pend && !(space && space > p))
        {
            for (const char *c = q; c > p + 1; c--)
            {
                if (c[-1] == '-')
                {
                    dash = c;
                    break;
                }
            }
        }

        if (q >= pend)
            e = next = pend;
        else if (space && space > p)
        {
            e = space;
            next = space + 1;
        }
        else if (dash)
            e = next = dash;
        else /* a long word, but at least a character per line */
            e = next = (q > p) ? q :
                       p + utf8seek((const unsigned char *)p, 1);

        add_line(p, e - p, time, form);
        p = next;
        while (p < pend && *p == ' ')
            p++;
    }
    font_set_text_form(-1);
}

/* the lines of the text at its own line breaks (any of \r\n, \n and \r,
   iTunes uses \r), or of each timed line */
static void wrap_lyrics(int width, int font, bool dashes)
{
    line_count = 0;
    if (time_count > 0)
    {
        for (int i = 0; i < time_count; i++)
        {
            times[i].line = MIN(line_count, LYRICS_MAX_LINES - 1);
            wrap_span(text + times[i].start,
                      text + times[i].start + times[i].len, i, width, font,
                      dashes);
        }
        return;
    }

    for (const char *s = text; *s && line_count < LYRICS_MAX_LINES; )
    {
        const char *pend = line_end(s);
        wrap_span(s, pend, -1, width, font, dashes);
        s = next_line(pend);
    }
    while (line_count > 0 && lines[line_count - 1].len == 0)
        line_count--;
}

/* A podcast's or an audiobook's notes where it has no lyrics: its title, its date
   and length, an empty line, then the import's notes; well inside text[]. */
static bool read_notes(const struct mp3entry *id3)
{
#ifdef HAVE_TAGCACHE
    if (!(itunesdb_track_flags(id3->path)
          & (ITUNESDB_PODCAST | ITUNESDB_AUDIOBOOK)))
        return false;
    const int n = itunesdb_read_notes(id3->path, (char *)raw, sizeof(raw));
    if (n <= 0)
        return false;
    char date[96];
    size_t used = 0;
    if (id3->title && id3->title[0])
    {
        /* 255 bytes of it at most, cut between characters */
        used = MIN(strlen(id3->title), 255);
        while (used > 0 && (id3->title[used] & 0xc0) == 0x80)
            used--;
        memcpy(text, id3->title, used);
        text[used++] = '\n';
    }
    if (id3->tagcache_idx > 0
        && tagtree_track_date(id3->tagcache_idx - 1, true, date, sizeof(date)))
        used += snprintf(text + used, sizeof(date) + 1, "%s\n", date);
    if (used)
        text[used++] = '\n';
    memcpy(text + used, raw, n);
    text[used + n] = '\0';
    text_cut = n > ITUNESDB_NOTES_MAX - 4;
    return true;
#else
    (void)id3;
    return false;
#endif
}

#ifdef HAVE_TAGCACHE
/* Finder writes no more of a song's Comments into iTunesDB than this many
   UTF-16 units, cutting longer ones there, mid-word; the song's file has
   them whole */
#define FINDER_COMMENTS_MAX 255

/* the UTF-16 units of the n bytes of UTF-8 at s */
static int utf16_units(const char *s, int n)
{
    int units = 0;
    for (int i = 0; i < n; i++)
    {
        const unsigned char c = s[i];
        if ((c & 0xc0) != 0x80)
            units += c >= 0xf0 ? 2 : 1;
    }
    return units;
}

/* s, Music's Comments as Finder kept them, begins t, the song file's: their
   line ends alike as CR LF, CR or LF, and the spaces at s's end left out,
   as the cut can leave one there */
static bool comments_begin(const char *s, const char *t)
{
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\n'
                     || s[n - 1] == '\r'))
        n--;
    for (size_t i = 0, j = 0; i < n; i++, j++)
    {
        char a = s[i], b = t[j];
        if (a == '\r')
        {
            a = '\n';
            if (i + 1 < n && s[i + 1] == '\n')
                i++;
        }
        if (b == '\r')
        {
            b = '\n';
            if (t[j + 1] == '\n')
                j++;
        }
        if (a != b)
            return false; /* the file's ended too, at its nil */
    }
    return true;
}

/* The song file's own comment (embedded_comment), read as the embedded
   lyrics are: the at bytes of text[] before it hold Finder's start of the
   Comments, which the file's must begin with (comments_begin()), as a file
   Finder didn't copy again after the Comments were changed in Music has
   the old ones. Its text then at the start of text[], 8 KB of it at most;
   false, text[] as it was before at, for none such */
static bool read_file_comment(const struct mp3entry *id3, size_t at)
{
    const struct embedded_lyrics *comment = &id3->embedded_comment;
    if (comment->size <= 0)
        return false;
    int fd = open(id3->path, O_RDONLY);
    if (fd < 0)
        return false;
    /* an Ogg track's across its pages: none if they aren't all there */
    const int n = embedded_comment_read(fd, id3, raw,
                                        MIN(comment->size, LYRICS_RAW_SIZE));
    close(fd);
    if (n <= 0)
        return false;
    decode_at(at, n, comment->encoding);
    if (!comments_begin(text, text + at))
        return false;
    const size_t len = strlen(text + at);
    memmove(text, text + at, len + 1);
    /* cut by the read, or by text[] where a codepage's letters take more
       room as UTF-8 */
    text_cut = comment->size > LYRICS_RAW_SIZE
               || at + len >= sizeof(text) - 4;
    return true;
}
#endif

/* Album Notes (LYRICS_PAGE_NOTES), plain text whatever it has, not parsed
   for times. A song of Finder's: its Comments, which the import keeps in
   its notes' file as it does a podcast's notes; where Finder kept only
   their start, as it does for longer ones, the song file's own, whole.
   Any other song: the first of an info.txt and an album.txt in its own
   folder, read as an .lrc is; not for Finder's songs, as its folders
   aren't an album's each */
static bool read_album_notes(const struct mp3entry *id3)
{
    static const char *const names[] = { "info.txt", "album.txt" };
    text_cut = false;
#ifdef HAVE_TAGCACHE
    if (itunesdb_synced_path(id3->path))
    {
        /* none in iTunesDB: Music shows none, nor does the page, whatever
           comment the file has */
        const int n = itunesdb_read_notes(id3->path, (char *)raw, sizeof(raw));
        if (n <= 0)
            return false;
        memcpy(text, raw, n);
        text[n] = '\0';
        text_cut = n > ITUNESDB_NOTES_MAX - 4;
        /* Finder's start: the file's whole text, else the start with the
           mark of a text cut short. Fewer units are the whole Comments */
        if (utf16_units(text, n) == FINDER_COMMENTS_MAX
            && !read_file_comment(id3, n + 1))
            text_cut = true;
        return true;
    }
#endif
    const char *slash = strrchr(id3->path, '/');
    if (!slash)
        return false;
    const size_t dir = slash + 1 - id3->path;
    char path[MAX_PATH];
    for (size_t i = 0; i < ARRAYLEN(names); i++)
    {
        if (dir + strlen(names[i]) >= sizeof(path))
            return false;
        memcpy(path, id3->path, dir);
        strcpy(path + dir, names[i]);
        if (file_exists(path) && read_file(path))
            return true;
    }
    return false;
}

/* the most of a word cut short that the ellipsis takes the place of: past
   that, as in a text without spaces, it goes at the cut itself */
#define CUT_WORD_MAX 32

static bool cut_break(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* Plain text that was cut short (text_cut): its last word, which the cut may
   have split, left out, the spaces before it too, and an ellipsis in its
   place, so that the page shows there is more; between characters, and
   within text[] */
static void text_cut_mark(void)
{
    size_t end = strlen(text);
    if (end > sizeof(text) - 4)
        end = sizeof(text) - 4;
    while (end > 0 && ((unsigned char)text[end] & 0xc0) == 0x80)
        end--;
    size_t word = end;
    while (word > 0 && end - word < CUT_WORD_MAX && !cut_break(text[word - 1]))
        word--;
    if (word > 0 && cut_break(text[word - 1]))
        end = word;
    while (end > 0 && cut_break(text[end - 1]))
        end--;
    memcpy(text + end, "\xe2\x80\xa6", 4); /* U+2026, and the end */
}

/* the end of the timed lines in text, which they are packed at the start of */
static const unsigned char *big_text_end(void)
{
    int end = 0;
    for (int i = 0; i < time_count; i++)
        end = MAX(end, times[i].start + times[i].len);
    return (const unsigned char *)text + end;
}

/* Whether the large view can show the timed lines: every letter the large
   font's own, none of an alphabet it lacks, which would come from a smaller
   font, nor written from the right, which the sweep's split of a row from
   its left can't light (font_other_alphabet()); and no more characters, the
   marks over letters among them, than its cache holds, LARGE_GLYPHS less
   its own blank one, in an even count, so that once read
   (big_glyphs_read()) all of them stay in it */
static bool big_alphabet(void)
{
    /* the characters seen, a bit each: up to U+04FF Latin, Greek and
       Cyrillic, the marks over letters among them; from U+1E00 to U+21FF
       Vietnamese's letters and Greek's with their accents, typography's
       quotes, dashes and ellipsis, currency, letterlike signs and arrows;
       any other one by one, as few as a song has */
    unsigned char low[0x500 / 8], high[0x400 / 8];
    ucschar_t others[16];
    int count = 0, other_count = 0;
    memset(low, 0, sizeof(low));
    memset(high, 0, sizeof(high));
    const unsigned char *s = (const unsigned char *)text;
    const unsigned char *const end = big_text_end();
    while (s < end)
    {
        ucschar_t ch;
        s = utf8decode(s, &ch);
        if (font_other_alphabet(ch))
            return false;
        unsigned char *seen = NULL;
        unsigned int bit = ch;
        if (ch < 0x500)
            seen = low;
        else if (ch >= 0x1e00 && ch < 0x2200)
        {
            seen = high;
            bit = ch - 0x1e00;
        }
        if (seen)
        {
            if (seen[bit >> 3] & (1 << (bit & 7)))
                continue;
            seen[bit >> 3] |= 1 << (bit & 7);
        }
        else
        {
            int i = 0;
            while (i < other_count && others[i] != ch)
                i++;
            if (i < other_count)
                continue;
            if (other_count == (int)ARRAYLEN(others))
                return false;
            others[other_count++] = ch;
        }
        if (++count > LARGE_GLYPHS - 2)
            return false;
    }
    return true;
}

/* The glyphs the large font draws the timed lines with read into its cache
   now, in the forms drawn (font_drawn_char()): the marks over letters too,
   which measuring the lines passes over; not those another font draws. As
   big_alphabet() found them no more than it holds, none is read again as
   the lines are drawn */
static void big_glyphs_read(void)
{
    const unsigned char *s = (const unsigned char *)text;
    const unsigned char *const end = big_text_end();
    while (s < end)
    {
        ucschar_t ch, glyph;
        s = utf8decode(s, &ch);
        if (font_char_invisible(ch))
            continue;
        struct font *pf = font_get(large_font);
        if (font_for_char(pf, font_drawn_char(ch), FONT_HAN_SC, &glyph) == pf)
            font_get_bits(pf, glyph);
    }
}

/* the large view's margin, left and right, in a viewport as wide */
static int big_margin(int width)
{
    return width / 25;
}

/* a line's height: its font's, or the theme's pitch if that is more */
static int line_pitch(int font)
{
    const int height = font_get(font)->height;
    return MAX(height, ui_metric(UI_METRIC_LYRICS_PITCH));
}

static void times_lead(void);

bool lyrics_load(const struct mp3entry *id3, struct viewport *vp, int head,
                 enum lyrics_page page)
{
    /* taken before the reads: vp is in the skin's memory, which can move
       while a file is read */
    int width = vp->width, font = vp->font;
    int height = line_pitch(font);
    if (!id3)
        return false;
    const bool same = loaded.path[0] && loaded.width == width
        && loaded.font == font && loaded.height == height
        && loaded.head == head && loaded.large == large_font
        && !strcmp(loaded.path, id3->path);
    /* the view again for the same track: the lines as they were, and
       scrolled where they were; or none, without looking again */
    if (same && loaded.page == (int)page)
        return loaded.found;
    /* the other page's lines kept, rather than lost to a page found to have
       nothing for this track already */
    if (same && loaded.pages[page].seen < 0)
        return false;
    if (!same)
        memset(loaded.pages, 0, sizeof(loaded.pages));
    else if (loaded.found)
    {
        /* the page whose lines give way, to be shown where it was */
        loaded.pages[loaded.page].top = top_line;
        loaded.pages[loaded.page].anchor = big_anchor;
        loaded.pages[loaded.page].hold = hold_until;
    }

    line_count = top_line = time_count = 0;
    head_lines = head > 0 ? (head + height - 1) / height : 0;
    current = big_anchor = big_live = -1;
    big_rows = big_skip = big_dots = 0;
    hold_until = current_tick;
    rows_shown = MAX(1, vp->height / height);
    text_cut = false;

    /* the track's own lyrics, unless they aren't synced and an .lrc is,
       or its synced ones (SYLT) are: synced lyrics before plain text, an
       .lrc's before the SYLT's, the track's own plain text before an
       .lrc's. Album Notes' text instead, as plain text */
    const bool lyrics = page == LYRICS_PAGE_LYRICS;
    bool embedded = lyrics && id3->has_embedded_lyrics && read_embedded(id3);
    if (embedded)
        parse_synced();
    bool found = embedded;
    if (lyrics && time_count == 0 && read_lrc(id3))
    {
        parse_synced();
        if (time_count > 0 || !embedded)
            found = true; /* synced, or plain text in an .lrc */
        else
            read_embedded(id3); /* the track's own plain text is first */
    }
    if (lyrics && time_count == 0 && id3->synced_lyrics.size > 0)
    {
        if (read_sylt(id3))
            found = true;
        /* the plain text again, which the frame may be read over */
        else if (found && !(embedded ? read_embedded(id3) : read_lrc(id3)))
            found = false;
    }
    if (!found)
        found = lyrics ? read_notes(id3) : read_album_notes(id3);
    if (time_count > 0)
        times_lead();
    else if (found && text_cut)
        text_cut_mark();
    /* synced, in the large view if its font has all their letters: all
       their glyphs read into its cache now, then wrapped in it within its
       margins, no header */
    big = found && time_count > 0 && global_settings.large_lyrics
          && large_font >= 0 && big_alphabet();
    if (big)
    {
        head_lines = 0;
        big_glyphs_read();
        wrap_lyrics(width - 2 * big_margin(width), large_font, true);
    }
    else if (found)
        wrap_lyrics(width, font, false);

    strlcpy(loaded.path, id3->path, sizeof(loaded.path));
    loaded.width = width;
    loaded.font = font;
    loaded.height = height;
    loaded.head = head;
    loaded.large = large_font;
    loaded.page = page;
    loaded.found = found && line_count > 0;
    /* read again: where it was left, within the lines it has now; synced
       lyrics follow the song from there once the wheel's hold is over */
    if (same && loaded.found && loaded.pages[page].seen > 0)
    {
        top_line = MAX(0, MIN(loaded.pages[page].top,
                              head_lines + line_count - rows_shown));
        big_anchor = MIN(loaded.pages[page].anchor, time_count - 1);
        hold_until = loaded.pages[page].hold;
    }
    loaded.pages[page].seen = loaded.found ? 1 : -1;
    return loaded.found;
}

void lyrics_forget(void)
{
    loaded.path[0] = '\0';
}

/* With the music stopped. Refused, or its file missing, the setting goes off
   rather than saying On over today's view; true if loaded */
static bool large_load(void)
{
    large_font = font_load_ex(LARGE_FONT, 0, LARGE_GLYPHS);
    large_due = false;
    if (large_font < 0)
        global_settings.large_lyrics = false;
    DEBUGF("lyrics: the large font %s\n",
           large_font >= 0 ? "loaded" : "refused, the setting off");
    lyrics_forget();
    return large_font >= 0;
}

/* freed, its cache's glyphs written down for the next load (font_unload()),
   nothing more due */
static void large_unload(void)
{
    large_due = false;
    if (large_font < 0)
        return;
    font_unload(large_font);
    large_font = -1;
    /* nothing of the view drawn in it, should anything draw the lyrics
       before they're looked for again */
    big = false;
    line_count = 0;
    lyrics_forget();
    DEBUGF("lyrics: the large font unloaded\n");
}

void lyrics_large_apply(void)
{
    large_started = true;
    large_thread = thread_self();
    /* as the setting is now, after Reset Settings too, which calls no
       setting's callback; with the music stopped for the skins */
    if (!global_settings.large_lyrics)
        large_unload();
    else if (large_font < 0)
        large_load();
}

void lyrics_large_changed(bool on)
{
    /* the config's read at boot: the skins' load comes after it */
    if (!large_started)
        return;
    if (!on)
    {
        large_unload();
        return;
    }
    large_due = false;
    if (large_font >= 0)
        return;
    /* not on a thread other than the skins', which loads the fonts, nor while
       recording, which a reload doesn't stop: at the next start from stopped
       on theirs (lyrics_large_start()). Settings' row is on the skins' */
    if (thread_self() != large_thread || (audio_status() & AUDIO_STATUS_RECORD))
    {
        large_due = true;
        DEBUGF("lyrics: the large font at the next start from stopped\n");
        return;
    }
    /* At once, in a reload as for a theme's fonts and Reset Settings: music
       that plays or is paused stops, the audio buffer gives way to the font,
       and the music goes on from its place, paused if it was. A break in the
       music, rather than the setting taking effect later; nothing stops with
       nothing playing */
    DEBUGF("lyrics: the large font in a reload\n");
    audio_reload_begin();
    const bool loaded = large_load();
    audio_reload_end();
    if (!loaded)
        splash(HZ * 2, ID2P(LANG_FAILED)); /* the row then Off again */
}

void lyrics_large_start(void)
{
    /* only on the skins' thread: not as the iAP's starts a playlist */
    if (large_due && global_settings.large_lyrics && !audio_status()
        && thread_self() == large_thread)
        large_load();
}

/* The song's time for the sweep: elapsed moves a buffer at a time, some 46
   ms on the iPod, so on from where it last moved at the pace it moved then
   (its last step over the ticks it took), no further than that step, and
   not while paused; never back by less than a quarter second, as a seek
   goes back */
static long sweep_time(long elapsed)
{
    static long seen = -1, seen_tick, step_ms, step_ticks = 1, shown;
    if (elapsed != seen)
    {
        if (seen >= 0 && elapsed > seen && elapsed - seen < 500
            && current_tick != seen_tick)
        {
            step_ms = elapsed - seen;
            step_ticks = current_tick - seen_tick;
        }
        seen = elapsed;
        seen_tick = current_tick;
    }
    long t = elapsed;
    if (!(audio_status() & AUDIO_STATUS_PAUSE))
    {
        if (step_ms > 0)
            t += MIN((current_tick - seen_tick) * step_ms / step_ticks, step_ms);
        else
            t += MIN((current_tick - seen_tick) * 1000 / HZ, 100);
    }
    if (t < shown && shown - t < 250)
        t = shown;
    shown = t;
    return t;
}

/* the first of the timed line's words in words[], and in *last one past
   its last; in *end_ms, if given, the end of its last word after the
   line's time, -1 if the file gives none */
static int line_words(int line, int *last, long *end_ms)
{
    const int start = times[line].start, end = start + times[line].len;
    int lo = 0, hi = word_count;
    while (lo < hi)
    {
        const int mid = (lo + hi) / 2;
        if (words[mid].at < start)
            lo = mid + 1;
        else
            hi = mid;
    }
    /* past the end of the line before, at this one's start */
    while (lo < word_count && words[lo].at == start
           && (words[lo].ms & WORD_END))
        lo++;
    int w = lo;
    while (w < word_count && words[w].at < end && !(words[w].ms & WORD_END))
        w++;
    *last = w;
    if (end_ms)
        *end_ms = w > lo && w < word_count && words[w].at == end
                  && (words[w].ms & WORD_END) ? WORD_MS(words[w]) : -1;
    return lo;
}

/* The word of the timed line sung at t: its text from *a0 to *a1 without
   the spaces after it, sung from *t0 to *t1. -1 before the line's first
   word, *a0 and *a1 both where that starts, what is before it lit with the
   line; and for a line without words' times, both at its end, all of it
   lit so; before the line's own time, which the view may come to it ahead
   of (times_lead()), both at its start, none of it lit. The last word's end,
   where the file gives none, as long as the line's words took on average,
   a second for one alone, and no later than the next line */
static int sung_word(int line, long t, int *a0, int *a1, long *t0, long *t1)
{
    int last;
    long end_ms;
    const int lo = line_words(line, &last, &end_ms);
    const int end = times[line].start + times[line].len;
    int w = -1;
    for (int i = lo; i < last && times[line].ms + WORD_MS(words[i]) <= t; i++)
        w = i;
    if (w < 0)
    {
        *a0 = *a1 = t < times[line].ms ? times[line].start
                    : lo < last ? words[lo].at : end;
        *t0 = *t1 = times[line].ms;
        return -1;
    }
    *a0 = words[w].at;
    *a1 = w + 1 < last ? words[w + 1].at : end;
    while (*a1 > *a0 && text[*a1 - 1] == ' ')
        (*a1)--;
    *t0 = times[line].ms + WORD_MS(words[w]);
    if (w + 1 < last)
        *t1 = times[line].ms + WORD_MS(words[w + 1]);
    else if (end_ms >= 0)
        *t1 = times[line].ms + end_ms;
    else
    {
        *t1 = *t0 + (w > lo ? (WORD_MS(words[w]) - WORD_MS(words[lo])) / (w - lo)
                            : 1000);
        if (line + 1 < time_count && times[line + 1].ms > *t0)
            *t1 = MIN(*t1, times[line + 1].ms);
    }
    *t1 = MAX(*t1, *t0 + 1);
    return w;
}

/* when the timed line, one with another after it, is seen to end: as its
   last word ends, by the file or as sung_word() reckons it; one without
   words' times, lit whole at its time, at the next line; a line of none, a
   pause, at its time */
static long sung_end(int line)
{
    int a0, a1;
    long t0, t1;
    if (times[line].len == 0)
        return times[line].ms;
    if (sung_word(line, LONG_MAX, &a0, &a1, &t0, &t1) < 0)
        return times[line + 1].ms;
    return t1;
}

/* Each timed line's lead, once the lines are read, the same for the lines of
   one time, as a duet or a line with its translation: the view passes over
   all but the last, as before. They are first heard as the earliest of them
   with words' times is, at its first word's time, or at its own for text
   before that word: the view comes to them LYRICS_LEAD before then, but not
   before the lines before are seen to end, as the latest of those with
   words' times does, or the last where none has them, nor after they are
   first heard; the song's start counts as an end for the first. Lines none
   of which has words' times, and those first heard no earlier than the next
   lines' time, come at their own time. Then the lines before keep the view
   at least as long as they did at the lines' own times, or LYRICS_SHOWN_MIN
   if that is less, unless the lines would come after they are first heard.
   So they come in their order, none passed over but as before, each by when
   it is first heard; the lead is at most LYRICS_LEAD, and less than 0 where
   the lines come after their own time, by no more than a word's time after
   its line can be (word_add()), which a short holds */
static void times_lead(void)
{
    long due_before = 0, end_before = 0;
    for (int i = 0; i < time_count;)
    {
        const long ms = times[i].ms;
        int next = i + 1;
        while (next < time_count && times[next].ms == ms)
            next++;
        /* -1 for none with words' times; their end only for lines after */
        long from = -1, end = -1;
        for (int line = i; line < next; line++)
        {
            int last;
            const int lo = line_words(line, &last, NULL);
            if (lo == last)
                continue;
            const long at = words[lo].at == times[line].start
                            ? ms + WORD_MS(words[lo]) : ms;
            if (from < 0 || at < from)
                from = at;
            if (next < time_count)
            {
                const long sung = sung_end(line);
                end = MAX(end, sung);
            }
        }
        if (end < 0 && next < time_count)
            end = sung_end(next - 1);
        long due = ms;
        if (from >= 0 && (next == time_count || from < times[next].ms))
            due = MIN(from, MAX(from - LYRICS_LEAD, end_before));
        else
            from = ms;
        /* later than due_before, as that is before this line's time,
           which from never is */
        if (i > 0)
            due = MAX(due, MIN(from, due_before + MIN(LYRICS_SHOWN_MIN,
                                                 ms - times[i - 1].ms)));
        for (; i < next; i++)
            times[i].lead = ms - due;
        due_before = due;
        end_before = end;
    }
}

/* when the view moves on to the timed line */
static long line_due(int line)
{
    return times[line].ms - times[line].lead;
}

/* the first timed line from t on with words, which the large view shows:
   a pause between lines, a line of none, takes no room in it but for a long
   one's dots (big_pause()) */
static int big_shown(int t)
{
    while (t < time_count && times[t].len == 0)
        t++;
    return t;
}

/* Whether the large view is at a long pause: the line sung now a pause, or
   none sung yet, with a line of words to come; in *from and *to, of the
   song's time, from the song's start, or from as the view moved on to the
   first of the pauses in a row before that line, to as it moves on to that
   line, LYRICS_DOTS_MIN or more apart. None at the song's end, with no line
   to come */
static bool big_pause(long *from, long *to)
{
    if (current >= 0 && times[current].len > 0)
        return false;
    const int next = big_shown(current + 1);
    if (next >= time_count)
        return false;
    int first = current;
    while (first > 0 && times[first - 1].len == 0)
        first--;
    *from = first > 0 ? line_due(first) : 0;
    *to = line_due(next);
    return *to - *from >= LYRICS_DOTS_MIN;
}

/* The dots lit at t of the pause from from to to: the first from its start,
   all three LYRICS_DOTS_LAST before its end, or a third of the pause if
   that is less, the second half way between; in *next when more are lit,
   -1 with all three */
static int dots_lit(long t, long from, long to, long *next)
{
    const long last = to - MIN(LYRICS_DOTS_LAST, (to - from) / 3);
    const long second = from + (last - from) / 2;
    *next = t < second ? second : t < last ? last : -1;
    return t < second ? 1 : t < last ? 2 : 3;
}

/* The rows of the line sung now to pass over at t when it is taller than
   the view: a row at a time, as the word being sung comes to one below the
   last shown, the rows above it sung already; for a line without words'
   times, as the share of its time gone reaches one when the view moves on
   to the next line, which is after this line's own time but for a next of
   the same time, which it is passed over for (times_lead()) */
static int big_skip_at(long t)
{
    if (current < 0)
        return 0;
    const int first = times[current].line;
    int rows = 0;
    while (first + rows < line_count && lines[first + rows].time == current)
        rows++;
    if (rows <= big_fit)
        return 0;
    int at, last;
    if (line_words(current, &last, NULL) < last)
    {
        int a1;
        long t0, t1;
        sung_word(current, t, &at, &a1, &t0, &t1);
    }
    else
    {
        if (current + 1 >= time_count)
            return 0;
        const long span = line_due(current + 1) - times[current].ms;
        if (span <= 0)
            return 0;
        at = times[current].start
             + (int)((long)times[current].len
                     * MAX(0, MIN(t - times[current].ms, span)) / span);
    }
    int r = 0;
    while (r + 1 < rows && lines[first + r + 1].start <= at)
        r++;
    return MAX(0, MIN(r - (big_fit - 1), rows - big_fit));
}

bool lyrics_follow(unsigned long elapsed)
{
    if (time_count == 0)
        return false;
    int now = current;
    if (now >= 0 && line_due(now) > (long)elapsed)
        now = -1; /* back, as after a seek */
    while (now + 1 < time_count && line_due(now + 1) <= (long)elapsed)
        now++;
    bool changed = now != current;
    current = now;
    if (big)
    {
        sweep_at = sweep_time(elapsed);
        /* a line taller than the view at its top moved up by a row */
        if (current >= 0 && big_shown(MAX(big_anchor, 0)) == current
            && big_skip_at(sweep_at) != big_skip)
            changed = true;
    }
    if (TIME_BEFORE(current_tick, hold_until))
        return changed;
    if (big)
    {
        /* the line sung now at the top again */
        if (big_anchor != current)
        {
            big_anchor = current;
            changed = true;
        }
        return changed;
    }

    /* the line sung now a third of the way down the text; the header above
       it until then, whole, and scrolled away at once after */
    int top = current < 0 ? -1 : times[current].line - rows_shown / 3;
    top = top < 0 ? 0 : head_lines + top;
    top = MAX(0, MIN(top, head_lines + line_count - rows_shown));
    if (top != top_line)
    {
        top_line = top;
        changed = true;
    }
    return changed;
}

#ifdef HAVE_LCD_COLOR
/* the lines not sung now: half way from the text's color to the ground */
static unsigned dimmed(unsigned fg, unsigned bg)
{
    return LCD_RGBPACK((RGB_UNPACK_RED(fg) + RGB_UNPACK_RED(bg)) / 2,
                       (RGB_UNPACK_GREEN(fg) + RGB_UNPACK_GREEN(bg)) / 2,
                       (RGB_UNPACK_BLUE(fg) + RGB_UNPACK_BLUE(bg)) / 2);
}
#endif

/* The colour of the synced lines not sung now, from fg, the line sung
   now's, for vp, the display's viewport; the ground they are on in
   *ground */
static unsigned lyrics_dim(struct screen *display, const struct viewport *vp,
                           unsigned fg, unsigned *ground)
{
    *ground = vp->bg_pattern;
    unsigned dim = fg;
#ifdef HAVE_LCD_COLOR
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    /* on the colours of the cover, toward their ground, not the theme's:
       toward white they were pale on a coloured one */
    const struct cover_palette *palette = cover_palette_get();
    if (palette && palette->whole_screen)
        *ground = palette->background;
#endif
    dim = dimmed(fg, *ground);
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    dim = cover_palette_dimmed(fg, dim, *ground);
#endif
    if (ui_metric(UI_METRIC_LYRICS_DIM) && display->screen_type == SCREEN_MAIN)
        dim = ui_colour(UI_COLOUR_LYRICS_DIM);
#else
    (void)display;
#endif
    return dim;
}

/* a from b by per_mille of the way to a */
static unsigned mixed(unsigned a, unsigned b, int per_mille)
{
#ifdef HAVE_LCD_COLOR
    const int ar = RGB_UNPACK_RED(a), ag = RGB_UNPACK_GREEN(a),
              ab = RGB_UNPACK_BLUE(a);
    const int br = RGB_UNPACK_RED(b), bg = RGB_UNPACK_GREEN(b),
              bb = RGB_UNPACK_BLUE(b);
    return LCD_RGBPACK(br + (ar - br) * per_mille / 1000,
                       bg + (ag - bg) * per_mille / 1000,
                       bb + (ab - bb) * per_mille / 1000);
#else
    return per_mille >= 500 ? a : b;
#endif
}

static int row_text(int l, char *buf, int size)
{
    int len = MIN(lines[l].len, size - 1);
    memcpy(buf, text + lines[l].start, len);
    buf[len] = '\0';
    return len;
}

static int big_edge(void)
{
    return font_get(large_font)->height / 3;
}

/* the width of n bytes of s in the large font */
static int big_width(const char *s, int n)
{
    return n > 0 ? font_getstringnsize((const unsigned char *)s, n, NULL, NULL,
                                       large_font) : 0;
}

/* How the rows of the line sung now are lit at t, up to BIG_ROWS of them
   into lit: those before the word being sung all, those after it none, and
   its own from its start lit across as it is sung, by the time it takes
   over all its width, the soft edge coming in at its start and gone at
   its end, never on another word; across its rows as one, should it wrap.
   The rows of the line */
static int big_lit_rows(long t, struct row_lit *lit)
{
    const int edge = big_edge();
    int a0, a1;
    long t0, t1;
    const int w = sung_word(current, t, &a0, &a1, &t0, &t1);
    int p0[BIG_ROWS], p1[BIG_ROWS];
    int n = 0, total = 0;
    for (int l = times[current].line; n < BIG_ROWS && l < line_count
                                      && lines[l].time == current; l++, n++)
    {
        const int rs = lines[l].start, re = rs + lines[l].len;
        p0[n] = big_width(text + rs, MAX(rs, MIN(a0, re)) - rs);
        p1[n] = big_width(text + rs, MAX(rs, MIN(a1, re)) - rs);
        total += p1[n] - p0[n];
    }
    /* where the front is, from the word's start: over its width and the
       edge's, the edge then past its end */
    long front = 0;
    if (w >= 0)
        front = (long)(total + edge) * MAX(0, MIN(t - t0, t1 - t0)) / (t1 - t0);
    for (int i = 0, before = 0; i < n; i++)
    {
        const int f = p0[i] + (int)front - before;
        lit[i].sung = MAX(p0[i], MIN(f - edge, p1[i]));
        lit[i].edge = MAX(p0[i], MIN(f, p1[i]));
        lit[i].front = lit[i].sung < lit[i].edge ? f : 0;
        before += p1[i] - p0[i];
    }
    return n;
}

/* buf drawn in colour within columns from to to of row, the display's
   viewport before and after: from the character that part starts in, the
   edge's columns each a character or two, not all of the row each time */
static void row_part(struct screen *display, struct viewport *row,
                     const char *buf, int len, int from, int to, unsigned colour)
{
    from = MAX(from, 0);
    to = MIN(to, row->width);
    if (from >= to)
        return;
    int skipped = 0;
    const int bytes = from > 0 ? font_measurestring((const unsigned char *)buf,
                                                    len, from, &skipped, NULL,
                                                    row->font) : 0;
    struct viewport clip = *row;
    clip.x += from;
    clip.width = to - from;
    display->set_viewport_ex(&clip, VP_FLAG_VP_SET_CLEAN);
    display->set_drawmode(DRMODE_FG);
    display->set_foreground(colour);
    display->putsxy(skipped - from, 0, buf + bytes);
    display->set_viewport_ex(row, VP_FLAG_VP_SET_CLEAN);
}

/* Row l of the lines at y of vp, within the margins, in the large font: in
   colour, or as lit, a row of the line sung now, sung, its edge, waiting;
   alone: cleared first and pushed. vp is the display's viewport before and
   after */
static void big_row_draw(struct screen *display, struct viewport *vp, int l,
                         int y, const struct row_lit *lit, unsigned colour,
                         unsigned sung, unsigned waiting, bool alone)
{
    char buf[256];
    const int len = row_text(l, buf, sizeof(buf));
    const int margin = big_margin(vp->width);
    struct viewport row = *vp;
    row.x += margin;
    row.width -= 2 * margin;
    row.y += y;
    row.height = font_get(large_font)->height;
    row.font = large_font;
    /* from the left, as the letters it has are written, whatever the
       language of the menus */
    row.flags &= ~VP_FLAG_ALIGNMENT_MASK;
    display->set_viewport_ex(&row, VP_FLAG_VP_SET_CLEAN);
    if (alone)
    {
        display->set_drawmode(DRMODE_SOLID);
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
        if (!cover_palette_clear(display, &row))
#endif
        {
            display->set_foreground(row.bg_pattern);
            display->fillrect(0, 0, row.width, row.height);
        }
    }
    if (!lit)
        row_part(display, &row, buf, len, 0, row.width, colour);
    else
    {
        const int edge = big_edge();
        row_part(display, &row, buf, len, 0, lit->sung, sung);
        for (int c = lit->sung; c < lit->edge; c++)
            row_part(display, &row, buf, len, c, c + 1,
                     mixed(sung, waiting, (2 * (lit->front - c) - 1) * 500 / edge));
        row_part(display, &row, buf, len, lit->edge, row.width, waiting);
    }
    display->set_drawmode(DRMODE_SOLID);
    if (alone)
        display->update_viewport();
    display->set_viewport_ex(vp, VP_FLAG_VP_SET_CLEAN);
}

/* A pause's dots in the row at big_dots_y of vp, the display's viewport
   before and after, big_dots of them lit, in the colour of the words sung,
   the others as those still to be sung of a line: round, in the large
   font's measures, none of its glyphs, from the row's start within the
   margins, as a line's text is, on the middle of its small letters, Inter's
   0.56 of its ascent; alone: only they, cleared first and pushed */
static void big_dots_draw(struct screen *display, struct viewport *vp,
                          unsigned lit, unsigned waiting, bool alone)
{
    const struct font *pf = font_get(large_font);
    const int small = pf->ascent * 56 / 100;
    /* across, 0.7 of the small letters' height, even, as a round of half
       that: 12 pixels in the 37 pixels' font, 8 in the photo's 28 */
    const int size = (small * 7 / 10 + 1) & ~1, gap = size / 2;
    struct viewport dots = *vp;
    dots.x += big_margin(vp->width) + size / 4;
    dots.y += big_dots_y + pf->ascent - small / 2 - size / 2;
    dots.width = 3 * size + 2 * gap;
    dots.height = size;
    dots.flags &= ~VP_FLAG_ALIGNMENT_MASK; /* from the left, as the lines */
    display->set_viewport_ex(&dots, VP_FLAG_VP_SET_CLEAN);
    if (alone)
    {
        display->set_drawmode(DRMODE_SOLID);
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
        if (!cover_palette_clear(display, &dots))
#endif
        {
            display->set_foreground(dots.bg_pattern);
            display->fillrect(0, 0, dots.width, dots.height);
        }
    }
    for (int i = 0; i < 3; i++)
        line_fill_rounded_over(display, i * (size + gap), 0, size, size,
                               size / 2, i < big_dots ? lit : waiting);
    display->set_drawmode(DRMODE_SOLID);
    if (alone)
        display->update_viewport();
    display->set_viewport_ex(vp, VP_FLAG_VP_SET_CLEAN);
}

/* All of vp, the display's viewport, in the large view: from the line at
   its top on, the line sung now as lit, the others faint, the rows that fit
   whole, the line sung now at the top from its row big_skip; at a long
   pause its dots at the top first; where that line's rows are kept for the
   sweep */
static void big_draw(struct screen *display, struct viewport *vp)
{
    const int height = font_get(large_font)->height, gap = height / 2;
    const unsigned fg = display->get_foreground();
    unsigned ground;
    const unsigned dim = lyrics_dim(display, vp, fg, &ground);
    /* those to come a third of the way on from dim to the ground */
    const unsigned faint = mixed(ground, dim, 350);
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    if (!cover_palette_clear(display, vp))
#endif
    {
        display->set_foreground(vp->bg_pattern);
        display->fillrect(0, 0, vp->width, vp->height);
    }
    big_live = current;
    big_rows = 0;
    int lit_count = 0;
    if (current >= 0)
        lit_count = big_lit_rows(sweep_at, big_lit);
    for (int i = 0; i < BIG_ROWS; i++)
        big_row_y[i] = -1;
    int y = height / 4;
    big_fit = MAX(1, (vp->height - y) / height);
    big_skip = big_skip_at(sweep_at);
    /* a long pause's dots in the place of the line sung now, where the view
       is on it, not where the wheel moved it */
    long from, to, next;
    big_dots = big_anchor == current && big_pause(&from, &to)
               ? dots_lit(sweep_at, from, to, &next) : 0;
    if (big_dots > 0)
    {
        big_dots_y = y;
        big_dots_draw(display, vp, fg, dim, false);
        y += height + gap;
    }
    const int top = big_shown(MAX(big_anchor, 0));
    for (int t = top; t < time_count && y + height <= vp->height;
         t = big_shown(t + 1))
    {
        const int skip = t == top && t == current ? big_skip : 0;
        for (int l = times[t].line + skip; l < line_count && lines[l].time == t
                                           && y + height <= vp->height; l++)
        {
            const int row = l - times[t].line;
            const bool live = t == current && row < lit_count;
            if (live)
            {
                big_row_y[row] = y;
                big_rows++;
            }
            big_row_draw(display, vp, l, y, live ? &big_lit[row] : NULL,
                         faint, fg, dim, false);
            y += height;
        }
        y += gap;
    }
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
    display->update_viewport();
}

void lyrics_sweep_draw(struct screen *display, struct viewport *vp)
{
    /* a long pause's dots, as more of them are lit */
    if (big && vp && big_dots > 0 && big_live == current
        && big_anchor == current)
    {
        long from, to, next;
        const int lit = big_pause(&from, &to)
                        ? dots_lit(sweep_at, from, to, &next) : big_dots;
        if (lit == big_dots)
            return;
        big_dots = lit;
        struct viewport *last_vp = display->set_viewport_ex(vp,
                                                            VP_FLAG_VP_SET_CLEAN);
        const unsigned fg = display->get_foreground();
        unsigned ground;
        big_dots_draw(display, vp, fg, lyrics_dim(display, vp, fg, &ground),
                      true);
        display->set_foreground(fg);
        display->set_viewport_ex(last_vp, VP_FLAG_VP_SET_CLEAN);
        return;
    }
    /* not drawn since the line changed, which lyrics_draw() is due for */
    if (!big || !vp || current < 0 || big_live != current || big_rows == 0)
        return;
    struct row_lit lit[BIG_ROWS];
    const int n = big_lit_rows(sweep_at, lit);
    struct viewport *last_vp = NULL;
    unsigned fg = 0, dim = 0;
    for (int i = 0; i < n; i++)
    {
        if (big_row_y[i] < 0 || (lit[i].sung == big_lit[i].sung
                                 && lit[i].edge == big_lit[i].edge
                                 && lit[i].front == big_lit[i].front))
            continue;
        if (!last_vp)
        {
            last_vp = display->set_viewport_ex(vp, VP_FLAG_VP_SET_CLEAN);
            fg = display->get_foreground();
            unsigned ground;
            dim = lyrics_dim(display, vp, fg, &ground);
        }
        big_lit[i] = lit[i];
        big_row_draw(display, vp, times[current].line + i, big_row_y[i],
                     &lit[i], 0, fg, dim, true);
    }
    if (last_vp)
    {
        display->set_foreground(fg);
        display->set_viewport_ex(last_vp, VP_FLAG_VP_SET_CLEAN);
    }
}

int lyrics_next_step(unsigned long elapsed)
{
    if (!big || (audio_status() & AUDIO_STATUS_PAUSE))
        return -1;
    /* a line come that isn't drawn yet */
    if (big_live != current)
        return 1;
    const long t = sweep_time(elapsed);
    long next = -1;
    if (big_dots > 0)
    {
        /* a long pause's dots: as more of them are lit */
        long from, to, at;
        if (big_pause(&from, &to) && dots_lit(t, from, to, &at) < 3)
            next = at - t;
    }
    else if (current >= 0 && big_rows > 0)
    {
        /* a word being sung: its sweep's next frame */
        int a0, a1;
        long t0, t1;
        if (sung_word(current, t, &a0, &a1, &t0, &t1) >= 0 && t < t1 && a1 > a0)
            return LYRICS_SWEEP_TICKS;
        /* else as the line's own time comes, where the view is on it ahead
           of that, or as its next word starts */
        if (t < times[current].ms)
            next = times[current].ms - t;
        else
        {
            int last;
            for (int i = line_words(current, &last, NULL); i < last; i++)
            {
                const long at = times[current].ms + WORD_MS(words[i]);
                if (at > t)
                {
                    next = at - t;
                    break;
                }
            }
        }
    }
    /* or the next line, by the song's own time, as the view moves on to it
       (times_lead()): then that line is current, and nothing wakes again
       for it */
    if (current + 1 < time_count)
    {
        const long line = line_due(current + 1) - (long)elapsed;
        if (next < 0 || line < next)
            next = line;
    }
    if (next < 0)
        return -1;
    return next <= 0 ? 1 : (int)((next * HZ + 999) / 1000);
}

void lyrics_draw(struct screen *display, struct viewport *vp,
                 void (*head_draw)(struct screen *display, int y))
{
    /* clean, as the skin sets its viewports: a dirty one made the WPS
       redraw everything at its next turn, five times a second */
    struct viewport *last_vp = display->set_viewport_ex(vp,
                                                        VP_FLAG_VP_SET_CLEAN);
    if (big)
    {
        big_draw(display, vp);
        display->set_viewport_ex(last_vp, VP_FLAG_VP_SET_CLEAN);
        return;
    }
    int height = line_pitch(vp->font);
    char buf[256];

    /* a plain background, the backdrop can have other things here; the
       text only draws its foreground as its background would be the
       backdrop again */
    unsigned fg = display->get_foreground();
    unsigned dim = fg;
#ifdef HAVE_LCD_COLOR
    if (time_count > 0)
    {
        unsigned ground;
        dim = lyrics_dim(display, vp, fg, &ground);
    }
#endif
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    if (!cover_palette_clear(display, vp))
#endif
    {
        display->set_foreground(vp->bg_pattern);
        display->fillrect(0, 0, vp->width, vp->height);
    }
    display->set_drawmode(DRMODE_FG);

    rows_shown = MAX(1, vp->height / height);
    if (head_draw && top_line < head_lines)
    {
        head_draw(display, -top_line * height);
        display->set_drawmode(DRMODE_FG);
    }
    for (int i = 0; i < rows_shown && top_line + i < head_lines + line_count; i++)
    {
        int l = top_line + i - head_lines;
        if (l < 0)
            continue;
        int len = MIN(lines[l].len, (int)sizeof(buf) - 1);
        memcpy(buf, text + lines[l].start, len);
        buf[len] = '\0';
        display->set_foreground(time_count == 0 || lines[l].time == current
                                ? fg : dim);
        font_set_text_form(lines[l].form);
        display->putsxy(0, i * height, buf);
    }
    font_set_text_form(-1);

    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
    display->update_viewport();
    display->set_viewport_ex(last_vp, VP_FLAG_VP_SET_CLEAN);
}

bool lyrics_shown(int *count, int *first, int *last)
{
    const int lines = head_lines + line_count;
    /* none beside the large view, as Apple Music has none beside its lyrics */
    if (big || lines <= rows_shown)
        return false;
    *count = lines;
    *first = top_line;
    *last = MIN(top_line + rows_shown, lines);
    return true;
}

/* where a scroll by delta lines takes the view, nothing changed: in *to
   the large view's timed line at its top, else the first line shown; false
   where it stays */
static bool scroll_target(int delta, int *to)
{
    if (big)
    {
        /* a timed line at a time, of those it shows; from a long pause's
           dots, the line under them first */
        const int from = big_shown(MAX(big_anchor, 0));
        int top = from;
        const bool off_dots = delta > 0 && big_dots > 0
                              && big_anchor == current;
        if (off_dots)
            delta--;
        for (; delta > 0 && big_shown(top + 1) < time_count; delta--)
            top = big_shown(top + 1);
        for (; delta < 0; delta++)
        {
            int before = top - 1;
            while (before >= 0 && times[before].len == 0)
                before--;
            if (before < 0)
                break;
            top = before;
        }
        *to = top;
        return top != from || off_dots;
    }
    *to = MAX(0, MIN(top_line + delta, head_lines + line_count - rows_shown));
    return *to != top_line;
}

bool lyrics_can_scroll(int delta)
{
    int to;
    return scroll_target(delta, &to);
}

bool lyrics_scroll(int delta)
{
    /* a look elsewhere: synced lyrics follow the song again later */
    hold_until = current_tick + LYRICS_HOLD;
    int to;
    if (!scroll_target(delta, &to))
        return false;
    if (big)
        big_anchor = to;
    else
        top_line = to;
    return true;
}

