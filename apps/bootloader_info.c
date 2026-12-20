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
#include "config.h"
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "disk.h"
#include "crc32.h"
#include "rbendian.h"
#include "core_alloc.h"
#include "file_write.h"
#include "health_log.h"
#include "norboot-target.h"
#include "bootloader_info.h"

#define INFO_FILE   ROCKBOX_DIR "/bootloader-info.txt"
#define INFO_MAX    256
/* The CRC-32 and version last found, and the image's they are: its
   header's data_sign and data_sz. NOTE_MAGIC, the sign, the size and the
   CRC little-endian, then the version in VERSION_MAX + 1 bytes, NUL-ended. */
#define NOTE_FILE   ROCKBOX_DIR "/bootloader-info.dat"
#define NOTE_MAGIC  "RWB1"
#define VERSION_MAX 32
#define NOTE_BYTES  (4 + SIGN_SZ + 4 + 4 + VERSION_MAX + 1)

struct image_note {
    uint8_t sign[SIGN_SZ];
    uint32_t size;
    uint32_t crc;
    char version[VERSION_MAX + 1];
};

/* "*PANIC* (<version>)" and its NUL, as panic.c makes it: the first whole
   one in the data, as tools' c4_expect.py finds it */
#define MARK        "*PANIC* ("
#define MARK_LEN    (sizeof(MARK) - 1)
/* the most bytes a whole one takes: what a read keeps for the next */
#define SCAN_TAIL   (MARK_LEN + VERSION_MAX + 2)

/* Whether one begins at p, left bytes before the data's end */
static bool version_at(const unsigned char *p, size_t left, char *text)
{
    if (left < MARK_LEN || memcmp(p, MARK, MARK_LEN))
        return false;
    p += MARK_LEN;
    left -= MARK_LEN;
    size_t n = 0;
    while (n < left && n <= VERSION_MAX && p[n] > ' ' && p[n] < 0x7f
           && p[n] != ')')
        n++;
    if (n == 0 || n > VERSION_MAX || n + 2 > left || p[n] != ')'
        || p[n + 1] != '\0')
        return false;
    memcpy(text, p, n);
    text[n] = '\0';
    return true;
}

/* After n bytes read at buf + *kept, those kept from before them: true once
   the version is in text. Else *kept is what is moved to buf's start, fewer
   than SCAN_TAIL; end when nothing is read after. */
static bool version_scan(unsigned char *buf, size_t *kept, size_t n,
                         bool end, char *text)
{
    const size_t total = *kept + n;
    const size_t last = end ? total : total - MIN(total, SCAN_TAIL - 1);
    for (size_t p = 0; p < last; p++)
        if (version_at(buf + p, total - p, text))
            return true;
    *kept = total - last;
    memmove(buf, buf + last, *kept);
    return false;
}

/* The CRC-32 and version of the size bytes after the header at
   NORBOOT_OFF, through a buffer taken at boot and given back */
static bool image_scan(uint32_t size, struct image_note *note)
{
    const int handle = core_alloc(SCAN_TAIL + NORBOOT_READ_MAX);
    if (handle <= 0)
        return false;
    core_pin(handle);
    unsigned char *buf = core_get_data(handle);

    uint32_t crc = 0xffffffff;
    size_t kept = 0;
    bool found = false;
    note->version[0] = '\0';
    for (uint32_t done = 0; done < size; )
    {
        const uint32_t n = MIN(size - done, NORBOOT_READ_MAX);
        norboot_read(NORBOOT_OFF + IM3HDR_SZ + done, buf + kept, n);
        crc = crc_32(buf + kept, n, crc);
        done += n;
        if (!found)
            found = version_scan(buf, &kept, n, done == size, note->version);
        if (found)
            kept = 0;
        yield();
    }
    core_free(handle);

    note->crc = crc;
    return true;
}

static bool note_read(struct image_note *note)
{
    uint8_t b[NOTE_BYTES];
    const int fd = open(NOTE_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    const bool whole = read(fd, b, sizeof(b)) == (ssize_t)sizeof(b);
    close(fd);
    const uint8_t *p = b + 4 + SIGN_SZ + 8;
    if (!whole || memcmp(b, NOTE_MAGIC, 4) || p[VERSION_MAX] != '\0')
        return false;
    for (const uint8_t *c = p; *c; c++)
        if (*c <= ' ' || *c >= 0x7f || *c == ')')
            return false;
    memcpy(note->sign, b + 4, SIGN_SZ);
    note->size = load_le32(b + 4 + SIGN_SZ);
    note->crc = load_le32(b + 4 + SIGN_SZ + 4);
    memcpy(note->version, p, VERSION_MAX + 1);
    return true;
}

static void note_write(const struct image_note *note)
{
    uint8_t b[NOTE_BYTES];
    memcpy(b, NOTE_MAGIC, 4);
    memcpy(b + 4, note->sign, SIGN_SZ);
    store_le32(b + 4 + SIGN_SZ, note->size);
    store_le32(b + 4 + SIGN_SZ + 4, note->crc);
    memcpy(b + 4 + SIGN_SZ + 8, note->version, VERSION_MAX + 1);

    struct fw w;
    const bool ok = fw_open(&w, NOTE_FILE, FW_OPTIONAL, NULL, 0)
                    && fw_put(&w, b, sizeof(b));
    fw_close(&w, ok);
}

/* True when the file already holds text, len bytes */
static bool info_same(const char *text, int len)
{
    char old[INFO_MAX];
    const int fd = open(INFO_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    const ssize_t n = read(fd, old, sizeof(old));
    close(fd);
    return n == len && !memcmp(old, text, len);
}

/* Where Apple's disk mode's window begins, in blocks of 4096 bytes, as the
   installers count it: 63 blocks before the data partition of the disk's
   own table, and where Apple's firmware partition (0x3f) before it ends.
   The table counts in the units the mount found the volume in, but for the
   data partition, whose start and size disk_mount() turned into sectors. */
static void window_note(void)
{
    struct partinfo data, firmware;
    if (!disk_partinfo(0, &data) || !disk_partinfo(1, &firmware)
        || (data.type != PARTITION_TYPE_FAT32
            && data.type != PARTITION_TYPE_FAT32_LBA)
        || firmware.type != 0x3f)
        return;
    const uint64_t sector = disk_get_log_sector_size(IF_MD(0));
    const uint64_t unit = sector * disk_get_sector_multiplier(IF_MD(0));
    const uint64_t data_block = (uint64_t)data.start * sector / 4096;
    const uint64_t firmware_end =
        ((uint64_t)firmware.start + firmware.size) * unit / 4096;
    if (data_block < 63)
        return;
    health_note("disk: Apple's window at block %lu by the data partition,"
                " %lu by the firmware partition's end",
                (unsigned long)(data_block - 63),
                (unsigned long)firmware_end);
}

void INIT_ATTR bootloader_info_boot(void)
{
    struct norboot_state nor;
    struct image_note note;
    bool known = false;
    uint32_t size = 0;

    norboot_state(&nor);
    if (nor.boot_ok)
    {
        size = load_le32(nor.boot.data_sz);
        known = note_read(&note) && note.size == size
                && !memcmp(note.sign, nor.boot.u.enc12.data_sign, SIGN_SZ);
        if (!known)
        {
            memcpy(note.sign, nor.boot.u.enc12.data_sign, SIGN_SZ);
            note.size = size;
            known = image_scan(size, &note);
            if (known)
                note_write(&note);
        }
    }

    char crc[9] = "unknown";
    if (known)
        snprintf(crc, sizeof(crc), "%08lx", (unsigned long)note.crc);
    char text[INFO_MAX];
    const int len = snprintf(text, sizeof(text),
                             "Format: 1\nSize: %lu\nCRC-32: %s\nSlot: %u\n"
                             "Unused: %u\nDual boot: %s\nVersion: %s\n",
                             (unsigned long)size, crc, nor.slot, nor.unused,
                             nor.behind ? "yes" : "no",
                             known ? note.version : "");
    if (len > 0 && len < (int)sizeof(text) && !info_same(text, len))
    {
        struct fw w;
        const bool ok = fw_open(&w, INFO_FILE, FW_OPTIONAL, NULL, 0)
                        && fw_put(&w, text, len);
        fw_close(&w, ok);
    }

    window_note();
}
