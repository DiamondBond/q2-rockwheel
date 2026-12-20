/* tests/mount: disk_mount_all() of BASE's disk.c (ref) and of the tree's
   (new) over disk images, in one configuration (include/config.h): the
   classic (MOUNT_CLASSIC), the Video (MOUNT_VIDEO) or the photo
   (MOUNT_PHOTO), their firmware or with BOOTLOADER their bootloader.

   An image holds the sectors its layout writes, zeros elsewhere: the
   Video's and the photo's tables in 512- and 2048-byte units, a disk with
   no table, GPT, a Mac's, the classic's as classic_fat32.py writes it
   (FAT32 at the window's block 63, where Apple's own table points), the
   classic's that only the window's search finds, and broken ones; then
   random changes of their bytes. Where ref mounts a volume, new must do
   exactly what it does, read for read; on the Video and the photo always.
   On the classic, where ref mounts nothing, new mounts what the layout
   expects or nothing. fat_mount() here is fat.c's acceptance of a boot
   sector and its FSInfo, in the iPod's 32-bit arithmetic (fat.c's own is
   test_fsinfo.c's). Then mounts again without a boot between, as after USB
   (remounts()): new as from boot, or with no table left where sector 0
   lost its signature.

   test_mount -v          every layout's results
   test_mount --blocks F  the classic's blocks 0, 49215, 49278 and 50239
                          of 4096 bytes (port-classic/backup), FSInfo added */
#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "storage.h"
#include "fs_stubs.h"
#include "disk.h"
#include "mount_impl.h"

#if defined(MOUNT_CLASSIC)
#define CONFIG_BIT TODAY_C
#elif defined(MOUNT_VIDEO)
#define CONFIG_BIT TODAY_V
#else
#define CONFIG_BIT TODAY_P
#endif
#define TODAY_C 1   /* ref mounts it on the classic */
#define TODAY_V 2   /* on the Video */
#define TODAY_P 4   /* on the photo */

/* ---- the disk ---------------------------------------------------------- */

#define MAX_BLOCKS 96
#define MAX_FAULTS 4

struct block
{
    uint64_t lba;           /* in 512-byte sectors */
    uint8_t data[512];
};

static struct image
{
    uint64_t total;             /* 512-byte sectors */
    unsigned int sector_size;   /* the drive's logical sector */
    int nblocks;
    struct block blocks[MAX_BLOCKS];
    int nfail, nunstable;
    uint64_t fail[MAX_FAULTS];      /* sectors that don't read */
    uint64_t unstable[MAX_FAULTS];  /* read every other time with byte 0
                                       changed */
} img;

static unsigned int unstable_reads[MAX_FAULTS];
static unsigned int reads;
static uint64_t trace;
static int phys_mult, onmounts, dc_out, dc_max;

static void put16(uint8_t *p, unsigned int v)
{
    p[0] = v; p[1] = v >> 8;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}

static unsigned int le16(const uint8_t *p)
{
    return p[0] | p[1] << 8;
}

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static const uint8_t *find(uint64_t lba)
{
    for (int i = 0; i < img.nblocks; i++)
        if (img.blocks[i].lba == lba)
            return img.blocks[i].data;
    return NULL;
}

/* the image's sector, zeros if not written yet */
static uint8_t *at(uint64_t lba)
{
    uint8_t *d = (uint8_t *)find(lba);
    if (d)
        return d;
    if (img.nblocks == MAX_BLOCKS)
    {
        fprintf(stderr, "test_mount: more than %d sectors\n", MAX_BLOCKS);
        exit(2);
    }
    struct block *b = &img.blocks[img.nblocks++];
    b->lba = lba;
    memset(b->data, 0, sizeof b->data);
    return b->data;
}

int storage_read_sectors(sector_t start, int count, void *buf)
{
    reads++;
    trace = (trace ^ start) * 0x100000001b3ull;
    trace = (trace ^ (uint64_t)count) * 0x100000001b3ull;

    const unsigned int per = img.sector_size / 512;
    const uint64_t limit = img.total / per;
    if (count < 1 || start >= limit || (uint64_t)count > limit - start)
        return -1;

    uint8_t *out = buf;
    for (uint64_t s = start * per; s < (start + count) * per; s++, out += 512)
    {
        for (int i = 0; i < img.nfail; i++)
            if (img.fail[i] == s)
                return -2;
        const uint8_t *d = find(s);
        if (d)
            memcpy(out, d, 512);
        else
            memset(out, 0, 512);
        for (int i = 0; i < img.nunstable; i++)
            if (img.unstable[i] == s && (unstable_reads[i]++ & 1))
                out[0] ^= 0xff;
    }
    return 0;
}

void storage_get_info(int drive, struct storage_info *info)
{
    (void)drive;
    memset(info, 0, sizeof *info);
    info->sector_size = img.sector_size;
    info->num_sectors = img.total / (img.sector_size / 512);
#ifdef MAX_PHYS_SECTOR_SIZE
    info->phys_sector_mult = 1;
#endif
}

bool storage_present(int drive)
{
    (void)drive;
    return true;
}

void ata_set_phys_sector_mult(unsigned int mult)
{
    phys_mult = mult;
}

/* each buffer its own allocation, so that ASan sees a use after release */
void *dc_get_buffer(void)
{
    if (++dc_out > dc_max)
        dc_max = dc_out;
    void *buf = malloc(DC_CACHE_BUFSIZE);
    if (!buf)
        abort();
    memset(buf, 0xa5, DC_CACHE_BUFSIZE);
    return buf;
}

void dc_release_buffer(void *buf)
{
    dc_out--;
    free(buf);
}

void panicf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "panicf: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    abort();
}

void volume_onmount_internal(IF_MV_NONVOID(int volume))
{
    IF_MV((void)volume;)
    onmounts++;
}

void volume_onunmount_internal(IF_MV_NONVOID(int volume))
{
    IF_MV((void)volume;)
}

/* ---- fat.c's fat_mount(), what it accepts ------------------------------ */

static struct fatvol
{
    bool mounted;
    uint32_t start;
    unsigned int bytes;
} fatv[NUM_VOLUMES];

void fat_init(void)
{
    memset(fatv, 0, sizeof fatv);
}

/* fat_mount_internal() and bpb_is_sane(), with unsigned long 32 bits as on
   the iPod; the free count's check is against the struct's earlier value,
   0 at boot, so it passes. FSInfo with its first signature, or zeroed (both
   signatures 0) among the reserved sectors after the boot sector. */
int fat_mount(IF_MV(int volume,) unsigned long startsector)
{
#ifndef HAVE_MULTIVOLUME
    const int volume = 0;
#endif
    struct fatvol *v = &fatv[volume];
    if (v->mounted)
        return -1;

    const uint32_t start = (uint32_t)startsector;
#ifdef MAX_VARIABLE_LOG_SECTOR
    const uint32_t log = img.sector_size;
#else
    const uint32_t log = SECTOR_SIZE;
#endif
    uint8_t *buf = dc_get_buffer();
    int rc = -1;
    if (storage_read_sectors(start, 1, buf))
        goto out;

    const uint32_t bytes = le16(buf + 11);
    const uint32_t secmult = bytes / log;
    const uint32_t secperclus = secmult * buf[13];
    const uint32_t rsvd = secmult * le16(buf + 14);
    const uint32_t numfats = buf[16];
    const uint32_t fatsz16 = secmult * le16(buf + 22);
    const uint32_t fatsz32 = secmult * le32(buf + 36);
    const uint32_t totsec16 = secmult * le16(buf + 19);
    const uint32_t totsec32 = secmult * le32(buf + 32);
    const uint32_t fatsize = fatsz16 ? fatsz16 : fatsz32;
    const uint32_t total = totsec16 ? totsec16 : totsec32;
    const uint32_t firstdata = rsvd + numfats * fatsize;
    const uint32_t datasec = total - firstdata;
    if (!secperclus || datasec / secperclus < 65525)
        goto out;
    if (bytes % log || secperclus * bytes / secmult > 128*1024u
        || le16(buf + 510) != 0xaa55)
        goto out;

    const uint32_t fsinfo = secmult * le16(buf + 48);
    if (storage_read_sectors((uint64_t)start + fsinfo, 1, buf) < 0
        || (le32(buf) != 0x41615252
            && (le32(buf) || le32(buf + 508) || !fsinfo || fsinfo >= rsvd)))
        goto out;

    v->mounted = true;
    v->start = start;
    v->bytes = bytes;
    rc = 0;
out:
    dc_release_buffer(buf);
    return rc;
}

int fat_unmount(IF_MV_NONVOID(int volume))
{
#ifndef HAVE_MULTIVOLUME
    const int volume = 0;
#endif
    fatv[volume].mounted = false;
    return 0;
}

int fat_get_bytes_per_sector(IF_MV_NONVOID(int volume))
{
#ifndef HAVE_MULTIVOLUME
    const int volume = 0;
#endif
    return fatv[volume].bytes;
}

void fat_recalc_free(IF_MV_NONVOID(int volume))
{
    IF_MV((void)volume;)
}

unsigned int fat_get_cluster_size(IF_MV_NONVOID(int volume))
{
    IF_MV((void)volume;)
    return 0;
}

bool fat_size(IF_MV(int volume,) sector_t *size, sector_t *free)
{
    IF_MV((void)volume;)
    (void)size; (void)free;
    return false;
}

int fat_recount_free(IF_MV(int volume,) void *buf, unsigned long size,
                     struct fat_recount *r)
{
    IF_MV((void)volume;)
    (void)buf; (void)size; (void)r;
    return -1;
}

bool fat_host_marks(IF_MV(int volume,) struct fat_host_marks *m)
{
    IF_MV((void)volume;)
    (void)m;
    return false;
}

/* ---- the layouts ------------------------------------------------------- */

/* the owner's classic: the window at 4096-byte block W of the disk, T
   blocks long (port-classic/backup) */
#define W 49215u
#define T 30632385u
#define CLASSIC_TOTAL ((uint64_t)(W + T) * 8)
/* the window's 4096-byte block x, in 512-byte sectors */
#define WIN(x) ((uint64_t)(W + (x)) * 8)
#define VIDEO_TOTAL 156301488u
#define PHOTO_TOTAL 117210240u

/* what new mounts on the classic where ref mounts nothing: none if size 0;
   the unit is 4096 bytes and the slot Apple's first */
static struct { uint64_t start, size; } want;

static void clear(uint64_t total, unsigned int sector_size)
{
    memset(&img, 0, sizeof img);
    img.total = total;
    img.sector_size = sector_size;
    want.start = want.size = 0;
}

static void entry(uint64_t lba, int slot, uint8_t boot, uint8_t type,
                  uint32_t start, uint32_t size)
{
    uint8_t *s = at(lba), *p = s + 0x1be + 16*slot;
    p[0] = boot;
    p[4] = type;
    put32(p + 8, start);
    put32(p + 12, size);
    s[510] = 0x55;
    s[511] = 0xaa;
}

struct fat32
{
    unsigned int bytes, cluster, reserved, fats, fsinfo, backup;
    uint32_t hidden, total, fat, root;
};

/* a FAT32 as newfs_msdos makes it: 32 KB clusters, FATs as long as the
   clusters need */
static struct fat32 geometry(unsigned int bytes, unsigned int reserved,
                             uint32_t hidden, uint32_t total)
{
    struct fat32 f = {
        .bytes = bytes, .cluster = bytes < 32768 ? 32768 / bytes : 1,
        .reserved = reserved, .fats = 2, .fsinfo = 1, .backup = 6,
        .hidden = hidden, .total = total, .root = 2,
    };
    const uint64_t clusters = (total - reserved) / f.cluster + 2;
    f.fat = (clusters * 4 + bytes - 1) / bytes;
    return f;
}

static void boot_sector(uint8_t *s, const struct fat32 *f)
{
    memset(s, 0, 512);
    s[0] = 0xeb; s[1] = 0x58; s[2] = 0x90;
    memcpy(s + 3, "BSD  4.4", 8);
    put16(s + 11, f->bytes);
    s[13] = f->cluster;
    put16(s + 14, f->reserved);
    s[16] = f->fats;
    s[21] = 0xf8;
    put16(s + 24, 32);
    put16(s + 26, 16);
    put32(s + 28, f->hidden);
    put32(s + 32, f->total);
    put32(s + 36, f->fat);
    put32(s + 44, f->root);
    put16(s + 48, f->fsinfo);
    put16(s + 50, f->backup);
    s[64] = 0x80;
    s[66] = 0x29;
    put32(s + 67, 0x12345678);
    memcpy(s + 71, "IPOD       FAT32   ", 19);
    s[510] = 0x55;
    s[511] = 0xaa;
}

static void fsinfo(uint8_t *s)
{
    put32(s, 0x41615252);
    put32(s + 484, 0x61417272);
    put32(s + 488, 1000);
    put32(s + 492, 3);
    put32(s + 508, 0xaa550000);
}

/* the volume at lba, its FSInfo, and its backup's two sectors */
static void put_fat32(uint64_t lba, const struct fat32 *f)
{
    const unsigned int per = f->bytes / 512;
    boot_sector(at(lba), f);
    fsinfo(at(lba + f->fsinfo * per));
    if (f->backup)
    {
        boot_sector(at(lba + f->backup * per), f);
        fsinfo(at(lba + (f->backup + 1) * per));
    }
}

/* Apple's table at the classic's sector 0 (classic_fat32.py apple_mbr()) */
static void classic(void)
{
    clear(CLASSIC_TOTAL, 512);
    entry(0, 0, 0x80, 0x0c, W + 63, T - 64);
    entry(0, 1, 0x00, 0x3f, 63, W - 63);
}

/* classic_fat32.py: the window's table, its entry 1 or 2, and FAT32 at
   window block 63 */
static void window63(int slot, unsigned int bytes)
{
    const unsigned int per = 4096 / bytes;
    classic();
    entry(WIN(0), slot, 0, 0x0b, 63, T - 64);
    struct fat32 f = geometry(bytes, 898 * per, 63 * per, (T - 64) * per);
    put_fat32(WIN(63), &f);
}

static void l_window63_e2(void) { window63(1, 4096); }
static void l_window63_e1(void) { window63(0, 4096); }
static void l_window63_512(void) { window63(1, 512); }

/* window-63 whose window table was rewritten for a FAT32 at 1024 that is
   there too: Apple's table still finds 63 */
static void l_window63_nested(void)
{
    window63(1, 4096);
    entry(WIN(0), 1, 0, 0x0b, 1024, T - 1024);
    struct fat32 f = geometry(4096, 32, 1024, T - 1024);
    put_fat32(WIN(1024), &f);
}

/* window-63 with its FAT32 gone */
static void l_window63_lost(void)
{
    classic();
    entry(WIN(0), 1, 0, 0x0b, 63, T - 64);
}

/* a table at the window's start, its FAT32 at window block r */
static struct fat32 nested(int slot, uint8_t boot, uint8_t type, uint32_t r)
{
    classic();
    entry(WIN(0), slot, boot, type, r, T - r);
    struct fat32 f = geometry(4096, 32, r, T - r);
    put_fat32(WIN(r), &f);
    want.start = WIN(r);
    want.size = (uint64_t)(T - r) * 8;
    return f;
}

static void l_nest_1024(void) { nested(1, 0, 0x0b, 1024); }
static void l_nest_256(void) { nested(0, 0, 0x0b, 256); }
static void l_nest_2(void) { nested(0, 0, 0x0b, 2); }
static void l_nest_1(void) { nested(0, 0, 0x0b, 1); }
static void l_nest_boot_0c(void) { nested(3, 0x80, 0x0c, 256); }

/* the owner's first conversion's nested volume, changed by fn; new mounts
   nothing */
static void broken(void (*fn)(uint8_t *bpb, struct fat32 *f))
{
    struct fat32 f = nested(1, 0, 0x0b, 1024);
    want.start = want.size = 0;
    fn(at(WIN(1024)), &f);
}

static void rewrite(uint8_t *s, struct fat32 *f)
{
    boot_sector(s, f);
}

static void b_hidden(uint8_t *s, struct fat32 *f) { f->hidden = 1000; rewrite(s, f); }
static void b_total(uint8_t *s, struct fat32 *f) { f->total -= 8; rewrite(s, f); }
static void b_bytes512(uint8_t *s, struct fat32 *f) { f->bytes = 512; f->cluster = 64; rewrite(s, f); }
static void b_cluster3(uint8_t *s, struct fat32 *f) { f->cluster = 3; rewrite(s, f); }
static void b_fats3(uint8_t *s, struct fat32 *f) { f->fats = 3; rewrite(s, f); }
static void b_fats0(uint8_t *s, struct fat32 *f) { f->fats = 0; rewrite(s, f); }
static void b_fat_short(uint8_t *s, struct fat32 *f) { f->fat = 100; rewrite(s, f); }
static void b_fat0(uint8_t *s, struct fat32 *f) { f->fat = 0; rewrite(s, f); }
static void b_reserved0(uint8_t *s, struct fat32 *f) { f->reserved = 0; rewrite(s, f); }
static void b_root0(uint8_t *s, struct fat32 *f) { f->root = 0; rewrite(s, f); }
static void b_root_far(uint8_t *s, struct fat32 *f) { f->root = 0x0ffffff0; rewrite(s, f); }
static void b_rootents(uint8_t *s, struct fat32 *f) { (void)f; s[17] = 0x02; }
static void b_totsec16(uint8_t *s, struct fat32 *f) { (void)f; s[19] = 0x01; }
static void b_fatsz16(uint8_t *s, struct fat32 *f) { (void)f; s[22] = 0x01; }
static void b_fsver(uint8_t *s, struct fat32 *f) { (void)f; s[42] = 0x01; }
static void b_unsigned(uint8_t *s, struct fat32 *f) { (void)f; s[510] = 0; }
/* FSInfo: its first signature wrong; zeroed but for the last; at the boot
   sector; at the first FAT's first sector, zeros in the image */
static void b_fsinfo_bad(uint8_t *s, struct fat32 *f) { (void)s; put32(at(WIN(1024) + f->fsinfo * 8), 0x52526141); }
static void b_fsinfo_trail(uint8_t *s, struct fat32 *f)
{
    (void)s;
    uint8_t *i = at(WIN(1024) + f->fsinfo * 8);
    memset(i, 0, 512);
    put32(i + 508, 0xaa550000);
}
static void b_fsinfo_at0(uint8_t *s, struct fat32 *f) { f->fsinfo = 0; rewrite(s, f); }
static void b_fsinfo_at_fat(uint8_t *s, struct fat32 *f) { f->fsinfo = f->reserved; rewrite(s, f); }

static void l_b_hidden(void) { broken(b_hidden); }
static void l_b_total(void) { broken(b_total); }
static void l_b_bytes512(void) { broken(b_bytes512); }
static void l_b_cluster3(void) { broken(b_cluster3); }
static void l_b_fats3(void) { broken(b_fats3); }
static void l_b_fats0(void) { broken(b_fats0); }
static void l_b_fat_short(void) { broken(b_fat_short); }
static void l_b_fat0(void) { broken(b_fat0); }
static void l_b_reserved0(void) { broken(b_reserved0); }
static void l_b_root0(void) { broken(b_root0); }
static void l_b_root_far(void) { broken(b_root_far); }
static void l_b_rootents(void) { broken(b_rootents); }
static void l_b_totsec16(void) { broken(b_totsec16); }
static void l_b_fatsz16(void) { broken(b_fatsz16); }
static void l_b_fsver(void) { broken(b_fsver); }
static void l_b_unsigned(void) { broken(b_unsigned); }
static void l_b_fsinfo_bad(void) { broken(b_fsinfo_bad); }
static void l_b_fsinfo_trail(void) { broken(b_fsinfo_trail); }
static void l_b_fsinfo_at0(void) { broken(b_fsinfo_at0); }
static void l_b_fsinfo_at_fat(void) { broken(b_fsinfo_at_fat); }

/* the volume with its FSInfo zeroed, as some tools leave it: mounted */
static void l_fsinfo_zeroed(void)
{
    struct fat32 f = nested(1, 0, 0x0b, 1024);
    memset(at(WIN(1024) + f.fsinfo * 8), 0, 512);
}

/* a volume too small for FAT32 */
static void l_b_small(void)
{
    classic();
    entry(WIN(0), 1, 0, 0x0b, 1024, 400000);
    struct fat32 f = geometry(4096, 32, 1024, 400000);
    put_fat32(WIN(1024), &f);
}

/* the window's table: two volumes, GPT's guard, NTFS, a volume at its own
   table, a bad flag, a volume past the disk's end */
static void l_inner_two(void)
{
    const uint32_t half = (T - 1024) / 2;
    classic();
    entry(WIN(0), 1, 0, 0x0b, 1024, half);
    entry(WIN(0), 2, 0, 0x0b, 1024 + half, T - 1024 - half);
    struct fat32 f = geometry(4096, 32, 1024, half);
    put_fat32(WIN(1024), &f);
    f = geometry(4096, 32, 1024 + half, T - 1024 - half);
    put_fat32(WIN(1024 + half), &f);
}

static void l_inner_gpt(void)
{
    nested(1, 0, 0x0b, 1024);
    entry(WIN(0), 1, 0, 0xee, 1, T - 1);
    want.size = 0;
}

static void l_inner_ntfs(void)
{
    nested(1, 0, 0x0b, 1024);
    entry(WIN(0), 1, 0, 0x07, 1024, T - 1024);
    want.size = 0;
}

static void l_inner_zero(void)
{
    nested(1, 0, 0x0b, 1024);
    entry(WIN(0), 1, 0, 0x0b, 0, T);
    want.size = 0;
}

static void l_inner_flag(void)
{
    nested(1, 0x81, 0x0b, 1024);
    want.size = 0;
}

static void l_inner_past(void)
{
    classic();
    entry(WIN(0), 1, 0, 0x0b, 1024, T);
    struct fat32 f = geometry(4096, 32, 1024, T);
    put_fat32(WIN(1024), &f);
}

/* Apple's table: no firmware partition, an extra entry, two firmware
   partitions, NTFS, a bad flag, overlapping, past the end, GPT's guard, an
   entry at 0 */
static void l_outer_no3f(void)
{
    nested(1, 0, 0x0b, 1024);
    memset(at(0) + 0x1ce, 0, 16);
    want.size = 0;
}

static void l_outer_extra(void)
{
    nested(1, 0, 0x0b, 1024);
    entry(0, 2, 0, 0x83, 1, 2);
    want.size = 0;
}

static void l_outer_two3f(void)
{
    nested(1, 0, 0x0b, 1024);
    entry(0, 2, 0, 0x3f, 1, 2);
    want.size = 0;
}

static void l_outer_ntfs(void)
{
    nested(1, 0, 0x0b, 1024);
    entry(0, 0, 0x80, 0x07, W + 63, T - 64);
    want.size = 0;
}

static void l_outer_flag(void)
{
    nested(1, 0, 0x0b, 1024);
    entry(0, 0, 0x81, 0x0c, W + 63, T - 64);
    want.size = 0;
}

static void l_outer_overlap(void)
{
    nested(1, 0, 0x0b, 1024);
    entry(0, 0, 0x80, 0x0c, W - 1, T + 1);
    want.size = 0;
}

static void l_outer_past(void)
{
    nested(1, 0, 0x0b, 1024);
    entry(0, 0, 0x80, 0x0c, W + 63, T);
    want.size = 0;
}

static void l_outer_gpt(void)
{
    nested(1, 0, 0x0b, 1024);
    entry(0, 2, 0, 0xee, 1, 100);
    want.size = 0;
}

static void l_outer_at0(void)
{
    nested(1, 0, 0x0b, 1024);
    entry(0, 0, 0x80, 0x0c, 0, T - 64);
    want.size = 0;
}

/* sectors that read differently each time, or not at all */
static void l_unstable_bpb(void)
{
    nested(1, 0, 0x0b, 1024);
    img.unstable[img.nunstable++] = WIN(1024);
    want.size = 0;
}

static void l_unstable_mbr(void)
{
    nested(1, 0, 0x0b, 1024);
    img.unstable[img.nunstable++] = 0;
    want.size = 0;
}

static void l_unstable_window(void)
{
    nested(1, 0, 0x0b, 1024);
    img.unstable[img.nunstable++] = WIN(0);
    want.size = 0;
}

static void l_fail_window(void)
{
    nested(1, 0, 0x0b, 1024);
    img.fail[img.nfail++] = WIN(0);
    want.size = 0;
}

static void l_fail_bpb(void)
{
    nested(1, 0, 0x0b, 1024);
    img.fail[img.nfail++] = WIN(1024);
    want.size = 0;
}

static void l_fail_fsinfo(void)
{
    nested(1, 0, 0x0b, 1024);
    img.fail[img.nfail++] = WIN(1025);
    want.size = 0;
}

/* a volume found in 2048-byte units too: which is meant can't be told */
static void l_ambiguous(void)
{
    nested(1, 0, 0x0b, 1024);
    struct fat32 f = geometry(2048, 32, 0, T);
    put_fat32((uint64_t)W * 4, &f);
    want.size = 0;
}

/* and one that isn't FAT32 there: the window's volume is meant */
static void l_ambiguous_small(void)
{
    nested(1, 0, 0x0b, 1024);
    struct fat32 f = geometry(2048, 32, 0, 800000);
    put_fat32((uint64_t)W * 4, &f);
}

/* a drive of 4096-byte logical sectors: the search reads 512 bytes a sector
   and leaves it alone */
static void l_log4096(void)
{
    clear(CLASSIC_TOTAL, 4096);
    entry(0, 0, 0x80, 0x0c, W + 63, T - 64);
    entry(0, 1, 0x00, 0x3f, 63, W - 63);
    entry(WIN(0), 1, 0, 0x0b, 1024, T - 1024);
    struct fat32 f = geometry(4096, 32, 1024, T - 1024);
    put_fat32(WIN(1024), &f);
}

/* FAT32 at the window's start */
static void l_at_start(void)
{
    classic();
    struct fat32 f = geometry(4096, 32, 0, T);
    put_fat32(WIN(0), &f);
    want.start = WIN(0);
    want.size = (uint64_t)T * 8;
}

/* the window's table lost, FAT32 2048 sectors in, its backup the same */
enum { D_DIFFERS = 1, D_UNSIGNED = 2, D_NO_COPY = 4, D_COPY_FAR = 8,
       D_DATA_USED = 16, D_START_USED = 32, D_START_SIGNED = 64 };

static void displaced(uint32_t hidden, int how)
{
    classic();
    struct fat32 f = geometry(4096, 32, hidden, T - 256);
    if (how & D_NO_COPY)
        f.backup = 0;
    if (how & D_COPY_FAR)
        f.backup = f.reserved;
    put_fat32(WIN(256), &f);
    if (f.backup && f.backup < f.reserved)
    {
        uint8_t *copy = at(WIN(256 + f.backup));
        if (how & D_DIFFERS)
            copy[67] ^= 1;
        if (how & D_UNSIGNED)
            copy[510] = 0;
    }
    if (how & D_DATA_USED)
        at(WIN(63))[100] = 1;
    if (how & D_START_USED)
        at(WIN(0))[0] = 0xeb;
    if (how & D_START_SIGNED)
    {
        at(WIN(0))[510] = 0x55;
        at(WIN(0))[511] = 0xaa;
    }
    if (!how && (!hidden || hidden == 256 || hidden == W + 256))
    {
        want.start = WIN(256);
        want.size = (uint64_t)(T - 256) * 8;
    }
}

static void l_disp_256(void) { displaced(256, 0); }
static void l_disp_0(void) { displaced(0, 0); }
static void l_disp_phys(void) { displaced(W + 256, 0); }
static void l_disp_6(void) { displaced(6, 0); }
static void l_disp_differs(void) { displaced(256, D_DIFFERS); }
static void l_disp_unsigned(void) { displaced(256, D_UNSIGNED); }
static void l_disp_no_copy(void) { displaced(256, D_NO_COPY); }
static void l_disp_copy_far(void) { displaced(256, D_COPY_FAR); }
static void l_disp_data_used(void) { displaced(256, D_DATA_USED); }
static void l_disp_start_used(void) { displaced(256, D_START_USED); }
static void l_disp_start_signed(void) { displaced(256, D_START_SIGNED); }

/* FATs of the fewest sectors that hold an entry for each cluster and the
   two before them, and of one sector fewer */
static void fat_least(uint32_t short_by)
{
    struct fat32 f = nested(1, 0, 0x0b, 1024);
    const uint32_t per = f.bytes / 4;
    uint32_t fat = 1;
    while ((uint64_t)fat * per
           < (f.total - f.reserved - 2ull * fat) / f.cluster + 2)
        fat++;
    f.fat = fat - short_by;
    put_fat32(WIN(1024), &f);
    if (short_by)
        want.size = 0;
}

static void l_fat_least(void) { fat_least(0); }
static void l_fat_least_1(void) { fat_least(1); }

/* sums and products past 2^32 sectors that, wrapped to 32 bits, would land
   on a volume that is there: none is taken */
#define WRAP (1ull << 32)

/* the window's table: the volume 2^32 sectors past window block 1024 */
static void l_wrap_relative(void)
{
    nested(1, 0, 0x0b, 1024);
    const uint32_t r = (uint32_t)((WRAP + WIN(1024) - WIN(0)) / 8);
    entry(WIN(0), 1, 0, 0x0b, r, T - 1024);
    struct fat32 f = geometry(4096, 32, r, T - 1024);
    put_fat32(WIN(1024), &f);
    want.size = 0;
}

/* a volume, and a displaced one, ending 8 sectors past 2^32 */
static void l_wrap_count(void)
{
    classic();
    const uint32_t c = (uint32_t)((WRAP - WIN(1024)) / 8 + 1);
    entry(WIN(0), 1, 0, 0x0b, 1024, c);
    struct fat32 f = geometry(4096, 32, 1024, c);
    put_fat32(WIN(1024), &f);
}

static void l_wrap_displaced(void)
{
    classic();
    const uint32_t c = (uint32_t)((WRAP - WIN(256)) / 8 + 1);
    struct fat32 f = geometry(4096, 32, 256, c);
    put_fat32(WIN(256), &f);
}

/* two FATs of 2^31 + 16 sectors: 32 sectors in 32 bits */
static void l_wrap_fat(void)
{
    struct fat32 f = nested(1, 0, 0x0b, 1024);
    f.fat = 0x80000010;
    put_fat32(WIN(1024), &f);
    want.size = 0;
}

/* Apple's table: the firmware partition ending 2^32 blocks past the window,
   from before the data partition and after it; the data partition ending
   past 2^32 blocks, and past 2^32 sectors in 4096-byte units */
static void l_wrap_fw(void)
{
    nested(1, 0, 0x0b, 1024);
    entry(0, 1, 0x00, 0x3f, W + 1, 0xffffffff);
    want.size = 0;
}

static void l_wrap_fw_high(void)
{
    nested(1, 0, 0x0b, 1024);
    entry(0, 1, 0x00, 0x3f, 0x80000000, (uint32_t)(WRAP - 0x80000000 + W));
    want.size = 0;
}

static void l_wrap_data(void)
{
    nested(1, 0, 0x0b, 1024);
    entry(0, 0, 0x80, 0x0c, W + 63, (uint32_t)(WRAP - (W + 63) + 10));
    want.size = 0;
}

static void l_wrap_data_units(void)
{
    nested(1, 0, 0x0b, 1024);
    entry(0, 0, 0x80, 0x0c, W + 63, (uint32_t)(WRAP / 8 - (W + 63) + 5));
    want.size = 0;
}

/* a disk past 2^32 sectors: the search sees its first 2^32 - 1. The data
   partition ends within them or at 2^32; the window's volume ends 8 sectors
   before 2^32, or at it */
#define BIG_TOTAL (WRAP + (1ull << 24))
static void big(uint32_t data_end, uint32_t count)
{
    clear(BIG_TOTAL, 512);
    entry(0, 0, 0x80, 0x0c, W + 63, data_end - (W + 63));
    entry(0, 1, 0x00, 0x3f, 63, W - 63);
    entry(WIN(0), 1, 0, 0x0b, 1024, count);
    struct fat32 f = geometry(4096, 32, 1024, count);
    put_fat32(WIN(1024), &f);
    if ((uint64_t)data_end * 8 < WRAP && WIN(1024) + (uint64_t)count * 8 < WRAP)
    {
        want.start = WIN(1024);
        want.size = (uint64_t)count * 8;
    }
}

static void l_big(void) { big(WRAP / 8 - 1, T - 1024); }
static void l_big_data_past(void) { big(WRAP / 8, T - 1024); }
static void l_big_to_end(void) { big(WRAP / 8 - 1, (WRAP - WIN(1024)) / 8 - 1); }
static void l_big_past_end(void) { big(WRAP / 8 - 1, (WRAP - WIN(1024)) / 8); }

/* a Mac's: Apple's partition map in the window, HFS+ in Apple's table */
static void l_classic_apm(void)
{
    classic();
    uint8_t *s = at(WIN(0));
    s[0] = 'E'; s[1] = 'R'; put16(s + 2, 0x1000);
    s = at(WIN(1));
    s[0] = 'P'; s[1] = 'M';
}

static void l_classic_hfs(void)
{
    classic();
    entry(0, 0, 0x80, 0xaf, W + 63, T - 64);
}

static void l_classic_gpt(void)
{
    classic();
    entry(WIN(0), 0, 0, 0xee, 1, T - 1);
    memcpy(at(WIN(1)), "EFI PART", 8);
}

/* the Video's and the photo's: Apple's firmware partition, then FAT32 */
static void apple_table(uint64_t total, unsigned int unit)
{
    const unsigned int per = unit / 512;
    const uint32_t first = 63, fw = 160587 / per, data = first + fw;
    const uint32_t count = total / per - data;
    clear(total, 512);
    entry(0, 0, 0, 0x00, first, fw);
    entry(0, 1, 0, 0x0b, data, count);
    struct fat32 f = geometry(unit, 32, data, count);
    put_fat32((uint64_t)data * per, &f);
}

static void l_video_512(void) { apple_table(VIDEO_TOTAL, 512); }
static void l_video_2048(void) { apple_table(VIDEO_TOTAL, 2048); }
static void l_photo_512(void) { apple_table(PHOTO_TOTAL, 512); }

/* apple_table()'s with its FSInfo zeroed, or its first signature wrong */
static uint8_t *apple_fsinfo(uint64_t total, unsigned int unit)
{
    const unsigned int per = unit / 512;
    apple_table(total, unit);
    return at((uint64_t)(63 + 160587 / per) * per + per);
}

static void l_video_512_fsinfo0(void) { memset(apple_fsinfo(VIDEO_TOTAL, 512), 0, 512); }
static void l_video_2048_fsinfo0(void) { memset(apple_fsinfo(VIDEO_TOTAL, 2048), 0, 512); }
static void l_video_512_fsinfo_bad(void) { apple_fsinfo(VIDEO_TOTAL, 512)[0] ^= 1; }

/* a drive of 4096-byte logical sectors: a table at 0, FAT32 at 256 */
static void l_log4096_part(void)
{
    clear(CLASSIC_TOTAL, 4096);
    const uint32_t count = CLASSIC_TOTAL / 8 - 256;
    entry(0, 0, 0x80, 0x0c, 256, count);
    struct fat32 f = geometry(4096, 32, 256, count);
    put_fat32(256 * 8, &f);
}

#ifdef MOUNT_CLASSIC
static void l_log4096_empty(void) { clear(CLASSIC_TOTAL, 4096); }
#endif

static void superfloppy(unsigned int bytes)
{
    clear(VIDEO_TOTAL, 512);
    struct fat32 f = geometry(bytes, 32, 0, VIDEO_TOTAL / (bytes / 512));
    put_fat32(0, &f);
}

static void l_floppy_512(void) { superfloppy(512); }
static void l_floppy_4096(void) { superfloppy(4096); }

/* GPT, its data partition at 2048 */
static void l_gpt(void)
{
    static const uint8_t data_guid[16] = {
        0xa2, 0xa0, 0xd0, 0xeb, 0xe5, 0xb9, 0x33, 0x44,
        0x87, 0xc0, 0x68, 0xb6, 0xb7, 0x26, 0x99, 0xc7 };
    clear(VIDEO_TOTAL, 512);
    entry(0, 0, 0, 0xee, 1, VIDEO_TOTAL - 1);
    uint8_t *h = at(1);
    memcpy(h, "EFI PART", 8);
    put32(h + 8, 0x00010000);
    put32(h + 12, 0x5c);
    put32(h + 24, 1);
    put32(h + 72, 2);
    put32(h + 80, 128);
    put32(h + 84, 128);
    uint8_t *e = at(2);
    memcpy(e, data_guid, 16);
    put32(e + 32, 2048);
    put32(e + 40, VIDEO_TOTAL - 34);
    struct fat32 f = geometry(512, 32, 2048, VIDEO_TOTAL - 34 - 2048 + 1);
    put_fat32(2048, &f);
}

/* a Mac's Video: Apple's partition map, no MBR */
static void l_apm(void)
{
    clear(VIDEO_TOTAL, 512);
    uint8_t *s = at(0);
    s[0] = 'E'; s[1] = 'R'; put16(s + 2, 2048);
    s = at(4);
    s[0] = 'P'; s[1] = 'M';
}

static void l_empty(void) { clear(VIDEO_TOTAL, 512); }

static const struct layout
{
    const char *name;
    void (*build)(void);
    int today;          /* where ref mounts it */
    bool classic_only;  /* a drive the Video and the photo refuse */
} layouts[] =
{
    { "video-512",          l_video_512,        TODAY_C|TODAY_V|TODAY_P, false },
    { "video-2048",         l_video_2048,       TODAY_C|TODAY_V,         false },
    { "photo-512",          l_photo_512,        TODAY_C|TODAY_V|TODAY_P, false },
    { "video-512-fsinfo0",  l_video_512_fsinfo0, TODAY_C|TODAY_V|TODAY_P, false },
    { "video-2048-fsinfo0", l_video_2048_fsinfo0, TODAY_C|TODAY_V,       false },
    { "video-512-fsinfo-bad", l_video_512_fsinfo_bad, 0,                 false },
    { "superfloppy-512",    l_floppy_512,       TODAY_C|TODAY_V|TODAY_P, false },
    { "superfloppy-4096",   l_floppy_4096,      TODAY_C|TODAY_V|TODAY_P, false },
    { "gpt",                l_gpt,              TODAY_C|TODAY_V|TODAY_P, false },
    { "apm",                l_apm,              0,                       false },
    { "empty",              l_empty,            0,                       false },
    { "window63-entry2",    l_window63_e2,      TODAY_C,                 false },
    { "window63-entry1",    l_window63_e1,      TODAY_C,                 false },
    { "window63-fat512",    l_window63_512,     TODAY_C,                 false },
    { "window63+nested",    l_window63_nested,  TODAY_C,                 false },
    { "window63-lost",      l_window63_lost,    0,                       false },
    { "nest-1024",          l_nest_1024,        0,                       false },
    { "nest-256",           l_nest_256,         0,                       false },
    { "nest-2",             l_nest_2,           0,                       false },
    { "nest-1",             l_nest_1,           0,                       false },
    { "nest-256-boot-0c",   l_nest_boot_0c,     0,                       false },
    { "at-start",           l_at_start,         0,                       false },
    { "displaced-256",      l_disp_256,         0,                       false },
    { "displaced-0",        l_disp_0,           0,                       false },
    { "displaced-phys",     l_disp_phys,        0,                       false },
    { "displaced-6",        l_disp_6,           0,                       false },
    { "displaced-differs",  l_disp_differs,     0,                       false },
    { "displaced-unsigned", l_disp_unsigned,    0,                       false },
    { "displaced-no-copy",  l_disp_no_copy,     0,                       false },
    { "displaced-copy-far", l_disp_copy_far,    0,                       false },
    { "displaced-data-used",l_disp_data_used,   0,                       false },
    { "displaced-start-used",l_disp_start_used, 0,                       false },
    { "displaced-start-signed",l_disp_start_signed, 0,                   false },
    { "fat-least",          l_fat_least,        0,                       false },
    { "fat-least-1",        l_fat_least_1,      0,                       false },
    { "wrap-relative",      l_wrap_relative,    0,                       false },
    { "wrap-count",         l_wrap_count,       0,                       false },
    { "wrap-displaced",     l_wrap_displaced,   0,                       false },
    { "wrap-fat",           l_wrap_fat,         0,                       false },
    { "wrap-fw",            l_wrap_fw,          0,                       false },
    { "wrap-fw-high",       l_wrap_fw_high,     0,                       false },
    { "wrap-data",          l_wrap_data,        0,                       false },
    { "wrap-data-units",    l_wrap_data_units,  0,                       false },
    { "big",                l_big,              0,                       false },
    { "big-data-past",      l_big_data_past,    0,                       false },
    { "big-to-end",         l_big_to_end,       0,                       false },
    { "big-past-end",       l_big_past_end,     0,                       false },
    { "bpb-hidden",         l_b_hidden,         0,                       false },
    { "bpb-total",          l_b_total,          0,                       false },
    { "bpb-bytes512",       l_b_bytes512,       0,                       false },
    { "bpb-cluster3",       l_b_cluster3,       0,                       false },
    { "bpb-fats3",          l_b_fats3,          0,                       false },
    { "bpb-fats0",          l_b_fats0,          0,                       false },
    { "bpb-fat-short",      l_b_fat_short,      0,                       false },
    { "bpb-fat0",           l_b_fat0,           0,                       false },
    { "bpb-reserved0",      l_b_reserved0,      0,                       false },
    { "bpb-root0",          l_b_root0,          0,                       false },
    { "bpb-root-far",       l_b_root_far,       0,                       false },
    { "bpb-rootents",       l_b_rootents,       0,                       false },
    { "bpb-totsec16",       l_b_totsec16,       0,                       false },
    { "bpb-fatsz16",        l_b_fatsz16,        0,                       false },
    { "bpb-fsver",          l_b_fsver,          0,                       false },
    { "bpb-unsigned",       l_b_unsigned,       0,                       false },
    { "fsinfo-zeroed",      l_fsinfo_zeroed,    0,                       false },
    { "fsinfo-bad",         l_b_fsinfo_bad,     0,                       false },
    { "fsinfo-trail-only",  l_b_fsinfo_trail,   0,                       false },
    { "fsinfo-at-0",        l_b_fsinfo_at0,     0,                       false },
    { "fsinfo-at-fat",      l_b_fsinfo_at_fat,  0,                       false },
    { "bpb-small",          l_b_small,          0,                       false },
    { "inner-two",          l_inner_two,        0,                       false },
    { "inner-gpt",          l_inner_gpt,        0,                       false },
    { "inner-ntfs",         l_inner_ntfs,       0,                       false },
    { "inner-at-0",         l_inner_zero,       0,                       false },
    { "inner-flag",         l_inner_flag,       0,                       false },
    { "inner-past-end",     l_inner_past,       0,                       false },
    { "outer-no-3f",        l_outer_no3f,       0,                       false },
    { "outer-extra",        l_outer_extra,      0,                       false },
    { "outer-two-3f",       l_outer_two3f,      0,                       false },
    { "outer-ntfs",         l_outer_ntfs,       0,                       false },
    { "outer-flag",         l_outer_flag,       0,                       false },
    { "outer-overlap",      l_outer_overlap,    0,                       false },
    { "outer-past-end",     l_outer_past,       0,                       false },
    { "outer-gpt",          l_outer_gpt,        0,                       false },
    { "outer-at-0",         l_outer_at0,        0,                       false },
    { "unstable-bpb",       l_unstable_bpb,     0,                       false },
    { "unstable-mbr",       l_unstable_mbr,     0,                       false },
    { "unstable-window",    l_unstable_window,  0,                       false },
    { "fail-window",        l_fail_window,      0,                       false },
    { "fail-bpb",           l_fail_bpb,         0,                       false },
    { "fail-fsinfo",        l_fail_fsinfo,      0,                       false },
    { "ambiguous-units",    l_ambiguous,        0,                       false },
    { "ambiguous-small",    l_ambiguous_small,  0,                       false },
    { "log-sector-4096",    l_log4096,          0,                       true  },
    { "log-4096-part",      l_log4096_part,     TODAY_C,                 true  },
    { "classic-apm",        l_classic_apm,      0,                       false },
    { "classic-hfs",        l_classic_hfs,      0,                       false },
    { "classic-gpt",        l_classic_gpt,      0,                       false },
};
#define NLAYOUTS ((int)(sizeof layouts / sizeof layouts[0]))

/* ---- a run and its result --------------------------------------------- */

struct result
{
    int mounted, mult, phys_mult, onmounts, dc_out, dc_max;
    struct partinfo part[MAX_PARTITIONS_PER_DRIVE];
    struct volumeinfo vol[NUM_VOLUMES];
    struct fatvol fat[NUM_VOLUMES];
    unsigned int reads;
    uint64_t trace;
};

/* disk_mount_all(), from disk.c's state at boot, or with reset false as the
   mount before left it, as after USB */
static void run_from(const struct mount_impl *m, struct result *r, bool reset)
{
    memset(r, 0, sizeof *r);
    memset(unstable_reads, 0, sizeof unstable_reads);
    reads = 0;
    trace = 0xcbf29ce484222325ull;
    phys_mult = -1;
    onmounts = dc_out = dc_max = 0;
    fat_init();
    if (reset)
        m->reset();

    r->mounted = m->mount_all();
    r->mult = m->multiplier();
    r->phys_mult = phys_mult;
    r->onmounts = onmounts;
    r->dc_out = dc_out;
    r->dc_max = dc_max;
    for (int i = 0; i < MAX_PARTITIONS_PER_DRIVE; i++)
    {
        struct partinfo p;
        memset(&p, 0, sizeof p);
        m->partinfo(i, &p);
        r->part[i].start = p.start;
        r->part[i].size = p.size;
        r->part[i].type = p.type;
    }
    for (int v = 0; v < NUM_VOLUMES; v++)
    {
        r->vol[v] = m->volumes[v];
        r->fat[v] = fatv[v];
    }
    r->reads = reads;
    r->trace = trace;
}

static void run(const struct mount_impl *m, struct result *r)
{
    run_from(m, r, true);
}

/* the same but for the reads, or with them */
static bool same(const struct result *a, const struct result *b, bool reads_too)
{
    if (a->mounted != b->mounted || a->mult != b->mult
        || a->phys_mult != b->phys_mult || a->onmounts != b->onmounts
        || a->dc_out != b->dc_out)
        return false;
    for (int i = 0; i < MAX_PARTITIONS_PER_DRIVE; i++)
        if (a->part[i].start != b->part[i].start
            || a->part[i].size != b->part[i].size
            || a->part[i].type != b->part[i].type)
            return false;
    for (int v = 0; v < NUM_VOLUMES; v++)
        if (a->vol[v].drive != b->vol[v].drive
            || a->vol[v].partition != b->vol[v].partition
            || a->fat[v].mounted != b->fat[v].mounted
            || (a->fat[v].mounted && (a->fat[v].start != b->fat[v].start
                                      || a->fat[v].bytes != b->fat[v].bytes)))
            return false;
    return !reads_too || (a->reads == b->reads && a->trace == b->trace
                          && a->dc_max == b->dc_max);
}

static void describe(const struct result *r, char *out, size_t size)
{
    int n = 0;
    if (!r->mounted)
        n = snprintf(out, size, "none");
    else
        for (int v = 0; v < NUM_VOLUMES && n < (int)size; v++)
            if (r->fat[v].mounted)
                n += snprintf(out + n, size - n, "%s%" PRIu32 " (%u B, part %d)",
                              n ? ", " : "", r->fat[v].start, r->fat[v].bytes,
                              r->vol[v].partition);
    if (n < (int)size)
        snprintf(out + n, size - n, "; x%d phys %d; %u reads",
                 r->mult, r->phys_mult, r->reads);
}

#ifdef MOUNT_CLASSIC
/* new's result where ref mounts nothing on the classic: the window's
   volume as expected (start 0: nothing), the rest as ref's */
static const char *check_window(const struct result *ref,
                                const struct result *new, uint64_t start,
                                uint64_t size)
{
    if (new->dc_out)
        return "a cache buffer kept";
    if (!size)
        return same(ref, new, false) ? NULL : "mounted, or changed state";
    if (new->mounted != 1 || new->onmounts != 1)
        return "not mounted once";
    if (!new->fat[0].mounted || new->fat[0].start != start
        || new->fat[0].bytes != 4096)
        return "volume 0 not at the window's volume";
    if (new->vol[0].drive != 0 || new->vol[0].partition != 0)
        return "volume 0 not on Apple's data slot";
    if (new->mult != 8 || new->phys_mult != 8)
        return "unit not 4096 bytes";
    if (new->part[0].start != start || new->part[0].size != size
        || new->part[0].type != ref->part[0].type)
        return "slot 0 not the volume";
    for (int i = 1; i < MAX_PARTITIONS_PER_DRIVE; i++)
        if (new->part[i].start != ref->part[i].start
            || new->part[i].size != ref->part[i].size
            || new->part[i].type != ref->part[i].type)
            return "another slot changed";
    for (int v = 1; v < NUM_VOLUMES; v++)
        if (new->fat[v].mounted || new->vol[v].drive != ref->vol[v].drive)
            return "another volume changed";
    return NULL;
}
#endif

/* ref and new over the image; NULL when new is right */
static const char *compare(const struct result *ref, const struct result *new,
                           uint64_t start, uint64_t size)
{
    if (ref->dc_out)
        return "ref kept a cache buffer";
    if (ref->mounted)
        return same(ref, new, true) ? NULL : "differs where ref mounts";
#ifdef MOUNT_CLASSIC
    return check_window(ref, new, start, size);
#else
    (void)start; (void)size;
    return same(ref, new, true) ? NULL : "differs";
#endif
}

#ifdef MOUNT_CLASSIC
/* new where ref mounts nothing on the classic, after random changes: one
   volume, as the window's search takes it, or ref's state */
static const char *check_random(const struct result *ref,
                                const struct result *new)
{
    if (new->dc_out)
        return "a cache buffer kept";
    if (!new->mounted)
        return same(ref, new, false) ? NULL : "changed state";
    const struct fatvol *f = &new->fat[0];
    const int slot = new->vol[0].partition;
    if (new->mounted != 1 || new->onmounts != 1 || !f->mounted
        || slot < 0 || slot >= MAX_PARTITIONS_PER_DRIVE)
        return "not one volume";
    if (new->mult < 1 || new->mult > 8 || (new->mult & (new->mult - 1))
        || new->phys_mult != new->mult
        || f->bytes != (unsigned int)new->mult * 512)
        return "unit and volume disagree";
    if (new->part[slot].start != f->start
        || new->part[slot].start + new->part[slot].size > img.total
        || new->part[slot].start + new->part[slot].size > UINT32_MAX)
        return "slot not the volume";
    for (int i = 0; i < MAX_PARTITIONS_PER_DRIVE; i++)
        if (i != slot && (new->part[i].start != ref->part[i].start
                          || new->part[i].size != ref->part[i].size
                          || new->part[i].type != ref->part[i].type))
            return "another slot changed";
    return NULL;
}
#endif

/* ---- random changes --------------------------------------------------- */

static uint64_t rng = 0x2545f4914f6cdd1dull;

static uint32_t rnd(uint32_t n)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (uint32_t)(rng >> 32) % n;
}

static void mutate(void)
{
    const int changes = 1 + rnd(4);
    for (int c = 0; c < changes && img.nblocks; c++)
    {
        struct block *b = &img.blocks[rnd(img.nblocks)];
        const uint32_t how = rnd(100);
        unsigned int pos;
        if (how < 45)
            pos = 0x1be + rnd(0x42);
        else if (how < 80)
            pos = rnd(90);
        else if (how < 92)
            pos = rnd(512);
        else if (how < 96)
        {
            memset(b->data, 0, sizeof b->data);
            continue;
        }
        else if (how < 98 && img.nfail < MAX_FAULTS)
        {
            img.fail[img.nfail++] = b->lba;
            continue;
        }
        else
        {
            if (img.nunstable < MAX_FAULTS)
                img.unstable[img.nunstable++] = b->lba;
            continue;
        }
        if (rnd(2))
            b->data[pos] ^= 1u << rnd(8);
        else
            b->data[pos] = rnd(256);
    }
}

/* ---- remounts --------------------------------------------------------- */

/* disk_mount_all() again without a boot between, as after a USB session in
   which the computer changed the disk: each step's image, sector 0's
   signature cleared if lost, mounted by ref and by new as the step before
   left them. Where sector 0 is signed, new must do what it does from boot,
   read for read; where it isn't, new must leave no partition and the unit
   1, where ref kept the step before's (counted, not a failure). */
struct step
{
    const char *name;
    void (*build)(void);
    bool lost;
};

static void build_step(const struct step *s)
{
    s->build();
    if (s->lost)
        at(0)[510] = 0;
}

static bool sector0_signed(void)
{
    const uint8_t *s = find(0);
    return s && s[510] == 0x55 && s[511] == 0xaa;
}

static bool no_partition(const struct result *r)
{
    for (int k = 0; k < MAX_PARTITIONS_PER_DRIVE; k++)
        if (r->part[k].type || r->part[k].start || r->part[k].size)
            return false;
    return true;
}

#define MAX_STEPS 8
static int remounts(const char *name, const struct step *steps, int n,
                    bool verbose, int *kept)
{
    struct result fresh[MAX_STEPS], ref, new;
    bool is_signed[MAX_STEPS];
    for (int i = 0; i < n; i++)
    {
        build_step(&steps[i]);
        is_signed[i] = sector0_signed();
        run(&new_impl, &fresh[i]);
    }

    int failed = 0;
    ref_impl.reset();
    new_impl.reset();
    for (int i = 0; i < n; i++)
    {
        build_step(&steps[i]);
        run_from(&ref_impl, &ref, false);
        run_from(&new_impl, &new, false);
        const char *bad = NULL;
        if (is_signed[i])
        {
            if (!same(&fresh[i], &new, true))
                bad = "differs from its mount from boot";
        }
        else
        {
            if (new.mounted || new.dc_out)
                bad = "mounted";
            else if (new.mult != 1)
                bad = "unit not 1";
            else if (!no_partition(&new))
                bad = "a partition left";
            *kept += ref.mult != 1 || !no_partition(&ref);
        }
        if (bad || verbose)
        {
            char a[200], b[200];
            describe(&ref, a, sizeof a);
            describe(&new, b, sizeof b);
            printf("  %s %d %-18s ref: %s%s\n  %*s new: %s%s%s\n", name, i,
                   steps[i].name, a,
                   !is_signed[i] && !no_partition(&ref) ? " (table kept)" : "",
                   (int)strlen(name) + 22, "", b, bad ? "  FAILED: " : "",
                   bad ? bad : "");
        }
        failed += bad != NULL;
    }
    return failed;
}

static int all_remounts(bool verbose)
{
#if defined(MOUNT_CLASSIC)
    static const struct step a[] = {
        { "nest-1024", l_nest_1024, false },
        { "nest-1024 unsigned", l_nest_1024, true },
        { "nest-1024", l_nest_1024, false } };
    static const struct step b[] = {
        { "window63-entry2", l_window63_e2, false },
        { "empty", l_empty, false },
        { "nest-256", l_nest_256, false },
        { "video-2048", l_video_2048, false } };
    static const struct step c[] = {
        { "log-4096-part", l_log4096_part, false },
        { "log-4096 unsigned", l_log4096_part, true },
        { "log-4096-part", l_log4096_part, false },
        { "log-4096-empty", l_log4096_empty, false },
        { "nest-1024", l_nest_1024, false },
        { "log-4096-part", l_log4096_part, false } };
#elif defined(MOUNT_VIDEO)
    static const struct step a[] = {
        { "video-2048", l_video_2048, false },
        { "video-2048 unsigned", l_video_2048, true },
        { "video-2048", l_video_2048, false } };
    static const struct step b[] = {
        { "video-2048", l_video_2048, false },
        { "empty", l_empty, false },
        { "video-512", l_video_512, false },
        { "apm", l_apm, false },
        { "gpt", l_gpt, false } };
    static const struct step c[] = {
        { "superfloppy-4096", l_floppy_4096, false },
        { "superfloppy unsigned", l_floppy_4096, true },
        { "video-2048", l_video_2048, false } };
#else
    static const struct step a[] = {
        { "photo-512", l_photo_512, false },
        { "photo-512 unsigned", l_photo_512, true },
        { "photo-512", l_photo_512, false } };
    static const struct step b[] = {
        { "gpt", l_gpt, false },
        { "empty", l_empty, false },
        { "photo-512", l_photo_512, false } };
    static const struct step c[] = {
        { "superfloppy-4096", l_floppy_4096, false },
        { "superfloppy unsigned", l_floppy_4096, true },
        { "photo-512", l_photo_512, false } };
#endif
    int failed = 0, kept = 0, steps = 0;
    failed += remounts("a", a, ARRAYLEN(a), verbose, &kept);
    failed += remounts("b", b, ARRAYLEN(b), verbose, &kept);
    failed += remounts("c", c, ARRAYLEN(c), verbose, &kept);
    steps = ARRAYLEN(a) + ARRAYLEN(b) + ARRAYLEN(c);
    printf("%s: remounts: %d steps, %d failed; ref kept the mount before's "
           "table or unit at %d unsigned steps\n", CONFIG_NAME, steps, failed,
           kept);
    return failed;
}

/* ---- the owner's blocks ----------------------------------------------- */

static int owner_blocks(const char *path)
{
    static const uint32_t numbers[4] = { 0, 49215, 49278, 50239 };
    static uint8_t data[4][4096];
    FILE *f = fopen(path, "rb");
    if (!f || fread(data, 1, sizeof data, f) != sizeof data)
    {
        fprintf(stderr, "test_mount: can't read 16384 bytes of %s\n", path);
        return 2;
    }
    fclose(f);

    clear(CLASSIC_TOTAL, 512);
    for (int k = 0; k < 4; k++)
        for (int i = 0; i < 8; i++)
        {
            static const uint8_t zero[512];
            if (memcmp(data[k] + i * 512, zero, 512))
                memcpy(at((uint64_t)numbers[k] * 8 + i), data[k] + i * 512, 512);
        }
    const uint8_t *bpb = data[3];
    const unsigned int fsinfo_at = le16(bpb + 48);
    printf("block 50239: %u bytes a sector, %u a cluster, %u reserved, "
           "%u FATs of %" PRIu32 ", hidden %" PRIu32 ", total %" PRIu32
           ", root %" PRIu32 ", FSInfo %u, backup %u\n",
           le16(bpb + 11), bpb[13], le16(bpb + 14), bpb[16], le32(bpb + 36),
           le32(bpb + 28), le32(bpb + 32), le32(bpb + 44), fsinfo_at,
           le16(bpb + 50));
    if (find(((uint64_t)50239 + fsinfo_at) * 8))
        printf("FSInfo there already\n");
    else
    {
        fsinfo(at(((uint64_t)50239 + fsinfo_at) * 8));
        printf("FSInfo added at block %u\n", 50239 + fsinfo_at);
    }
    for (int i = 0; i < 4; i++)
    {
        const uint8_t *p = data[0] + 0x1be + 16*i;
        printf("block 0 slot %d: type 0x%02x flag 0x%02x start %" PRIu32
               " size %" PRIu32 "\n", i, p[4], p[0], le32(p + 8), le32(p + 12));
    }

    struct result ref, new;
    char a[200], b[200];
    run(&ref_impl, &ref);
    run(&new_impl, &new);
    describe(&ref, a, sizeof a);
    describe(&new, b, sizeof b);
    printf("ref: %s\nnew: %s\n", a, b);
    const char *bad = compare(&ref, &new, (uint64_t)50239 * 8,
                              (uint64_t)le32(bpb + 32) * 8);
    printf("%s\n", bad ? bad : "as expected: new mounts block 50239");
    return bad ? 1 : 0;
}

/* ---- main ------------------------------------------------------------- */

int main(int argc, char **argv)
{
    const bool verbose = argc > 1 && !strcmp(argv[1], "-v");
    if (argc > 2 && !strcmp(argv[1], "--blocks"))
        return owner_blocks(argv[2]);

    int failed = 0, run_count = 0, alone = 0, random_failed = 0;
    for (int i = 0; i < NLAYOUTS; i++)
    {
        const struct layout *l = &layouts[i];
#ifndef MAX_VARIABLE_LOG_SECTOR
        if (l->classic_only)
            continue;
#endif
        struct result ref, new;
        char a[200], b[200];
        l->build();
        const uint64_t start = want.start, size = want.size;
        run(&ref_impl, &ref);
        run(&new_impl, &new);
        run_count++;

        const char *bad = compare(&ref, &new, start, size);
        if (!bad && !ref.mounted != !(l->today & CONFIG_BIT))
            bad = ref.mounted ? "ref mounts it" : "ref doesn't mount it";
        describe(&ref, a, sizeof a);
        describe(&new, b, sizeof b);
        if (bad || verbose || !same(&ref, &new, false))
            printf("  %-24s ref: %s\n  %-24s new: %s%s%s\n", l->name, a, "",
                   b, bad ? "  FAILED: " : "", bad ? bad : "");
        failed += bad != NULL;

        for (int k = 0; k < 400; k++)
        {
            l->build();
            mutate();
            run(&ref_impl, &ref);
            run(&new_impl, &new);
#ifdef MOUNT_CLASSIC
            if (!ref.dc_out && !ref.mounted)
                bad = check_random(&ref, &new);
            else
#endif
                bad = compare(&ref, &new, 0, 0);
            if (bad)
            {
                if (random_failed < 10)
                    printf("  %-24s random change %d: FAILED: %s\n",
                           l->name, k, bad);
                random_failed++;
            }
            alone += !ref.mounted && new.mounted;
        }
    }
    printf("%s: %d layouts, %d failed; random changes: %d, %d failed, "
           "%d mounted by new alone\n", CONFIG_NAME, run_count, failed,
           run_count * 400, random_failed, alone);
    const int remounts_failed = all_remounts(verbose);
    return failed || random_failed || remounts_failed;
}
