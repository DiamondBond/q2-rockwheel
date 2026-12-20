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
/* Overclock's check (apps/overclock.c): turbo_load.h says what this is.
   Every read and write of the memory under test goes through a volatile
   pointer, so that each is made, once, where the test says. Debug > Turbo
   stress's load (stage A), as it ran on the owner's iPod Video. */
#include <string.h>
#include "turbo_load.h"

void tl_error_set(struct tl_error *e, uint32_t test, uint32_t core,
                  uint32_t addr, uint32_t want, uint32_t got, uint32_t detail)
{
    if (e->valid)
        return; /* the first one stays */
    e->test = test;
    e->core = core;
    e->addr = addr;
    e->want = want;
    e->got = got;
    e->detail = detail;
    /* the rest before valid, for the other core */
    __asm__ __volatile__ ("" : : : "memory");
    e->valid = 1;
}

/** CRC **/

void tl_crc_table_make(uint32_t table[256])
{
    for (uint32_t i = 0; i < 256; i++)
    {
        uint32_t c = i;
        for (int k = 0; k < 8; k++)
            c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
        table[i] = c;
    }
}

uint32_t tl_crc_words(const uint32_t *table, uint32_t crc,
                      const volatile uint32_t *p, uint32_t words)
{
    while (words--)
    {
        crc ^= *p++;
        crc = table[crc & 0xff] ^ (crc >> 8);
        crc = table[crc & 0xff] ^ (crc >> 8);
        crc = table[crc & 0xff] ^ (crc >> 8);
        crc = table[crc & 0xff] ^ (crc >> 8);
    }
    return crc;
}

void tl_fill_random(uint32_t *p, uint32_t words, uint32_t seed)
{
    uint32_t s = seed ? seed : 1;
    volatile uint32_t *v = p;
    while (words--)
        *v++ = tl_rand(&s);
}

/** March C- **/

static const uint32_t tl_backgrounds[8] =
{
    0x00000000, 0x55555555, 0x33333333, 0x0f0f0f0f,
    0x00ff00ff, 0x0000ffff, 0x96696996, 0x6db6db6d
};

void tl_march_init(struct tl_march *m, volatile uint32_t *base,
                   uint32_t words, uint32_t test)
{
    m->base = base;
    m->words = words;
    m->pos = 0;
    m->element = 0;
    m->pass = 0;
    m->test = test;
}

int tl_march_run(struct tl_march *m, uint32_t n, struct tl_error *e,
                 uint32_t core)
{
    const uint32_t bg = tl_backgrounds[m->pass & 7];
    const uint32_t mix = (m->pass & 8) ? ~0u : 0;
    const uint32_t element = m->element;
    const bool down = element == 3 || element == 4;
    volatile uint32_t *const base = m->base;
    const uint32_t words = m->words;
    uint32_t pos = m->pos;

    while (n--)
    {
        volatile uint32_t *p = &base[down ? words - 1 - pos : pos];
        const uint32_t pat = bg ^ ((uint32_t)(uintptr_t)p & mix);
        uint32_t want = 0, got = 0;
        bool bad = false;

        switch (element)
        {
        case 0:
            *p = pat;
            break;
        case 1:
        case 3:
            got = *p;
            want = pat;
            bad = got != want;
            if (!bad) /* a bad word left as read, for a read again */
                *p = ~pat;
            break;
        case 2:
        case 4:
            got = *p;
            want = ~pat;
            bad = got != want;
            if (!bad)
                *p = pat;
            break;
        default:
            got = *p;
            want = pat;
            bad = got != want;
            break;
        }
        if (bad)
        {
            tl_error_set(e, m->test, core, (uint32_t)(uintptr_t)p, want, got,
                         (element << 16) | (m->pass & 0xffff));
            m->pos = pos;
            return TL_FAIL;
        }
        if (++pos == words)
        {
            pos = 0;
            m->pos = 0;
            if (++m->element == 6)
            {
                m->element = 0;
                m->pass++;
                return TL_PASS_DONE;
            }
            return TL_MORE; /* the next element's background is set again */
        }
    }
    m->pos = pos;
    return TL_MORE;
}

/** Pattern, by either path **/

static uint32_t tl_pattern_seed(uint32_t pass)
{
    const uint32_t s = 0x2545f491u ^ (pass * 0x9e3779b9u);
    return s ? s : 1;
}

void tl_pattern_init(struct tl_pattern *p, volatile uint32_t *cached,
                     volatile uint32_t *uncached, uint32_t words)
{
    p->cached = cached;
    p->uncached = uncached;
    p->words = words;
    p->pos = 0;
    p->phase = 0;
    p->pass = 0;
    p->state = tl_pattern_seed(0);
}

int tl_pattern_run(struct tl_pattern *p, uint32_t n, struct tl_error *e,
                   uint32_t core)
{
    const uint32_t mode = p->pass & 3;
    /* 0: cached, then uncached; 1: uncached, cached; 2: cached, cached;
       3: uncached, uncached */
    const bool cached = p->phase == 0 ? (mode == 0 || mode == 2)
                                      : (mode == 1 || mode == 2);
    volatile uint32_t *const base = cached ? p->cached : p->uncached;
    uint32_t pos = p->pos;
    uint32_t s = p->state;

    if (pos == 0)
        tl_cache_commit_discard(); /* the phase's first piece */

    while (n-- && pos < p->words)
    {
        const uint32_t v = tl_rand(&s);
        if (p->phase == 0)
            base[pos] = v;
        else
        {
            const uint32_t got = base[pos];
            if (got != v)
            {
                tl_error_set(e, TL_PATTERN, core,
                             (uint32_t)(uintptr_t)&base[pos], v, got,
                             p->pass);
                p->pos = pos;
                p->state = s;
                return TL_FAIL;
            }
        }
        pos++;
    }
    p->pos = pos;
    p->state = s;
    if (pos < p->words)
        return TL_MORE;

    p->pos = 0;
    if (p->phase == 0)
    {
        p->phase = 1;
        p->state = tl_pattern_seed(p->pass);
        return TL_MORE;
    }
    p->phase = 0;
    p->pass++;
    p->state = tl_pattern_seed(p->pass);
    return TL_PASS_DONE;
}

/** CRC against a reference **/

void tl_crc_init(struct tl_crc *c, const uint32_t *table,
                 const volatile uint32_t *cached,
                 const volatile uint32_t *uncached, uint32_t words,
                 uint32_t ref, uint32_t test)
{
    c->cached = cached;
    c->uncached = uncached;
    c->table = table;
    c->words = words;
    c->pos = 0;
    c->crc = tl_crc_begin();
    c->ref = ref;
    c->pass = 0;
    c->test = test;
}

int tl_crc_run(struct tl_crc *c, uint32_t n, struct tl_error *e,
               uint32_t core)
{
    const bool uncached = c->uncached && (c->pass & 1);
    const volatile uint32_t *const base = uncached ? c->uncached : c->cached;
    if (n > c->words - c->pos)
        n = c->words - c->pos;
    c->crc = tl_crc_words(c->table, c->crc, base + c->pos, n);
    c->pos += n;
    if (c->pos < c->words)
        return TL_MORE;

    const uint32_t got = tl_crc_end(c->crc);
    const uint32_t pass = c->pass;
    c->pos = 0;
    c->crc = tl_crc_begin();
    c->pass++;
    if (got != c->ref)
    {
        tl_error_set(e, c->test, core, (uint32_t)(uintptr_t)base, c->ref, got,
                     (pass & 0x7fffffff) | (uncached ? 0x80000000u : 0));
        return TL_FAIL;
    }
    return TL_PASS_DONE;
}

/** memcpy() and memmove() **/

void tl_copy_init(struct tl_copy *c, const uint8_t *src, uint32_t src_bytes,
                  uint8_t *dst)
{
    c->src = src;
    c->src_bytes = src_bytes;
    c->dst = dst;
    c->op = 0;
}

static bool tl_bytes_same(const volatile uint8_t *got,
                          const volatile uint8_t *want, uint32_t n,
                          struct tl_error *e, uint32_t test, uint32_t core,
                          uint32_t op)
{
    for (uint32_t i = 0; i < n; i++)
    {
        const uint8_t g = got[i], w = want[i];
        if (g != w)
        {
            tl_error_set(e, test, core, (uint32_t)(uintptr_t)&got[i], w, g,
                         op);
            return false;
        }
    }
    return true;
}

int tl_copy_run(struct tl_copy *c, struct tl_error *e, uint32_t core)
{
    const uint32_t op = c->op++;
    uint32_t s = op * 0x9e3779b9u + 0x7f4a7c15u;
    if (!s)
        s = 1;
    const uint32_t len = 2 + tl_rand(&s) % (TL_COPY_MOST - 1);
    const uint32_t starts = (c->src_bytes - TL_COPY_MOST - 16 - 256) / 16;
    const uint8_t *src = c->src + (tl_rand(&s) % starts) * 16 + (op & 15);
    uint8_t *dst = c->dst + ((op * 7) & 15);

    memcpy(dst, src, len);
    if (!tl_bytes_same(dst, src, len, e, TL_COPY, core, op))
        return TL_FAIL;

    uint32_t sh = 1 + tl_rand(&s) % 255;
    if (sh >= len)
        sh = len - 1;
    if (op & 1)
    {
        memmove(dst + sh, dst, len - sh);   /* up: the copy from its end */
        if (!tl_bytes_same(dst + sh, src, len - sh, e, TL_MOVE, core, op))
            return TL_FAIL;
    }
    else
    {
        memmove(dst, dst + sh, len - sh);   /* down */
        if (!tl_bytes_same(dst, src + sh, len - sh, e, TL_MOVE, core, op))
            return TL_FAIL;
    }
    return (op & 255) == 255 ? TL_PASS_DONE : TL_MORE;
}

/** Ping-pong through IRAM **/

static inline uint32_t tl_ping_word(uint32_t seq, uint32_t i)
{
    const uint32_t x = seq * 0x9e3779b9u + i * 0x85ebca6bu;
    return x ^ (x >> 15) ^ (i << 27);
}

static inline uint32_t tl_pong_word(uint32_t seq, uint32_t i)
{
    return ~tl_ping_word(seq, i) ^ 0xa5a5a5a5u;
}

void tl_ping_init(struct tl_ping *p, struct tl_box *to_cop,
                  struct tl_box *to_cpu)
{
    p->to_cop = to_cop;
    p->to_cpu = to_cpu;
    to_cop->seq = 0;
    to_cpu->seq = 0;
    p->seq = 1;
    p->posted = false;
    p->trips = 0;
    p->served_seq = 0;
    p->served = 0;
}

int tl_ping_cpu(struct tl_ping *p, struct tl_error *e)
{
    if (!p->posted)
    {
        struct tl_box *b = p->to_cop;
        for (uint32_t i = 0; i < TL_BOX_WORDS; i++)
            b->w[i] = tl_ping_word(p->seq, i);
        b->seq = p->seq;
        p->posted = true;
        return TL_MORE;
    }
    struct tl_box *b = p->to_cpu;
    if (b->seq != p->seq)
        return TL_MORE;
    for (uint32_t i = 0; i < TL_BOX_WORDS; i++)
    {
        const uint32_t got = b->w[i], want = tl_pong_word(p->seq, i);
        if (got != want)
        {
            tl_error_set(e, TL_PING, 0, (uint32_t)(uintptr_t)&b->w[i], want,
                         got, 0);
            return TL_FAIL;
        }
    }
    p->trips++;
    p->seq++;
    if (!p->seq)
        p->seq = 1;
    p->posted = false;
    return TL_PASS_DONE;
}

int tl_ping_cop(struct tl_ping *p, struct tl_error *e)
{
    struct tl_box *in = p->to_cop;
    const uint32_t seq = in->seq;
    if (seq == 0 || seq == p->served_seq)
        return TL_MORE;
    for (uint32_t i = 0; i < TL_BOX_WORDS; i++)
    {
        const uint32_t got = in->w[i], want = tl_ping_word(seq, i);
        if (got != want)
        {
            tl_error_set(e, TL_PING, 1, (uint32_t)(uintptr_t)&in->w[i], want,
                         got, 1);
            p->served_seq = seq; /* answered no more */
            return TL_FAIL;
        }
    }
    struct tl_box *out = p->to_cpu;
    for (uint32_t i = 0; i < TL_BOX_WORDS; i++)
        out->w[i] = tl_pong_word(seq, i);
    out->seq = seq;
    p->served_seq = seq;
    p->served++;
    return TL_PASS_DONE;
}

/** A core's load **/

static int tl_slot_run(struct tl_load *l, uint32_t slot, struct tl_error *e)
{
    switch (slot)
    {
    case TL_SLOT_MARCH_C:
        return tl_march_run(&l->march_c, 512, e, l->core);
    case TL_SLOT_MARCH_U:
        return tl_march_run(&l->march_u, 128, e, l->core);
    case TL_SLOT_MARCH_I:
        return tl_march_run(&l->march_i, 256, e, l->core);
    case TL_SLOT_PATTERN:
        return tl_pattern_run(&l->pattern, 512, e, l->core);
    case TL_SLOT_CRC:
        return tl_crc_run(&l->crc, 1024, e, l->core);
    case TL_SLOT_CRC_CODE:
        return tl_crc_run(&l->crc_code, 1024, e, l->core);
    default:
        return tl_copy_run(&l->copy, e, l->core);
    }
}

static bool tl_slot_used(const struct tl_load *l, uint32_t slot)
{
    switch (slot)
    {
    case TL_SLOT_MARCH_C:  return l->march_c.words != 0;
    case TL_SLOT_MARCH_U:  return l->march_u.words != 0;
    case TL_SLOT_MARCH_I:  return l->march_i.words != 0;
    case TL_SLOT_PATTERN:  return l->pattern.words != 0;
    case TL_SLOT_CRC:      return l->crc.words != 0;
    case TL_SLOT_CRC_CODE: return l->crc_code.words != 0;
    default:               return l->copy.dst != NULL;
    }
}

bool tl_piece(struct tl_load *l, struct tl_error *e)
{
    for (uint32_t tries = 0; tries < TL_SLOTS; tries++)
    {
        const uint32_t slot = l->turn;
        l->turn = (l->turn + 1) % TL_SLOTS;
        if (!tl_slot_used(l, slot))
            continue;
        const int rc = tl_slot_run(l, slot, e);
        if (rc == TL_FAIL)
            return false;
        if (rc == TL_PASS_DONE)
            l->passes[slot]++;
        l->pieces++;
        break;
    }
    if (l->ping)
    {
        const int rc = l->cop ? tl_ping_cop(l->ping, e)
                              : tl_ping_cpu(l->ping, e);
        if (rc == TL_FAIL)
            return false;
    }
    return true;
}
