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
#ifndef USB_IAP2_H
#define USB_IAP2_H

#include "config.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* iAP2, for cars that take an iPhone but no longer an iPod: Settings >
 * General > Newer Cars (global_settings.iap2), experimental and off by
 * default. Its code is firmware/usbstack/iap2/.
 *
 * Off, every hook below is false or does nothing: iAP1 cars, docks and
 * Finder are as without it. On, with its memory reserved (iap2_apply()):
 * - configuration 2, the iAP one, is named "iPod USB Interface", and the
 *   vendor request 0x53 is answered with four zero bytes, as an iPhone
 *   does; configuration 1, the disk Finder syncs through, is as with it
 *   off, handed over at once;
 * - the iAP2 probe on configuration 2's HID interface is answered, and
 *   every report after it is iAP2's, not libiap's, until the configuration
 *   is left;
 * - a host that has sent 0x53 or the probe is a car until the cable goes,
 *   and is never handed the disk. A computer sends neither. */

#ifdef USB_ENABLE_IAP
#define HAVE_USB_IAP2
#endif
/* the setting's row: with iAP2, and in the iPods' simulator, to be seen */
#if defined(HAVE_USB_IAP2) || (defined(SIMULATOR) && defined(IPOD_ARCH))
#define HAVE_IAP2_SETTING
#endif

#ifdef HAVE_USB_IAP2
struct usb_ctrlrequest;
struct usb_string_descriptor;

/* The setting at boot and as a .cfg is loaded (settings_apply()): on, the
 * block of a fixed size taken, the audio buffer giving way, and the
 * library's table at Updating Library; off, both given back, at once or
 * once a car's connection has ended. UI thread. */
void iap2_apply(bool on);
/* the setting's change in Settings: the table made too, at once */
void iap2_setting(bool on);
/* the setting on and its memory had */
bool usb_iap2_enabled(void);
/* The table of the library's songs and playlists made again, for the
 * database as it is: at Updating Library, music stopped, while go_on says,
 * the memory taken first if it was refused before. UI thread. Due only
 * with the setting on. */
bool iap2_library_due(void);
void iap2_library_update(bool (*go_on)(void));

/* the USB stack's (usb_core.c), on the USB thread */
bool usb_iap2_host_is_car(void);
void usb_iap2_host_new(void);
/* the vendor request 0x53, answered: false to STALL it, as an iPod does */
bool usb_iap2_vendor_request(struct usb_ctrlrequest *req, uint8_t *reqdata);
/* configuration 2's name, or NULL */
const struct usb_string_descriptor *usb_iap2_config_string(void);
#define USB_STRING_INDEX_IAP2_CONFIG USB_STRING_INDEX_MAX

/* The iAP driver's (usb_iap.c), on its worker, "iap usb", without
 * libiap's lock: a session's start and end, as the worker opens and closes
 * libiap's */
void usb_iap2_connect(void);
void usb_iap2_disconnect(void);
/* an output report from SET_REPORT, its ID first: true when it was iAP2's,
 * the probe or a report after it, which libiap never sees */
bool usb_iap2_report(const uint8_t *report, size_t len);
/* the HID IN endpoint finished: true when the report was iAP2's */
bool usb_iap2_sent(void);
/* every tenth of a second, and when asked for sooner: true once the probe
 * has been answered, the session iAP2's and libiap quiet. It runs the jobs
 * a car's commands leave too (iap2_run_jobs()) */
bool usb_iap2_tick(void);
/* the probe has been answered in this session: from any thread */
bool usb_iap2_engaged(void);
/* the iAP sink's rate, as playback sets it (iap/audio.c sink_set_freq()),
 * from the audio thread: the rate an iAP2 car is told the stream runs at */
void usb_iap2_sink_rate(unsigned long rate);
/* The work a car's commands leave that waits for playback and the disk
 * (playing the songs it chose, shuffle, repeat): posted to the UI thread as
 * SYS_IAP2_JOB, and run there by default_event_handler(), so that the
 * worker goes on taking the car's reports meanwhile */
void iap2_run_jobs(void);
#else
static inline bool usb_iap2_enabled(void) { return false; }
static inline void iap2_apply(bool on) { (void)on; }
static inline void iap2_setting(bool on) { (void)on; }
static inline bool iap2_library_due(void) { return false; }
static inline void iap2_library_update(bool (*go_on)(void)) { (void)go_on; }
#endif

#endif /* USB_IAP2_H */
