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
/* Overclock's fault mark (turbo.h): the last TURBO_MARK_BYTES of the crash
 * record's reserve after its copies, which the database's scan mark leaves
 * (it takes the first 108 bytes, tagcache.c's scan_guard_boot()). Written
 * through the reserve's uncached alias, as the record is, in three copies,
 * each with its CRC: a reset flips a few bits of that RAM (panic_record.h),
 * and the copies' vote, or one copy, whole is enough. Plain code, no lock
 * and no library, for the crash screens, interrupts off and the clock at
 * 24 MHz or as the fault left it. The simulator keeps the reserve in a
 * file, as crash_log.c does. */

#include "config.h"
#include <string.h>
#include "system.h"
#include "turbo.h"

#if defined(HAVE_CPU_OVERCLOCK) && defined(HAVE_PANIC_RECORD)
#include "panic.h"
#include "panic_record.h"
#ifdef SIMULATOR
#include "file.h"
#endif

#define TURBO_MARK_MAGIC  0x434f5752u /* "RWOC" */
#define TURBO_MARK_COPIES 3
/* the database's scan mark, before it in the spare: SCAN_MARK_COPIES of
   struct scan_mark (tagcache.c) */
#define TURBO_SCAN_MARK_ROOM (3 * 36)

struct turbo_mark
{
    uint32_t magic;
    uint32_t fault;  /* enum turbo_fault */
    uint32_t flags;  /* TURBO_MARK_* */
    uint32_t sum;    /* mark_sum() */
};

_Static_assert(TURBO_MARK_COPIES * sizeof(struct turbo_mark)
               == TURBO_MARK_BYTES, "the mark's room");

volatile int turbo_check SHAREDBSS_ATTR;
/* the copies, found at the boot's take (turbo_mark_take()); NULL before, or
   without room */
static struct turbo_mark *mark_area IBSS_ATTR;

static struct turbo_mark *mark_place(void)
{
    size_t size;
    unsigned char *spare = panic_record_spare(&size);
    if (!spare || size < TURBO_SCAN_MARK_ROOM + TURBO_MARK_BYTES)
        return NULL;
    return (struct turbo_mark *)(spare + size - TURBO_MARK_BYTES);
}

bool turbo_mark_available(void)
{
    return mark_place() != NULL;
}

/* CRC-32 of the three words before the sum, a bit at a time */
static uint32_t mark_sum(uint32_t magic, uint32_t fault, uint32_t flags)
    ICODE_ATTR;
static uint32_t mark_sum(uint32_t magic, uint32_t fault, uint32_t flags)
{
    const uint32_t w[3] = { magic, fault, flags };
    uint32_t crc = 0xffffffffu;
    for (int i = 0; i < 3; i++)
    {
        crc ^= w[i];
        for (int b = 0; b < 32; b++)
            crc = (crc >> 1) ^ (0xedb88320u & -(crc & 1));
    }
    return ~crc;
}

/* a mark whole, of these words: its fault and flags */
static bool mark_whole(uint32_t magic, uint32_t f, uint32_t fl, uint32_t sum,
                       uint32_t *fault, uint32_t *flags) ICODE_ATTR;
static bool mark_whole(uint32_t magic, uint32_t f, uint32_t fl, uint32_t sum,
                       uint32_t *fault, uint32_t *flags)
{
    if (magic != TURBO_MARK_MAGIC || sum != mark_sum(magic, f, fl)
        || f == TURBO_FAULT_NONE || f >= TURBO_FAULTS)
        return false;
    *fault = f;
    *flags = fl;
    return true;
}

/* two of three, bit by bit */
static inline uint32_t mark_vote(uint32_t a, uint32_t b, uint32_t c)
{
    return (a & b) | (a & c) | (b & c);
}

/* The mark, if there is one: the copies' vote, bit by bit, whole by its sum,
   as the bits a reset flips (2 to 7 of the slot's 4096 on the owner's Video,
   survive-20261115.log) seldom fall on one bit of two copies; else the
   first copy whole, should they have */
static bool mark_find(const volatile struct turbo_mark *m, uint32_t *fault,
                      uint32_t *flags) ICODE_ATTR;
static bool mark_find(const volatile struct turbo_mark *m, uint32_t *fault,
                      uint32_t *flags)
{
    _Static_assert(TURBO_MARK_COPIES == 3, "a vote of three");
    if (mark_whole(mark_vote(m[0].magic, m[1].magic, m[2].magic),
                   mark_vote(m[0].fault, m[1].fault, m[2].fault),
                   mark_vote(m[0].flags, m[1].flags, m[2].flags),
                   mark_vote(m[0].sum, m[1].sum, m[2].sum), fault, flags))
        return true;
    for (int i = 0; i < TURBO_MARK_COPIES; i++)
    {
        if (mark_whole(m[i].magic, m[i].fault, m[i].flags, m[i].sum, fault,
                       flags))
            return true;
    }
    return false;
}

#ifdef SIMULATOR
/* the simulator's RAM ends with it: the reserve to its file */
static void mark_sim_store(void)
{
    const struct panic_record *area = panic_record_area();
    if (!area)
        return;
    int fd = open(PANIC_RECORD_SIM_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0)
    {
        write(fd, area, PANIC_REC_RESERVE);
        close(fd);
    }
}
#endif

/* The first fault of a boot names it: a later one, as the panic after a
   PLL's (turbo_pll_fault()), only adds its flags */
void turbo_mark_set(unsigned int fault, unsigned int flags) ICODE_ATTR;
void turbo_mark_set(unsigned int fault, unsigned int flags)
{
    volatile struct turbo_mark *m = mark_area;
    if (!m)
        return;
    uint32_t f, fl;
    if (mark_find(m, &f, &fl))
    {
        fault = f;
        flags |= fl;
    }
    const uint32_t sum = mark_sum(TURBO_MARK_MAGIC, fault, flags);
    for (int i = 0; i < TURBO_MARK_COPIES; i++)
    {
        m[i].magic = TURBO_MARK_MAGIC;
        m[i].fault = fault;
        m[i].flags = flags;
        m[i].sum = sum;
    }
#ifdef SIMULATOR
    mark_sim_store();
#endif
}

bool turbo_mark_take(unsigned int *fault, unsigned int *flags)
{
    struct turbo_mark *m = mark_place();
    mark_area = m;
    uint32_t f = 0, fl = 0;
    const bool found = m && mark_find(m, &f, &fl);
    *fault = f;
    *flags = fl;
    return found;
}

void turbo_mark_clear(void)
{
    unsigned char *m = (unsigned char *)mark_area;
    if (!m)
        return;
#ifdef SIMULATOR
    /* the file written only if there was something to clear */
    bool was = false;
    for (int i = 0; i < TURBO_MARK_BYTES; i++)
        was |= m[i] != 0;
#endif
    memset(m, 0, TURBO_MARK_BYTES);
#ifdef SIMULATOR
    if (was)
        mark_sim_store();
#endif
}

#else /* HAVE_CPU_OVERCLOCK without the reserve */

volatile int turbo_check SHAREDBSS_ATTR;

bool turbo_mark_available(void)
{
    return false;
}

void turbo_mark_set(unsigned int fault, unsigned int flags)
{
    (void)fault;
    (void)flags;
}

bool turbo_mark_take(unsigned int *fault, unsigned int *flags)
{
    *fault = *flags = 0;
    return false;
}

void turbo_mark_clear(void)
{
}
#endif
