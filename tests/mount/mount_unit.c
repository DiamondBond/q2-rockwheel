/* tests/mount: one disk.c, DISK_SOURCE (BASE's, which make_ref.py takes
   out of git, or the tree's), its functions named with MOUNT_PFX (ref_ or
   new_) so that both link into one test, and its table for test_mount.c,
   named MOUNT_LABEL */
#include "config.h"

#define MOUNT_CAT2(a, b) a##b
#define MOUNT_CAT(a, b) MOUNT_CAT2(a, b)
#define MOUNT_NAME(x) MOUNT_CAT(MOUNT_PFX, x)

#define disk_init                   MOUNT_NAME(disk_init)
#define disk_partinfo               MOUNT_NAME(disk_partinfo)
#define disk_mount                  MOUNT_NAME(disk_mount)
#define disk_mount_all              MOUNT_NAME(disk_mount_all)
#define disk_unmount                MOUNT_NAME(disk_unmount)
#define disk_unmount_all            MOUNT_NAME(disk_unmount_all)
#define disk_present                MOUNT_NAME(disk_present)
#define disk_get_sector_multiplier  MOUNT_NAME(disk_get_sector_multiplier)
#define disk_set_sector_multiplier  MOUNT_NAME(disk_set_sector_multiplier)
#ifdef MAX_VARIABLE_LOG_SECTOR
/* disk.h makes it SECTOR_SIZE otherwise */
#define disk_get_log_sector_size    MOUNT_NAME(disk_get_log_sector_size)
#endif
#define volume_recalc_free          MOUNT_NAME(volume_recalc_free)
#define volume_recount_free         MOUNT_NAME(volume_recount_free)
#define volume_host_marks           MOUNT_NAME(volume_host_marks)
#define volume_get_cluster_size     MOUNT_NAME(volume_get_cluster_size)
#define volume_size                 MOUNT_NAME(volume_size)
#define volume_partition            MOUNT_NAME(volume_partition)
#define volume_ismounted            MOUNT_NAME(volume_ismounted)

#include DISK_SOURCE

#include "mount_impl.h"

static void reset(void)
{
    memset(part, 0, sizeof part);
    memset(volumes, 0, sizeof volumes);
#ifdef MAX_VIRT_SECTOR_SIZE
    disk_sector_multiplier[0] = 1;
#endif
#ifdef MAX_VARIABLE_LOG_SECTOR
    disk_log_sector_size[0] = SECTOR_SIZE;
#endif
}

static int multiplier(void)
{
#ifdef MAX_VIRT_SECTOR_SIZE
    return disk_get_sector_multiplier();
#else
    return 1;
#endif
}

const struct mount_impl MOUNT_NAME(impl) =
{
    .name = MOUNT_LABEL,
    .reset = reset,
    .mount_all = disk_mount_all,
    .partinfo = disk_partinfo,
    .multiplier = multiplier,
    .volumes = volumes,
};
