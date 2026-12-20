/* tests/atawait: how long a thread's run of disk transfers keeps the CPU
   without a switch, through the ATA drivers' own waits: BASE's (ref, out of
   git by make_src.py) or the tree's (new), the PortalPlayer's DMA and PIO
   (ata.c, ata-pp5020.c: the 4G, the photo, the Video) and the classic's
   (storage_ata-6g.c), for each kind of thread that reads, on flash, on a
   drive ready at every first look and on a hard disk. The scheduler doesn't
   preempt, and the hang catcher calls a thread hung after 10 s without a
   switch (HANG_NO_YIELD_S): a thread should give the CPU up once it has kept
   it 8 ms, the UI's thread 200 ms (ata_wait.c), give or take a transfer.

   Each run goes once with no work between transfers and once with the
   thread computing past its hold before each, as a sort between reads: the
   bound is then that work's and the hold's. ref checks that BASE goes over
   the bound where it was found to, and only there; new, that it never does,
   and given ref's lines, that each run on a hard disk, of a thread past its
   hold too, keeps and gives up the CPU exactly as ref's.

   test_atawait [REF_LINES] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sim.h"

#ifndef ATAWAIT_LABEL
#error ATAWAIT_LABEL: "ref" or "new"
#endif

/** The firmware, played **/

static unsigned long now;          /* us */
static unsigned long ready_at;     /* the drive is busy until then */
static bool flash;                 /* what ata_disk_isssd() says */
static unsigned int current;       /* the running thread */
static int priority[8];
static unsigned long running_since, longest;
static unsigned long switches;
/* the time the CPU is away at a yield: the others' turn */
#define AWAY_US 100

unsigned long IDE_DMA_CONTROL, IDE_DMA_LENGTH, IDE_DMA_ADDR;
struct sim_counters counters;
volatile uint32_t sim_csd;
static unsigned long ide0_cfg;

unsigned long sim_usec(void)
{
    return ++now;
}

long sim_tick(void)
{
    return (long)(now / (1000000 / HZ));
}

static void switched(unsigned long away)
{
    const unsigned long held = now - running_since;
    if (held > longest)
        longest = held;
    switches++;
    now += away;
    running_since = now;
}

unsigned int thread_self(void)
{
    return current;
}

int thread_get_priority(unsigned int thread_id)
{
    return priority[thread_id];
}

unsigned long thread_running_usec(void)
{
    return now - running_since;
}

void yield(void)
{
    switched(AWAY_US);
}

void sleep(int ticks)
{
    switched((unsigned long)ticks * (1000000 / HZ));
}

/* the thread a semaphore blocks until the transfer's interrupt */
static void blocked(void)
{
    switched(ready_at > now ? ready_at - now : AWAY_US);
}

unsigned int button_ui_thread(void)
{
    return 1;
}

static bool busy(void)
{
    return ++now < ready_at;
}

unsigned long *sim_ide0_cfg(void)
{
    /* INTRQ (8) once the transfer is over */
    ide0_cfg = (ide0_cfg & ~8ul) | (busy() ? 0 : 8);
    return &ide0_cfg;
}

void commit_dcache(void)
{
}

void commit_discard_dcache(void)
{
}

uint8_t sim_ata_in8(int reg)
{
    (void)reg;
    return busy() ? STATUS_BSY : STATUS_RDY;
}

void keep_ata_active(void)
{
}

void ata_keep_active(void)
{
}

int ata_disk_isssd(void)
{
    return flash;
}

uint8_t ata_read_cbr(uint32_t volatile *reg)
{
    (void)reg;
    return busy() ? 0x80 : 0x40;
}

int mmc_fastio_read(uint32_t addr, uint32_t *data)
{
    (void)addr;
    *data = busy() ? 0x80 : 0;
    return 0;
}

#include ATAWAIT_SRC

/** The runs **/

enum path { PP_DMA, PP_PIO, CLASSIC_PIO, CLASSIC_DMA, CLASSIC_CEATA, PATHS };
static const char *const path_names[PATHS] = {
    "PP DMA", "PP PIO", "classic PIO", "classic DMA", "classic CE-ATA",
};

enum drive { FLASH, INSTANT, DISK, DRIVES };
static const char *const drive_names[DRIVES] = {
    "flash", "ready at once", "hard disk",
};
/* a 512-byte read's time in the drive */
static const unsigned long latency[DRIVES] = { 250, 0, 6000 };

struct kind
{
    const char *name;
    unsigned int id;
    int priority;
    bool spins;         /* ata_spin_waits() */
    bool yields;        /* ata_dma_yield_always() */
};

static const struct kind kinds[] = {
    { "UI",                    1, PRIORITY_USER_INTERFACE, false, false },
    { "UI spinning",           1, PRIORITY_USER_INTERFACE, true,  false },
    { "storage thread",        2, PRIORITY_USER_INTERFACE, false, false },
    { "reader at UI priority", 3, PRIORITY_USER_INTERFACE, false, false },
    { "behind the UI",         4, PRIORITY_BACKGROUND,     false, false },
    { "before the UI",         5, PRIORITY_BUFFERING,      false, false },
    { "yielding reader",       6, PRIORITY_USER_INTERFACE, false, true  },
};
#define KINDS ((int)(sizeof(kinds) / sizeof(kinds[0])))

/* the most a thread may keep the CPU, and a transfer's wait past it */
#define HOLD_US     8000
#define UI_HOLD_US  200000
#define SLACK_US    4500

static unsigned long bound(const struct kind *k)
{
    return (k->id == button_ui_thread() ? UI_HOLD_US : HOLD_US) + SLACK_US;
}

/* where BASE was found to go over it: on flash, a DMA read's spin by a
   thread of the UI's priority, then a wait that finds it over; the PIO
   waits of a spinning thread; and every wait of a drive that is ready at
   the first look but the classic's semaphores' */
static bool base_over(const struct kind *k, enum path p, enum drive d)
{
    if (d == DISK)
        return false;
    switch (p)
    {
    case PP_DMA:
        return k->priority == PRIORITY_USER_INTERFACE && !k->yields;
    case PP_PIO:
        return d == INSTANT || k->spins;
    case CLASSIC_PIO:
        return d == INSTANT;
    default:
        return false;
    }
}

static uint8_t dma_buf[512] __attribute__((aligned(16)));

/* a read of 512 bytes, as the drivers' transfers go: the drive ready for
   the command, then busy for the read */
static void transfer(enum path p, enum drive d)
{
    ready_at = 0;
    switch (p)
    {
    case PP_DMA:
        wait_for_bsy();                     /* wait_for_rdy() */
        ata_dma_setup(dma_buf, sizeof(dma_buf), false);
        ready_at = now + latency[d];
        ata_dma_finish();
        break;
    case PP_PIO:
        wait_for_bsy();                     /* wait_for_rdy() */
        ready_at = now + latency[d];
        wait_for_bsy();                     /* wait_for_start_of_transfer() */
        now += 50;                          /* the copy */
        wait_for_bsy();                     /* wait_for_end_of_transfer() */
        break;
    case CLASSIC_PIO:
        ata_wait_for_not_bsy(100000);       /* ata_wait_for_rdy() */
        ready_at = now + latency[d];
        ata_wait_for_not_bsy(100000);       /* ...start_of_transfer() */
        now += 50;
        ata_wait_for_not_bsy(100000);       /* ...end_of_transfer() */
        break;
    case CLASSIC_DMA:
        ata_wait_for_not_bsy(100000);
        ready_at = now + latency[d];
        ata_wait_for_not_bsy(100000);
        blocked();                          /* semaphore_wait(&ata_wakeup) */
        ata_wait_for_not_bsy(100000);
        break;
    default:
        ceata_wait_idle();
        ready_at = now + latency[d];
        blocked();                          /* the transfer's semaphores */
        break;
    }
}

struct result { unsigned long longest, switches, took; };

/* work: the thread's computing before each transfer, in us */
static struct result run(const struct kind *k, enum path p, enum drive d,
                         long transfers, unsigned long work)
{
    now = running_since = longest = switches = 0;
    ready_at = 0;
    flash = d != DISK;
    current = k->id;
    priority[k->id] = k->priority;
    ata_spin_waits(k->spins);
    ata_dma_yield_always(k->yields);
    for (long i = 0; i < transfers; i++)
    {
        now += work;
        transfer(p, d);
    }
    switched(0);
    switches--; /* the run's end, not one of its */
    ata_spin_waits(false);
    ata_dma_yield_always(false);
    return (struct result){ longest, switches, now };
}

/* ref's line of the run, from its output, without its "ref " */
static bool ref_line(const char *path, const char *name, char *out, size_t n)
{
    FILE *f = fopen(path, "r");
    if (!f)
    {
        perror(path);
        exit(2);
    }
    char buf[256];
    const size_t len = strlen(name);
    bool found = false;
    while (!found && fgets(buf, sizeof buf, f))
        found = !strncmp(buf, "ref ", 4) && !strncmp(buf + 4, name, len)
                && buf[4 + len] == ':';
    fclose(f);
    if (found)
    {
        buf[strcspn(buf, "\n")] = '\0';
        snprintf(out, n, "%s", buf + 4);
    }
    return found;
}

#define TRANSFERS 5000L
#define WORK_TRANSFERS 200L
/* the user's: the storage thread's search of a 256 GB card's FAT */
#define LONG_RUN  45000L

int main(int argc, char **argv)
{
    if (argc > 2)
    {
        fprintf(stderr, "usage: test_atawait [REF_LINES]\n");
        return 2;
    }
    const char *ref_lines = argc > 1 ? argv[1] : NULL;
    const bool is_ref = !strcmp(ATAWAIT_LABEL, "ref");
    int runs = 0, failed = 0;

    for (int wi = 0; wi < 2; wi++)
    for (int pi = 0; pi < PATHS; pi++)
    for (int di = 0; di < DRIVES; di++)
    for (int ki = 0; ki < KINDS; ki++)
    {
        const enum path p = pi;
        const enum drive d = di;
        const struct kind *k = &kinds[ki];
        /* a DMA transfer takes its time: none is over at the first look */
        if (p == PP_DMA && d == INSTANT)
            continue;
        /* past the hold by a millisecond */
        const unsigned long work = wi ? bound(k) - SLACK_US + 1000 : 0;
        char name[128], line[224];
        snprintf(name, sizeof name, "%s, %s, %s%s", path_names[p],
                 drive_names[d], k->name,
                 wi ? ", computing past its hold" : "");
        const struct result r = run(k, p, d, wi ? WORK_TRANSFERS : TRANSFERS,
                                    work);
        const unsigned long most = bound(k) + work;
        const bool over = r.longest > most;
        snprintf(line, sizeof line, "%s: longest %lu us, %lu switches in"
                 " %lu us%s", name, r.longest, r.switches, r.took,
                 over ? ", over the bound" : "");
        printf("%s %s\n", ATAWAIT_LABEL, line);
        runs++;

        const bool want_over = is_ref && base_over(k, p, d);
        if (over != want_over)
        {
            failed++;
            printf("  FAIL: %s %lu us, the bound %lu\n",
                   over ? "over," : "within, BASE was found over:",
                   r.longest, most);
        }
        if (!is_ref && ref_lines && d == DISK)
        {
            char ref[224];
            if (!ref_line(ref_lines, name, ref, sizeof ref))
            {
                failed++;
                printf("  FAIL: no ref line\n");
            }
            else if (strcmp(ref, line))
            {
                failed++;
                printf("  FAIL: on a disk, not as ref:\n  ref %s\n", ref);
            }
        }
    }

    /* the user's case */
    const struct result r = run(&kinds[2], PP_DMA, FLASH, LONG_RUN, 0);
    printf("%s the storage thread's %ld reads of the FAT on flash: longest"
           " %lu ms without a switch in %lu ms (the hang catcher's D1: 10000"
           " ms)\n", ATAWAIT_LABEL, LONG_RUN, r.longest / 1000, r.took / 1000);
    runs++;
    if ((r.longest >= 10000000) != is_ref)
    {
        failed++;
        printf("  FAIL: %s\n", is_ref ? "BASE was found to hang"
                                      : "the hang catcher would fire");
    }

    printf("atawait %s: %d runs, %d failed%s\n", ATAWAIT_LABEL, runs, failed,
           ref_lines ? ", those on a disk against ref's lines" : "");
    return failed != 0;
}
