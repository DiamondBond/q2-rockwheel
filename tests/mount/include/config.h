/* tests/mount: the iPod's configuration as disk.c reads it, for the classic
   (MOUNT_CLASSIC), the Video (MOUNT_VIDEO) or the photo (MOUNT_PHOTO): their
   firmware/export/config/ipod6g.h, ipodvideo.h and ipodcolor.h, and
   config.h's counts for them. BOOTLOADER for their bootloaders. */
#ifndef TEST_MOUNT_CONFIG_H
#define TEST_MOUNT_CONFIG_H
/* firmware/export/config.h's guard: disk.h and mv.h include "config.h" from
   their own folder first */
#define __CONFIG_H__

#define STORAGE_ATA         (1 << 0)
#define STORAGE_MMC         (1 << 1)
#define STORAGE_SD          (1 << 2)
#define STORAGE_NAND        (1 << 3)
#define STORAGE_RAMDISK     (1 << 4)
#define STORAGE_USB         (1 << 5)
#define STORAGE_HOSTFS      (1 << 6)
#define PLATFORM_NATIVE     (1 << 0)
#define PLATFORM_HOSTED     (1 << 1)

#define CONFIG_STORAGE      STORAGE_ATA
#define CONFIG_PLATFORM     PLATFORM_NATIVE
#define HAVE_LBA48
#define HAVE_DISK_STORAGE
#define SECTOR_SIZE         512
#define NUM_DRIVES          1
/* ATA with LBA48: multivolume, but not in a bootloader */
#ifdef BOOTLOADER
#define NUM_VOLUMES_PER_DRIVE 1
#else
#define HAVE_MULTIVOLUME
#define NUM_VOLUMES_PER_DRIVE 4
#define HAVE_DIRCACHE
#endif
#define NUM_VOLUMES         (NUM_DRIVES * NUM_VOLUMES_PER_DRIVE)

#if defined(MOUNT_CLASSIC)
#define IPOD_6G
#define MAX_VIRT_SECTOR_SIZE 4096
#define DEFAULT_VIRT_SECTOR_SIZE 4096
#define MAX_PHYS_SECTOR_SIZE 4096
#define MAX_VARIABLE_LOG_SECTOR 4096
#elif defined(MOUNT_VIDEO)
#define IPOD_VIDEO
#define MAX_VIRT_SECTOR_SIZE 2048
#define DEFAULT_VIRT_SECTOR_SIZE 2048
#define MAX_PHYS_SECTOR_SIZE 1024
#elif defined(MOUNT_PHOTO)
#define IPOD_COLOR
#else
#error "MOUNT_CLASSIC, MOUNT_VIDEO or MOUNT_PHOTO"
#endif

/* fs_defines.h's */
#ifdef MAX_VARIABLE_LOG_SECTOR
#define DC_CACHE_BUFSIZE MAX_VARIABLE_LOG_SECTOR
#else
#define DC_CACHE_BUFSIZE SECTOR_SIZE
#endif

#endif
