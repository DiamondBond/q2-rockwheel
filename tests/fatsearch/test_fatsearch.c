/* tests/fatsearch: fat.c's search for a free cluster, BASE's (ref, out of
   git by make_ref.py) or the tree's (new), with the file system tools/fstest
   builds around it, over FAT32 images of the geometry of a user's 256 GB
   card: 15,633,056 clusters of 16 KB, a FAT of 122,134 sectors, about a
   third of it taken, laid out as each case has it. A case mounts, counts
   the free clusters again if it says so (as after a USB session), and
   writes once: the FAT's sectors that write reads, the most of them read
   between two of fat.c's yields, and the cluster it took. ref yields
   nowhere in the search; on flash its reads didn't give the CPU up either
   (test_atawait). new must yield every FAT_SEARCH_YIELD sectors at most and
   read no more than the case allows; given ref's lines, it must take ref's
   cluster where the case says the two take the same.

   test_fatsearch IMG [REF_LINES]   the images go to IMG, one at a time */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include "file.h"
#include "dir.h"
#include "fat.h"
#include "disk_cache.h"
#include "pathfuncs.h"
#include "fileobj_mgr.h"
#include "rb_namespace.h"
#include "file_internal.h"
#include "host.h"

#ifndef FATSEARCH_LABEL
#error FATSEARCH_LABEL: "ref" or "new"
#endif

#define LEAD  0x41615252u
#define STRUC 0x61417272u
#define TRAIL 0xaa550000u

#define CLUSTERS 15633056ul
#define LAST     (CLUSTERS + 1)                 /* the last cluster's number */
#define SPC      32                             /* 16 KB of 512 bytes */
#define RSVD     32
#define PER      128                            /* entries in a FAT sector */
#define FATSZ    ((LAST + 1 + PER - 1) / PER)   /* 122,134 */
#define DATA_LBA (RSVD + 2ul * FATSZ)
#define TOTAL    (DATA_LBA + CLUSTERS * SPC)
#define THIRD    (CLUSTERS / 3)
#define NO_HINT  0xfffffffful

/* the most sectors new reads between yields (fat.c's FAT_SEARCH_YIELD) */
#define YIELD_SECTORS 32

static const char *img_path;

/** The cases **/

struct span { unsigned long first, end; };

struct scase
{
    const char *name;
    struct span used[2];        /* taken; the root folder's 2 always */
    unsigned long hole_every;   /* a free cluster in each so many sectors */
    unsigned long hole_at;      /* of a span, at this one of them */
    unsigned long hint;         /* FSInfo's next free */
    bool counted;               /* the count after USB made before the write */
    unsigned long host_end;     /* after it, the host took from used[0]'s
                                   end to here, and left hint in FSInfo */
    bool append;                /* the write appends to A.BIN, whose cluster
                                   is used[0].first - 1 */
    bool same;                  /* new takes the cluster ref takes */
    long ref_min, new_max;      /* the sectors each reads, the FAT's and
                                   FSInfo's at the close */
};

/* the first cluster after the root folder's */
#define C3 3ul
/* a third taken from there, the free space after it; or the FAT's last
   third, from a sector's first entry */
#define HEAD  { { C3, C3 + THIRD }, { 0, 0 } }
#define TAIL0 ((LAST + 1 - THIRD) / PER * PER)
#define TAIL  { { TAIL0, LAST + 1 }, { 0, 0 } }

static const struct scase cases[] = {
    /* FSInfo's hint behind a third taken, as a host or the firmware may
       leave it (what each leaves is assumed, not known): at a boot, no part
       of the FAT counted */
    { "behind",          HEAD, 0, 0, C3,      false, 0, false, true,
      40000, 1000 },
    /* the same after the count of a USB session, its parts kept */
    { "behind-counted",  HEAD, 0, 0, C3,      true,  0, false, true,
      40000, 200 },
    /* the count made, then a USB session in which the host took 1000
       sectors' worth after the third and left the hint behind it */
    { "host-wrote",      HEAD, 0, 0, C3,      true,  C3 + THIRD + 1000 * PER,
      false, true, 40000, 400 },
    /* no hint: BASE began at an arbitrary sector, new at cluster 2, as
       FAT32's specification says and the count would set it */
    { "no-hint-head",    HEAD, 0, 0, NO_HINT, false, 0, false, false,
      1, 1000 },
    { "no-hint-tail",    TAIL, 0, 0, NO_HINT, false, 0, false, false,
      30000, 1 },
    /* a third taken to the FAT's end, the hint at its start: around */
    { "wrap",            TAIL, 0, 0, TAIL0,   false, 0, false, true,
      40000, 1000 },
    /* a file's next cluster after a third taken */
    { "append",          { { C3 + 1, C3 + 1 + THIRD }, { 0, 0 } }, 0, 0, C3,
      false, 0, true, true, 40000, 1000 },
    /* a free cluster in each 128 sectors of the third, one new passes
       over: it takes the first after the third */
    { "holes",           HEAD, 128, 100, C3,  false, 0, false, false,
      100, 1000 },
    /* one free cluster, halfway: new passes over it, then reads all */
    { "nearly-full",     { { C3, LAST / 2 + 37 }, { LAST / 2 + 38, LAST + 1 } },
      0, 0, C3, false, 0, false, true, 60000, 64000 },
    /* none free: the whole FAT read, by new once more but a 64th */
    { "full",            { { C3, LAST + 1 }, { 0, 0 } }, 0, 0, C3,
      false, 0, false, true, FATSZ - 1, FATSZ + FATSZ / 63 + 64 },
    /* counted: new knows the parts are full and reads it once, as ref */
    { "full-counted",    { { C3, LAST + 1 }, { 0, 0 } }, 0, 0, C3,
      true,  0, false, true, FATSZ - 1, FATSZ + 1 },
};

static bool in_span(const struct span *s, unsigned long c)
{
    return c >= s->first && c < s->end;
}

static bool is_used(const struct scase *k, unsigned long c)
{
    if (c == 2 || (k->append && c == k->used[0].first - 1))
        return true;
    for (int i = 0; i < 2; i++)
    {
        const struct span *s = &k->used[i];
        if (!in_span(s, c))
            continue;
        if (k->hole_every)
        {
            const unsigned long sec = (c - s->first) / PER;
            if (sec % k->hole_every == k->hole_at
                && (c - s->first) % PER == PER / 2)
                return false;
        }
        return true;
    }
    return false;
}

/** The image **/

static void put16(uint8_t *p, unsigned int v)
{
    p[0] = v; p[1] = v >> 8;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}

static uint32_t get32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void die(const char *what)
{
    fprintf(stderr, "test_fatsearch: %s: %s\n", what, strerror(errno));
    exit(2);
}

static void put_at(FILE *f, unsigned long sector, const void *p)
{
    if (fseeko(f, (off_t)sector * 512, SEEK_SET) || fwrite(p, 1, 512, f) != 512)
        die(img_path);
}

static void get_at(FILE *f, unsigned long sector, void *p)
{
    if (fseeko(f, (off_t)sector * 512, SEEK_SET) || fread(p, 1, 512, f) != 512)
        die(img_path);
}

static void put_fsinfo(FILE *f, unsigned long free, unsigned long next)
{
    uint8_t s[512] = { 0 };
    put32(s, LEAD);
    put32(s + 484, STRUC);
    put32(s + 488, free);
    put32(s + 492, next);
    put32(s + 508, TRAIL);
    put_at(f, 1, s);
}

/* the FAT's sector nr as the case has it, in both copies if any is taken;
   the clusters taken in it */
static unsigned long put_fat_sector(FILE *f, const struct scase *k,
                                    unsigned long nr)
{
    uint8_t s[512] = { 0 };
    unsigned long taken = 0;
    for (unsigned long i = 0; i < PER; i++)
    {
        const unsigned long c = nr * PER + i;
        uint32_t v = 0;
        if (c == 0)
            v = 0x0ffffff8;
        else if (c == 1)
            v = 0x0fffffff;
        else if (c <= LAST && is_used(k, c))
        {
            v = 0x0fffffff;
            taken++;
        }
        put32(s + i * 4, v);
    }
    if (nr == 0 || taken)
    {
        put_at(f, RSVD + nr, s);
        put_at(f, RSVD + FATSZ + nr, s);
    }
    return taken;
}

/* the volume; its free clusters */
static unsigned long make_image(const struct scase *k)
{
    FILE *f = fopen(img_path, "wb");
    if (!f)
        die(img_path);
    uint8_t s[512] = { 0 };
    s[0] = 0xeb; s[1] = 0x58; s[2] = 0x90;
    memcpy(s + 3, "MSWIN4.1", 8);
    put16(s + 11, 512);
    s[13] = SPC;
    put16(s + 14, RSVD);
    s[16] = 2;
    s[21] = 0xf8;
    put32(s + 32, TOTAL);
    put32(s + 36, FATSZ);
    put32(s + 44, 2);
    put16(s + 48, 1);
    put16(s + 50, 6);
    s[66] = 0x29;
    memcpy(s + 71, "FAT SEARCH ", 11);
    memcpy(s + 82, "FAT32   ", 8);
    s[510] = 0x55; s[511] = 0xaa;
    put_at(f, 0, s);

    unsigned long taken = 0;
    for (unsigned long nr = 0; nr < FATSZ; nr++)
        taken += put_fat_sector(f, k, nr);
    const unsigned long free = CLUSTERS - taken;
    put_fsinfo(f, free, k->hint);

    /* the root folder: A.BIN, one cluster long */
    memset(s, 0, sizeof s);
    if (k->append)
    {
        const unsigned long c = k->used[0].first - 1;
        memcpy(s, "A       BIN", 11);
        s[11] = 0x20;
        put16(s + 20, c >> 16);
        put16(s + 26, c & 0xffff);
        put32(s + 28, SPC * 512);
    }
    put_at(f, DATA_LBA, s);

    /* the volume's size; the rest reads as zeros */
    memset(s, 0, sizeof s);
    put_at(f, TOTAL - 1, s);
    if (fclose(f))
        die(img_path);
    /* all of it new, as if a host had written it: no count of the case
       before stays (fat_disk_written()) */
    fat_disk_written(0, (int)TOTAL);
    return free;
}

/* the host's write in a USB session: clusters from..end taken, and
   FSInfo's counts, as the USB storage driver writes them while the volume
   is unmounted (fat_disk_written(), from storage_write_sectors()) */
static void host_takes(const struct scase *k, unsigned long from,
                       unsigned long end, unsigned long free)
{
    FILE *f = fopen(img_path, "r+b");
    if (!f)
        die(img_path);
    for (unsigned long nr = from / PER; nr <= (end - 1) / PER; nr++)
    {
        uint8_t s[512];
        get_at(f, RSVD + nr, s);
        for (unsigned long i = 0; i < PER; i++)
        {
            const unsigned long c = nr * PER + i;
            if (c >= from && c < end)
                put32(s + i * 4, 0x0fffffff);
        }
        for (unsigned long copy = 0; copy < 2; copy++)
        {
            put_at(f, RSVD + copy * FATSZ + nr, s);
            fat_disk_written(RSVD + copy * FATSZ + nr, 1);
        }
    }
    put_fsinfo(f, free, k->hint);
    fat_disk_written(1, 1);
    if (fclose(f))
        die(img_path);
}

static unsigned long fsinfo_next(void)
{
    FILE *f = fopen(img_path, "rb");
    if (!f)
        die(img_path);
    uint8_t s[512];
    get_at(f, 1, s);
    fclose(f);
    return get32(s + 492);
}

/** The file system **/

static void mount(void)
{
    host_open(img_path);
    init_volume_names();
    filesystem_init();
    fat_init();
    if (fat_mount(IF_MV(0,) IF_MD(0,) 0) < 0)
        die("fat_mount");
    volume_onmount_internal(IF_MV(0));
}

static void unmount(void)
{
    volume_onunmount_internal(IF_MV(0));
    fat_unmount(IF_MV(0));
    host_close();
}

static void recount(void)
{
    static uint8_t buf[128 * 1024] __attribute__((aligned(64)));
    struct fat_recount r;
    int rc;
    while ((rc = fat_recount_free(IF_MV(0,) buf, sizeof buf, &r)) > 0)
        ;
    if (rc < 0)
        die("fat_recount_free");
}

/* the sectors read below the data since the case's write began, and the
   most between two yields */
static long at_yield, most_between;

void yield(void)
{
    const long now = host_counted_reads();
    if (now - at_yield > most_between)
        most_between = now - at_yield;
    at_yield = now;
}

struct result { long reads, most; unsigned long cluster; };

static struct result first_write(const struct scase *k)
{
    static char text[100];
    memset(text, 'x', sizeof text);
    const int fd = k->append ? open("/A.BIN", O_WRONLY|O_APPEND)
                             : open("/CONFIG.NEW", O_CREAT|O_TRUNC|O_WRONLY,
                                    0666);
    if (fd < 0)
        die("open");
    host_count_reads(DATA_LBA);
    at_yield = most_between = 0;
    errno = 0;
    /* the cluster is taken as the sector is written: at the close */
    bool ok = write(fd, text, sizeof text) == (ssize_t)sizeof text;
    ok = close(fd) == 0 && ok;
    const int e = errno;
    struct result r = { host_counted_reads(), 0, 0 };
    yield();
    r.most = most_between;
    if (!ok && e != ENOSPC)
        die("write");
    if (ok)
        r.cluster = 1; /* known after the unmount */
    return r;
}

/* ref's line of the case, from its output, without its "ref " */
static bool ref_line(const char *path, const char *name, char *out, size_t n)
{
    FILE *f = fopen(path, "r");
    if (!f)
        die(path);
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

static bool is_ref(void)
{
    return !strcmp(FATSEARCH_LABEL, "ref");
}

static int run(const struct scase *k, const char *ref_lines)
{
    int failed = 0;
    unsigned long free = make_image(k);
    mount();
    if (k->counted)
    {
        recount();
        if (k->host_end)
        {
            unmount();
            const unsigned long from = k->used[0].end;
            free -= k->host_end - from;
            host_takes(k, from, k->host_end, free);
            mount();
        }
    }
#ifdef FATSEARCH_MARK
    struct fat_search_mark seen = *fat_get_search_mark();
    fat_search_mark_written(&seen);
#endif
    struct result r = first_write(k);
#ifdef FATSEARCH_MARK
    /* health.log's: the search's own reads of the FAT, not FSInfo's at the
       close or the file's chain's as an append seeks its end */
    const struct fat_search_mark *m = fat_get_search_mark();
    const long marked = (long)m->reads;
    const bool marked_found = m->found;
#endif
    unmount();
    if (r.cluster)
        r.cluster = fsinfo_next();

    char line[256];
    snprintf(line, sizeof line, "%s: %ld sectors of the FAT and FSInfo read,"
             " at most %ld between yields, cluster %lu", k->name, r.reads,
             r.most, r.cluster);
    printf("%s %s\n", FATSEARCH_LABEL, line);

#define CHECK(cond, ...) do { if (!(cond)) { failed = 1; \
        printf("  FAIL %s: ", k->name); printf(__VA_ARGS__); \
        printf("\n"); } } while (0)

    CHECK(!r.cluster == !free, "cluster %lu with %lu free", r.cluster, free);
    if (r.cluster)
        CHECK(r.cluster >= 2 && r.cluster <= LAST && !is_used(k, r.cluster)
              && !(k->host_end && r.cluster >= k->used[0].end
                   && r.cluster < k->host_end),
              "cluster %lu wasn't free", r.cluster);
    if (is_ref())
        CHECK(r.reads >= k->ref_min, "%ld sectors read, the case wants"
              " %ld at least", r.reads, k->ref_min);
    else
    {
        CHECK(r.reads <= k->new_max, "%ld sectors read, %ld at most",
              r.reads, k->new_max);
        CHECK(r.most <= YIELD_SECTORS, "%ld sectors between yields",
              r.most);
#ifdef FATSEARCH_MARK
        CHECK(marked <= r.reads && marked >= r.reads - 3
              && marked_found == !!r.cluster, "marked %ld reads%s", marked,
              marked_found ? ", found" : ", none found");
#endif
    }

    if (!is_ref() && ref_lines && k->same)
    {
        char ref[256];
        CHECK(ref_line(ref_lines, k->name, ref, sizeof ref), "no ref line");
        const char *at = strstr(ref, ", cluster ");
        CHECK(at && strtoul(at + 10, NULL, 10) == r.cluster,
              "not ref's cluster:\n  ref %s", ref);
    }
#undef CHECK
    return failed;
}

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 3)
    {
        fprintf(stderr, "usage: test_fatsearch IMG [REF_LINES]\n");
        return 2;
    }
    img_path = argv[1];
    const char *ref_lines = argc > 2 ? argv[2] : NULL;
    int failed = 0;
    const int n = sizeof cases / sizeof cases[0];
    for (int i = 0; i < n; i++)
        failed += run(&cases[i], ref_lines);
    remove(img_path);
    printf("fatsearch %s: %d cases, %d failed%s\n", FATSEARCH_LABEL, n,
           failed, ref_lines ? ", the clusters against ref's lines" : "");
    return failed != 0;
}
