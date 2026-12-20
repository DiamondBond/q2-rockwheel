/* tests/mount: the rest of what disk.c calls, from fat.h, disk_cache.h,
   fileobj_mgr.h, debug.h and panic.h; the test answers (test_mount.c).
   kernel.h, debug.h, disk_cache.h, fileobj_mgr.h, dir.h, rb_namespace.h,
   panic.h and fat.h each include this. */
#ifndef TEST_MOUNT_FS_STUBS_H
#define TEST_MOUNT_FS_STUBS_H
#include <stdbool.h>
#include "config.h"
#include "mv.h"

#define DEBUGF(...) do { } while (0)
#define ARRAYLEN(a) (sizeof(a) / sizeof((a)[0]))
void panicf(const char *fmt, ...);

void *dc_get_buffer(void);
void dc_release_buffer(void *buf);

#define file_internal_lock_READER()   do { } while (0)
#define file_internal_unlock_READER() do { } while (0)
#define file_internal_lock_WRITER()   do { } while (0)
#define file_internal_unlock_WRITER() do { } while (0)
void volume_onmount_internal(IF_MV_NONVOID(int volume));
void volume_onunmount_internal(IF_MV_NONVOID(int volume));

int fat_mount(IF_MV(int volume,) IF_MD(int drive,) unsigned long startsector);
int fat_unmount(IF_MV_NONVOID(int volume));
void fat_init(void);
int fat_get_bytes_per_sector(IF_MV_NONVOID(int volume));
void fat_recalc_free(IF_MV_NONVOID(int volume));
unsigned int fat_get_cluster_size(IF_MV_NONVOID(int volume));
bool fat_size(IF_MV(int volume,) sector_t *size, sector_t *free);
struct fat_recount;
int fat_recount_free(IF_MV(int volume,) void *buf, unsigned long size,
                     struct fat_recount *r);
struct fat_host_marks;
bool fat_host_marks(IF_MV(int volume,) struct fat_host_marks *m);
#endif
