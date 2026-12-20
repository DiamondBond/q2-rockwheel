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

/* The research's genres.py, its regular expressions written out: each step
   names the expression it stands for. \s is Python's (str.isspace()), \w a
   letter, digit or "_" (str.isalnum()), \d an ASCII digit. One change:
   split() splits at NUL ; \ | before it reads ID3's numbers, which genres.py
   read first, losing "(17)" of "(17); (18)". */

#include <string.h>
#include "genres.h"
#include "genres_fold.h"

#define MAX_DEPTH 16                  /* split()'s go() within itself */
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static uint32_t get16(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8;
}

static uint32_t get32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16
        | (uint32_t)p[3] << 24;
}

/* ---- characters ---- */

/* The character at *i, past it; U+FFFD for a byte that starts none */
static uint32_t utf8_next(const char *str, size_t len, size_t *i)
{
    const unsigned char *s = (const unsigned char *)str;
    uint32_t c = s[*i], min;
    int n;
    if (c < 0x80)
    {
        (*i)++;
        return c;
    }
    if (c >= 0xc2 && c <= 0xdf)
        n = 1, c &= 0x1f, min = 0x80;
    else if (c >= 0xe0 && c <= 0xef)
        n = 2, c &= 0x0f, min = 0x800;
    else if (c >= 0xf0 && c <= 0xf4)
        n = 3, c &= 0x07, min = 0x10000;
    else
    {
        (*i)++;
        return 0xfffd;
    }
    for (int k = 1; k <= n; k++)
    {
        if (*i + k >= len || (s[*i + k] & 0xc0) != 0x80)
        {
            (*i)++;
            return 0xfffd;
        }
        c = c << 6 | (s[*i + k] & 0x3f);
    }
    if (c < min || c > 0x10ffff || (c >= 0xd800 && c < 0xe000))
    {
        (*i)++;
        return 0xfffd;
    }
    *i += n + 1;
    return c;
}

static bool utf8_put(char *out, size_t size, size_t *o, uint32_t c)
{
    unsigned char b[4];
    int n;
    if (c < 0x80)
        b[0] = c, n = 1;
    else if (c < 0x800)
        b[0] = 0xc0 | c >> 6, b[1] = 0x80 | (c & 0x3f), n = 2;
    else if (c < 0x10000)
        b[0] = 0xe0 | c >> 12, b[1] = 0x80 | ((c >> 6) & 0x3f),
        b[2] = 0x80 | (c & 0x3f), n = 3;
    else
        b[0] = 0xf0 | c >> 18, b[1] = 0x80 | ((c >> 12) & 0x3f),
        b[2] = 0x80 | ((c >> 6) & 0x3f), b[3] = 0x80 | (c & 0x3f), n = 4;
    if (*o + n > size)
        return false;
    memcpy(out + *o, b, n);
    *o += n;
    return true;
}

static bool is_space(uint32_t c)
{
    if (c < 0x80)
        return (c >= 0x09 && c <= 0x0d) || (c >= 0x1c && c <= 0x20);
    return c == 0x85 || c == 0xa0 || c == 0x1680
        || (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029
        || c == 0x202f || c == 0x205f || c == 0x3000;
}

static bool is_word(uint32_t c)
{
    if (c < 0x80)
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z')
            || (c >= 'A' && c <= 'Z') || c == '_';
    for (size_t r = 0; r < COUNT(genre_word_ranges); r++)
    {
        const struct genre_word_range *wr = &genre_word_ranges[r];
        if (c >= wr->first && c - wr->first < wr->count)
            return wr->bits[(c - wr->first) >> 3] >> ((c - wr->first) & 7) & 1;
    }
    /* past the table: letters, but for private use, the variation
       selectors and forms of punctuation, the specials and the symbols */
    return !((c >= 0xe000 && c < 0xf900) || (c >= 0xfe00 && c < 0xfe70)
             || (c >= 0xfff0 && c < 0x10000)
             || (c >= 0x1f000 && c < 0x1fb00) || c >= 0xe0000);
}

/* c as fold() leaves it: 0 to 4 characters in out */
static int fold_char(uint32_t c, uint32_t *out)
{
    static const char ligatures[7][4] = {
        "ff", "fi", "fl", "ffi", "ffl", "st", "st"
    };
    if (c < 0x80)
    {
        out[0] = c >= 'A' && c <= 'Z' ? c + 32 : c;
        return 1;
    }
    for (size_t r = 0; r < COUNT(genre_fold_ranges); r++)
    {
        const struct genre_fold_range *fr = &genre_fold_ranges[r];
        if (c < fr->first || c - fr->first >= fr->count)
            continue;
        uint32_t v = fr->map[c - fr->first];
        if (v == 0)
            break;
        if (v == 0xffff)
            return 0;
        if (v >= 0xf000)
        {
            const uint16_t *m = genre_fold_more[v - 0xf000];
            int n = 0;
            while (n < 4 && m[n])
            {
                out[n] = m[n];
                n++;
            }
            return n;
        }
        out[0] = v;
        return 1;
    }
    if (c >= 0xff01 && c <= 0xff5e)  /* full width */
    {
        c -= 0xfee0;
        out[0] = c >= 'A' && c <= 'Z' ? c + 32 : c;
        return 1;
    }
    if (c >= 0xfb00 && c <= 0xfb06)
    {
        int n = 0;
        for (const char *l = ligatures[c - 0xfb00]; *l; l++)
            out[n++] = *l;
        return n;
    }
    if ((c >= 0x1ab0 && c < 0x1b00) || (c >= 0x1dc0 && c < 0x1e00)
        || (c >= 0xfe20 && c < 0xfe30))
        return 0;                     /* accents */
    out[0] = c == 0x3000 ? ' ' : c;
    return 1;
}

/* s's characters into d; their count, or -1 if too many */
static int decode(const char *s, size_t len, uint32_t *d)
{
    int n = 0;
    for (size_t i = 0; i < len; )
    {
        if (n == GENRE_MAX_CHARS)
            return -1;
        d[n++] = utf8_next(s, len, &i);
    }
    return n;
}

/* ---- words(): fold(), the spellings evened out, the words ---- */

static bool put(uint32_t *d, int *o, uint32_t c)
{
    if (*o == GENRE_MAX_CHARS)
        return false;
    d[(*o)++] = c;
    return true;
}

static bool put_str(uint32_t *d, int *o, const char *s)
{
    for (; *s; s++)
        if (!put(d, o, (unsigned char)*s))
            return false;
    return true;
}

static int skip_spaces(const uint32_t *s, int n, int i)
{
    while (i < n && is_space(s[i]))
        i++;
    return i;
}

static int skip_nonword(const uint32_t *s, int n, int i)
{
    while (i < n && !is_word(s[i]))
        i++;
    return i;
}

/* \s*&\s*|\s*\+\s*|\s+'?n'?\s+|'n' at i: its end, or i */
static int match_and(const uint32_t *s, int n, int i)
{
    int j = skip_spaces(s, n, i);
    if (j < n && (s[j] == '&' || s[j] == '+'))
        return skip_spaces(s, n, j + 1);
    if (j > i && j < n)
    {
        int k = j;
        if (s[k] == '\'' && k + 1 < n && s[k + 1] == 'n')
            k += 2;
        else if (s[k] == 'n')
            k++;
        else
            k = -1;
        if (k >= 0)
        {
            if (k + 1 < n && s[k] == '\'' && is_space(s[k + 1]))
                k++;
            if (k < n && is_space(s[k]))
                return skip_spaces(s, n, k);
        }
    }
    if (i + 2 < n && s[i] == '\'' && s[i + 1] == 'n' && s[i + 2] == '\'')
        return i + 3;
    return i;
}

static bool starts_word(const uint32_t *s, int i)
{
    return i == 0 || !is_word(s[i - 1]);
}

static bool ends_word(const uint32_t *s, int n, int i)
{
    return i == n || !is_word(s[i]);
}

static bool at(const uint32_t *s, int n, int i, const char *lit)
{
    for (; *lit; lit++, i++)
        if (i >= n || s[i] != (unsigned char)*lit)
            return false;
    return true;
}

/* \bhip\W*hop\b at i: its end, or i */
static int match_hiphop(const uint32_t *s, int n, int i)
{
    if (!at(s, n, i, "hip") || !starts_word(s, i))
        return i;
    int j = skip_nonword(s, n, i + 3);
    if (at(s, n, j, "hop") && ends_word(s, n, j + 3))
        return j + 3;
    return i;
}

/* \br\W*(?:and|n)\W*b\b at i: its end, or i */
static int match_rnb(const uint32_t *s, int n, int i)
{
    if (!at(s, n, i, "r") || !starts_word(s, i))
        return i;
    int j = skip_nonword(s, n, i + 1);
    if (at(s, n, j, "and"))
    {
        int k = skip_nonword(s, n, j + 3);
        if (at(s, n, k, "b") && ends_word(s, n, k + 1))
            return k + 1;
    }
    if (at(s, n, j, "n"))
    {
        int k = skip_nonword(s, n, j + 1);
        if (at(s, n, k, "b") && ends_word(s, n, k + 1))
            return k + 1;
    }
    return i;
}

/* re.sub(): each match of s at i, left to right, as with */
static int substitute(const uint32_t *s, int n, uint32_t *d,
                      int (*match)(const uint32_t *, int, int),
                      const char *with)
{
    int o = 0;
    for (int i = 0; i < n; )
    {
        int end = match(s, n, i);
        if (end > i)
        {
            if (!put_str(d, &o, with))
                return -1;
            i = end;
        }
        else if (!put(d, &o, s[i++]))
            return -1;
    }
    return o;
}

/* words() of the n characters in w->b: the words in w->text with a space
   between them; their count, or -1 if too long */
static int words_of_b(struct genre_work *w, int n)
{
    uint32_t *a = w->a, *b = w->b;
    int m = 0;
    for (int i = 0; i < n; i++)
    {
        uint32_t f[4];
        int k = fold_char(b[i], f);
        for (int j = 0; j < k; j++)
            if (!put(a, &m, f[j]))
                return w->words = -1;
    }
    for (int i = 0; i < m; i++)       /* [’`´] -> ' */
        if (a[i] == 0x2019 || a[i] == '`' || a[i] == 0xb4)
            a[i] = '\'';
    m = substitute(a, m, b, match_and, " and ");
    if (m >= 0)
        m = substitute(b, m, a, match_hiphop, "hiphop");
    if (m >= 0)
        m = substitute(a, m, b, match_rnb, "rnb");
    if (m < 0)
        return w->words = -1;
    /* re.split(r"[^\w]+") */
    size_t o = 0;
    int count = 0;
    for (int i = 0; i < m; )
    {
        if (!is_word(b[i]))
        {
            i++;
            continue;
        }
        if (count == GENRE_MAX_WORDS
            || (count && !utf8_put(w->text, GENRE_TEXT_SIZE - 1, &o, ' ')))
            return w->words = -1;
        size_t start = o;
        for (; i < m && is_word(b[i]); i++)
            if (!utf8_put(w->text, GENRE_TEXT_SIZE - 1, &o, b[i]))
                return w->words = -1;
        w->word_start[count] = start;
        w->word_len[count] = o - start;
        count++;
    }
    w->text[o] = '\0';
    return w->words = count;
}

static int words(struct genre_work *w, const char *s, size_t len)
{
    int n = decode(s, len, w->b);
    return n < 0 ? (w->words = -1) : words_of_b(w, n);
}

static bool word_is(const struct genre_work *w, int i, const char *lit)
{
    size_t n = strlen(lit);
    return w->word_len[i] == n && !memcmp(w->text + w->word_start[i], lit, n);
}

static bool word_in(const struct genre_work *w, int i, const char *const *list)
{
    for (; *list; list++)
        if (word_is(w, i, *list))
            return true;
    return false;
}

/* key(): the words [*first, *last) of words()'s, a last "music" dropped but
   for "World Music", and a first "Musique" */
static void key_words(const struct genre_work *w, int *first, int *last)
{
    static const char *const music[] = {
        "music", "musik", "musique", "musica",
        "\xd0\xbc\xd1\x83\xd0\xb7\xd1\x8b\xd0\xba\xd0\xb0", /* "muzyka" */
        NULL
    };
    static const char *const kept[] = { "world", "kids", "country", NULL };
    static const char *const lead[] = { "musique", "musica", "musik", NULL };
    int f = 0, l = w->words;
    if (l > 1 && word_in(w, l - 1, music) && !(l == 2 && word_in(w, 0, kept)))
        l--;
    if (l - f > 1 && word_in(w, f, lead))
        f++;
    *first = f;
    *last = l;
}

static uint32_t hash_words(const struct genre_work *w, int first, int last,
                           size_t *len)
{
    uint32_t h = 2166136261u;
    size_t n = 0;
    for (int i = first; i < last; i++)
    {
        const unsigned char *p =
            (const unsigned char *)w->text + w->word_start[i];
        for (int k = 0; k < w->word_len[i]; k++)
            h = (h ^ p[k]) * 16777619u;
        n += w->word_len[i];
    }
    *len = n;
    return h;
}

uint32_t genre_hash(const char *s, size_t len)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++)
        h = (h ^ (unsigned char)s[i]) * 16777619u;
    return h;
}

/* ---- the table ---- */

/* The name of that key, or NULL */
static const uint8_t *find_name(const struct genre_table *t, uint32_t h,
                                size_t len)
{
    uint32_t lo = 0, hi = t->names_count;
    while (lo < hi)
    {
        uint32_t mid = lo + (hi - lo) / 2;
        const uint8_t *e = t->names + 8 * mid;
        uint32_t eh = get32(e);
        if (eh == h)
            return (size_t)e[7] == (len > 255 ? 255 : len) ? e : NULL;
        if (eh < h)
            lo = mid + 1;
        else
            hi = mid;
    }
    return NULL;
}

static uint32_t name_shown(const uint8_t *e)
{
    return e ? get16(e + 4) : GENRE_NO_SHOWN;
}

static bool has_whole(const struct genre_table *t, uint32_t h)
{
    uint32_t lo = 0, hi = t->wholes_count;
    while (lo < hi)
    {
        uint32_t mid = lo + (hi - lo) / 2;
        uint32_t eh = get32(t->wholes + 4 * mid);
        if (eh == h)
            return true;
        if (eh < h)
            lo = mid + 1;
        else
            hi = mid;
    }
    return false;
}

/* says_nothing() of words()'s in w */
static bool says_nothing_words(const struct genre_table *t,
                               const struct genre_work *w)
{
    int first, last;
    size_t len;
    if (w->words < 0)
        return false;
    key_words(w, &first, &last);
    uint32_t h = hash_words(w, first, last, &len);
    if (len == 0)
        return true;
    const uint8_t *e = find_name(t, h, len);
    if (e && (e[6] & GENRE_NAME_SAYS_NOTHING))
        return true;
    /* (?:19|20)?\d0s: "80s", "1990s", "80's" */
    if (len != 3 && len != 5)
        return false;
    char k[5];
    size_t o = 0;
    for (int i = first; i < last; i++)
    {
        memcpy(k + o, w->text + w->word_start[i], w->word_len[i]);
        o += w->word_len[i];
    }
    if (len == 5 && memcmp(k, "19", 2) && memcmp(k, "20", 2))
        return false;
    return k[len - 3] >= '0' && k[len - 3] <= '9' && k[len - 2] == '0'
        && k[len - 1] == 's';
}

/* family_by_words() of words()'s in w: a family, or -1 */
static int family_by_words(const struct genre_table *t,
                           const struct genre_work *w)
{
    int family = -1;
    for (int i = 0; i < w->words; i++)
    {
        const char *x = w->text + w->word_start[i];
        size_t xlen = w->word_len[i];
        for (int pass = 0; pass < 2; pass++)
        {
            /* the words, then the stems if none has matched yet */
            if (pass == 1 && family >= 0)
                break;
            const uint8_t *p = t->words;
            for (uint32_t k = 0; k < t->words_count; k++, p += 3 + p[2])
            {
                size_t n = p[2];
                const char *kw = (const char *)p + 3;
                bool stem = p[1] & GENRE_WORD_STEM;
                if (stem != (pass == 1))
                    continue;
                if (stem ? xlen >= n && !memcmp(x, kw, n)
                    : (xlen == n && !memcmp(x, kw, n))
                      || ((p[1] & GENRE_WORD_ENDING) && xlen >= n
                          && !memcmp(x + xlen - n, kw, n)))
                    family = p[0];
            }
        }
    }
    return family;
}

/* the shown genre of words()'s in w by its longest ending, or none */
static uint32_t shown_by_ending(const struct genre_table *t,
                                const struct genre_work *w)
{
    for (int i = 1; i < w->words; i++)
    {
        size_t len;
        uint32_t h = hash_words(w, i, w->words, &len);
        uint32_t shown = name_shown(find_name(t, h, len));
        if (shown != GENRE_NO_SHOWN)
            return shown;
    }
    return GENRE_NO_SHOWN;
}

static uint32_t shown_by_key(const struct genre_table *t,
                             const struct genre_work *w)
{
    int first, last;
    size_t len;
    key_words(w, &first, &last);
    uint32_t h = hash_words(w, first, last, &len);
    return name_shown(find_name(t, h, len));
}

static bool has_family(const struct genre_table *t, struct genre_work *w,
                       const char *s, size_t len)
{
    if (words(w, s, len) < 0)
        return false;
    return shown_by_key(t, w) != GENRE_NO_SHOWN
        || shown_by_ending(t, w) != GENRE_NO_SHOWN
        || family_by_words(t, w) >= 0;
}

/* " zzslash " -> "/" in s, in place, as str.replace() */
static void replace_all(char *s, const char *from, const char *to)
{
    size_t flen = strlen(from), tlen = strlen(to);
    char *r = s, *d = s;
    while (*r)
    {
        if (!strncmp(r, from, flen))
        {
            memcpy(d, to, tlen);
            d += tlen;
            r += flen;
        }
        else
            *d++ = *r++;
    }
    *d = '\0';
}

/* whole_key() in w->text: its length, or -1 */
static int whole_key(struct genre_work *w, const char *s, size_t len)
{
    int n = decode(s, len, w->a);
    if (n < 0)
        return -1;
    /* re.sub(r'\s*([/,;])\s*', r' \1 '), each mark then as a word */
    int o = 0;
    for (int i = 0; i < n; )
    {
        int j = skip_spaces(w->a, n, i);
        const char *mark = NULL;
        if (j < n)
            mark = w->a[j] == '/' ? "  zzslash  "
                : w->a[j] == ',' ? "  zzcomma  "
                : w->a[j] == ';' ? "  zzsemi  " : NULL;
        if (mark)
        {
            if (!put_str(w->b, &o, mark))
                return -1;
            i = skip_spaces(w->a, n, j + 1);
        }
        else if (!put(w->b, &o, w->a[i++]))
            return -1;
    }
    if (words_of_b(w, o) < 0)
        return -1;
    replace_all(w->text, " zzslash ", "/");
    replace_all(w->text, " zzcomma ", ",");
    replace_all(w->text, " zzsemi ", ";");
    char *d = w->text;
    for (char *r = w->text; *r; r++)
        if (*r != ' ')
            *d++ = *r;
    *d = '\0';
    return d - w->text;
}

static bool says_nothing(const struct genre_table *t, struct genre_work *w,
                         const char *s, size_t len)
{
    return words(w, s, len) >= 0 && says_nothing_words(t, w);
}

static bool known(const struct genre_table *t, struct genre_work *w,
                  const char *s, size_t len)
{
    int n = whole_key(w, s, len);
    if (n >= 0 && has_whole(t, genre_hash(w->text, n)))
        return true;
    return says_nothing(t, w, s, len);
}

/* ---- split() ---- */

struct split
{
    const struct genre_table *t;
    struct genre_work *w;
    char *out;
    size_t size, used;
    int count;
    uint32_t id3;
    uint32_t hash[GENRE_MAX_VALUES];
    int len[GENRE_MAX_VALUES];        /* the key's; -1: too long, the value's */
};

/* s without its spaces at either end, as str.strip() */
static void strip(const char **s, size_t *len)
{
    size_t i = 0, start = *len, end = 0;
    while (i < *len)
    {
        size_t p = i;
        if (!is_space(utf8_next(*s, *len, &i)))
        {
            if (start == *len)
                start = p;
            end = i;
        }
    }
    if (start == *len)
        *len = 0;
    else
    {
        *s += start;
        *len = end - start;
    }
}

/* add(): the spaces made one, the ends stripped of ' "\'\t', each key once.
   A 0 is taken for a space: genres.py keeps it in a whole known name, but
   a 0 ends a value here, and the key is the same. */
static void add(struct split *sp, const char *s, size_t len, bool id3)
{
    if (sp->count == GENRE_MAX_VALUES || sp->used >= sp->size)
        return;
    char *d = sp->out + sp->used;
    size_t room = sp->size - sp->used - 1, o = 0;
    bool space = false;
    for (size_t i = 0; i < len; )
    {
        size_t p = i;
        uint32_t c = utf8_next(s, len, &i);
        if (is_space(c) || c == 0)
        {
            space = true;
            continue;
        }
        if (space && o)
        {
            if (o == room)
                return;
            d[o++] = ' ';
        }
        space = false;
        if (i - p > room - o)
            return;
        memcpy(d + o, s + p, i - p);
        o += i - p;
    }
    size_t start = 0;
    while (start < o && memchr(" \"'\t", d[start], 4))
        start++;
    while (o > start && memchr(" \"'\t", d[o - 1], 4))
        o--;
    if (o == start)
        return;
    memmove(d, d + start, o - start);
    o -= start;
    d[o] = '\0';
    /* the key, as the earlier values' */
    size_t klen;
    int kl;
    uint32_t h;
    if (words(sp->w, d, o) >= 0)
    {
        int first, last;
        key_words(sp->w, &first, &last);
        h = hash_words(sp->w, first, last, &klen);
        kl = klen;
    }
    else
    {
        h = genre_hash(d, o);
        kl = -1;
    }
    for (int i = 0; i < sp->count; i++)
        if (sp->hash[i] == h && sp->len[i] == kl)
            return;
    sp->hash[sp->count] = h;
    sp->len[sp->count] = kl;
    if (id3)
        sp->id3 |= 1u << sp->count;
    sp->count++;
    sp->used += o + 1;
}

static bool is_id3_name(const struct genre_table *t, const char *s, size_t len)
{
    const char *name;
    for (unsigned int n = 0; t->id3_name && (name = t->id3_name(n)); n++)
        if (strlen(name) == len && !memcmp(name, s, len))
            return true;
    return false;
}

static const char *id3_name(const struct genre_table *t, unsigned int n)
{
    return t->id3_name ? t->id3_name(n) : NULL;
}

static void go(struct split *sp, const char *s, size_t len, int depth);

/* id3_number(): "(17)", "17", "(17)Rock", "(13)(17)"; "(RX)" and "(CR)"
   name nothing. False if s is none. */
static bool id3_number(struct split *sp, const char *s, size_t len, int depth)
{
    const struct genre_table *t = sp->t;
    /* \s*((?:\((?:\d{1,3}|RX|CR)\))+)(.*), s stripped */
    size_t i = 0, groups = 0;
    while (i < len && s[i] == '(')
    {
        size_t j = i + 1, d = 0;
        while (j < len && d < 3 && s[j] >= '0' && s[j] <= '9')
            j++, d++;
        if (d && j < len && s[j] == ')')
            i = j + 1;
        else if (!d && j + 2 < len && s[j + 2] == ')'
                 && ((s[j] == 'R' && s[j + 1] == 'X')
                     || (s[j] == 'C' && s[j + 1] == 'R')))
            i = j + 3;
        else
            break;
        groups++;
    }
    if (groups && !memchr(s + i, '\n', len - i))
    {
        const char *rest = s + i;
        size_t rlen = len - i;
        strip(&rest, &rlen);
        if (rlen && rest[0] != '(')
        {
            if (is_id3_name(t, rest, rlen))
                add(sp, rest, rlen, false);
            else
                go(sp, rest, rlen, depth + 1);
            return true;
        }
        for (size_t k = 0; k < i; )
        {
            size_t j = k + 1;
            unsigned int n = 0;
            bool number = s[j] >= '0' && s[j] <= '9';
            for (; s[j] != ')'; j++)
                n = n * 10 + (s[j] - '0');
            const char *name = number ? id3_name(t, n) : NULL;
            if (name)
                add(sp, name, strlen(name), true);
            k = j + 1;
        }
        return true;
    }
    /* \s*\d{1,3}\s* */
    if (len > 3)
        return false;
    unsigned int n = 0;
    for (size_t k = 0; k < len; k++)
    {
        if (s[k] < '0' || s[k] > '9')
            return false;
        n = n * 10 + (s[k] - '0');
    }
    const char *name = id3_name(t, n);
    if (!name)
        return false;
    add(sp, name, strlen(name), true);
    return true;
}

/* " / " or ", " from i, \s+[/]\s*|\s*[/]\s+|,\s+|\s+,\s*: its start and
   end, or false */
static bool spaced_mark(const char *s, size_t len, size_t i,
                        size_t *start, size_t *end)
{
    while (i < len)
    {
        size_t p = i;
        uint32_t c = utf8_next(s, len, &i);
        if (is_space(c))
        {
            size_t q = i;
            while (q < len)
            {
                size_t r = q;
                if (!is_space(utf8_next(s, len, &r)))
                    break;
                q = r;
            }
            if (q < len && (s[q] == '/' || s[q] == ','))
            {
                size_t e = q + 1;
                while (e < len)
                {
                    size_t r = e;
                    if (!is_space(utf8_next(s, len, &r)))
                        break;
                    e = r;
                }
                *start = p;
                *end = e;
                return true;
            }
            i = q;                    /* none within these spaces */
        }
        else if (c == '/' || c == ',')
        {
            size_t e = i;
            while (e < len)
            {
                size_t r = e;
                if (!is_space(utf8_next(s, len, &r)))
                    break;
                e = r;
            }
            if (e > i)
            {
                *start = p;
                *end = e;
                return true;
            }
        }
    }
    return false;
}

static void go(struct split *sp, const char *s, size_t len, int depth)
{
    strip(&s, &len);
    if (!len)
        return;
    if (depth > MAX_DEPTH)
    {
        add(sp, s, len, false);
        return;
    }
    /* 1. a whole known name */
    if (known(sp->t, sp->w, s, len))
    {
        add(sp, s, len, false);
        return;
    }
    /* 2. \x00|;|\\|\|: the parsers' "; " among them, so before ID3's rule,
       which would take "; (18)" in "(17); (18)" for (17)'s refinement */
    size_t i, from;
    for (i = 0; i < len && !memchr("\0;\\|", s[i], 4); i++)
        ;
    if (i < len)
    {
        for (from = 0, i = 0; i <= len; i++)
            if (i == len || memchr("\0;\\|", s[i], 4))
            {
                go(sp, s + from, i - from, depth + 1);
                from = i + 1;
            }
        return;
    }
    /* 3. ID3's numbers, in one value */
    if (id3_number(sp, s, len, depth))
        return;
    /* 4. "/" or "," with a space */
    size_t start, end;
    if (spaced_mark(s, len, 0, &start, &end))
    {
        from = 0;
        do
        {
            go(sp, s + from, start - from, depth + 1);
            from = end;
        }
        while (spaced_mark(s, len, from, &start, &end));
        go(sp, s + from, len - from, depth + 1);
        return;
    }
    /* 5. a bare "/" or "," between two that have a family */
    int parts = 1, families = 0;
    for (from = 0, i = 0; i <= len; i++)
        if (i == len || s[i] == '/' || s[i] == ',')
        {
            families += has_family(sp->t, sp->w, s + from, i - from);
            parts += i < len;
            from = i + 1;
        }
    if (parts > 1 && families >= 2)
    {
        for (from = 0, i = 0; i <= len; i++)
            if (i == len || s[i] == '/' || s[i] == ',')
            {
                go(sp, s + from, i - from, depth + 1);
                from = i + 1;
            }
        return;
    }
    /* 6. one genre */
    add(sp, s, len, false);
}

int genre_split(const struct genre_table *t, struct genre_work *w,
                const char *raw, size_t len, char *out, size_t size,
                uint32_t *id3)
{
    struct split sp;
    memset(&sp, 0, sizeof(sp));
    sp.t = t;
    sp.w = w;
    sp.out = out;
    sp.size = size;
    go(&sp, raw, len, 0);
    if (id3)
        *id3 = sp.id3;
    return sp.count;
}

struct genre_found genre_lookup(const struct genre_table *t,
                                struct genre_work *w,
                                const char *value, size_t len)
{
    struct genre_found f = { GENRE_NO_SHOWN, GENRE_NO_FAMILY, GENRE_HOW_NONE };
    if (words(w, value, len) < 0)
        return f;
    uint32_t shown;
    if (says_nothing_words(t, w))
    {
        f.how = GENRE_HOW_NOTHING;
        return f;
    }
    if ((shown = shown_by_key(t, w)) != GENRE_NO_SHOWN)
        f.how = GENRE_HOW_NAME;
    else if ((shown = shown_by_ending(t, w)) != GENRE_NO_SHOWN)
        f.how = GENRE_HOW_ENDING;
    else
    {
        int family = family_by_words(t, w);
        if (family < 0 || family >= GENRE_FAMILIES
            || (shown = t->family_word[family]) == GENRE_NO_SHOWN)
            return f;
        f.how = GENRE_HOW_WORD;
    }
    f.shown = shown;
    f.family = t->shown[8 * shown + 4];
    return f;
}

const char *genre_shown_name(const struct genre_table *t, unsigned int shown)
{
    return shown < t->shown_count ? t->pool + get32(t->shown + 8 * shown)
        : NULL;
}

bool genre_table_load(struct genre_table *t, const void *data, size_t size)
{
    const uint8_t *d = data;
    memset(t, 0, sizeof(*t));
    if (size < GENRE_TABLE_HEAD || memcmp(d, "RWGT", 4)
        || get16(d + 4) != GENRE_TABLE_VERSION
        || get16(d + 6) != GENRE_TABLE_HEAD)
        return false;
    uint32_t names = get32(d + 8), shown = get32(d + 16);
    uint32_t words_count = get32(d + 20), pool = get32(d + 24);
    uint32_t wholes = get32(d + 28);
    size_t rest = size - GENRE_TABLE_HEAD;
    if (names > rest / 8)
        return false;
    rest -= 8 * (size_t)names;
    if (wholes > rest / 4)
        return false;
    rest -= 4 * (size_t)wholes;
    if (shown > rest / 8 || shown >= GENRE_NO_SHOWN)
        return false;
    rest -= 8 * (size_t)shown;
    if (pool == 0 || pool > rest)
        return false;
    size_t words_size = rest - pool;
    const uint8_t *p = d + GENRE_TABLE_HEAD;
    t->names = p;
    t->wholes = p += 8 * (size_t)names;
    t->shown = p += 4 * (size_t)wholes;
    t->words = p += 8 * (size_t)shown;
    t->pool = (const char *)(p + words_size);
    if (t->pool[pool - 1])
        return false;
    for (int f = 0; f < GENRE_FAMILIES; f++)
        t->family_word[f] = GENRE_NO_SHOWN;
    for (uint32_t i = 0; i < shown; i++)
    {
        const uint8_t *e = t->shown + 8 * i;
        if (get32(e) >= pool || e[4] > GENRE_NOT_MUSIC)
            return false;
        if (e[5] & GENRE_SHOWN_FAMILY_WORD)
        {
            if (e[4] >= GENRE_FAMILIES
                || t->family_word[e[4]] != GENRE_NO_SHOWN)
                return false;
            t->family_word[e[4]] = i;
        }
    }
    for (uint32_t i = 0; i < names; i++)
    {
        const uint8_t *e = t->names + 8 * i;
        uint32_t s = get16(e + 4);
        if ((i && get32(e) <= get32(e - 8))
            || (s != GENRE_NO_SHOWN && s >= shown))
            return false;
    }
    for (uint32_t i = 1; i < wholes; i++)
        if (get32(t->wholes + 4 * i) <= get32(t->wholes + 4 * (i - 1)))
            return false;
    size_t o = 0;
    for (uint32_t i = 0; i < words_count; i++)
    {
        if (words_size - o < 3 || t->words[o] >= GENRE_FAMILIES
            || !t->words[o + 2] || t->words[o + 2] > words_size - o - 3)
            return false;
        o += 3 + t->words[o + 2];
    }
    if (o != words_size)
        return false;
    t->names_count = names;
    t->wholes_count = wholes;
    t->shown_count = shown;
    t->words_count = words_count;
    t->pool_size = pool;
    t->crc = get32(d + 12);
    return true;
}

/* ---- for the tools and tests ---- */

static int copy_text(const char *text, int n, char *out, size_t size)
{
    if (n < 0 || (size_t)n >= size)
        return -1;
    memcpy(out, text, n);
    out[n] = '\0';
    return n;
}

int genre_key(struct genre_work *w, const char *s, size_t len,
              char *out, size_t size)
{
    if (words(w, s, len) < 0)
        return -1;
    int first, last;
    size_t o = 0;
    key_words(w, &first, &last);
    for (int i = first; i < last; i++)
    {
        if (o + w->word_len[i] >= size)
            return -1;
        memcpy(out + o, w->text + w->word_start[i], w->word_len[i]);
        o += w->word_len[i];
    }
    if (o >= size)
        return -1;
    out[o] = '\0';
    return o;
}

int genre_whole_key(struct genre_work *w, const char *s, size_t len,
                    char *out, size_t size)
{
    return copy_text(w->text, whole_key(w, s, len), out, size);
}

int genre_words(struct genre_work *w, const char *s, size_t len,
                char *out, size_t size)
{
    int n = words(w, s, len);
    return n < 0 ? -1 : copy_text(w->text, strlen(w->text), out, size);
}
