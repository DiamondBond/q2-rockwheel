/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * The macOS SCSI task code is ipodpatcher's ipod_scsi_inquiry()
 * (utils/ipodpatcher/ipodio-posix.c).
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

/* ipodvpd: the description an iPod connected to the Mac gives of itself
 * (SysInfoExtended), read with SCSI INQUIRY of its pages of vital product
 * data and nothing else, into a new file:
 *
 *     ipodvpd SysInfoExtended.xml
 *
 * Read-only: no disk is opened, nothing is written to the iPod, and the
 * file isn't overwritten if it exists. For an iPod in Apple's disk mode, or
 * under RockWheel's own USB mode, which answers the same pages. One iPod
 * connected at a time. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include "vpd.h"

#if defined(__APPLE__) && defined(__MACH__)
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/scsi/SCSITaskLib.h>

struct mac_ipod {
    IOCFPlugInInterface **plugin;
    SCSITaskDeviceInterface **device;
    int exclusive;
};

/* The one iPod whose SCSI device Apple's iPod driver offers to programs,
   as iTunes reads it ("iPodUserClientDevice"); none or several is an error */
static int mac_open(struct mac_ipod *ipod, char *err, size_t errlen)
{
    memset(ipod, 0, sizeof(*ipod));
    CFMutableDictionaryRef match = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks);
    CFMutableDictionaryRef sub = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks);
    if (!match || !sub) {
        snprintf(err, errlen, "out of memory");
        return -1;
    }
    CFDictionarySetValue(sub, CFSTR(kIOPropertySCSITaskDeviceCategory),
                         CFSTR("iPodUserClientDevice"));
    CFDictionarySetValue(match, CFSTR(kIOPropertyMatchKey), sub);
    CFRelease(sub);

    io_iterator_t it = IO_OBJECT_NULL;
    /* consumes match; MACH_PORT_NULL as the default port, as ipodpatcher
       has it for macOS 11 */
    if (IOServiceGetMatchingServices(MACH_PORT_NULL, match, &it)
        != kIOReturnSuccess || !it) {
        snprintf(err, errlen, "no iPod found");
        return -1;
    }
    io_service_t first = IOIteratorNext(it), other = IOIteratorNext(it);
    IOObjectRelease(it);
    if (!first) {
        snprintf(err, errlen, "no iPod found: connect one, in Apple's disk "
                 "mode or RockWheel's USB mode");
        return -1;
    }
    if (other) {
        IOObjectRelease(first);
        IOObjectRelease(other);
        snprintf(err, errlen, "more than one iPod: connect only the one to "
                 "read");
        return -1;
    }

    SInt32 score;
    kern_return_t kr = IOCreatePlugInInterfaceForService(first,
        kIOSCSITaskDeviceUserClientTypeID, kIOCFPlugInInterfaceID,
        &ipod->plugin, &score);
    IOObjectRelease(first);
    if (kr != kIOReturnSuccess || !ipod->plugin) {
        snprintf(err, errlen, "the iPod's SCSI device can't be opened (%d)",
                 kr);
        return -1;
    }
    if ((*ipod->plugin)->QueryInterface(ipod->plugin,
            CFUUIDGetUUIDBytes(kIOSCSITaskDeviceInterfaceID),
            (LPVOID *)&ipod->device) != S_OK || !ipod->device) {
        IODestroyPlugInInterface(ipod->plugin);
        snprintf(err, errlen, "the iPod's SCSI device has no task interface");
        return -1;
    }
    kr = (*ipod->device)->ObtainExclusiveAccess(ipod->device);
    if (kr != kIOReturnSuccess) {
        (*ipod->device)->Release(ipod->device);
        IODestroyPlugInInterface(ipod->plugin);
        snprintf(err, errlen, "the iPod is busy (%d): quit Finder's sync or "
                 "other iPod programs and try again", kr);
        return -1;
    }
    ipod->exclusive = 1;
    return 0;
}

static void mac_close(struct mac_ipod *ipod)
{
    if (ipod->device) {
        if (ipod->exclusive)
            (*ipod->device)->ReleaseExclusiveAccess(ipod->device);
        (*ipod->device)->Release(ipod->device);
    }
    if (ipod->plugin)
        IODestroyPlugInInterface(ipod->plugin);
}

static int mac_inquiry(void *ctx, int page, unsigned char *buf)
{
    struct mac_ipod *ipod = ctx;
    SCSITaskInterface **task = (*ipod->device)->CreateSCSITask(ipod->device);
    if (!task)
        return -1;
    SCSICommandDescriptorBlock cdb;
    SCSI_Sense_Data sense;
    SCSITaskStatus status = kSCSITaskStatus_No_Status;
    UInt64 count = 0;
    IOVirtualRange range;
    int result = -1;

    memset(cdb, 0, sizeof(cdb));
    memset(&sense, 0, sizeof(sense));
    vpd_cdb(cdb, page);
    range.address = (IOVirtualAddress)buf;
    range.length = VPD_ALLOC;
    if ((*task)->SetCommandDescriptorBlock(task, cdb, kSCSICDBSize_6Byte)
            == kIOReturnSuccess
        && (*task)->SetScatterGatherEntries(task, &range, 1, VPD_ALLOC,
               kSCSIDataTransfer_FromTargetToInitiator) == kIOReturnSuccess
        && (*task)->SetTimeoutDuration(task, 10000) == kIOReturnSuccess
        && (*task)->ExecuteTaskSync(task, &sense, &status, &count)
            == kIOReturnSuccess
        && status == kSCSITaskStatus_GOOD)
        result = count < VPD_ALLOC ? (int)count : VPD_ALLOC;
    (*task)->Release(task);
    return result;
}
#endif /* __APPLE__ */

int main(int argc, char **argv)
{
    if (argc != 2 || argv[1][0] == '-') {
        fprintf(stderr, "usage: %s <new file for the XML>\n"
                "Reads the description a connected iPod gives of itself "
                "(SysInfoExtended)\nwith SCSI INQUIRY only; writes nothing "
                "to the iPod.\n", argv[0]);
        return 2;
    }
#if defined(__APPLE__) && defined(__MACH__)
    static char xml[VPD_XML_MAX + 1];
    char err[256], summary[2048];
    struct mac_ipod ipod;

    /* the file first, so that a name in use costs no iPod access */
    int fd = open(argv[1], O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
        fprintf(stderr, "[ERR] %s: %s\n", argv[1], strerror(errno));
        return 1;
    }
    int len = -1;
    if (mac_open(&ipod, err, sizeof(err)) == 0) {
        len = vpd_collect(mac_inquiry, &ipod, xml, err, sizeof(err));
        mac_close(&ipod);
    }
    if (len < 0) {
        close(fd);
        unlink(argv[1]);
        fprintf(stderr, "[ERR] %s\n", err);
        return 1;
    }
    if (write(fd, xml, len) != len || close(fd) != 0) {
        fprintf(stderr, "[ERR] %s: %s\n", argv[1], strerror(errno));
        return 1;
    }
    vpd_summary(xml, len, summary, sizeof(summary));
    fprintf(stderr, "[INFO] %s written\n%s", argv[1], summary);
    return 0;
#else
    fprintf(stderr, "[ERR] only macOS is supported\n");
    return 1;
#endif
}
