#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"

/* The iAP packets a car or dock and the iPod exchange over USB, and short
 * notes of the session (the configuration chosen, the identification, play
 * starts, errors), always go to the accessory log in RAM (acclog.h), written
 * only at the next computer connection. Define IAP_TRACE for the driver's
 * detailed notes there as well: the USB setup requests, each decision. */
/* #define IAP_TRACE */

#ifdef USB_ENABLE_IAP
/* usbstack/iap/notification.c */
void iap_on_track_time_position(uint32_t pos_ms);
void iap_on_track_playback_index(uint32_t index, bool track_ready);
void iap_on_tracks_count(uint32_t count);
void iap_on_play_status(int status /* AUDIO_STATUS_* */);
void iap_on_volume(int volume);
/* SHUFFLE_OFF, _SONGS, _ALBUMS, _EXCEPT_ALBUMS (told as Tracks) */
void iap_on_shuffle_state(int state);
void iap_on_repeat_state(int state);

/* What drives the iPod over USB iAP, for the UI to read: nothing, a host
 * that chose the iAP configuration (a car, a dock), or one that has
 * identified itself over iAP as an accessory, as a car's head unit does
 * before it browses and plays. */
enum iap_usb_state {
    IAP_USB_NONE = 0,
    IAP_USB_CONFIGURED,
    IAP_USB_IDENTIFIED,
};
enum iap_usb_state iap_usb_state(void);

/* SYS_IAP_USB_RESUME, on the UI thread: the music the accessory asked to
 * play resumed where it was, nothing shown (usb_iap.c) */
void iap_usb_resume_ui(void);
#else
static inline void iap_on_track_time_position(uint32_t pos_ms) {
    (void)pos_ms;
}
static inline void iap_on_track_playback_index(uint32_t index, bool track_ready) {
    (void)index;
    (void)track_ready;
}
static inline void iap_on_tracks_count(uint32_t count) {
    (void)count;
}
static inline void iap_on_play_status(int status) {
    (void)status;
}
static inline void iap_on_volume(int volume) {
    (void)volume;
}
static inline void iap_on_shuffle_state(int state) {
    (void)state;
}
static inline void iap_on_repeat_state(int state) {
    (void)state;
}
#endif

#if defined(USB_ENABLE_IAP) && defined(IAP_TRACE)
/* usbstack/iap/debug.c: into the accessory log, from threads only, never
 * from an interrupt handler (acclog_note()) */
void iap_trace_logf(const char* fmt, ...);
void iap_trace_hex(const char* prefix, const void* data, size_t len);
#else
#define iap_trace_logf(...)        do { } while(0)
#define iap_trace_hex(...)         do { } while(0)
#endif
