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
#ifndef BOOTLOADER_INFO_H
#define BOOTLOADER_INFO_H

/* The iPod classic's bootloader as its NOR holds it, for the installers,
   which can't read the NOR: ROCKBOX_DIR "/bootloader-info.txt", lines of
   "<name>: <value>" and a newline, in this order:

       Format: 1
       Size: <the IM3 header's data_sz at NORBOOT_OFF, decimal>
       CRC-32: <8 lowercase hex digits, or "unknown">
       Slot: <im3_nor_sz(), decimal>
       Unused: <flsh_get_unused(), decimal>
       Dual boot: yes|no
       Version: <the bootloader's version, or nothing>

   CRC-32 is crc_32() (crc32.c: polynomial 0x04c11db7, not reflected, no
   final xor) from 0xffffffff over the data_sz bytes after the header: a
   bootloader-<model>.ipod past its 8-byte header, padded with zeros to 16,
   as the DFU installer writes it. "unknown" when the data couldn't be
   read, or there is no IM3 header at NORBOOT_OFF: Size and Slot then 0.
   Dual boot is an IM3 header at NORBOOT_OFF + Slot, Apple's bootloader
   behind ours. Version is what the bootloader's panic screen shows in
   brackets (firmware/panic.c), up to 32 characters.

   Made at boot, before USB starts: the data read again only when the
   header's data_sign changed, the file written only when its text
   changes. The Apple disk mode window's place goes to health.log. */
void bootloader_info_boot(void);

#endif /* BOOTLOADER_INFO_H */
