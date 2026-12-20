/* tests/mount: fat.c's mount of a FAT32 volume by its FSInfo, BASE's fat.c
   (ref, out of git by make_ref.py) or the tree's (new), with the file
   system tools/fstest builds around it, over images this test writes:
   4 KB clusters of 512- or 2048-byte sectors, the FSInfo's sector number
   and contents as each case has them. A case mounts, writes a file of three
   clusters, unmounts and mounts again. The test checks its own column of
   the table and prints a line per case; given ref's lines, new also checks
   that each case both columns agree on gives the same line: return codes,
   free space, sectors read, the FSInfo after the write and the whole
   image, byte for byte.

   test_fsinfo IMG [REF_LINES]   the images are written to IMG, one at a time */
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

#ifndef FSINFO_LABEL
#error FSINFO_LABEL: "ref" or "new"
#endif

#define LEAD  0x41615252u
#define STRUC 0x61417272u
#define TRAIL 0xaa550000u

/* past 0xffff sectors of 512 bytes in all, so that FSInfo number 0xffff is
   a sector of the data */
#define CLUSTERS 8200u
#define FREE     (CLUSTERS - 1)   /* the root folder has one */
#define WRITTEN  3                /* the file's clusters */
#define KB(c)    ((long)(c) * 4)

static const char *img_path;

/* the image: its FAT sectors' size, and in those the reserved sectors, one
   FAT's and the whole volume's */
struct geo { unsigned int bytes, spc, rsvd, fatsz; unsigned long total; };

static struct geo geo_of(unsigned int bytes)
{
    struct geo g = { .bytes = bytes, .spc = 4096 / bytes,
                     .rsvd = 32 * 512 / bytes };
    g.fatsz = ((CLUSTERS + 2) * 4 + bytes - 1) / bytes;
    g.total = g.rsvd + 2ul * g.fatsz + (unsigned long)CLUSTERS * g.spc;
    return g;
}

/* the 512-byte sector after the reserved sectors and the FATs */
static unsigned long data_lba(const struct geo *g)
{
    return (unsigned long)(g->rsvd + 2 * g->fatsz) * (g->bytes / 512);
}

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
    fprintf(stderr, "test_fsinfo: %s: %s\n", what, strerror(errno));
    exit(2);
}

static void put_at(FILE *f, unsigned long long at, const void *p, size_t n)
{
    if (fseeko(f, (off_t)at, SEEK_SET) || fwrite(p, 1, n, f) != n)
        die(img_path);
}

static void get_at(unsigned long long at, void *p, size_t n)
{
    FILE *f = fopen(img_path, "rb");
    if (!f || fseeko(f, (off_t)at, SEEK_SET) || fread(p, 1, n, f) != n)
        die(img_path);
    fclose(f);
}

/** The cases **/

enum after { NONE, KEPT, CHANGED };

/* what a column expects: the first mount's code and free KB, whether it
   read the whole FAT (the count made at the mount), the FSInfo sector after
   the write (KEPT: as it was; CHANGED: the count WRITTEN fewer), and the
   second mount's free KB and FAT walk */
struct want { int rc; long free1; bool walk1; enum after fsinfo;
              long free2; bool walk2; };

struct fcase {
    const char *name;
    unsigned int bytes, number;  /* the FSInfo's, in the BPB's sectors */
    bool place;                  /* the sector below is written there */
    uint32_t lead, struc, trail, free, next;
    uint8_t fill;                /* the sector's other bytes */
    struct want ref, new;
};

#define NO_MOUNT(code) { code, 0, false, NONE, 0, false }
/* an FSInfo's counts, taken and written */
#define TRUSTED { 0, KB(8190), false, CHANGED, KB(8190 - WRITTEN), false }
/* the counts made at each mount, the FSInfo's sector never written */
#define COUNTED { 0, KB(FREE), true, KEPT, KB(FREE - WRITTEN), true }

static const struct fcase cases[] = {
    /* as BASE mounts them */
    { "good",            512, 1, true, LEAD, STRUC, TRAIL, 8190, 3, 0,
      TRUSTED, TRUSTED },
    { "good-2048",      2048, 1, true, LEAD, STRUC, TRAIL, 8190, 3, 0,
      TRUSTED, TRUSTED },
    /* a count unknown, made at the mount and then written */
    { "good-unknown",    512, 1, true, LEAD, STRUC, TRAIL,
      0xffffffff, 0xffffffff, 0,
      { 0, KB(FREE), true, CHANGED, KB(FREE - WRITTEN), false },
      { 0, KB(FREE), true, CHANGED, KB(FREE - WRITTEN), false } },
    { "lead-only",       512, 1, true, LEAD, 0, 0, 8190, 3, 0,
      TRUSTED, TRUSTED },
    { "lead-bad-trail",  512, 1, true, LEAD, STRUC, 0x12345678, 8190, 3, 0,
      TRUSTED, TRUSTED },
    /* not FSInfo, as before */
    { "bad-lead",        512, 1, true, 0x52526141, STRUC, TRAIL, 8190, 3, 0,
      NO_MOUNT(-92), NO_MOUNT(-92) },
    { "trail-only",      512, 1, true, 0, 0, TRAIL, 0, 0, 0,
      NO_MOUNT(-92), NO_MOUNT(-92) },
    /* the boot sector; the FAT's first sector */
    { "at-0",            512, 0, false, 0, 0, 0, 0, 0, 0,
      NO_MOUNT(-92), NO_MOUNT(-92) },
    { "at-reserved",     512, 32, false, 0, 0, 0, 0, 0, 0,
      NO_MOUNT(-92), NO_MOUNT(-92) },
    /* past the image's end: the read fails */
    { "past-end-2048",  2048, 0xffff, false, 0, 0, 0, 0, 0, 0,
      NO_MOUNT(-182), NO_MOUNT(-182) },
    /* zeroed, among the reserved sectors: mounted now */
    { "zeroed",          512, 1, true, 0, 0, 0, 0, 0, 0,
      NO_MOUNT(-92), COUNTED },
    { "zeroed-2048",    2048, 1, true, 0, 0, 0, 0, 0, 0,
      NO_MOUNT(-92), COUNTED },
    /* only the two signatures zero: its count isn't taken */
    { "zero-signatures", 512, 1, true, 0, STRUC, 0, 8190, 3, 0x11,
      NO_MOUNT(-92), COUNTED },
    /* zero sectors outside the reserved ones: in the FAT, in the data */
    { "past-reserved-zero", 512, 40, false, 0, 0, 0, 0, 0, 0,
      NO_MOUNT(-92), NO_MOUNT(-102) },
    { "at-ffff-zero",    512, 0xffff, false, 0, 0, 0, 0, 0, 0,
      NO_MOUNT(-92), NO_MOUNT(-102) },
    /* a first signature at 0xffff, in the data: BASE takes its counts and
       writes them in a file's sector; new makes them, and writes nothing */
    { "at-ffff-planted", 512, 0xffff, true, LEAD, STRUC, TRAIL, 8190, 3, 0,
      TRUSTED, COUNTED },
};

static bool is_ref(void)
{
    return !strcmp(FSINFO_LABEL, "ref");
}

static void make_image(const struct fcase *c, const struct geo *g)
{
    FILE *f = fopen(img_path, "wb");
    if (!f)
        die(img_path);
    const unsigned int b = g->bytes;
    uint8_t *s = calloc(1, b);
    if (!s)
        die("calloc");

    /* the boot sector */
    s[0] = 0xeb; s[1] = 0x58; s[2] = 0x90;
    memcpy(s + 3, "MSWIN4.1", 8);
    put16(s + 11, b);
    s[13] = g->spc;
    put16(s + 14, g->rsvd);
    s[16] = 2;
    s[21] = 0xf8;
    put32(s + 32, g->total);
    put32(s + 36, g->fatsz);
    put32(s + 44, 2);
    put16(s + 48, c->number);
    put16(s + 50, 6);
    s[66] = 0x29;
    memcpy(s + 71, "FSINFO TEST", 11);
    memcpy(s + 82, "FAT32   ", 8);
    s[510] = 0x55; s[511] = 0xaa;
    put_at(f, 0, s, b);

    /* both FATs: the root folder's cluster, ended */
    memset(s, 0, b);
    put32(s, 0x0ffffff8);
    put32(s + 4, 0x0fffffff);
    put32(s + 8, 0x0fffffff);
    for (int i = 0; i < 2; i++)
        put_at(f, (unsigned long long)(g->rsvd + i * g->fatsz) * b, s, b);

    if (c->place)
    {
        memset(s, c->fill, b);
        put32(s, c->lead);
        put32(s + 484, c->struc);
        put32(s + 488, c->free);
        put32(s + 492, c->next);
        put32(s + 508, c->trail);
        put_at(f, (unsigned long long)c->number * b, s, b);
    }

    /* the volume's size; the rest reads as zeros */
    memset(s, 0, b);
    put_at(f, (unsigned long long)(g->total - 1) * b, s, b);
    free(s);
    if (fclose(f))
        die(img_path);
}

/* FNV-1a of the whole image */
static unsigned long long image_hash(void)
{
    FILE *f = fopen(img_path, "rb");
    if (!f)
        die(img_path);
    static uint8_t buf[1 << 16];
    unsigned long long h = 0xcbf29ce484222325ull;
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0)
        for (size_t i = 0; i < n; i++)
            h = (h ^ buf[i]) * 0x100000001b3ull;
    fclose(f);
    return h;
}

/* fat_mount() of the image: its code, the free KB fat_size() gives and the
   sectors read below the data meanwhile */
static int mount(const struct geo *g, long *free_kb, long *reads)
{
    host_open(img_path);
    init_volume_names();
    filesystem_init();
    fat_init();
    host_count_reads(data_lba(g));
    int rc = fat_mount(IF_MV(0,) IF_MD(0,) 0);
    *reads = host_counted_reads();
    *free_kb = -1;
    if (rc < 0)
    {
        host_close();
        return rc;
    }
    sector_t free_sectors;
    if (!fat_size(IF_MV(0,) NULL, &free_sectors))
        die("fat_size");
    *free_kb = (long)free_sectors;
    volume_onmount_internal(IF_MV(0));
    return rc;
}

static void unmount(void)
{
    volume_onunmount_internal(IF_MV(0));
    fat_unmount(IF_MV(0));
    host_close();
}

static void write_file(void)
{
    static char buf[WRITTEN * 4096];
    memset(buf, 0x5a, sizeof buf);
    int fd = open("/A.BIN", O_CREAT|O_TRUNC|O_WRONLY, 0666);
    if (fd < 0 || write(fd, buf, sizeof buf) != (ssize_t)sizeof buf
        || close(fd) < 0)
        die("A.BIN");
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

static int run(const struct fcase *c, const char *ref_lines)
{
    const struct geo g = geo_of(c->bytes);
    const struct want *w = is_ref() ? &c->ref : &c->new;
    const long fat512 = (long)g.fatsz * (g.bytes / 512);
    const unsigned long long at = (unsigned long long)c->number * g.bytes;
    const bool in_image = c->number < g.total;
    int failed = 0;

    make_image(c, &g);
    uint8_t before[512] = { 0 }, after[512] = { 0 };
    if (in_image)
        get_at(at, before, sizeof before);

    long free1, reads1, free2 = -1, reads2 = -1;
    int rc2 = 0;
    const int rc = mount(&g, &free1, &reads1);
    if (rc >= 0)
    {
        write_file();
        unmount();
        rc2 = mount(&g, &free2, &reads2);
        if (rc2 >= 0)
            unmount();
    }
    if (in_image)
        get_at(at, after, sizeof after);
    enum after fsinfo = NONE;
    if (rc >= 0)
        fsinfo = memcmp(before, after, sizeof before) ? CHANGED : KEPT;

    char line[256];
    snprintf(line, sizeof line,
             "%s: rc %d free %ld reads %ld | fsinfo %08lx count %lu %s"
             " | rc %d free %ld reads %ld | image %016llx",
             c->name, rc, free1, reads1, (unsigned long)get32(after),
             (unsigned long)get32(after + 488),
             fsinfo == NONE ? "-" : fsinfo == KEPT ? "kept" : "changed",
             rc2, free2, reads2, image_hash());
    printf("%s %s\n", FSINFO_LABEL, line);

#define CHECK(cond, ...) do { if (!(cond)) { failed = 1; \
        printf("  FAIL %s: ", c->name); printf(__VA_ARGS__); \
        printf("\n"); } } while (0)

    CHECK(rc == w->rc, "rc %d, want %d", rc, w->rc);
    if (w->rc >= 0 && rc >= 0)
    {
        CHECK(free1 == w->free1, "free %ld KB, want %ld", free1, w->free1);
        CHECK((reads1 >= fat512) == w->walk1, "%ld sectors read below the"
              " data at the mount: the FAT walked %s", reads1,
              w->walk1 ? "expected" : "not expected");
        CHECK(fsinfo == w->fsinfo, "FSInfo %s",
              fsinfo == KEPT ? "kept" : "changed");
        if (w->fsinfo == CHANGED)
        {
            /* only the counts */
            const uint32_t count = w->free2 / 4;
            CHECK(get32(after + 488) == count, "count %lu, want %lu",
                  (unsigned long)get32(after + 488), (unsigned long)count);
            CHECK(!memcmp(before, after, 488)
                  && !memcmp(before + 496, after + 496, 16),
                  "FSInfo bytes besides the counts changed");
        }
        CHECK(rc2 == 0, "second mount %d", rc2);
        CHECK(free2 == w->free2, "second free %ld KB, want %ld", free2,
              w->free2);
        CHECK((reads2 >= fat512) == w->walk2, "%ld sectors read below the"
              " data at the second mount: the FAT walked %s", reads2,
              w->walk2 ? "expected" : "not expected");
    }

    /* the cases the columns agree on: new does what ref does */
    if (ref_lines && !memcmp(&c->ref, &c->new, sizeof c->ref))
    {
        char ref[256];
        CHECK(ref_line(ref_lines, c->name, ref, sizeof ref),
              "no ref line");
        if (!failed)
            CHECK(!strcmp(ref, line), "ref's line differs:\n  ref %s", ref);
    }
#undef CHECK
    return failed;
}

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 3)
    {
        fprintf(stderr, "usage: test_fsinfo IMG [REF_LINES]\n");
        return 2;
    }
    img_path = argv[1];
    const char *ref_lines = argc > 2 ? argv[2] : NULL;
    int failed = 0;
    const int n = sizeof cases / sizeof cases[0];
    for (int i = 0; i < n; i++)
        failed += run(&cases[i], ref_lines);
    printf("fsinfo %s: %d cases, %d failed%s\n", FSINFO_LABEL, n, failed,
           ref_lines ? ", the shared ones against ref's lines" : "");
    return failed != 0;
}
