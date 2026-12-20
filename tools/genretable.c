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

/* genre-table.dat from the text table (tools/genres/genre-table.txt, whose
   head tells its lines), keyed by apps/genres.c, as the iPod keys a tag:

       genretable <genre-table.txt> <genre-table.dat>

   It refuses a table with two keys of one hash, a name of two genres, a
   family without its own row, or a word that isn't one word as a key's. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "genres.h"

struct name
{
    uint32_t hash;
    char *key;
    uint16_t shown;
    uint8_t flags;
};

struct shown
{
    char *name;
    uint8_t family, flags;
    uint32_t offset;
};

static struct name *names;
static size_t names_count, names_room;
static uint32_t *wholes;
static size_t wholes_count, wholes_room;
static struct shown *shown;
static size_t shown_count, shown_room;
static unsigned char *words;
static size_t words_size, words_count;

static char *family_name[GENRE_FAMILIES], *family_word[GENRE_FAMILIES];
static int families;

static struct genre_work work;
static const char *table_path;
static int line_no;

static void fail(const char *what, const char *s)
{
    fprintf(stderr, "%s:%d: %s%s%s%s\n", table_path, line_no, what,
            s ? ": \"" : "", s ? s : "", s ? "\"" : "");
    exit(1);
}

static void *grow(void *p, size_t *room, size_t want, size_t each)
{
    if (want <= *room)
        return p;
    *room = want * 2;
    p = realloc(p, *room * each);
    if (!p)
    {
        fprintf(stderr, "genretable: out of memory\n");
        exit(1);
    }
    return p;
}

static char *copy(const char *s, size_t n)
{
    char *d = malloc(n + 1);
    if (!d)
        fail("out of memory", NULL);
    memcpy(d, s, n);
    d[n] = '\0';
    return d;
}

static struct name *name_of_key(const char *spelling)
{
    char key[GENRE_TEXT_SIZE];
    int n = genre_key(&work, spelling, strlen(spelling), key, sizeof(key));
    if (n <= 0)
        fail(n < 0 ? "a name too long" : "a name of no letters", spelling);
    uint32_t h = genre_hash(key, n);
    for (size_t i = 0; i < names_count; i++)
        if (names[i].hash == h)
        {
            if (strcmp(names[i].key, key))
                fail("two keys of one hash, one of them", spelling);
            return &names[i];
        }
    names = grow(names, &names_room, names_count + 1, sizeof(*names));
    struct name *e = &names[names_count++];
    e->hash = h;
    e->key = copy(key, n);
    e->shown = GENRE_NO_SHOWN;
    e->flags = 0;
    return e;
}

/* a spelling of shown genre s */
static void add_name(const char *spelling, size_t s)
{
    struct name *e = name_of_key(spelling);
    if (e->shown != GENRE_NO_SHOWN && e->shown != s)
        fail("a name of two genres", spelling);
    e->shown = s;
    char whole[GENRE_TEXT_SIZE];
    int n = genre_whole_key(&work, spelling, strlen(spelling), whole,
                            sizeof(whole));
    if (n < 0)
        fail("a name too long", spelling);
    wholes = grow(wholes, &wholes_room, wholes_count + 1, sizeof(*wholes));
    wholes[wholes_count++] = genre_hash(whole, n);
}

static int by_hash(const void *a, const void *b)
{
    uint32_t x = ((const struct name *)a)->hash;
    uint32_t y = ((const struct name *)b)->hash;
    return x < y ? -1 : x > y;
}

static int by_value(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static int family_by_name(const char *s)
{
    for (int f = 0; f < families; f++)
        if (!strcmp(family_name[f], s))
            return f;
    return -1;
}

static void add_word(const char *line)
{
    const char *colon = strstr(line, ": ");
    if (!colon || strstr(colon + 1, ": "))
        fail("a word not as \"word: Family\"", line);
    int f = family_by_name(colon + 2);
    if (f < 0 || f >= GENRE_FAMILIES)
        fail("a word of no family", line);
    size_t n = colon - line;
    int flags = 0;
    if (n && line[n - 1] == '*')
    {
        flags |= GENRE_WORD_STEM;
        n--;
    }
    char *w = copy(line, n), as_key[GENRE_TEXT_SIZE];
    int k = genre_words(&work, w, n, as_key, sizeof(as_key));
    if (k <= 0 || strcmp(as_key, w))
        fail("a word that a key's words don't have as it is", w);
    size_t chars = 0;
    for (size_t i = 0; i < n; i++)
        chars += ((unsigned char)w[i] & 0xc0) != 0x80;
    if (!(flags & GENRE_WORD_STEM) && chars > 4)
        flags |= GENRE_WORD_ENDING;  /* "synthpop", "deathmetal" */
    if (n > 255)
        fail("a word too long", w);
    words = realloc(words, words_size + 3 + n);
    if (!words)
        fail("out of memory", NULL);
    words[words_size] = f;
    words[words_size + 1] = flags;
    words[words_size + 2] = n;
    memcpy(words + words_size + 3, w, n);
    words_size += 3 + n;
    words_count++;
    free(w);
}

static void put16(unsigned char *p, uint32_t v)
{
    p[0] = v;
    p[1] = v >> 8;
}

static void put32(unsigned char *p, uint32_t v)
{
    p[0] = v;
    p[1] = v >> 8;
    p[2] = v >> 16;
    p[3] = v >> 24;
}

/* the firmware's crc_32(), from 0xffffffff */
static uint32_t crc32(const unsigned char *p, size_t n)
{
    uint32_t crc = 0xffffffff;
    while (n--)
    {
        crc ^= (uint32_t)*p++ << 24;
        for (int i = 0; i < 8; i++)
            crc = crc & 0x80000000 ? crc << 1 ^ 0x04c11db7 : crc << 1;
    }
    return crc;
}

static void parse(char *text)
{
    enum { NONE, FAMILY, SAYS_NOTHING, WORDS } section = NONE;
    int family = -1;
    long current = -1;                 /* the shown genre of the lines after */
    char *line = text, *next;
    for (line_no = 1; line; line = next, line_no++)
    {
        next = strchr(line, '\n');
        if (next)
            *next++ = '\0';
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' '))
            line[--n] = '\0';
        char *lead = line;
        while (*lead == ' ')
            lead++;
        if (!*lead || line[0] == '#')
            continue;
        if (line[0] == '[')
        {
            if (line[n - 1] != ']')
                fail("a section not closed", line);
            line[n - 1] = '\0';
            char *inner = line + 1, *colon = strstr(inner, ": ");
            current = -1;
            if (!strcmp(inner, "says nothing"))
                section = SAYS_NOTHING;
            else if (!strcmp(inner, "words"))
                section = WORDS;
            else if (!strcmp(inner, "not music"))
            {
                section = FAMILY;
                family = GENRE_NOT_MUSIC;
            }
            else
            {
                if (families == GENRE_FAMILIES)
                    fail("a family too many", inner);
                if (colon)
                    *colon = '\0';
                if (family_by_name(inner) >= 0)
                    fail("a family twice", inner);
                family = families++;
                family_name[family] = copy(inner, strlen(inner));
                family_word[family] = colon ? copy(colon + 2, strlen(colon + 2))
                    : NULL;
                section = FAMILY;
            }
            continue;
        }
        switch (section)
        {
        case NONE:
            fail("a line before the first section", line);
            break;
        case FAMILY:
            if (lead == line)          /* a shown genre */
            {
                if (shown_count >= GENRE_NO_SHOWN)
                    fail("too many genres", line);
                shown = grow(shown, &shown_room, shown_count + 1,
                             sizeof(*shown));
                struct shown *s = &shown[shown_count];
                s->name = copy(line, n);
                s->family = family;
                s->flags = family < GENRE_FAMILIES && family_word[family]
                    && !strcmp(family_word[family], line)
                    ? GENRE_SHOWN_FAMILY_WORD : 0;
                current = shown_count++;
                add_name(line, current);
            }
            else                       /* "Alt. Rock = Alternative" */
            {
                char *eq = NULL, *p;
                for (p = lead; (p = strstr(p, " = ")) != NULL; p++)
                    eq = p;
                for (p = lead; (p = strstr(p, " > ")) != NULL; p++)
                    if (p > eq || !eq)
                        eq = p;
                if (!eq || current < 0)
                    fail("a name not as \"name = Genre\" under its genre",
                         lead);
                *eq = '\0';
                if (strcmp(eq + 3, shown[current].name))
                    fail("a name of another genre than the one above it",
                         eq + 3);
                add_name(lead, current);
            }
            break;
        case SAYS_NOTHING:
            name_of_key(lead)->flags |= GENRE_NAME_SAYS_NOTHING;
            break;
        case WORDS:
            add_word(lead);
            break;
        }
    }
    line_no = 0;
    if (families != GENRE_FAMILIES)
        fail("families missing", NULL);
    for (int f = 0; f < GENRE_FAMILIES; f++)
    {
        if (!family_word[f])
            continue;
        size_t i;
        for (i = 0; i < shown_count; i++)
            if (shown[i].family == f
                && (shown[i].flags & GENRE_SHOWN_FAMILY_WORD))
                break;
        if (i == shown_count)
            fail("a family without its own row", family_name[f]);
    }
}

int main(int argc, char **argv)
{
    if (argc != 3)
    {
        fprintf(stderr, "genretable <genre-table.txt> <genre-table.dat>\n");
        return 1;
    }
    table_path = argv[1];
    FILE *f = fopen(argv[1], "rb");
    if (!f)
    {
        perror(argv[1]);
        return 1;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *text = malloc(size + 1);
    if (!text || fread(text, 1, size, f) != (size_t)size)
    {
        fprintf(stderr, "%s: can't read it\n", argv[1]);
        return 1;
    }
    text[size] = '\0';
    fclose(f);
    parse(text);

    qsort(names, names_count, sizeof(*names), by_hash);
    qsort(wholes, wholes_count, sizeof(*wholes), by_value);
    size_t w = 0;
    for (size_t i = 0; i < wholes_count; i++)
        if (!w || wholes[i] != wholes[w - 1])
            wholes[w++] = wholes[i];
    wholes_count = w;
    size_t pool = 1;                   /* 0: an empty name */
    for (size_t i = 0; i < shown_count; i++)
    {
        shown[i].offset = pool;
        pool += strlen(shown[i].name) + 1;
    }
    size_t total = GENRE_TABLE_HEAD + 8 * names_count + 4 * wholes_count
        + 8 * shown_count + words_size + pool;
    unsigned char *out = calloc(1, total), *p = out;
    if (!out)
        fail("out of memory", NULL);
    memcpy(p, "RWGT", 4);
    put16(p + 4, GENRE_TABLE_VERSION);
    put16(p + 6, GENRE_TABLE_HEAD);
    put32(p + 8, names_count);
    put32(p + 16, shown_count);
    put32(p + 20, words_count);
    put32(p + 24, pool);
    put32(p + 28, wholes_count);
    p += GENRE_TABLE_HEAD;
    for (size_t i = 0; i < names_count; i++, p += 8)
    {
        size_t n = strlen(names[i].key);
        put32(p, names[i].hash);
        put16(p + 4, names[i].shown);
        p[6] = names[i].flags;
        p[7] = n > 255 ? 255 : n;
    }
    for (size_t i = 0; i < wholes_count; i++, p += 4)
        put32(p, wholes[i]);
    for (size_t i = 0; i < shown_count; i++, p += 8)
    {
        put32(p, shown[i].offset);
        p[4] = shown[i].family;
        p[5] = shown[i].flags;
    }
    memcpy(p, words, words_size);
    p += words_size + 1;
    for (size_t i = 0; i < shown_count; i++)
    {
        size_t n = strlen(shown[i].name) + 1;
        memcpy(p, shown[i].name, n);
        p += n;
    }
    put32(out + 12, crc32(out + GENRE_TABLE_HEAD, total - GENRE_TABLE_HEAD));

    struct genre_table t;
    if (!genre_table_load(&t, out, total))
        fail("the table made doesn't load", NULL);
    f = fopen(argv[2], "wb");
    if (!f || fwrite(out, 1, total, f) != total || fclose(f))
    {
        perror(argv[2]);
        return 1;
    }
    free(out);
    free(text);
    return 0;
}
