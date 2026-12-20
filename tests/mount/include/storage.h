/* tests/mount: what disk.c calls of the storage, storage.h's and ata.h's;
   the test's image answers (test_mount.c) */
#ifndef TEST_MOUNT_STORAGE_H
#define TEST_MOUNT_STORAGE_H
#include <stdbool.h>
#include "config.h"
#include "mv.h"

struct storage_info
{
    unsigned int sector_size;
    sector_t num_sectors;
#ifdef MAX_PHYS_SECTOR_SIZE
    uint16_t phys_sector_mult;
#endif
    char *vendor;
    char *product;
    char *revision;
};

void storage_get_info(int drive, struct storage_info *info);
int storage_read_sectors(IF_MD(int drive,) sector_t start, int count,
                         void *buf);
bool storage_present(int drive);
void ata_set_phys_sector_mult(unsigned int mult);
#endif
