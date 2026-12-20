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
 * ****************************************************************************/

/* apps/genres.c with the genre-table.dat tools/genretable made of the tree's
   table: its crc as the firmware's crc_32() has it; each case of cases.txt
   split and looked up as the research's genres.py and genre_b.py do it;
   every name of the table found as its own genre and kept whole; and the
   table cut short or with a byte changed never read past its end.

       test_genres <genre-table.dat> <cases.txt> <genre-table.txt>
                   <id3tags.c>

   genre-table.txt is the text table the .dat was made of; ID3v1's names are
   id3tags.c's own, read from its genres[]. */

#include <stdlib.h>
#include <string.h>
#include "crc32.h"
#include "genres.h"
#include "check.h"

static char *id3[256];
static unsigned int id3_count;

static char *id3_name(unsigned int n)
{
    return n < id3_count ? id3[n] : NULL;
}

static char *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
    {
        perror(path);
        exit(1);
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *data = malloc(n + 1);
    if (!data || fread(data, 1, n, f) != (size_t)n)
    {
        fprintf(stderr, "%s: can't read it\n", path);
        exit(1);
    }
    data[n] = '\0';
    fclose(f);
    *size = n;
    return data;
}

static void load_id3_names(const char *path)
{
    size_t size;
    char *src = read_file(path, &size);
    char *p = strstr(src, "genres[] = {"), *end = p ? strstr(p, "};") : NULL;
    if (!end)
    {
        fprintf(stderr, "%s: no genres[]\n", path);
        exit(1);
    }
    while ((p = strchr(p, '"')) && p < end && id3_count < 256)
    {
        char *q = strchr(p + 1, '"');
        id3[id3_count] = strndup(p + 1, q - p - 1);
        id3_count++;
        p = q + 1;
    }
    free(src);
}

static const char *how_name(int how)
{
    static const char *const names[] = {
        "none", "name", "ending", "family word", "id3", "says nothing"
    };
    return how >= 0 && how <= GENRE_HOW_NOTHING ? names[how] : "?";
}

static const char *family_name(const struct genre_table *t, int family)
{
    /* a family's name in cases.txt: its section's, but for Other's */
    static const char *const names[GENRE_FAMILIES + 1] = {
        "Rock", "Metal", "Pop", "Electronic", "Hip-Hop", "R&B", "Jazz",
        "Blues", "Classical", "Country", "Folk", "Reggae", "Latin", "World",
        "Soundtrack", "Easy Listening", "Children's", "Comedy",
        "Christian & Gospel", "Other", "not music"
    };
    (void)t;
    return family <= GENRE_NOT_MUSIC ? names[family] : "-";
}

/* cases.txt's escapes undone in place: its length */
static size_t unescape(char *s)
{
    char *d = s;
    for (char *r = s; *r; r++)
    {
        if (*r != '\\' || !r[1])
        {
            *d++ = *r;
            continue;
        }
        r++;
        *d++ = *r == '0' ? '\0' : *r == 't' ? '\t' : *r == 'n' ? '\n' : *r;
    }
    *d = '\0';
    return d - s;
}

static struct genre_work work;

/* one case: raw, len bytes, and its lines of genres */
static void check_split(const struct genre_table *t, const char *raw,
                        size_t len, char **lines, int count)
{
    char out[4096], got[512], want[512];
    uint32_t id3_mask;
    int n = genre_split(t, &work, raw, len, out, sizeof(out), &id3_mask);
    CHECK_EQ(n, count);
    const char *v = out;
    for (int i = 0; i < n && i < count; i++)
    {
        size_t vl = strlen(v);
        struct genre_found f = genre_lookup(t, &work, v, vl);
        const char *shown = genre_shown_name(t, f.shown);
        snprintf(got, sizeof(got), "%s\t%s\t%s\t%s\t%s", v,
                 shown ? shown : "-", family_name(t, f.family),
                 how_name(f.how), id3_mask >> i & 1 ? "id3" : "-");
        snprintf(want, sizeof(want), "%s", lines[i]);
        unescape(want);
        check_count++;
        if (strcmp(got, want))
        {
            char buf[1200];
            snprintf(buf, sizeof(buf), "genre %d: \"%s\", not \"%s\"", i,
                     got, want);
            check_fail(__FILE__, __LINE__, buf);
        }
        v += vl + 1;
    }
}

static int run_cases(const struct genre_table *t, char *text)
{
    char *lines[GENRE_MAX_VALUES + 1], *raw = NULL;
    int count = 0, cases = 0;
    size_t raw_len = 0;
    for (char *line = text, *next; line; line = next)
    {
        next = strchr(line, '\n');
        if (next)
            *next++ = '\0';
        bool case_line = !strncmp(line, "= ", 2);
        if ((case_line || !next) && raw)
        {
            check_case = raw;
            check_split(t, raw, raw_len, lines, count);
            raw = NULL;
        }
        if (case_line)
        {
            raw = line + 2;
            raw_len = unescape(raw);
            count = 0;
            cases++;
        }
        else if (raw && *line && *line != '#' && count <= GENRE_MAX_VALUES)
            lines[count++] = line;
    }
    check_case = NULL;
    return cases;
}

/* every name of the text table: kept whole, but for the quotes split()
   strips off a value (Jerkin'), and its own genre */
static int check_names(const struct genre_table *t, char *text)
{
    int names = 0;
    const char *shown = NULL;
    bool in_genres = false;
    for (char *line = text, *next; line; line = next)
    {
        next = strchr(line, '\n');
        if (next)
            *next++ = '\0';
        if (*line == '#' || !*line)
            continue;
        if (*line == '[')
        {
            in_genres = strcmp(line, "[says nothing]") && strcmp(line, "[words]");
            continue;
        }
        if (!in_genres)
            continue;
        char *name = line;
        if (*line != ' ')
            shown = line;
        else
        {
            while (*name == ' ')
                name++;
            char *mark = strstr(name, " = ");
            if (!mark)
                mark = strstr(name, " > ");
            if (mark)
                *mark = '\0';
        }
        names++;
        check_case = name;
        size_t from = strspn(name, "'\""), to = strlen(name);
        while (to > from && strchr("'\"", name[to - 1]))
            to--;
        char out[512] = "";
        uint32_t id3_mask;
        int n = genre_split(t, &work, name, strlen(name), out, sizeof(out),
                            &id3_mask);
        CHECK_EQ(n, 1);
        CHECK(n < 1 || (strlen(out) == to - from
                        && !memcmp(out, name + from, to - from)));
        struct genre_found f = genre_lookup(t, &work, out, strlen(out));
        const char *s = genre_shown_name(t, f.shown);
        /* "Other" is ID3v1's and Apple's genre, but says nothing */
        if (f.how != GENRE_HOW_NOTHING)
        {
            CHECK_EQ(f.how, GENRE_HOW_NAME);
            CHECK(s && !strcmp(s, shown));
        }
    }
    check_case = NULL;
    return names;
}

/* the table cut short, and with each byte of its head and of a sample
   changed: read as no table or as one, never past its end (ASan) */
static void check_damaged(const uint8_t *dat, size_t size)
{
    struct genre_table t;
    static const char *const probes[] = {
        "Rock", "Swedish Indie Rock", "SID-Metal", "80s", "Rock/Pop; (17)",
    };
    for (size_t n = 0; n < size; n++)
    {
        uint8_t *cut = malloc(n ? n : 1);
        memcpy(cut, dat, n);
        CHECK(!genre_table_load(&t, cut, n));
        free(cut);
    }
    uint8_t *copy = malloc(size);
    unsigned int seed = 1;
    for (int k = 0; k < 4000; k++)
    {
        memcpy(copy, dat, size);
        seed = seed * 1103515245 + 12345;
        size_t at = k < GENRE_TABLE_HEAD ? (size_t)k : (seed >> 8) % size;
        copy[at] ^= 1 + (seed >> 24) % 255;
        if (!genre_table_load(&t, copy, size))
            continue;
        t.id3_name = id3_name;
        for (size_t p = 0; p < sizeof(probes) / sizeof(probes[0]); p++)
        {
            char out[256];
            int n = genre_split(&t, &work, probes[p], strlen(probes[p]), out,
                                sizeof(out), NULL);
            const char *v = out;
            for (int i = 0; i < n; i++, v += strlen(v) + 1)
            {
                struct genre_found f = genre_lookup(&t, &work, v, strlen(v));
                CHECK(f.shown == GENRE_NO_SHOWN || genre_shown_name(&t, f.shown));
            }
        }
    }
    free(copy);
}

int main(int argc, char **argv)
{
    if (argc != 5)
    {
        fprintf(stderr, "test_genres <genre-table.dat> <cases.txt> "
                "<genre-table.txt> <id3tags.c>\n");
        return 2;
    }
    size_t size, n;
    uint8_t *dat = (uint8_t *)read_file(argv[1], &size);
    load_id3_names(argv[4]);
    CHECK_EQ(id3_count, 192);

    struct genre_table t;
    CHECK(genre_table_load(&t, dat, size));
    if (check_failed)
        goto done;
    t.id3_name = id3_name;
    CHECK_EQ(t.crc, crc_32(dat + GENRE_TABLE_HEAD, size - GENRE_TABLE_HEAD,
                           0xffffffff));
    /* each family its own row but Other; that row in its family */
    for (int f = 0; f < GENRE_FAMILIES; f++)
    {
        check_case = family_name(&t, f);
        CHECK((t.family_word[f] == GENRE_NO_SHOWN) == (f == GENRE_FAMILIES - 1));
        if (t.family_word[f] != GENRE_NO_SHOWN)
            CHECK_EQ(t.shown[8 * t.family_word[f] + 4], f);
    }
    check_case = NULL;

    char *text = read_file(argv[2], &n);
    int cases = run_cases(&t, text);
    free(text);
    text = read_file(argv[3], &n);
    int names = check_names(&t, text);
    free(text);
    check_damaged(dat, size);
    printf("genres: %d cases, %d names of %u shown genres, %u keys, "
           "%u bytes\n", cases, names, t.shown_count, t.names_count,
           (unsigned int)size);
done:
    free(dat);
    for (unsigned int i = 0; i < id3_count; i++)
        free(id3[i]);
    return check_done("genres");
}
