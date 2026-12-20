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

/* Settings > Connections > Car, after USB (global_settings.car_mode): what
 * a car, a dock or a speaker finds on the iPod's USB port, and only that: a
 * computer, which takes configuration 1, the disk Finder syncs through,
 * sees the same iPod whatever Car is. iAP's configuration 2 is offered in
 * every value, in charge-only too, Finder's check of the iPod's
 * configurations going by it.
 * - Standard, the default: configuration 2 is iAP1's, as before;
 * - iPhone Mode: iAP1's configuration 2, also answering over iAP 2 a car
 *   that takes only an iPhone in an iPhone's place, as below; experimental;
 * - USB Drive: the same descriptors, but nothing of iAP answers. A host
 *   that chooses configuration 2 is a car that plays iPods, and one that
 *   turns down an iPod's IDs, choosing no configuration, a car that reads
 *   drives: either is shown the plain drive, at once or a few seconds
 *   later, until the cable is pulled or Car is changed (usb_fallback.h).
 * iAP2's code is firmware/usbstack/iap2/.
 *
 * Without iPhone Mode, every iAP2 hook below is false or does nothing. With
 * it, and its memory reserved (iap2_apply()):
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
/* the setting's row: with USB iAP, and in the iPods' simulator, to be
 * seen */
#if defined(HAVE_USB_IAP2) || (defined(SIMULATOR) && defined(IPOD_ARCH))
#define HAVE_CAR_SETTING
#endif
/* its values, as config.cfg's "car" has them */
enum { CAR_MODE_IAP, CAR_MODE_IAP2, CAR_MODE_USB_DRIVE, CAR_MODES };

#ifdef HAVE_USB_IAP2
/* The largest JPEG of a song's own that an iPhone Mode car is sent as it
 * is (artwork.c), read a piece at a time as it is sent: covers of 480, 600
 * and 1000 pixels a side pass; a larger one, the car gets one made from
 * ArtworkDB. To be tuned from the first cars' logs, which note each cover's
 * bytes. */
#define IAP2_COVER_FILE_MAX (512 * 1024)

struct usb_ctrlrequest;
struct usb_string_descriptor;

/* The setting at boot and as a .cfg is loaded (settings_apply()), and its
 * change on its row, the library's table made at once then. UI thread.
 * Configuration 2's offer follows at the next USB connection; but a change
 * on the row that changes it, with a host that has the iPod and not its
 * disk (a car or a dock on configuration 2, a computer on charge-only's),
 * makes the iPod leave the bus and come back, for the host to enumerate it
 * anew (usb_car_changed()). */
void car_mode_apply(int mode);
void car_mode_setting(int mode);
/* configuration 2, iAP's, offered (usb.c): in every Car value, but on the
 * plain drive, which has the disk's alone */
bool usb_iap_offered(void);
/* Car is USB Drive: a connection's host is shown the plain drive if it
 * chooses configuration 2 or none in time (usb.c, usb_fallback.h) */
bool usb_car_usb_drive(void);
/* iAP answers a host that chooses configuration 2: not on a connection
 * that began in USB Drive (usb_iap.c's init_connection()) */
bool usb_iap_answers(void);

/* The setting at boot and as a .cfg is loaded (settings_apply()): on, the
 * block of a fixed size taken, the audio buffer giving way, and the
 * library's table at Updating Library; off, both given back, at once or,
 * during a car's session, once it has ended (iap2_session_ended()). UI
 * thread. */
void iap2_apply(bool on);
/* SYS_IAP2_FREE, on the UI thread: a car's session over, the memory given
 * back if iPhone Mode was switched off during it */
void iap2_session_ended(void);
/* the setting's change in Settings: the table had too, at once, from its
 * copy, or made on a screen of its own (the car's) and the copy written,
 * music playing on */
void iap2_setting(bool on);
/* the setting on and its memory had */
bool usb_iap2_enabled(void);
/* The table of the library's songs and playlists for the library as it
 * is, read from its copy or made again and the copy written: at Updating
 * Library, music stopped, while go_on says, the memory taken first if it
 * was refused before. UI thread. Due with the setting on; with it off and
 * the memory a car's session kept still held, given back; and at the boot
 * (at_boot) with a copy there (iPhone Mode used before), made again for a
 * library changed since in memory taken for the step alone. Made under
 * Updating Library's screen if it came (shown) or the boot's logo, else
 * under a screen of its own: true if that came, for the screen under it
 * to be drawn again. */
bool iap2_library_due(bool at_boot);
bool iap2_library_update(bool (*go_on)(void), bool at_boot, bool shown);

/* the USB stack's (usb_core.c), on the USB thread */
bool usb_iap2_host_is_car(void);
void usb_iap2_host_new(void);
/* the vendor request 0x53, answered: false to STALL it, as an iPod does */
bool usb_iap2_vendor_request(struct usb_ctrlrequest *req, uint8_t *reqdata);
/* configuration 2's name, or NULL */
const struct usb_string_descriptor *usb_iap2_config_string(void);
#define USB_STRING_INDEX_IAP2_CONFIG USB_STRING_INDEX_MAX

/* The covers' reader's (album_header.c): an iPhone Mode car's cover to
 * read, and a step of its read, which may wait for the disk (artwork.c);
 * and whether one is on its way, its ring full for now, for which the
 * reader's thread is kept rather than ended and made again for each
 * piece */
bool iap2_cover_to_read(void);
void iap2_cover_read(void);
bool iap2_cover_waits(void);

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
 * a car's commands leave too (iap2_run_jobs()), on the worker as iAP1's */
bool usb_iap2_tick(void);
/* the probe has been answered in this session: from any thread */
bool usb_iap2_engaged(void);
/* the iAP sink's rate, as playback sets it (iap/audio.c sink_set_freq()),
 * from the thread that sets it, the audio thread's or the worker's as it
 * switches to the sink: the rate an iAP2 car is told the stream runs at */
void usb_iap2_sink_rate(unsigned long rate);
/* The work a car's commands leave that waits for playback and the disk
 * (playing the songs it chose, shuffle, repeat), on the worker */
void iap2_run_jobs(void);
#else
static inline bool usb_iap2_enabled(void) { return false; }
static inline bool usb_car_usb_drive(void) { return false; }
static inline bool usb_iap_answers(void) { return true; }
static inline void car_mode_apply(int mode) { (void)mode; }
static inline void car_mode_setting(int mode) { (void)mode; }
static inline void iap2_apply(bool on) { (void)on; }
static inline void iap2_setting(bool on) { (void)on; }
static inline bool iap2_library_due(bool at_boot)
{ (void)at_boot; return false; }
static inline bool iap2_library_update(bool (*go_on)(void), bool at_boot,
                                       bool shown)
{ (void)go_on; (void)at_boot; (void)shown; return false; }
#endif

#endif /* USB_IAP2_H */
