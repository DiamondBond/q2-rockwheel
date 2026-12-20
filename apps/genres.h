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

#ifndef _GENRES_H_
#define _GENRES_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A tag's genre string split into its genres, and each looked up in the
   genre table (tools/genres/genre-table.txt, as genre-table.dat): the shown
   genre it counts in, and that genre's family. The rules are those of the
   research's genres.py and genre_b.py, which tests/genres checks this
   against. Listening History's build calls it on the iPod (each song's
   genres, history_build.c, and the genres' keys of the year pages,
   history_years.c), and tools/genretable builds this file on the host, so
   the table's keys and the iPod's are made by the same code. */

/* genre-table.dat, little-endian:
   head, 32 bytes: "RWGT", u16 version, u16 head size (32), u32 names,
     u32 crc (crc_32() of the bytes after the head, from 0xffffffff),
     u32 shown genres, u32 words, u32 pool size, u32 whole names;
   names, 8 bytes each, sorted by hash, no hash twice: u32 the key's
     FNV-1a-32, u16 shown genre (GENRE_NO_SHOWN: none), u8 flags
     (GENRE_NAME_*), u8 the key's length in bytes, at most 255;
   whole names, u32 each, sorted: the FNV-1a-32 of each name's whole key,
     which keeps "/", "," and ";";
   shown genres, 8 bytes each: u32 the name's offset in the pool, u8 family
     (0-19, GENRE_NOT_MUSIC), u8 flags (GENRE_SHOWN_*), u16 0;
   words: u8 family, u8 flags (GENRE_WORD_*), u8 length, its bytes;
   then the pool: UTF-8 names, each ended by a 0. */
#define GENRE_TABLE_VERSION  1
#define GENRE_TABLE_HEAD     32
#define GENRE_FAMILIES       20     /* 0 Rock ... 19 Other, as in the table */
#define GENRE_NOT_MUSIC      20     /* a family: podcasts, books and speech */
#define GENRE_NO_FAMILY      0xff
#define GENRE_NO_SHOWN       0xffff

#define GENRE_NAME_SAYS_NOTHING 0x01  /* "Female Vocal": no genre */
#define GENRE_SHOWN_FAMILY_WORD 0x01  /* the family's own row: Rock, Pop */
#define GENRE_WORD_STEM         0x01  /* matches a word's start */
#define GENRE_WORD_ENDING       0x02  /* matches a word's end too */

struct genre_table
{
    const uint8_t *names;
    const uint8_t *wholes;
    const uint8_t *shown;
    const uint8_t *words;
    const char *pool;
    uint32_t names_count, wholes_count, shown_count, words_count, pool_size;
    uint32_t crc;                     /* the head's: the caller checks it */
    uint16_t family_word[GENRE_FAMILIES]; /* a shown genre, or none */
    /* ID3v1's genre n, NULL past the last (id3_get_num_genre()) */
    char *(*id3_name)(unsigned int n);
};

/* A string's characters worked on: a longer string, or one whose words
   don't fit in text, is no name and is found by none */
#define GENRE_MAX_CHARS  512
#define GENRE_TEXT_SIZE  1024
#define GENRE_MAX_WORDS  64
#define GENRE_MAX_VALUES 16           /* a string's genres: the rest dropped */

/* The scratch the calls below use, the caller's: about 5.5 KB */
struct genre_work
{
    uint32_t a[GENRE_MAX_CHARS], b[GENRE_MAX_CHARS];
    char text[GENRE_TEXT_SIZE];       /* the words, a space between them */
    uint16_t word_start[GENRE_MAX_WORDS], word_len[GENRE_MAX_WORDS];
    int words;
};

/* How a value was found: as genres.dat keeps it */
enum genre_how
{
    GENRE_HOW_NONE = 0,
    GENRE_HOW_NAME,                   /* a name of the table */
    GENRE_HOW_ENDING,                 /* its longest ending that is */
    GENRE_HOW_WORD,                   /* a family's word in it */
    GENRE_HOW_ID3,                    /* an ID3 number: genre_split()'s mask */
    GENRE_HOW_NOTHING,                /* it says nothing of the music */
};

struct genre_found
{
    uint16_t shown;                   /* GENRE_NO_SHOWN: none */
    uint8_t family;                   /* GENRE_NO_FAMILY: none */
    uint8_t how;                      /* enum genre_how */
};

/* The table in data, size bytes kept by the caller: false if it is no table
   or its parts don't fit together. The crc is the caller's to check;
   t->id3_name is NULL until the caller sets it. */
bool genre_table_load(struct genre_table *t, const void *data, size_t size);

/* A shown genre's name, or NULL */
const char *genre_shown_name(const struct genre_table *t, unsigned int shown);

/* The genres of a tag's string, len bytes of UTF-8: each once, in order,
   each ended by a 0 in out. Returns how many; bit i of *id3, if given, is
   set when genre i is ID3v1's name for a number in the tag. Genres past
   GENRE_MAX_VALUES or past size are left out. */
int genre_split(const struct genre_table *t, struct genre_work *w,
                const char *raw, size_t len, char *out, size_t size,
                uint32_t *id3);

/* One genre of genre_split()'s */
struct genre_found genre_lookup(const struct genre_table *t,
                                struct genre_work *w,
                                const char *value, size_t len);

/* For tools/genretable and the tests: a name's key (the table looks names
   up by), its whole key, and its words with a space between them, in out
   with a 0 after; each returns the length, or -1 if too long */
int genre_key(struct genre_work *w, const char *s, size_t len,
              char *out, size_t size);
int genre_whole_key(struct genre_work *w, const char *s, size_t len,
                    char *out, size_t size);
int genre_words(struct genre_work *w, const char *s, size_t len,
                char *out, size_t size);
uint32_t genre_hash(const char *s, size_t len);

#endif /* _GENRES_H_ */
