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
/* The load of Settings > Overclock's check (overclock.c), Debug > Turbo
 * stress's of stage A. Memory tests that go a piece at a time, each keeping
 * its place, so that a slice of the clock above 80 MHz can end between two
 * pieces and the next slice go on from there. Plain C over the memory it
 * is given, with no hardware of its own: the same file builds on the host
 * for its test. */
#ifndef TURBO_LOAD_H
#define TURBO_LOAD_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

enum tl_test
{
    TL_MARCH_CACHED = 0, /* March C- through the cache */
    TL_MARCH_UNCACHED,   /* the same around it, by the uncached alias */
    TL_MARCH_IRAM,       /* the same over a block of IRAM */
    TL_PATTERN,          /* a pseudo-random fill, read back by either path */
    TL_CRC,              /* a fill made at 80 MHz: its CRC against that one */
    TL_CRC_CODE,         /* the firmware's code in SDRAM: the same */
    TL_COPY,             /* memcpy() at odd offsets, compared */
    TL_MOVE,             /* memmove() over itself, compared */
    TL_PING,             /* words between the cores through IRAM */
    TL_CRC_IRAM,         /* the IRAM image at the step's clock against 80's */
    TL_LOOP,             /* the timed loop off the step's clock */
    TL_TESTS
};

/* What a test found wrong first. The COP's lies in IRAM, which is uncached:
   tl_error_set() writes valid last, so that the CPU reading it sees the
   rest. */
struct tl_error
{
    volatile uint32_t valid;
    uint32_t test;   /* enum tl_test */
    uint32_t core;   /* 0 the CPU, 1 the COP */
    uint32_t addr;   /* of the word or byte; a region's start for a CRC */
    uint32_t want;
    uint32_t got;
    uint32_t detail; /* march: element << 16 | pass; pattern: the pass;
                        CRC: the pass, its bit 31 the uncached path's;
                        copy: the operation's number; ping: 1 the COP read */
};

void tl_error_set(struct tl_error *e, uint32_t test, uint32_t core,
                  uint32_t addr, uint32_t want, uint32_t got, uint32_t detail);

/* The platform's: commit the running core's dirty lines to memory and drop
   all its lines (commit_discard_dcache() there, nothing on the host), as an
   area changes between cached and uncached access */
void tl_cache_commit_discard(void);

/* CRC-32 (zlib's), a word at a time over little-endian words */
void tl_crc_table_make(uint32_t table[256]);
uint32_t tl_crc_words(const uint32_t *table, uint32_t crc,
                      const volatile uint32_t *p, uint32_t words);
static inline uint32_t tl_crc_begin(void) { return 0xffffffffu; }
static inline uint32_t tl_crc_end(uint32_t crc) { return ~crc; }

/* xorshift32, never 0 */
static inline uint32_t tl_rand(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}
void tl_fill_random(uint32_t *p, uint32_t words, uint32_t seed);

/* A piece's result */
enum { TL_FAIL = 0, TL_MORE, TL_PASS_DONE };

/* March C-: up w(P); up r(P) w(~P); up r(~P) w(P); down r(P) w(~P);
   down r(~P) w(P); r(P). The background P follows the pass: eight
   patterns, and from pass 8 on each word's own address XORed in, for the
   address lines. */
struct tl_march
{
    volatile uint32_t *base; /* as it is accessed: cached, or uncached */
    uint32_t words;
    uint32_t pos;
    uint32_t element;        /* 0-5 */
    uint32_t pass;
    uint32_t test;           /* enum tl_test, for its errors */
};
void tl_march_init(struct tl_march *m, volatile uint32_t *base,
                   uint32_t words, uint32_t test);
int tl_march_run(struct tl_march *m, uint32_t n, struct tl_error *e,
                 uint32_t core);

/* A pseudo-random fill written by one path and read back by one, by the
   pass: 0 written cached, read uncached; 1 uncached, cached; 2 cached,
   cached; 3 uncached, uncached. The cache is committed and dropped at each
   change of phase. */
struct tl_pattern
{
    volatile uint32_t *cached, *uncached; /* the same memory */
    uint32_t words;
    uint32_t pos;
    uint32_t phase;        /* 0 writing, 1 reading */
    uint32_t state;        /* the generator's at pos */
    uint32_t pass;
};
void tl_pattern_init(struct tl_pattern *p, volatile uint32_t *cached,
                     volatile uint32_t *uncached, uint32_t words);
int tl_pattern_run(struct tl_pattern *p, uint32_t n, struct tl_error *e,
                   uint32_t core);

/* A CRC over memory nothing writes meanwhile, against ref: passes
   alternate the cached and, if given, the uncached path */
struct tl_crc
{
    const volatile uint32_t *cached, *uncached; /* uncached may be NULL */
    const uint32_t *table;
    uint32_t words;
    uint32_t pos;
    uint32_t crc;
    uint32_t ref;
    uint32_t pass;
    uint32_t test;
};
void tl_crc_init(struct tl_crc *c, const uint32_t *table,
                 const volatile uint32_t *cached,
                 const volatile uint32_t *uncached, uint32_t words,
                 uint32_t ref, uint32_t test);
int tl_crc_run(struct tl_crc *c, uint32_t n, struct tl_error *e,
               uint32_t core);

/* memcpy() from src, which nothing writes (a CRC test's area), into dst at
   offsets 0-15 each, lengths up to TL_COPY_MOST, compared; then memmove()
   of it over itself by 1-255 bytes up or down, compared again */
#define TL_COPY_MOST 4096
#define TL_COPY_DST_BYTES (TL_COPY_MOST + 16 + 256)
struct tl_copy
{
    const uint8_t *src;
    uint32_t src_bytes;    /* at least TL_COPY_MOST + 16 + 256 */
    uint8_t *dst;          /* TL_COPY_DST_BYTES */
    uint32_t op;
};
void tl_copy_init(struct tl_copy *c, const uint8_t *src, uint32_t src_bytes,
                  uint8_t *dst);
int tl_copy_run(struct tl_copy *c, struct tl_error *e, uint32_t core);

/* Words between the cores through two boxes in IRAM: the CPU posts a box
   of words made from a number, the COP checks them and answers with
   others made from it, which the CPU checks */
#define TL_BOX_WORDS 32
struct tl_box
{
    volatile uint32_t seq;            /* written after the words */
    volatile uint32_t w[TL_BOX_WORDS];
};
struct tl_ping
{
    struct tl_box *to_cop, *to_cpu;
    uint32_t seq;          /* the CPU's: the round posted or to post */
    bool posted;
    uint32_t trips;        /* rounds the CPU has had answered */
    uint32_t served_seq;   /* the COP's: the last round it answered */
    uint32_t served;
};
void tl_ping_init(struct tl_ping *p, struct tl_box *to_cop,
                  struct tl_box *to_cpu);
/* the CPU's turn: posts, or takes the answer; TL_FAIL at a bad word */
int tl_ping_cpu(struct tl_ping *p, struct tl_error *e);
/* the COP's: answers a round posted */
int tl_ping_cop(struct tl_ping *p, struct tl_error *e);

/* One core's load: its tests take turns a piece at a time, a piece about
   0.1-0.6 ms at 80 MHz. A test of no words, or none given, is left out. */
enum
{
    TL_SLOT_MARCH_C = 0,
    TL_SLOT_MARCH_U,
    TL_SLOT_MARCH_I,
    TL_SLOT_PATTERN,
    TL_SLOT_CRC,
    TL_SLOT_CRC_CODE,
    TL_SLOT_COPY,
    TL_SLOTS
};
struct tl_load
{
    struct tl_march march_c, march_u, march_i;
    struct tl_pattern pattern;
    struct tl_crc crc, crc_code;
    struct tl_copy copy;
    struct tl_ping *ping;  /* NULL: none */
    bool cop;              /* the COP's side of ping, else the CPU's */
    uint32_t core;
    uint32_t turn;
    uint32_t passes[TL_SLOTS];
    uint32_t pieces;
};
/* the next test's piece, and the ping's turn: false at an error, *e set */
bool tl_piece(struct tl_load *l, struct tl_error *e);

/* The slice's timing (overclock.c), here for the host's model of it.
   A slice begins as a tick's interrupt has been seen, the edge: the next
   tick comes at edge + 10 ms, held back while the slice runs with
   interrupts off, the one after at edge + 20 ms, which must find the
   first taken, or one is lost. So the clock is back at 80 MHz and
   interrupts on by edge + TL_SPAN_US at the latest, a lost tick only past
   the 2 ms left. The load stops at edge + tl_load_us(): its last piece may
   go on TL_PIECE_US, then the COP is waited for and the clock goes back,
   as long as each has taken at most (the worst seen, each bounded). */
#define TL_TICK_US    10000
#define TL_SPAN_US    18000
#define TL_PIECE_US    1000
#define TL_MARGIN_US    300
#define TL_BACK_LEAST   800
static inline uint32_t tl_load_us(uint32_t leave_most, uint32_t stop_most)
{
    uint32_t back = leave_most + stop_most + TL_MARGIN_US;
    if (back < TL_BACK_LEAST)
        back = TL_BACK_LEAST;
    if (back > TL_SPAN_US - TL_PIECE_US - 2000)
        back = TL_SPAN_US - TL_PIECE_US - 2000;
    return TL_SPAN_US - TL_PIECE_US - back;
}

/* the PLL's word for 4 x m MHz: (24 MHz x m / 3) / 2, as 80 MHz is
   0x8a121403 with m 20 (system-pp502x.c) */
static inline uint32_t tl_pll_word(uint32_t mhz)
{
    return 0x8a120003u | ((mhz / 4) << 8);
}

/* DEV_TIMING1 for a step: Apple's 90 ns rule (report.md §2), n = f x 90 ns
   rounded down, plus one (24 MHz 3, 80 8, 96 9, 100 10, as Apple's), in
   both bytes as 0x0303 and 0x0808; never less than the study's 0x0a0a,
   nor more than 15: 0x0a0a to 108 MHz, 0x0b0b at 116, 0x0c0c at 124 */
static inline uint32_t tl_dev_timing(uint32_t mhz)
{
    uint32_t n = mhz * 90 / 1000 + 1;
    if (n < 10)
        n = 10;
    if (n > 15)
        n = 15;
    return n | (n << 8);
}

/* How a check ended (overclock.c), here for the host's test of what each
   end does */
enum tl_end
{
    TL_END_NONE = 0,
    TL_END_PASSED,
    TL_END_ERROR,
    TL_END_USER,
    TL_END_EVENT,
    TL_END_USB,
    TL_END_MUSIC,
    TL_END_BATTERY,
    TL_END_PLL,
    TL_END_PLL_80,
    TL_END_COP,
    TL_END_CLOCK,
    TL_END_TICK,
    TL_END_NO_START,  /* no memory free, no thread for the COP, a disk
                         command throughout: not run */
    TL_ENDS
};

/* An end other than passing, Menu or a stop with no error found (USB,
   music, the battery, the system's event, none run) puts the boot's RAM
   under suspicion: from then on nothing may reach the disk until a reset */
static inline bool tl_end_taints(int end)
{
    switch (end)
    {
    case TL_END_NONE:
    case TL_END_PASSED:
    case TL_END_USER:
    case TL_END_EVENT:
    case TL_END_USB:
    case TL_END_MUSIC:
    case TL_END_BATTERY:
    case TL_END_NO_START:
        return false;
    default:
        return true;
    }
}

/* What Overclock does at a check's end: On (passed); a fault, marked for
   the next boot, which turns it Off, nothing written meanwhile and a
   restart; or, stopped with no error found, nothing: Off as it was, or, at
   the boot, On but not raised until a check passes */
enum tl_outcome { TL_OUT_PASSED, TL_OUT_FAULT, TL_OUT_STOPPED };
static inline int tl_end_outcome(int end)
{
    if (end == TL_END_PASSED)
        return TL_OUT_PASSED;
    return tl_end_taints(end) ? TL_OUT_FAULT : TL_OUT_STOPPED;
}

/* What the boot does with a fault's mark (overclock_boot()), found or not,
   the fault's flags in the check as it was switched On (TURBO_MARK_CHECK)
   and its screen's word given (TURBO_MARK_TOLD): Overclock On turned Off,
   which the boot saves and says; Off still after that check, its restart
   before its screen said so, said; else nothing */
enum tl_boot_word { TL_BOOT_NOTHING, TL_BOOT_TURNED_OFF, TL_BOOT_FAILED };
static inline int tl_boot_mark(bool found, bool in_on_check, bool told,
                               bool *on)
{
    if (!found)
        return TL_BOOT_NOTHING;
    if (*on)
    {
        *on = false;
        return TL_BOOT_TURNED_OFF;
    }
    return in_on_check && !told ? TL_BOOT_FAILED : TL_BOOT_NOTHING;
}

/* And whether that boot then clears the mark (turbo_mark_clear()): found or
   not, as what a reset left of an older one is no mark; but not while the
   Off it turned to isn't saved, for the next boot to find it again */
static inline bool tl_boot_clears(int word, bool saved)
{
    return word != TL_BOOT_TURNED_OFF || saved;
}

#endif /* TURBO_LOAD_H */
