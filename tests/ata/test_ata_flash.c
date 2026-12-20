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
 * firmware/drivers/ata_flash.c's ata_identify_says_flash(), included here
 * for its model helpers, against ata_identify_isssd() as it was at BASE (ref/ata_ref.c), as the iPod Video and photo build it (an
 * unknown model isn't an adapter: they time the power-on) and as the classic
 * does (it is). Drives: the owner's, from the drive.txt RockWheel writes
 * (samples/), a user's adapter's words, and made-up ones after the stock
 * disks, CF cards and a microdrive. Each has what it was and what it is to
 * be on each; then random words, where a change from BASE must be one of
 * the rules that changed.
 *
 * Then ata_identify_says_disk(), and the time after power-on as the Video
 * and photo take it (ata_power_on_fastest(), ata_power_on_says_flash())
 * against ata.c's rule at TIME_BASE (ref/ata_ref.c): drives and the times
 * set in turn, as a read from power off and drive.txt at boot set them,
 * then random words and times. The 1.8" disks' models and the flash and
 * look-alike ones include PR #45's cases (Nick Andrade).
 *
 ****************************************************************************/
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MIN(a, b) ((a) < (b) ? (a) : (b))

static unsigned short *identify_now;
static unsigned short *ata_get_identify(void) { return identify_now; }

#include "ata_ref.c"
#include "ata_flash.c"

#define WORDS 256

static int failed, checks;

static void load(unsigned short *id, const char *name)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", SAMPLES, name);
    FILE *f = fopen(path, "r");
    if (!f)
    {
        printf("FAIL no sample %s\n", path);
        exit(1);
    }
    memset(id, 0, WORDS * sizeof(*id));
    char line[256];
    int seen = 0;
    while (fgets(line, sizeof(line), f))
    {
        unsigned w, v[8];
        if (sscanf(line, "w%3u: %x %x %x %x %x %x %x %x", &w, &v[0], &v[1],
                   &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) != 9
            || w % 8 || w >= WORDS)
            continue;
        for (int i = 0; i < 8; i++)
            id[w + i] = v[i];
        seen += 8;
    }
    fclose(f);
    if (seen != WORDS)
    {
        printf("FAIL sample %s: %d words\n", name, seen);
        exit(1);
    }
}

static void model(unsigned short *id, const char *s)
{
    char m[40];
    memset(m, ' ', sizeof(m));
    memcpy(m, s, strlen(s) < sizeof(m) ? strlen(s) : sizeof(m));
    for (int i = 0; i < 20; i++)
        id[27 + i] = (unsigned char)m[2 * i] << 8 | (unsigned char)m[2 * i + 1];
}

/* s as the model's last letters */
static void model_at_end(unsigned short *id, const char *s)
{
    char m[41];
    snprintf(m, sizeof(m), "%40s", s);
    model(id, m);
}

/* a stock disk's words: the photo's Toshiba's, with its model */
static unsigned short disk[WORDS];

static void a_disk(unsigned short *id, const char *name)
{
    memcpy(id, disk, sizeof(disk));
    model(id, name);
}

/* a CF card: the signature, CFA in a valid word 83, power level 0 */
static void a_cf_card(unsigned short *id, const char *name)
{
    memset(id, 0, WORDS * sizeof(*id));
    id[0] = 0x848a;
    id[83] = 0x4004;
    model(id, name);
}

struct result { int ref, video, classic; };

static struct result ask(unsigned short *id)
{
    identify_now = id;
    struct result r;
    r.ref = ref_ata_identify_isssd() != 0;
    r.video = ata_identify_says_flash(id, 0) != 0;
    r.classic = ata_identify_says_flash(id, 1) != 0;
    return r;
}

static void expect(const char *name, unsigned short *id, int ref, int video,
                   int classic, const char *why)
{
    const struct result r = ask(id);
    checks++;
    const int ok = r.ref == ref && r.video == video && r.classic == classic;
    if (!ok)
        failed++;
    printf("%s %-44s %-5s %-5s %-5s %s\n", ok ? "  " : "FAIL", name,
           r.ref ? "flash" : "disk", r.video ? "flash" : "disk",
           r.classic ? "flash" : "disk", why);
    if (!ok)
        printf("     expected      %d %d %d\n", ref, video, classic);
}

static unsigned long long seed = 0x0123456789abcdefULL;
static unsigned rnd(void)
{
    seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
    return seed >> 33;
}

static unsigned short pick(const unsigned short *v, int n)
{
    return v[rnd() % n];
}

/* words of the kinds the rules look at, a model among these */
static void random_words(unsigned short *id)
{
    static const unsigned short w0s[] = { 0, 0x0040, 0x045a, 0x848a, 0x844a,
                                          0x8000, 0xffff, 0x0c5a };
    static const unsigned short w83s[] = { 0, 0x0004, 0x4004, 0x8004, 0xc004,
                                           0x7404, 0x7d09, 0x5004, 0xffff,
                                           0x4000 };
    static const unsigned short w160s[] = { 0, 0x8000, 0x81f4, 0x0064, 0xffff };
    static const unsigned short w163s[] = { 0, 0, 0, 0x0012, 0x0092 };
    static const unsigned short w168s[] = { 0, 0, 0, 0x0003, 0x0005, 0x0006,
                                            0x0007, 0xfff5 };
    static const unsigned short w169s[] = { 0, 0, 0, 0x0001, 0xfffe };
    static const unsigned short w217s[] = { 0, 0, 0x0001, 0x0100, 0x0400,
                                            0x0401, 0x0e10, 0x1194, 0xfffe,
                                            0xffff, 0x0002 };
    static const char *const models[] = {
        "TOSHIBA MK3008GAL", "MK1634GAL", "SAMSUNG HS12YHA", "HS081HA",
        "HTC426040G9AT00", "iFlash-Platform iPod Adapters", "JINZHE 256GB",
        "SD CF ADAPTER", "", "HMS360404D5CF00", "X iFlash", "MKZ", "HSX1",
    };
    memset(id, 0, WORDS * sizeof(*id));
    id[0] = pick(w0s, sizeof(w0s) / sizeof(*w0s));
    id[83] = pick(w83s, sizeof(w83s) / sizeof(*w83s));
    id[160] = pick(w160s, sizeof(w160s) / sizeof(*w160s));
    id[163] = pick(w163s, sizeof(w163s) / sizeof(*w163s));
    id[168] = pick(w168s, sizeof(w168s) / sizeof(*w168s));
    id[169] = pick(w169s, sizeof(w169s) / sizeof(*w169s));
    id[217] = pick(w217s, sizeof(w217s) / sizeof(*w217s));
    model(id, models[rnd() % (sizeof(models) / sizeof(*models))]);
    if (rnd() % 8 == 0)
        id[27 + rnd() % 20] = rnd() & 0xffff;
}

static int disk_failed, disk_checks;

static void expect_disk(const char *name, unsigned short *id, int disk,
                        const char *why)
{
    const int r = ata_identify_says_disk(id) != 0;
    disk_checks++;
    if (r != disk)
        disk_failed++;
    printf("%s %-44s %-8s %s\n", r == disk ? "  " : "FAIL", name,
           r ? "a disk" : "-", why);
}

/* what the words say of a disk: the speed, a microdrive by 160, the model */
static int check_disk_words(void)
{
    static unsigned short id[WORDS];
    printf("\n   drive                                        "
           "its words say\n");

    /* the disks Apple fitted, and Hitachi's 1.8" ones: PR #45's cases
       first; a_disk() gives the photo's Toshiba's words, 217 0 */
    static const char *const disks[] = {
        "TOSHIBA MK8010GAH", "TOSHIBA MK3008GAL", "TOSHIBA MK6008GAH",
        "TOSHIBA MK2004GAL", "HTC426040G5CE00", "SAMSUNG HS081HA",
        "TOSHIBA MK3006GAL", "TOSHIBA MK1634GAL", "MK8022GAA",
        "SAMSUNG HS12YHA", "HS161JQ", "HITACHI HTC426060G9AT00",
        "HTS541612J9SA00",
    };
    for (unsigned i = 0; i < sizeof(disks) / sizeof(*disks); i++)
    {
        char name[64];
        snprintf(name, sizeof(name), "model: %s", disks[i]);
        a_disk(id, disks[i]);
        expect_disk(name, id, 1, "a 1.8\" disk's model");
    }
    load(id, "photo-toshiba-mk3006gal.txt");
    expect_disk("owner's photo: TOSHIBA MK3006GAL (drive.txt)", id, 1,
                "its model");

    /* flash, and models only like a disk's */
    static const struct { const char *model, *why; } others[] = {
        { "iFlash-Quad", "flash" },
        { "SDCFXS-128G", "flash" },
        { "TOSHIBA THNCF8G", "a make alone: Toshiba's CF card" },
        { "SAMSUNG MZMPA032HMCD", "a make alone: Samsung's SSD" },
        { "HITACHI XX", "a make alone" },
        { "TOSHIBA MK", "MK and no digit" },
        { "MKX008GAL", "MK and no digit" },
        { "XMK3008GAL", "MK not at a word's start" },
        { "HSX1", "HS and no digit" },
        { "toshiba mk3008gal", "lower case" },
        { "SD-CF ADAPTER V2", "no make" },
        { "", "no model" },
    };
    for (unsigned i = 0; i < sizeof(others) / sizeof(*others); i++)
    {
        char name[64];
        snprintf(name, sizeof(name), "model: \"%s\"", others[i].model);
        a_disk(id, others[i].model);
        expect_disk(name, id, 0, others[i].why);
    }
    load(id, "video-iflash.txt");
    expect_disk("owner's Video: iFlash (drive.txt)", id, 0, "flash");
    load(id, "photo-iflash.txt");
    expect_disk("owner's photo: iFlash (drive.txt)", id, 0, "flash");

    a_disk(id, "ACME 1.8 HDD 120");
    id[217] = 0x0e10;
    expect_disk("no make, 217 a speed (3600)", id, 1, "the speed");
    id[217] = 0x0401;
    expect_disk("no make, 217 0x0401", id, 1, "the slowest speed");
    id[217] = 0xfffe;
    expect_disk("no make, 217 0xfffe", id, 1, "the fastest speed");
    id[217] = 0x0400;
    expect_disk("no make, 217 0x0400 (reserved)", id, 0, "no speed");
    id[217] = 0xffff;
    expect_disk("no make, 217 0xffff (reserved)", id, 0, "no speed");
    id[217] = 0x0001;
    expect_disk("no make, 217 solid state", id, 0, "no speed");

    a_cf_card(id, "HMS360404D5CF00");
    id[83] = 0x5004; id[160] = 0x81f4;
    expect_disk("microdrive: Hitachi HMS360404D5CF00", id, 1, "160 bit 15");
    a_cf_card(id, "ST1.3 Series ST640211CF");
    id[83] = 0x500c; id[160] = 0x8190;
    expect_disk("microdrive: Seagate ST640211CF", id, 1, "160 bit 15");
    a_cf_card(id, "SanDisk SDCFB-1024");
    expect_disk("CF card, power level 0", id, 0, "flash");

    printf("%d drives, %d failed\n", disk_checks, disk_failed);
    return disk_failed;
}

/* the time after power-on, by TIME_BASE's rule and by ata_flash.c's, each
   of times[] set in turn from none, as ata.c's ata_set_power_on_ms() */
struct timed { int base, now; unsigned base_ms, now_ms; };

static struct timed time_rule(unsigned short *id, const int *times, int n)
{
    struct timed t;
    identify_now = id;
    ref_power_on_ms = 0;
    unsigned fastest = 0;
    for (int i = 0; i < n; i++)
    {
        ref_ata_set_power_on_ms(times[i]);
        fastest = ata_power_on_fastest(fastest, times[i]);
    }
    t.base = ref_ata_flash_by_power_on();
    t.base_ms = ref_power_on_ms;
    t.now = ata_power_on_says_flash(id, fastest) != 0;
    t.now_ms = fastest;
    return t;
}

static int timed_failed, timed_checks;

#define TIMES(...) (const int[]){ __VA_ARGS__ }, \
    (int)(sizeof((const int[]){ __VA_ARGS__ }) / sizeof(int))

static void expect_timed(const char *name, unsigned short *id,
                         const int *times, int n, int base, int now,
                         unsigned now_ms, const char *why)
{
    const struct timed t = time_rule(id, times, n);
    timed_checks++;
    const int ok = t.base == base && t.now == now && t.now_ms == now_ms;
    if (!ok)
        timed_failed++;
    char seq[64];
    int len = 0;
    seq[0] = '\0';
    for (int i = 0; i < n && len < (int)sizeof(seq) - 8; i++)
        len += snprintf(seq + len, sizeof(seq) - len, "%s%d", i ? "," : "",
                        times[i]);
    printf("%s %-40s %-13s %5u %-5s %5u %-5s %s\n", ok ? "  " : "FAIL", name,
           seq, t.base_ms, t.base ? "flash" : "disk", t.now_ms,
           t.now ? "flash" : "disk", why);
    if (!ok)
        printf("     expected %d %d %u\n", base, now, now_ms);
}

/* drives and their times: after power off, and drive.txt's at boot */
static int check_power_on(void)
{
    static unsigned short id[WORDS];
    const int least = ATA_POWER_ON_LEAST_MS;
    printf("\n   drive                                    times (ms)    "
           "TIME_BASE     now\n");

    a_disk(id, "TOSHIBA MK8010GAH");
    expect_timed("5.5G's MK8010GAH: drive.txt's 280", id, TIMES(280), 1, 0,
                 0, "changed: the model, and 280 not kept");
    expect_timed("MK8010GAH: 280, then from power off", id,
                 TIMES(280, 2100), 1, 0, 2100,
                 "changed: the model; 2100 kept");
    expect_timed("MK8010GAH: 700", id, TIMES(700), 1, 0, 700,
                 "changed: the model");
    expect_timed("MK8010GAH: from power off", id, TIMES(2100), 0, 0, 2100,
                 "a disk");
    load(id, "photo-toshiba-mk3006gal.txt");
    expect_timed("owner's photo: MK3006GAL (drive.txt)", id, TIMES(2110), 0,
                 0, 2110, "a disk");
    expect_timed("owner's photo: MK3006GAL, quick", id, TIMES(450), 1, 0,
                 450, "changed: the model");

    /* flash that says so only by its time: a model of no make */
    a_disk(id, "SD-CF ADAPTER V2");
    expect_timed("adapter: from power off (iFlash's best)", id, TIMES(460),
                 1, 1, 460, "flash by its time, as before");
    expect_timed("adapter: from power off (a user's)", id, TIMES(670), 1, 1,
                 670, "as before");
    expect_timed("adapter: 280", id, TIMES(280), 1, 0, 0,
                 "changed: 280 not kept");
    expect_timed("adapter: drive.txt's 280, then 460", id, TIMES(280, 460),
                 1, 1, 460, "460 kept, not 280");
    expect_timed("adapter: 460, then 280", id, TIMES(460, 280), 1, 1, 460,
                 "280 not kept");
    expect_timed("adapter: 670, then 460", id, TIMES(670, 460), 1, 1, 460,
                 "the faster kept");
    expect_timed("adapter: 460, then 670", id, TIMES(460, 670), 1, 1, 460,
                 "the faster kept");
    expect_timed("adapter: just under the least", id, TIMES(least - 1), 1,
                 0, 0, "changed: not kept");
    expect_timed("adapter: the least", id, TIMES(least), 1, 1,
                 (unsigned)least, "kept");
    expect_timed("adapter: 999", id, TIMES(999), 1, 1, 999, "flash");
    expect_timed("adapter: 1000", id, TIMES(1000), 0, 0, 1000, "a disk");
    expect_timed("adapter: no time", id, TIMES(0), 0, 0, 0, "none");
    expect_timed("adapter: a time below 0", id, TIMES(-5), 0, 0, 0, "none");
    expect_timed("adapter: 70000", id, TIMES(70000), 0, 0, 0xffff,
                 "at most 0xffff");
    expect_timed("adapter: 70000, then 65535", id, TIMES(70000, 65535), 0,
                 0, 0xffff, "the same");

    /* a make alone isn't a disk's model */
    a_disk(id, "TOSHIBA THNCF8G");
    expect_timed("TOSHIBA THNCF8G (CF card's model)", id, TIMES(460), 1, 1,
                 460, "flash by its time, as before");
    a_disk(id, "SAMSUNG MZMPA032HMCD");
    expect_timed("SAMSUNG MZMPA032HMCD (SSD's model)", id, TIMES(460), 1, 1,
                 460, "flash by its time, as before");

    a_cf_card(id, "HMS360404D5CF00");
    id[83] = 0x5004; id[160] = 0x81f4;
    expect_timed("microdrive: HMS360404D5CF00", id, TIMES(900), 1, 0, 900,
                 "changed: 160 bit 15");
    a_disk(id, "ACME 1.8 HDD 120");
    id[217] = 0x0e10;
    expect_timed("disk of no make that gives its speed", id, TIMES(300), 0,
                 0, 0, "a disk, as before");
    expect_timed("... its speed, from power off", id, TIMES(1500), 0, 0,
                 1500, "a disk, as before");
    /* by its words: flash first (ata_disk_isssd()), the time not asked */
    load(id, "video-iflash.txt");
    expect_timed("owner's Video: iFlash (drive.txt)", id, TIMES(460), 1, 1,
                 460, "flash by its words too");

    printf("%d drives, %d failed\n", timed_checks, timed_failed);
    return timed_failed;
}

/* random words and times: the kept time is the fastest a power-on can give,
   and a change from TIME_BASE is the words saying a disk or a time not
   kept, never flash where it wasn't */
static long check_power_on_random(void)
{
    static unsigned short id[WORDS];
    static const int picks[] = { 0, -1, 10, 260, 270, 280, 290, 370, 379,
                                 380, 381, 400, 460, 670, 999, 1000, 1001,
                                 1500, 2110, 65535, 65536, 70000 };
    long bad_rounds = 0;
    const long rounds = 1000000;
    for (long n = 0; n < rounds; n++)
    {
        random_words(id);
        int times[4];
        const int count = rnd() % 5;
        for (int i = 0; i < count; i++)
            times[i] = rnd() % 2
                ? picks[rnd() % (sizeof(picks) / sizeof(*picks))]
                : (int)(rnd() % 3000);
        const struct timed t = time_rule(id, times, count);

        unsigned least_kept = 0, any_kept = 0;
        for (int i = 0; i < count; i++)
        {
            const unsigned ms = MIN((unsigned)times[i], 0xffffu);
            if (times[i] >= ATA_POWER_ON_LEAST_MS
                && (!least_kept || ms < least_kept))
                least_kept = ms;
            if (times[i] > 0 && (!any_kept || ms < any_kept))
                any_kept = ms;
        }
        const int disk = ata_identify_says_disk(id) != 0;
        int bad = 0;
        if (t.now_ms != least_kept || t.base_ms != any_kept)
            bad = 1;
        else if (t.now && !t.base)
            bad = 2;
        else if (t.now != t.base && !disk && t.now_ms == t.base_ms)
            bad = 3;
        else if (t.now && disk)
            bad = 4;
        if (bad && bad_rounds++ < 10)
            printf("FAIL random time %d: w160 %04x w217 %04x, %d times, "
                   "kept %u %u: %d %d\n", bad, id[160], id[217], count,
                   t.base_ms, t.now_ms, t.base, t.now);
    }
    printf("random words and times: %ld, %ld failed\n", rounds, bad_rounds);
    return bad_rounds;
}

int main(void)
{
    static unsigned short id[WORDS];
    load(disk, "photo-toshiba-mk3006gal.txt");

    printf("   drive                                        BASE  "
           "Video classic  (Video/photo: their power-on timing unchanged)\n");

    load(id, "video-iflash.txt");
    expect("owner's Video: iFlash (drive.txt)", id, 1, 1, 1,
           "163, 83 (valid), model");
    load(id, "photo-iflash.txt");
    expect("owner's photo: iFlash (drive.txt)", id, 1, 1, 1,
           "163, 83 (valid), model");
    load(id, "photo-toshiba-mk3006gal.txt");
    expect("owner's photo: TOSHIBA MK3006GAL (drive.txt)", id, 0, 0, 0,
           "a stock disk");

    /* a user's adapter for an mSATA card, from the drive.txt it sent */
    memset(id, 0, sizeof(id));
    id[0] = 0x0040; id[83] = 0x7509; id[168] = 0x0007; id[169] = 0x0001;
    id[217] = 0x0001;
    model(id, "JINZHE 256GB");
    expect("a user's JINZHE 256GB (its drive.txt's words)", id, 1, 1, 1,
           "217, 168, TRIM");

    /* the owner's classic: an iFlash too; no drive.txt there (drive_info.c
       is built only where the power-on is timed). Its words as the Video's */
    load(id, "video-iflash.txt");
    expect("owner's classic: iFlash uDUAL, as the Video's", id, 1, 1, 1,
           "163, 83 (valid), model");

    static const char *const disks[] = {
        "TOSHIBA MK3008GAL", "TOSHIBA MK6008GAH", "TOSHIBA MK8010GAH",
        "TOSHIBA MK3006GAL", "TOSHIBA MK6006GAH", "TOSHIBA MK1634GAL",
        "TOSHIBA MK1626GCB", "TOSHIBA MK2431GAH", "MK8022GAA",
        "SAMSUNG HS081HA", "SAMSUNG HS12YHA", "HS161JQ", "HS12YHA",
        "HITACHI HTC426040G9AT00", "HTC426060G9AT00", "HTS541612J9SA00",
    };
    for (unsigned i = 0; i < sizeof(disks) / sizeof(*disks); i++)
    {
        char name[64];
        snprintf(name, sizeof(name), "disk: %s", disks[i]);
        a_disk(id, disks[i]);
        expect(name, id, 0, 0, 0, "a stock or 1.8\" disk's model");
    }

    a_cf_card(id, "SanDisk SDCFX-016G");
    id[163] = 0x0092;
    expect("CF card, CFA and advanced timing", id, 1, 1, 1, "163, 83");
    a_cf_card(id, "SanDisk SDCFB-1024");
    expect("CF card, CFA, no advanced timing", id, 1, 1, 1, "83 (valid)");
    a_cf_card(id, "CF CARD 4GB");
    id[83] = 0;
    expect("CF card, the signature alone", id, 0, 1, 1,
           "changed: the CF signature");
    a_cf_card(id, "CF CARD 4GB");
    id[0] = 0x844a; id[83] = 0;
    expect("CF card, 0x844a alone", id, 0, 1, 1,
           "changed: the CF signature");
    a_cf_card(id, "CF CARD 4GB");
    id[83] = 0; id[160] = 0x8064;
    expect("CF card, the signature, power level 1", id, 0, 0, 0,
           "taken for a microdrive, as before");

    /* microdrives: CF's signature and CFA, CF+ power level 1 */
    a_cf_card(id, "HMS360404D5CF00");
    id[83] = 0x5004; id[160] = 0x81f4;
    expect("microdrive: Hitachi HMS360404D5CF00", id, 0, 0, 0,
           "160 bit 15: a disk");
    a_cf_card(id, "ST1.3 Series ST640211CF");
    id[83] = 0x500c; id[160] = 0x8190;
    expect("microdrive: Seagate ST640211CF", id, 0, 0, 0,
           "160 bit 15: a disk");

    a_disk(id, "SD CF ADAPTER");
    id[217] = 0x0100;
    expect("adapter: rate 0x0100 (byte-swapped)", id, 0, 1, 1,
           "changed: 217 swapped");
    a_disk(id, "iFlash-Solo");
    expect("iFlash: the model alone", id, 0, 1, 1, "changed: the model");
    a_disk(id, "SD-CF ADAPTER V2");
    expect("adapter of no make, nothing said", id, 0, 0, 1,
           "classic: unknown model");
    a_disk(id, "Generic SSD 128GB");
    expect("adapter of no make, nothing said (2)", id, 0, 0, 1,
           "classic: unknown model");
    a_disk(id, "ACME 1.8 HDD 120");
    id[217] = 0x0e10;
    expect("disk of no make that gives its speed", id, 0, 0, 0,
           "the speed vetoes the model");
    a_disk(id, "ACME 1.8 HDD 120");
    expect("disk of no make, no speed", id, 0, 0, 1,
           "classic: the accepted guess");
    a_disk(id, "TOSHIBA MK1634GAL");
    id[83] = 0x0004;
    expect("83 bit 2 with 15:14 = 00 (not valid)", id, 1, 0, 0,
           "changed: 83 not valid");
    a_disk(id, "TOSHIBA MK1634GAL");
    id[83] = 0x8004;
    expect("83 bit 2 with 15:14 = 10 (not valid)", id, 1, 0, 0,
           "changed: 83 not valid");
    a_disk(id, "TOSHIBA MK1634GAL");
    id[0] = 0x848a; id[217] = 0x0e10;
    expect("CF signature with a speed", id, 0, 0, 0, "the speed vetoes");
    a_disk(id, "SAMSUNG HS12YHA");
    id[217] = 0x0001;
    expect("a disk's model, 217 solid state", id, 1, 1, 1, "217 first");

    memset(id, 0, sizeof(id));
    expect("all words 0 (nothing read)", id, 0, 0, 0, "no model, no guess");
    memset(id, 0xff, sizeof(id));
    expect("all words 0xffff", id, 1, 1, 1, "163 > 0, as before");
    a_disk(id, "");
    expect("a disk's words, a blank model", id, 0, 0, 0, "no guess");
    a_disk(id, "MK3008GAL");
    id[27] = 0x01ff;
    expect("a model with unprintable letters", id, 0, 0, 0, "no guess");

    /* the model rules: where in the 40 letters, and words of them */
    a_disk(id, "THE iFlash");
    expect("model: iFlash after a word", id, 0, 1, 1, "changed: the model");
    a_disk(id, "");
    model_at_end(id, "iFlash");
    expect("model: iFlash at its end", id, 0, 1, 1, "changed: the model");
    model_at_end(id, "iFlas");
    expect("model: iFlas cut at its end", id, 0, 0, 1, "classic: unknown");
    a_disk(id, "XMK3008GAL");
    expect("model: MK not at a word's start", id, 0, 0, 1, "classic: unknown");
    a_disk(id, "MKX008GAL");
    expect("model: MK and no digit", id, 0, 0, 1, "classic: unknown");
    model_at_end(id, "MK30");
    expect("model: MK and a digit at its end", id, 0, 0, 0, "a disk");
    model_at_end(id, "MK");
    expect("model: MK, its last letters", id, 0, 0, 1, "classic: unknown");
    a_disk(id, "toshiba mk3008gal");
    expect("model: lower case", id, 0, 0, 1, "classic: unknown");

    printf("%d drives, %d failed\n", checks, failed);

    /* random words: every change from BASE is one of the changed rules */
    long random_failed = 0;
    const long rounds = 2000000;
    for (long n = 0; n < rounds; n++)
    {
        random_words(id);

        const struct result r = ask(id);
        const int speed = id[217] >= 0x0401 && id[217] <= 0xfffe;
        const int pl1 = id[160] & 0x8000;
        const int cfa_invalid = (id[83] & 0x0004) && (id[83] & 0xc000) != 0x4000;
        const int added = id[217] == 0x0100
            || ((id[0] == 0x848a || id[0] == 0x844a) && !pl1 && !speed)
            || ata_id_model_has(id, "iFlash");
        int bad = 0;
        /* the Video's and photo's: flash only by a new rule, a disk only
           by word 83 not being valid */
        if (r.video && !r.ref && !added)
            bad = 1;
        if (!r.video && r.ref && !(cfa_invalid && !pl1))
            bad = 2;
        /* the classic's: the Video's, and the guess for an unknown model */
        if (r.classic < r.video)
            bad = 3;
        if (r.classic != r.video
            && (speed || pl1 || ata_id_hard_disk_model(id)
                || !ata_id_model_readable(id)))
            bad = 4;
        if (bad && random_failed++ < 10)
            printf("FAIL random %d: w0 %04x w83 %04x w160 %04x w163 %04x "
                   "w168 %04x w169 %04x w217 %04x: %d %d %d\n", bad, id[0],
                   id[83], id[160], id[163], id[168], id[169], id[217],
                   r.ref, r.video, r.classic);
    }
    printf("random words: %ld, %ld failed\n", rounds, random_failed);

    const int disk_failed = check_disk_words();
    const int timed_failed = check_power_on();
    const long timed_random_failed = check_power_on_random();
    return failed || random_failed || disk_failed || timed_failed
        || timed_random_failed;
}
