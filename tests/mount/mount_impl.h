/* tests/mount: what test_mount.c takes of each disk.c (mount_unit.c) */
#ifndef TEST_MOUNT_IMPL_H
#define TEST_MOUNT_IMPL_H
#include <stdbool.h>
#include "config.h"
#include "disk.h"

struct mount_impl
{
    const char *name;
    void (*reset)(void);        /* disk.c's state as at boot */
    int (*mount_all)(void);     /* disk_mount_all() */
    bool (*partinfo)(int partition, struct partinfo *info);
    int (*multiplier)(void);    /* disk_get_sector_multiplier(), or 1 */
    const struct volumeinfo *volumes;   /* disk.c's volumes[NUM_VOLUMES] */
};

extern const struct mount_impl ref_impl, new_impl;
#endif
