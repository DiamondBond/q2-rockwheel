/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 by Alan Korr & Nick Robinson
 *
 * All files in this archive are subject to the GNU General Public License.
 * See the file COPYING in the source tree root for full license agreement.
 *
 * This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
 * KIND, either express or implied.
 *
 ****************************************************************************/
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>

#include "string-extra.h"
#include "panic.h"
#include "iap-core.h"
#include "iap-lingo.h"
#include "button.h"
#include "config.h"
#include "cpu.h"
#include "system.h"
#include "kernel.h"
#include "thread.h"
#include "serial.h"
#include "appevents.h"
#include "core_alloc.h"

#include "playlist.h"
#include "tagcache.h"
#include "tagtree.h"
#include "playback.h"
#include "audio.h"
#include "settings.h"
#include "metadata.h"
#include "sound.h"
#include "action.h"
#include "powermgmt.h"
#include "usb.h"
#include "acclog.h"
#include "root_menu.h"
#ifdef HAVE_IAP_ACCESSORY_POLL
#include "adc.h"
#endif
#include "misc.h"

#include "tuner.h"
#if CONFIG_TUNER
#include "ipod_remote_tuner.h"
#endif


/* MS_TO_TICKS converts a milisecond time period into the
 * corresponding amount of ticks. If the time period cannot
 * be accurately measured in ticks it will round up.
 */
#if (HZ>1000)
#error "HZ is >1000, please fix MS_TO_TICKS"
#endif
#define MS_PER_HZ (1000/HZ)
#define MS_TO_TICKS(x) (((x)+MS_PER_HZ-1)/MS_PER_HZ)
/* IAP specifies a timeout of 25ms for traffic from a device to the iPod.
 * Depending on HZ this cannot be accurately measured. Find out the next
 * best thing.
 */
#define IAP_PKT_TIMEOUT (MS_TO_TICKS(25))

/* Events in the iap_queue */
#define IAP_EV_TICK         (1)     /* The regular task timeout */
#define IAP_EV_MSG_RCVD     (2)     /* A complete message has been received from the device */
#define IAP_EV_MALLOC       (3)     /* Allocate memory for the RX/TX buffers */

static bool iap_started = false;
static bool iap_setupflag = false, iap_running = false;
/* This is set to true if a SYS_POWEROFF message is received,
 * signalling impending power off
 */
static bool iap_shutdown = false;
static struct timeout iap_task_tmo;

unsigned long iap_remotebtn = 0;
/* Used to make sure a button press is delivered to the processing
 * backend. While this is !0, no new incoming messasges are processed.
 * Counted down by remote_control_rx()
 */
int iap_repeatbtn = 0;
/* Used to time out button down events in case we miss the button up event
 * from the device somehow.
 * If a device sends a button down event it's required to repeat that event
 * every 30 to 100ms as long as the button is pressed, and send an explicit
 * button up event if the button is released.
 * In case the button up event is lost any down events will time out after
 * ~200ms.
 * iap_periodic() will count down this variable and reset all buttons if
 * it reaches 0
 */
unsigned int iap_timeoutbtn = 0;
bool iap_btnrepeat = false, iap_btnshuffle = false, iap_btnstop = false;
/* Set when a session ends while muted, see iap_reset_device() */
static bool iap_unmute_pending = false;
/* The user's volume when an accessory muted, see iap_periodic() */
static int iap_mute_volume;
/* Consecutive iap_periodic() ticks playback has been stopped for, up
 * to 2. Playback also stops briefly when a new playlist starts, so a
 * stop is only notified on the second tick. */
static int pb_stopped_ticks = 2;
/* The seek in progress, then the seek stop to notify: 0x02 forward,
 * 0x03 backward, or 0 */
static unsigned char pb_seeking = 0;
static unsigned char pb_seek_stopped = 0;
/* The shuffle and repeat modes to put back when the accessory detaches,
 * or -1, see iap_set_shuffle() and iap_set_repeat() */
static int iap_saved_shuffle = -1;
static int iap_saved_repeat = -1;
/* The modes the accessory set last with Restore on Exit: a mode other than
 * these was chosen on the iPod since, and stays */
static int iap_acc_shuffle = -1;
static int iap_acc_repeat = -1;
/* Set when a session ends with saved modes to restore */
static bool iap_restore_pending = false;

static long thread_stack[(DEFAULT_STACK_SIZE*9)/sizeof(long)];
static struct event_queue iap_queue;
/* At most one tick and one packet event in iap_queue at a time: while a
 * handler keeps the thread busy, the 100 ms ticks and the UART's packets
 * filled it, and a full queue drops its oldest event, which could be the USB
 * connect whose answer the USB thread waits for without end */
static volatile bool tick_queued, msg_queued;

/* From an interrupt handler too */
static void iap_post_once(volatile bool *queued, long id)
{
    int level = disable_irq_save();
    if (!*queued)
    {
        *queued = true;
        queue_post(&iap_queue, id, 0);
    }
    restore_irq(level);
}

/* A USB connect in the queue answered at once, from a wait or a long loop
 * on the iAP thread: the USB thread gives the computer the disk only once
 * every thread has answered, so it doesn't wait for the handler's end.
 * True if one was. */
bool iap_answer_usb(void)
{
    struct queue_event ev;
    bool answered = false;

    while (queue_peek_ex(&iap_queue, &ev, QPEEK_REMOVE_EVENTS,
                         QPEEK_FILTER1(SYS_USB_CONNECTED)))
    {
        usb_acknowledge(SYS_USB_CONNECTED_ACK, ev.data);
        answered = true;
    }
    return answered;
}

/* These are pointer used to manage a dynamically allocated buffer which
 * will hold both the RX and TX side of things.
 *
 * iap_buffer_handle is the handle returned from core_alloc()
 * iap_buffers points to the start of the complete buffer
 *
 * The buffer is partitioned as follows:
 * - TX_BUFLEN+6 bytes for the TX buffer
 *   The 6 extra bytes are for the sync byte, the SOP byte, the length indicators
 *   (3 bytes) and the checksum byte.
 *   iap_txstart points to the beginning of the TX buffer
 *   iap_txpayload points to the beginning of the payload portion of the TX buffer
 *   iap_txnext points to the position where the next byte will be placed
 *
 * - RX_BUFLEN+2 bytes for the RX buffer
 *   The RX buffer can hold multiple packets at once, up to it's
 *   maximum capacity. Every packet consists of a two byte length
 *   indicator followed by the actual payload. The length indicator
 *   is two bytes for every length, even for packets with a length <256
 *   bytes.
 *
 *   Once a packet has been processed from the RX buffer the rest
 *   of the buffer (and the pointers below) are shifted to the front
 *   so that the next packet again starts at the beginning of the
 *   buffer. This happens with interrupts disabled, to prevent
 *   writing into the buffer during the move.
 *
 *   iap_rxstart points to the beginning of the RX buffer
 *   iap_rxpayload starts to the beginning of the currently recieved
 *   packet
 *   iap_rxnext points to the position where the next incoming byte
 *   will be placed
 *   iap_rxlen is not a pointer, but an indicator of the free
 *   space left in the RX buffer.
 *
 * The RX buffer is placed behind the TX buffer so that an eventual TX
 * buffer overflow has some place to spill into where it will not cause
 * immediate damage. See the comments for IAP_TX_* and iap_send_tx()
 */
#define IAP_MALLOC_SIZE (TX_BUFLEN+6+RX_BUFLEN+2)
#ifdef IAP_MALLOC_DYNAMIC
static int iap_buffer_handle;
#endif
static unsigned char* iap_buffers;
static unsigned char* iap_rxstart;
static unsigned char* iap_rxpayload;
static unsigned char* iap_rxnext;
static uint32_t iap_rxlen;
static unsigned char* iap_txstart;
/* Counts RX buffer discards by iap_reset_state(), so that
 * iap_handlepkt() can tell the packet it is handling has gone */
static volatile unsigned int iap_rx_discards;
/* Frames taken and thrown away by the de-framing in the UART interrupt,
 * said in the accessory log by iap_periodic() as they change */
static volatile unsigned int iap_rx_frames, iap_rx_bad_sum, iap_rx_too_long,
                             iap_rx_cut_off;
unsigned char* iap_txpayload;
unsigned char* iap_txnext;

/* The versions of the various Lingoes we support. A major version
 * of 0 means unsupported
 */
unsigned char lingo_versions[32][2] = {
    {1, 9},     /* General lingo, 0x00 */
#ifdef HAVE_LINE_REC
    {1, 1},     /* Microphone lingo, 0x01 */
#else
    {0, 0},     /* Microphone lingo, 0x01, disabled */
#endif
    {1, 2},     /* Simple remote lingo, 0x02 */
    {1, 5},     /* Display remote lingo, 0x03 */
    {1, 12},    /* Extended Interface lingo, 0x04 */
    {1, 1},     /* RF/BT Transmitter lingo, 0x05 */
    {0, 0},     /* USB Host lingo, 0x06, disabled */
#if CONFIG_TUNER
    {1, 0},     /* RF Receiver lingo, 0x07 */
#else
    {0, 0},     /* RF Receiver lingo, 0x07 disabled */
#endif
    {}          /* every other lingo, disabled */
};

/* states of the iap de-framing state machine */
enum fsm_state {
    ST_SYNC = 0,    /* wait for 0xFF sync byte */
    ST_SOF,     /* wait for 0x55 start-of-frame byte */
    ST_LEN,     /* receive length byte (small packet) */
    ST_LENH,    /* receive length high byte (large packet) */
    ST_LENL,    /* receive length low byte (large packet) */
    ST_DATA,    /* receive data */
    ST_CHECK    /* verify checksum */
};

static struct state_t {
    enum fsm_state state;   /* current fsm state */
    unsigned int len;       /* payload data length */
    unsigned int check;     /* running checksum over [len,payload,check] */
    unsigned int count;     /* playload bytes counter */
} frame_state = {
    .state = ST_SYNC
};

enum interface_state interface_state = IST_STANDARD;

struct device_t device;

#ifdef IAP_MALLOC_DYNAMIC
static int iap_move_callback(int handle, void* current, void* new);

static struct buflib_callbacks iap_buflib_callbacks = {
    iap_move_callback,
    NULL
};
#endif

static void iap_malloc(void);

static void iap_reset_buffers(void)
{
    iap_txstart = iap_buffers;
    iap_txpayload = iap_txstart+5;
    iap_txnext = iap_txpayload;
    iap_rxstart = iap_buffers+(TX_BUFLEN+6);
    iap_rxpayload = iap_rxstart;
    iap_rxnext = iap_rxpayload;
    iap_rxlen = RX_BUFLEN+2;
}

void put_u16(unsigned char *buf, const uint16_t data)
{
    buf[0] = (data >>  8) & 0xFF;
    buf[1] = (data >>  0) & 0xFF;
}

void put_u32(unsigned char *buf, const uint32_t data)
{
    buf[0] = (data >> 24) & 0xFF;
    buf[1] = (data >> 16) & 0xFF;
    buf[2] = (data >>  8) & 0xFF;
    buf[3] = (data >>  0) & 0xFF;
}

uint32_t get_u32(const unsigned char *buf)
{
    /* Widen before shifting: buf[0] promotes to int, and shifting a
     * value of 0x80 or more left by 24 overflows it */
    return ((uint32_t)buf[0] << 24) | ((uint32_t)buf[1] << 16) |
           ((uint32_t)buf[2] << 8) | buf[3];
}

uint16_t get_u16(const unsigned char *buf)
{
    return (buf[0] << 8) | buf[1];
}

#if defined(LOGF_ENABLE) && defined(ROCKBOX_HAS_LOGF)
/* Convert a buffer into a printable string, perl style
 * buf contains the data to be converted, len is the length
 * of the buffer.
 *
 * This will convert at most 1024 bytes from buf
 */
static char* hexstring(const unsigned char *buf, unsigned int len) {
    static char hexbuf[4097];
    unsigned int l;
    const unsigned char* p;
    unsigned char* out;
    unsigned char h[] = {'0', '1', '2', '3', '4', '5', '6', '7',
                         '8', '9', 'A', 'B', 'C', 'D', 'E', 'F'};

    if (len > 1024) {
        l = 1024;
    } else {
        l = len;
    }
    p = buf;
    out = hexbuf;
    do {
            *out++ = h[(*p)>>4];
            *out++ = h[*p & 0x0F];
    } while(--l && p++);

    *out = 0x00;

    return hexbuf;
}
#endif


void iap_tx_strlcpy(const unsigned char *str)
{
    ptrdiff_t txfree;
    int r;

    /* Metadata fields are NULL when a file lacks the tag */
    if (str == NULL)
        str = "";

    txfree = TX_BUFLEN - (iap_txnext - iap_txstart);
    r = strlcpy(iap_txnext, str, txfree);

    if (r < txfree)
    {
        /* No truncation occured
         * Account for the terminating \0
         */
        iap_txnext += (r+1);
    } else {
        /* Truncation occured, the TX buffer is now full. */
        iap_txnext = iap_txstart + TX_BUFLEN;
    }
}

void iap_reset_auth(struct auth_t* auth)
{
    auth->state = AUST_NONE;
    auth->max_section = 0;
    auth->next_section = 0;
}

void iap_reset_state(IF_IAP_MP_NONVOID(int port))
{
    int level;

    if (!iap_running)
        return;

    /* 0 is dock, 1 is headphone.  This is for
       when we eventually maintain independent state */
    IF_IAP_MP((void)port);

    /* Drop whatever the old accessory left in the RX buffer, or
     * iap_handlepkt() hands it to the new session. This may run in
     * interrupt context (a tick on the 6G, a timeout for the headphone
     * port), so only reset the pointers, with interrupts disabled.
     */
    level = disable_irq_save();
    frame_state.state = ST_SYNC;
    iap_rxnext = iap_rxstart;
    iap_rxpayload = iap_rxstart;
    iap_rxlen = RX_BUFLEN+2;
    iap_rx_discards++;
    restore_irq(level);

    iap_reset_device(&device);
    iap_bitrate_set(global_settings.serial_bitrate);
}

/* Reset the session state. Called from interrupt context via
 * iap_reset_state(), so this must not block.
 */
void iap_reset_device(struct device_t* device)
{
    iap_reset_auth(&(device->auth));
    device->lingoes = 0;
    device->notifications = 0;
    device->changed_notifications = 0;
    device->do_notify = false;
    device->pb_notifications = 0;
    device->pb_track_changed = false;
    device->pb_trackpos_ms = 0xFFFFFFFF;
    device->do_power_notify = false;
    device->accinfo = ACCST_NONE;
    device->capabilities = 0;
    device->capabilities_queried = 0;
    /* Lift a mute the accessory left behind. That needs the codec, so
     * leave it to iap_periodic(): this may run in interrupt context. */
    if (device->mute)
        iap_unmute_pending = true;
    device->mute = false;
    /* Likewise for shuffle and repeat changed with Restore on Exit */
    if (iap_saved_shuffle >= 0 || iap_saved_repeat >= 0)
        iap_restore_pending = true;

    interface_state = IST_STANDARD;

    /* Release a button the accessory was holding. A held seek keeps
     * iap_timeoutbtn up for several seconds, and nothing will send the
     * release now.
     */
    iap_remotebtn = BUTTON_NONE;
    iap_timeoutbtn = 0;
    iap_repeatbtn = 0;
    iap_btnshuffle = false;
    iap_btnrepeat = false;
    iap_btnstop = false;
    pb_seeking = 0;
    pb_seek_stopped = 0;

#if CONFIG_TUNER
    /* Set again when the next accessory identifies with the RF Tuner
     * lingo */
    radio_present = 0;
    rmt_tuner_detached();
#endif
}

static int iap_task(struct timeout *tmo)
{
    (void) tmo;

    iap_post_once(&tick_queued, IAP_EV_TICK);
    return MS_TO_TICKS(100);
}


/* Map a volume within lo..hi onto 0..255 */
static unsigned char iap_scale_volume(int volume, int lo, int hi)
{
    if (hi <= lo || volume <= lo)
        return 0;
    if (volume >= hi)
        return 255;

    return ((volume - lo) * 255 + (hi - lo) / 2) / (hi - lo);
}

/* The upper end of the UI volume scale: the volume limit, which never
 * exceeds the codec's maximum */
static int iap_ui_volume_max(void)
{
    return MIN(global_settings.volume_limit, sound_max(SOUND_VOLUME));
}

/* The absolute volume byte, 0..255 over the codec's whole range */
unsigned char iap_volume_to_byte(int volume)
{
    return iap_scale_volume(volume, sound_min(SOUND_VOLUME),
                            sound_max(SOUND_VOLUME));
}

/* The UI volume byte, which the spec normalises to the volume limit:
 * 255 is the loudest the user lets the player go */
unsigned char iap_volume_to_ui_byte(int volume)
{
    return iap_scale_volume(volume, sound_min(SOUND_VOLUME),
                            iap_ui_volume_max());
}

/* The inverse of iap_volume_to_ui_byte(), for volumes set by an
 * accessory */
int iap_byte_to_volume(unsigned char level)
{
    int lo = sound_min(SOUND_VOLUME);
    int hi = iap_ui_volume_max();

    if (hi <= lo)
        return lo;

    return lo + (level * (hi - lo) + 127) / 255;
}

/* The inverse of iap_volume_to_byte(), still kept within the volume
 * limit */
int iap_abs_byte_to_volume(unsigned char level)
{
    int lo = sound_min(SOUND_VOLUME);
    int hi = sound_max(SOUND_VOLUME);

    if (hi <= lo)
        return lo;

    return MIN(lo + (level * (hi - lo) + 127) / 255, iap_ui_volume_max());
}

/* Mute or unmute on behalf of an accessory. Thread context only.
 *
 * The codec goes silent by a flag of its own (sound_set_volume_muted()),
 * the volume as set kept, so that unmuting plays it again and a volume of
 * 0% isn't taken for a mute. The volume kept is noted: one changed on the
 * player lifts the mute (below, where iap_unmute_pending is).
 */
void iap_set_mute(bool mute)
{
    if (mute)
    {
        iap_mute_volume = global_status.volume;
        sound_set_volume_muted(true);
    }
    else
    {
        setvol();
    }

    device.mute = mute;
}

void iap_set_remote_volume(void)
{
    IAP_TX_INIT(0x03, 0x0D);
    IAP_TX_PUT(0x04);
    IAP_TX_PUT(0x00);
    IAP_TX_PUT(iap_volume_to_ui_byte(global_status.volume));
    iap_send_tx();
}

/* This thread is waiting for events posted to iap_queue and calls
 * the appropriate subroutines in response
 */
static void iap_thread(void)
{
    struct queue_event ev;
    while(1) {
        queue_wait(&iap_queue, &ev);
        switch (ev.id)
        {
            /* Handle the regular 100ms tick used for driving the
             * authentication state machine and notifications
             */
            case IAP_EV_TICK:
            {
                tick_queued = false;
                iap_periodic();
                /* pick up packets whose IAP_EV_MSG_RCVD event was lost
                   to a queue overflow, they would otherwise sit in the
                   RX buffer until the next packet arrives */
                iap_handlepkt();
                break;
            }

            /* Handle a newly received message from the device */
            case IAP_EV_MSG_RCVD:
            {
                /* a packet in from now on posts again; one in before is
                 * drained by this */
                msg_queued = false;
                iap_handlepkt();
                break;
            }

            /* Handle memory allocation. This is used only once, during
             * startup
             */
            case IAP_EV_MALLOC:
            {
                iap_malloc();
                break;
            }

            /* Handle poweroff message */
            case SYS_POWEROFF:
            case SYS_REBOOT:
            {
                /* iap_periodic() only runs once IAP is running, so do
                 * not leave the flag for a later accessory */
                if (iap_running)
                    iap_shutdown = true;
                break;
            }

            /* Ack USB thread */
            case SYS_USB_CONNECTED:
            {
                usb_acknowledge(SYS_USB_CONNECTED_ACK, ev.data);
                break;
            }
        }
    }
}

/* called by playback when the next track starts. This runs on the
 * audio thread, so leave building and sending the notification to
 * iap_periodic(), which owns the TX buffer.
 */
static void iap_track_changed(unsigned short id, void *ignored)
{
    (void)id;
    (void)ignored;
    device.pb_track_changed = true;
}

#ifdef HAVE_IAP_ACCESSORY_POLL
static void iap_start(void);

/* Undock, after PodBox's 4866061c03 (from RockPod 951d17c057 by Nux Li):
 * the accessory detect reads below 10 with an accessory in the dock, as
 * ipod_remote_tuner.c reads it too, and a second above that ends the
 * session, so the next accessory doesn't inherit its identification,
 * lingoes, notifications or held button. The detect is behind the PCF's
 * I2C, which takes a mutex, so it is read on the iAP thread, ten times a
 * second (adc_read() reads the chip at most every 0.4 s). */
static bool acc_plugged;
static int acc_absent;

/* true when it ended the session */
static bool iap_accessory_poll(void)
{
    if (adc_read(ADC_ACCESSORY) < 10)
    {
        if (!acc_plugged)
            acclog_note("accessory in the dock");
        acc_plugged = true;
        acc_absent = 0;
    }
    else if (acc_plugged && ++acc_absent >= 10)
    {
        acc_plugged = false;
        acclog_note("accessory gone from the dock: session reset");
        iap_reset_state(IF_IAP_MP(0));
        return true;
    }
    return false;
}

/* An accessory in the dock at boot that hasn't spoken two seconds later is
 * sent RequestIdentify once. With the bit rate on auto, that goes at 19200
 * baud, the remotes' rate, which stays set a second for the answer. */
static long probe_at;       /* when to ask, 0 for not */
static long probe_rate_end; /* when 19200 baud ends, 0 for not set */

static void iap_probe(void)
{
    if (probe_rate_end
        && (iap_rx_frames || TIME_AFTER(current_tick, probe_rate_end)))
    {
        /* an answer keeps the rate, as autobaud would have */
        if (!iap_rx_frames)
        {
            acclog_note("no answer to RequestIdentify");
            iap_bitrate_set(global_settings.serial_bitrate);
        }
        probe_rate_end = 0;
    }

    if (!probe_at || TIME_BEFORE(current_tick, probe_at))
        return;
    probe_at = 0;
    if (iap_rx_frames || !acc_plugged)
        return;

    /* RequestIdentify */
    static const unsigned char data[] = {0x00, 0x00};
    acclog_note("an accessory in the dock since start has not spoken:"
                " RequestIdentify");
    if (global_settings.serial_bitrate == 0)
    {
        serial_bitrate(19200);
        probe_rate_end = current_tick + HZ;
    }
    iap_send_pkt(data, sizeof(data));
}
#endif /* HAVE_IAP_ACCESSORY_POLL */

/* Between a long reply's records, or in a long wait: true once it must
 * stop. The accessory left the dock, which is polled here every 100 ms, as
 * iap_periodic() can't while the handler holds the thread; or USB waited
 * for this thread, whose connect is then answered, after which the disk is
 * the computer's and records would be made of failed reads. True from then
 * until the next packet is handled, for the handler's outer loops too.
 * After PodBox's iap_reply_must_stop() (df287ce13f). */
static bool reply_stopped;

bool iap_reply_must_stop(void)
{
    bool gone = false;
#ifdef HAVE_IAP_ACCESSORY_POLL
    static long next_poll;

    if (TIME_AFTER(current_tick, next_poll))
    {
        next_poll = current_tick + MS_TO_TICKS(100);
        gone = iap_accessory_poll();
    }
#endif
    if (iap_answer_usb() || gone)
        reply_stopped = true;
    return reply_stopped;
}

/* Set up the needed infrastructure: the message queue and message
 * handler thread. This runs at boot, in thread context. The buffers and
 * the notification timer are set up later by iap_malloc(), on the iAP
 * thread, after the first sync byte.
 */
void iap_setup(const int ratenum)
{
    iap_bitrate_set(ratenum);
    iap_remotebtn = BUTTON_NONE;
    iap_running = false;

    if (!iap_started)
    {
        unsigned int tid;

        iap_reset_device(&device);
        queue_init(&iap_queue, true);
        tid = create_thread(iap_thread, thread_stack, sizeof(thread_stack),
                0, "iap"
                IF_PRIO(, PRIORITY_SYSTEM)
                IF_COP(, CPU));
        if (!tid)
            panicf("Could not create iap thread");
        add_event(PLAYBACK_EVENT_TRACK_CHANGE, iap_track_changed);
        iap_started = true;
#ifdef HAVE_IAP_ACCESSORY_POLL
        /* An accessory in the dock at power on may have identified
         * before the UART listened, and some only do so when powered:
         * ask it again, see iap_probe() */
        if (adc_read(ADC_ACCESSORY) < 10)
        {
            probe_at = current_tick + 2*HZ;
            iap_start();
        }
#endif
    }

    /* Only now let the UART interrupt post to the queue */
    iap_setupflag = true;
}

/* Start up on the first received sync byte.
 *
 * NOTE: This is running in interrupt context. Creating threads and
 * allocating memory are not allowed here, so post a message to our own
 * queue and let the iAP thread allocate the buffers.
 */
static void iap_start(void)
{
    static bool malloc_posted = false;

    /* Every sync byte calls this until iap_malloc() has run, so post
     * only once instead of filling the queue */
    if (malloc_posted)
        return;

    malloc_posted = true;
    queue_post(&iap_queue, IAP_EV_MALLOC, 0);
}

static void iap_malloc(void)
{
#ifndef IAP_MALLOC_DYNAMIC
    static unsigned char serbuf[IAP_MALLOC_SIZE];
#endif

    if (iap_running)
        return;

#ifdef IAP_MALLOC_DYNAMIC
    iap_buffer_handle = core_alloc_ex(IAP_MALLOC_SIZE, &iap_buflib_callbacks);
    if (iap_buffer_handle < 0)
        panicf("Could not allocate buffer memory");
    iap_buffers = core_get_data(iap_buffer_handle);
#else
    iap_buffers = serbuf;
#endif

    iap_reset_buffers();
    iap_running = true;

    /* Only tick the iAP thread once an accessory has sent a sync byte */
    timeout_register(&iap_task_tmo, iap_task, MS_TO_TICKS(100),
                     (intptr_t)NULL);
}

void iap_bitrate_set(const int ratenum)
{
    switch(ratenum)
    {
        case 0:
            serial_bitrate(0);
            break;
        case 1:
            serial_bitrate(9600);
            break;
        case 2:
            serial_bitrate(19200);
            break;
        case 3:
            serial_bitrate(38400);
            break;
        case 4:
            serial_bitrate(57600);
            break;
    }
}

/* Message format:
   0xff
   0x55
   length
   mode
   command (2 bytes)
   parameters (0-n bytes)
   checksum (length+mode+parameters+checksum == 0)
*/

/* Frame a payload, from its lingo byte on, and write it to the UART. The
 * bytes go out one by one without yielding, so a frame leaves whole even
 * when another thread sends too.
 */
static void iap_write_frame(const unsigned char *payload, ptrdiff_t len)
{
    unsigned char head[5];
    int i, n = 0, chksum;

    head[n++] = 0xFF;
    head[n++] = 0x55;
    if (len < 256)
    {
        /* Short packet */
        head[n++] = len;
        chksum = len;
    } else {
        /* Long packet */
        head[n++] = 0x00;
        head[n++] = (len >> 8) & 0xFF;
        head[n++] = len & 0xFF;
        chksum = head[3] + head[4];
    }
    for (i = 0; i < len; i++)
        chksum += payload[i];

#if defined(LOGF_ENABLE) && defined(ROCKBOX_HAS_LOGF)
    logf("T: %s", hexstring(payload, len));
#endif
    acclog_packet(ACCLOG_OUT, ACCLOG_SERIAL, payload, len);

    for (i = 0; i < n; i++)
    {
        while(!tx_rdy()) ;
        tx_writec(head[i]);
    }
    for (i = 0; i < len; i++)
    {
        while(!tx_rdy()) ;
        tx_writec(payload[i]);
    }
    while(!tx_rdy()) ;
    tx_writec((0x100 - (chksum & 0xFF)) & 0xFF);
}

/* Send the current content of the TX buffer.
 * This will check for TX buffer overflow and panic, but it might
 * be too late by then (although one would have to overflow the complete
 * RX buffer as well)
 *
 * Only the iAP thread builds packets in the TX buffer: a handler may wait
 * on the disk with one half built, and another thread's packet would
 * overwrite it. Other threads send with iap_send_pkt().
 */
void iap_send_tx(void)
{
    ptrdiff_t txlen;

    txlen = iap_txnext - iap_txpayload;

    if (txlen <= 0)
        return;

    if (txlen > TX_BUFLEN)
        panicf("IAP: TX buffer overflow");

    iap_write_frame(iap_txpayload, txlen);
}

/* Send a whole packet from the caller's memory, from its lingo byte on.
 * It doesn't touch the TX buffer, so any thread may: the radio's tuner
 * from the UI thread, the recording source from audio_set_source().
 */
void iap_send_pkt(const unsigned char * data, const int len)
{
    if (!iap_running)
        return;

    if (len <= 0)
        return;

    if (len > TX_BUFLEN)
        panicf("IAP: TX buffer overflow");

    iap_write_frame(data, len);
}

bool iap_getc(IF_IAP_MP(int port,) const unsigned char x)
{
    struct state_t *s = &frame_state;
    static long pkt_timeout;

    /* Report "still hunting" while IAP is not set up yet, otherwise
     * the serial driver would lock its autobaud detection onto the
     * default bitrate before any real traffic was seen.
     */
    if (!iap_setupflag)
        return true;

    /* Check the time since the last packet arrived. */
    if ((s->state != ST_SYNC) && TIME_AFTER(current_tick, pkt_timeout)) {
        /* Packet timeouts only make sense while not waiting for the
         * sync byte */
         if (s->state != ST_SOF)
             iap_rx_cut_off++;
         s->state = ST_SYNC;
         return iap_getc(IF_IAP_MP(port,) x);
    }


    /* run state machine to detect and extract a valid frame */
    switch (s->state) {
    case ST_SYNC:
        if (x == 0xFF) {
            /* The IAP infrastructure is started by the first received sync
             * byte. It takes a while to spin up, so do not advance the state
             * machine until it has started.
             */
            if (!iap_running)
            {
                iap_start();
                break;
            }
            iap_rxnext = iap_rxpayload;
            s->state = ST_SOF;
        }
        break;
    case ST_SOF:
        if (x == 0x55) {
            /* received a valid sync/SOF pair */
            s->state = ST_LEN;
        } else {
            s->state = ST_SYNC;
            return iap_getc(IF_IAP_MP(port,) x);
        }
        break;
    case ST_LEN:
        s->check = x;
        s->count = 0;
        if (x == 0) {
            /* large packet */
            s->state = ST_LENH;
        } else {
            /* small packet. Compare by addition: iap_rxlen is unsigned,
             * so (iap_rxlen-2) wraps once the buffer is within a byte of
             * full, and every frame would then be accepted. */
            if ((uint32_t)x + 2 > iap_rxlen)
            {
                /* Packet too long for buffer */
                iap_rx_too_long++;
                s->state = ST_SYNC;
                break;
            }
            s->len = x;
            s->state = ST_DATA;
            put_u16(iap_rxnext, s->len);
            iap_rxnext += 2;
        }
        break;
    case ST_LENH:
        s->check += x;
        s->len = x << 8;
        s->state = ST_LENL;
        break;
    case ST_LENL:
        s->check += x;
        s->len += x;
        if ((s->len == 0) || ((uint32_t)s->len + 2 > iap_rxlen)) {
            /* invalid length */
            iap_rx_too_long++;
            s->state = ST_SYNC;
            break;
        } else {
            s->state = ST_DATA;
            put_u16(iap_rxnext, s->len);
            iap_rxnext += 2;
        }
        break;
    case ST_DATA:
        s->check += x;
        *(iap_rxnext++) = x;
        s->count += 1;
        if (s->count == s->len) {
            s->state = ST_CHECK;
        }
        break;
    case ST_CHECK:
        s->check += x;
        if ((s->check & 0xFF) == 0) {
            /* done, received a valid frame */
            iap_rxlen -= (s->len + 2);
            iap_rxpayload = iap_rxnext;
            iap_rx_frames++;
            iap_post_once(&msg_queued, IAP_EV_MSG_RCVD);
        } else {
            /* Invalid frame */
            iap_rx_bad_sum++;
        }
        s->state = ST_SYNC;
        break;
    default:
#ifdef LOGF_ENABLE
           logf("Unhandled iap state %d", (int) s->state);
#else
           panicf("Unhandled iap state %d", (int) s->state);
#endif
        break;
    }

    pkt_timeout = current_tick + IAP_PKT_TIMEOUT;

    /* return true while still hunting for the sync and start-of-frame byte */
    return (s->state == ST_SYNC) || (s->state == ST_SOF);
}

void iap_get_trackinfo(const unsigned int track, struct mp3entry* id3)
{
    int tracknum;
    struct playlist_track_info info;
    struct mp3entry *current = NULL;

    tracknum = track;

    tracknum += playlist_get_first_index(NULL);
    if(tracknum >= playlist_amount())
        tracknum -= playlist_amount();

    /* The playback engine only has the current track's metadata while
     * playing. When stopped, e.g. right after the saved playlist was
     * loaded, it is empty and the track would be listed without a name. */
    if (audio_status() & AUDIO_STATUS_PLAY)
        current = audio_current_track();

    if (playlist_get_track_info(NULL, tracknum, &info) < 0)
        info.filename[0] = '\0';

    /* Read the id3 from disk if the track is not the one playing. Right
     * after a skip, the playlist is at the new track before the playback
     * engine has switched to it, so compare the files too: an accessory
     * that asks for the new track's title right away would get the old
     * one's, and may not ask again. Playback drops leading directories
     * of a playlist entry that don't exist, so a track that plays may
     * not be read by the name in the playlist; keep the playing track's
     * then. */
    if (current && playlist_get_current()->index == tracknum &&
        !strcmp(current->path, info.filename))
    {
        /* not memcpy(): the copy's tags would point into the playing
           track's entry, which playback writes over at a track change */
        copy_mp3entry(id3, current);
    }
    /* memset(id3, 0, sizeof(*id3)) --get_metadata does this for us */
    else if (!get_metadata(id3, -1, info.filename))
    {
        if (current && playlist_get_current()->index == tracknum)
            copy_mp3entry(id3, current);
        else
            strlcpy(id3->path, info.filename, sizeof(id3->path));
    }

    /* An untagged file, e.g. a voice recording, has no title. The
     * database lists it by its file name, so send that rather than an
     * empty title. */
    if (!id3->title || !id3->title[0])
    {
        const char *name = strrchr(id3->path, '/');
        id3->title = (char *)(name ? name + 1 : id3->path);
    }
}

/* Set while the playlist loaded by iap_load_playlist_ui() has not been
 * started yet */
static bool resume_playlist_loaded = false;
/* Loading is only done once per boot: if the saved playlist can't be
 * loaded, every later database query would wait for it again.
 * POSTED: the UI thread has been asked to load it, LOADING: it is. */
enum { RESUME_IDLE, RESUME_POSTED, RESUME_LOADING, RESUME_DONE };
static volatile int resume_load_state = RESUME_IDLE;
static long resume_post_tick;
/* Requests the UI thread didn't take, or loads that failed. After two,
 * accessories get the answers for an empty playlist again. */
static int resume_load_failures = 0;
#define RESUME_MAX_FAILURES 2

static void resume_load_failed(void)
{
    resume_load_state = (++resume_load_failures < RESUME_MAX_FAILURES) ?
                        RESUME_IDLE : RESUME_DONE;
}

static bool resume_playlist_wanted(void)
{
    return playlist_amount() <= 0 &&
           global_status.resume_index != -1 &&
           !(audio_status() & AUDIO_STATUS_PLAY);
}

/* As resume_playlist_wanted(), but while RockWheel's boot or Updating
 * Library runs (root_menu_playlist_ready()), or a quiet load fills the list
 * (playlist_preload_running()), a resume point with nothing playing is
 * enough: the count so far may be a part of the list, and the accessory
 * isn't told that. Updating Library after USB loads it at the end of its
 * steps; the boot's load is owed to the main menu's idle
 * (playlist_preload_later()), which may be running it now. */
static bool resume_playlist_maybe_wanted(void)
{
    if (!root_menu_playlist_ready() || playlist_preload_running())
        return global_status.resume_index != -1 &&
               !(audio_status() & AUDIO_STATUS_PLAY);
    return resume_playlist_wanted();
}

/* An accessory that powers the iPod up starts browsing before the user
 * resumed playback, while the current playlist is still empty. It then
 * finds no tracks and gives up until it is reconnected. Returns true
 * when the saved playlist would give it something to show and hasn't
 * been loaded yet, or is still loading.
 */
bool iap_resume_playlist_pending(void)
{
    if (resume_load_state == RESUME_POSTED ||
        resume_load_state == RESUME_LOADING)
        return true;
    /* Once the boot is over, and no quiet load is filling the list, as the
     * boot's owed one at the main menu, with the list loaded or nothing to
     * load, it is done for this boot, as after a load: a later Updating
     * Library, while the gate is closed, doesn't hold queries again */
    if (resume_load_state == RESUME_IDLE && root_menu_playlist_ready()
        && !playlist_preload_running() && !resume_playlist_wanted())
        resume_load_state = RESUME_DONE;
    return resume_load_state == RESUME_IDLE && resume_playlist_maybe_wanted();
}

/* Load the saved playlist without starting playback, quietly, as
 * RockWheel's boot does (playlist_preload()), and on the UI thread, where
 * RockWheel's own loads of the playlist run: ask it to, then wait with
 * iap_wait_resume_playlist().
 */
void iap_load_resume_playlist(void)
{
    /* Not during RockWheel's boot or Updating Library's steps, whose loops
     * pass system events on: a load there would run in the middle of their
     * work, and after USB, Updating Library's own preload at their end may
     * load the list. The request is asked again until then
     * (iap_wait_resume_playlist()). Asked during the boot's owed load at the
     * main menu (playlist_preload_running()): its event stops that load,
     * which is given up as soon as one waits, and the request's own load
     * then reads the list whole. */
    if (resume_load_state != RESUME_IDLE || !root_menu_playlist_ready())
        return;
    resume_load_state = RESUME_POSTED;
    resume_post_tick = current_tick;
    button_queue_post(SYS_IAP_LOAD_PLAYLIST, 0);
}

/* Wait at most timeout ticks for the load. Returns true once it is done
 * or has been given up. */
bool iap_wait_resume_playlist(long timeout)
{
    long end = current_tick + timeout;

    while (resume_load_state != RESUME_DONE && TIME_BEFORE(current_tick, end))
    {
        /* not asked yet: unless a preload has loaded it meanwhile, which is
         * known once RockWheel lets it be asked and no quiet load is filling
         * the list, asked then. After the boot its load may still be owed to
         * the main menu, or running there: the request is then the first, or
         * stops it and loads the list itself. */
        if (resume_load_state == RESUME_IDLE)
        {
            if (!resume_playlist_maybe_wanted())
            {
                resume_load_state = RESUME_DONE;
                break;
            }
            iap_load_resume_playlist();
        }
        /* The screen showing may not pass system events on, as some
         * plugins don't. Forget a request not taken within 2 s, so that
         * a late event is ignored. */
        if (resume_load_state == RESUME_POSTED &&
            TIME_AFTER(current_tick, resume_post_tick + 2*HZ))
        {
            resume_load_failed();
            break;
        }
        sleep(HZ/20);
        /* the accessory gone, or the computer given the disk */
        if (iap_reply_must_stop())
            break;
    }
    return resume_load_state == RESUME_DONE;
}

/* SYS_IAP_LOAD_PLAYLIST, on the UI thread */
void iap_load_playlist_ui(void)
{
    if (resume_load_state != RESUME_POSTED)
        return;
    resume_load_state = RESUME_LOADING;
    /* Check again: the user may have resumed playback meanwhile */
    if (resume_playlist_wanted())
    {
        /* as RockWheel's boot loads it: nothing shown and no keys read,
         * and given up after 5 s */
        if (playlist_preload())
            resume_playlist_loaded = true;
        else if (playlist_amount() <= 0)
        {
            /* it may load later, for example once a plugin that took
             * the buffer has exited */
            resume_load_failed();
            return;
        }
    }
    resume_load_state = RESUME_DONE;
}

/* Music can't start from stopped now: a database commit holds the memory the
 * audio buffer needs (tagcache_commit_holds_memory()). The accessory's
 * command is answered as failed then, as with nothing to play.
 */
bool iap_start_held_off(void)
{
#ifdef HAVE_TAGCACHE
    return tagcache_commit_holds_memory();
#else
    return false;
#endif
}

/* Start playback of the current playlist when stopped, or resume it
 * when paused. Returns false when there is nothing to play, or it can't
 * start now (iap_start_held_off()).
 */
bool iap_play_or_resume(void)
{
    int index;

    /* or stopped to go on after, as while the skins load
       (audio_reload_held()): from its place, not started afresh */
    if ((audio_status() & AUDIO_STATUS_PLAY) || audio_reload_held())
    {
        resume_playlist_loaded = false;
        audio_resume();
        return true;
    }

    if (playlist_amount() <= 0 || iap_start_held_off())
        return false;

    /* continue where the user left off: in the list loaded for the
     * accessory, or the one RockWheel's boot preloaded, not started since */
    if ((resume_playlist_loaded || playlist_resumed())
        && global_status.resume_index != -1)
    {
        resume_playlist_loaded = false;
        playlist_resume_track(global_status.resume_index,
                              global_status.resume_crc32,
                              global_status.resume_elapsed,
                              global_status.resume_offset);
        return true;
    }

    index = playlist_get_current()->index;
    playlist_start(index >= 0 ? index : 0, 0, 0);
    return true;
}

/* Hold a remote seek button until iap_seek_stop(), or until the
 * timeout releases it should the accessory never end the seek */
void iap_seek_start(bool forward)
{
    pb_seeking = forward ? 0x02 : 0x03;
    iap_remotebtn = forward ? BUTTON_RC_RIGHT : BUTTON_RC_LEFT;
    iap_repeatbtn = 2;
    iap_timeoutbtn = IAP_SEEK_TIMEOUT;
}

void iap_seek_stop(void)
{
    if (iap_timeoutbtn == 0)
        return;

    pb_seek_stopped = pb_seeking;
    pb_seeking = 0;

    /* Let the button driver see the release before the next packet */
    iap_remotebtn = BUTTON_NONE;
    iap_repeatbtn = 2;
    iap_timeoutbtn = 0;
}

/* 1 while a seek forward is held, -1 back, 0 for none */
int iap_seek_dir(void)
{
    if (pb_seeking == 0x02)
        return 1;
    if (pb_seeking == 0x03)
        return -1;
    return 0;
}

uint32_t iap_get_trackpos(void)
{
    struct mp3entry *id3 = audio_current_track();

    return id3->elapsed;
}

/* The index of the current track as the accessory counts them, from
 * first_index on. Under shuffle the current track can come before
 * first_index in the playlist, so wrap the difference around.
 */
uint32_t iap_get_trackindex(void)
{
    struct playlist_info* playlist = playlist_get_current();
    int index = playlist->index - playlist->first_index;

    if (index < 0)
        index += playlist->amount;

    return index;
}

/* PlayStatusChangeNotification without extra data */
static void send_play_status(unsigned char status)
{
    IAP_TX_INIT4(0x04, 0x0027);
    IAP_TX_PUT(status);

    iap_send_tx();
}

/* SHUFFLE_OFF, _SONGS or _ALBUMS, or the user's _EXCEPT_ALBUMS restored, as
 * Settings' Shuffle sets it (shuffle_playlist_callback()): a list playing or
 * paused is put in the new order, but for a show's episodes or a book's
 * parts, as they were marked when the list was made: this is the iap
 * thread's, which can't ask the lists (tagtree_queue_in_order()); a stopped
 * one keeps its order */
static void apply_shuffle(int mode)
{
    if (global_settings.playlist_shuffle == mode)
        return;

    global_settings.playlist_shuffle = mode;
    playlist_reorder_asked(mode, false);
}

unsigned char iap_shuffle_byte(void)
{
    const int mode = global_settings.playlist_shuffle;
    return mode == SHUFFLE_EXCEPT_ALBUMS ? SHUFFLE_SONGS : mode;
}

/* The mode an accessory asks for, as it is to be set: Tracks with Except
 * Albums set, which it reports as Tracks (iap_shuffle_byte()), is set
 * already, so Except Albums stays */
static int iap_shuffle_asked(int mode)
{
    return mode == SHUFFLE_SONGS
           && global_settings.playlist_shuffle == SHUFFLE_EXCEPT_ALBUMS ?
           SHUFFLE_EXCEPT_ALBUMS : mode;
}

static void apply_repeat(int mode)
{
    if (global_settings.repeat_mode == mode)
        return;

    global_settings.repeat_mode = mode;
    if (audio_status() & AUDIO_STATUS_PLAY)
        audio_flush_and_reload_tracks();
}

/* Put back the shuffle and repeat modes an accessory changed with the
 * Restore on Exit byte set, once it is gone: each only if it is still the
 * accessory's */
static void iap_restore_modes(void)
{
    if (!iap_restore_pending)
        return;

    iap_restore_pending = false;
    if (iap_saved_shuffle < 0 && iap_saved_repeat < 0)
        return;
    if (iap_saved_shuffle >= 0
        && global_settings.playlist_shuffle == iap_acc_shuffle)
        apply_shuffle(iap_saved_shuffle);
    if (iap_saved_repeat >= 0 && global_settings.repeat_mode == iap_acc_repeat)
        apply_repeat(iap_saved_repeat);
    iap_saved_shuffle = -1;
    iap_saved_repeat = -1;
    /* Anything that saved the settings meanwhile wrote the accessory's
     * modes to disk */
    settings_save();
}

/* Set once the modes are final for this power cycle */
static bool iap_modes_final = false;

/* Called at shutdown on the UI thread, after playback stopped: keep the
 * modes an accessory changed with Restore on Exit off disk. save_playlist
 * is false where the playlist won't be saved.
 */
void iap_prepare_shutdown(bool save_playlist)
{
    /* Playback has stopped, so only the settings go back: the playlist is
     * saved in the order it has, as after Shuffle is changed in Settings
     * while stopped (apply_shuffle()) */
    (void)save_playlist;
    iap_modes_final = true;
    if (iap_saved_shuffle >= 0
        && global_settings.playlist_shuffle == iap_acc_shuffle)
        global_settings.playlist_shuffle = iap_saved_shuffle;
    if (iap_saved_repeat >= 0 && global_settings.repeat_mode == iap_acc_repeat)
        global_settings.repeat_mode = iap_saved_repeat;
    iap_saved_shuffle = -1;
    iap_saved_repeat = -1;
}

/* SetShuffle. With restore set, the change lasts until the accessory
 * detaches and isn't saved; otherwise it is kept like a change made on
 * the iPod. */
void iap_set_shuffle(int mode, bool restore)
{
    if (iap_modes_final)
        return;
    /* finish restoring for a previous session first */
    iap_restore_modes();
    mode = iap_shuffle_asked(mode);

    if (restore)
    {
        /* the user's: one chosen on the iPod since the last such change
           is the one to put back */
        if (iap_saved_shuffle < 0
            || global_settings.playlist_shuffle != iap_acc_shuffle)
            iap_saved_shuffle = global_settings.playlist_shuffle;
        /* before the apply, which may yield to a power-off's
           iap_prepare_shutdown() */
        iap_acc_shuffle = mode;
        apply_shuffle(mode);
    }
    else
    {
        bool was_temporary = iap_saved_shuffle >= 0;

        iap_saved_shuffle = -1;
        if (was_temporary || global_settings.playlist_shuffle != mode)
        {
            apply_shuffle(mode);
            settings_save();
        }
    }
}

/* SetRepeat, see iap_set_shuffle() */
void iap_set_repeat(int mode, bool restore)
{
    if (iap_modes_final)
        return;
    iap_restore_modes();

    if (restore)
    {
        if (iap_saved_repeat < 0 || global_settings.repeat_mode != iap_acc_repeat)
            iap_saved_repeat = global_settings.repeat_mode;
        iap_acc_repeat = mode;
        apply_repeat(mode);
    }
    else
    {
        bool was_temporary = iap_saved_repeat >= 0;

        iap_saved_repeat = -1;
        if (was_temporary || global_settings.repeat_mode != mode)
        {
            apply_repeat(mode);
            settings_save();
        }
    }
}

void iap_periodic(void)
{
    static int count;
    static int pb_count;
    static unsigned int noted_bad_sum, noted_too_long, noted_cut_off;

    if(!iap_setupflag) return;

#ifdef HAVE_IAP_ACCESSORY_POLL
    iap_accessory_poll();
    iap_probe();
#endif
#if CONFIG_TUNER
    rmt_tuner_periodic();
#endif

    if (iap_rx_bad_sum != noted_bad_sum || iap_rx_too_long != noted_too_long
        || iap_rx_cut_off != noted_cut_off)
    {
        noted_bad_sum = iap_rx_bad_sum;
        noted_too_long = iap_rx_too_long;
        noted_cut_off = iap_rx_cut_off;
        /* frames, if none came whole: an accessory spoke, and the log, with
         * the boot probe's notes, is written */
        acclog_mark();
        acclog_note("serial since start: %u frames taken; thrown away: %u"
                    " bad checksum, %u too long, %u cut off", iap_rx_frames,
                    noted_bad_sum, noted_too_long, noted_cut_off);
    }

    if (iap_unmute_pending)
    {
        iap_unmute_pending = false;
        if (!device.mute)
            setvol();
    }

    /* setvol() makes a volume changed on the player audible, which lifts
     * an accessory's mute. The volume notification reports it. */
    if (device.mute && (global_status.volume != iap_mute_volume))
        device.mute = false;

    iap_restore_modes();

    /* Handle pending authentication tasks */
    switch (device.auth.state)
    {
        case AUST_INIT:
        {
            /* Send out GetDevAuthenticationInfo */
            IAP_TX_INIT(0x00, 0x14);

            iap_send_tx();
            device.auth.state = AUST_CERTREQ;
            break;
        }

        case AUST_CERTDONE:
        {
            /* Send out GetDevAuthenticationSignature, with
             * 20 bytes of challenge and a retry counter of 1.
             * Since we do not really care about the content of the
             * challenge we just use the first 20 bytes of whatever
             * is in the RX buffer right now.
             */
            IAP_TX_INIT(0x00, 0x17);
            IAP_TX_PUT_DATA(iap_rxstart,
                        (device.auth.version == 0x100) ? 16 : 20);
            IAP_TX_PUT(0x01);

            iap_send_tx();
            device.auth.state = AUST_CHASENT;
            break;
        }

        default:
        {
            break;
        }
    }

    /* Time out button down events */
    if (iap_timeoutbtn)
        iap_timeoutbtn -= 1;

    if (!iap_timeoutbtn)
    {
        /* a seek the accessory never ended has been released */
        if (pb_seeking)
        {
            pb_seek_stopped = pb_seeking;
            pb_seeking = 0;
        }
        iap_remotebtn = BUTTON_NONE;
        iap_repeatbtn = 0;
        iap_btnshuffle = false;
        iap_btnrepeat = false;
        iap_btnstop = false;
    }

    /* Handle power down messages. This is a one-shot event: a shutdown
     * can be cancelled, and a latched flag would then tell the next
     * accessory to identify that we are going down.
     */
    if (iap_shutdown)
    {
        iap_shutdown = false;

        if (device.do_power_notify)
        {
            /* NotifyiPodStateChange */
            IAP_TX_INIT(0x00, 0x23);
            IAP_TX_PUT(0x01);

            iap_send_tx();

            /* No further actions, we're going down */
            iap_reset_device(&device);
            return;
        }
    }

    /* Handle GetAccessoryInfo messages */
    if (device.accinfo == ACCST_INIT)
    {
        /* GetAccessoryInfo */
        IAP_TX_INIT(0x00, 0x27);
        IAP_TX_PUT(0x00);

        iap_send_tx();
        device.accinfo = ACCST_SENT;
    }

    /* Do not send requests for device information while
     * an authentication is still running, this seems to
     * confuse some devices
     */
    if (!DEVICE_AUTH_RUNNING && (device.accinfo == ACCST_DATA))
    {
        int first_set;

        /* Find the first bit set in the capabilities field,
         * ignoring those we already asked for
         */
        first_set = find_first_set_bit(device.capabilities & (~device.capabilities_queried));

        if (first_set != 32)
        {
            /* Add bit to queried cababilities */
            device.capabilities_queried |= BIT_N(first_set);

            switch (first_set)
            {
                /* Name */
                case 0x01:
                /* Firmware version */
                case 0x04:
                /* Hardware version */
                case 0x05:
                /* Manufacturer */
                case 0x06:
                /* Model number */
                case 0x07:
                /* Serial number */
                case 0x08:
                /* Maximum payload size */
                case 0x09:
                {
                    IAP_TX_INIT(0x00, 0x27);
                    IAP_TX_PUT(first_set);

                    iap_send_tx();
                    break;
                }

                /* Minimum supported iPod firmware version */
                case 0x02:
                {
                    IAP_TX_INIT(0x00, 0x27);
                    IAP_TX_PUT(2);
                    IAP_TX_PUT_U32(IAP_IPOD_MODEL);
                    IAP_TX_PUT(IAP_IPOD_FIRMWARE_MAJOR);
                    IAP_TX_PUT(IAP_IPOD_FIRMWARE_MINOR);
                    IAP_TX_PUT(IAP_IPOD_FIRMWARE_REV);

                    iap_send_tx();
                    break;
                }

                /* Minimum supported lingo version. Queries Lingo 0 */
                case 0x03:
                {
                    IAP_TX_INIT(0x00, 0x27);
                    IAP_TX_PUT(3);
                    IAP_TX_PUT(0);

                    iap_send_tx();
                    break;
                }
            }

            device.accinfo = ACCST_SENT;
        }
    }

    /* Extended Interface PlayStatusChangeNotification */
    {
        bool stopped = !(audio_status() & AUDIO_STATUS_PLAY);
        bool basic = (interface_state == IST_EXTENDED) &&
                     (device.pb_notifications & BIT_N(0));

        /* Playback stopped */
        if (!stopped)
            pb_stopped_ticks = 0;
        else if (pb_stopped_ticks < 2 && ++pb_stopped_ticks == 2 && basic)
            send_play_status(0x00);

        /* Playback forward or backward seek stop */
        if (pb_seek_stopped)
        {
            if (basic)
                send_play_status(pb_seek_stopped);
            pb_seek_stopped = 0;
        }
    }

    if (device.pb_track_changed)
    {
        device.pb_track_changed = false;

        /* Track index */
        if ((interface_state == IST_EXTENDED) &&
            (device.pb_notifications & BIT_N(2)))
        {
            IAP_TX_INIT4(0x04, 0x0027);
            IAP_TX_PUT(0x01);
            IAP_TX_PUT_U32(iap_get_trackindex());

            iap_send_tx();
        }
    }

    if ((interface_state == IST_EXTENDED) &&
        (device.pb_notifications & BIT_N(3)))
    {
        /* Track position, at most every 500ms, and only when it has
         * changed: nothing is sent while paused or stopped */
        if (++pb_count >= 5)
        {
            uint32_t t = iap_get_trackpos();

            pb_count = 0;

            if (t != device.pb_trackpos_ms)
            {
                IAP_TX_INIT4(0x04, 0x0027);
                IAP_TX_PUT(0x04);
                IAP_TX_PUT_U32(t);

                iap_send_tx();

                device.pb_trackpos_ms = t;
            }
        }
    }

    if (!device.do_notify) return;
    if (device.notifications == 0) return;

    /* Volume changes are checked every 100ms */
    if (device.notifications & (BIT_N(4) | BIT_N(16)))
    {
        unsigned char volume = iap_volume_to_ui_byte(global_status.volume);

        if ((device.volume != volume) || (device.mute_notified != device.mute))
        {
            /* Mute/UI volume */
            if (device.notifications & BIT_N(4))
            {
                IAP_TX_INIT(0x03, 0x09);
                IAP_TX_PUT(0x04);
                IAP_TX_PUT(device.mute ? 0x01 : 0x00);
                IAP_TX_PUT(device.mute ? 0x00 : volume);
                device.changed_notifications |= BIT_N(4);

                iap_send_tx();
            }

            /* Mute/UI/Absolute volume */
            if (device.notifications & BIT_N(16))
            {
                IAP_TX_INIT(0x03, 0x09);
                IAP_TX_PUT(0x10);
                IAP_TX_PUT(device.mute ? 0x01 : 0x00);
                IAP_TX_PUT(device.mute ? 0x00 : volume);
                IAP_TX_PUT(device.mute ? 0x00 :
                           iap_volume_to_byte(global_status.volume));
                device.changed_notifications |= BIT_N(16);

                iap_send_tx();
            }

            device.volume = volume;
            device.mute_notified = device.mute;
        }
    }

    /* All other events are sent every 500ms */
    count += 1;
    if (count < 5) return;

    count = 0;

    /* RemoteEventNotification */

    /* Track position (ms)  or Track position (s) */
    if (device.notifications & (BIT_N(0) | BIT_N(15)))
    {
        uint32_t t;
        uint16_t ts;
        bool changed = false;

        t = iap_get_trackpos();
        ts = (t / 1000) & 0xFFFF;

        if ((device.notifications & BIT_N(0)) && (device.trackpos_ms != t))
        {
            IAP_TX_INIT(0x03, 0x09);
            IAP_TX_PUT(0x00);
            IAP_TX_PUT_U32(t);
            device.changed_notifications |= BIT_N(0);
            changed = true;

            iap_send_tx();
        }

        if ((device.notifications & BIT_N(15)) && (device.trackpos_s != ts)) {
            IAP_TX_INIT(0x03, 0x09);
            IAP_TX_PUT(0x0F);
            IAP_TX_PUT_U16(ts);
            device.changed_notifications |= BIT_N(15);
            changed = true;

            iap_send_tx();
        }

        if (changed)
        {
            device.trackpos_ms = t;
            device.trackpos_s = ts;
        }
    }

    /* Track index */
    if (device.notifications & BIT_N(1))
    {
        uint32_t index;

        index = iap_get_trackindex();

        if (device.track_index != index) {
            IAP_TX_INIT(0x03, 0x09);
            IAP_TX_PUT(0x01);
            IAP_TX_PUT_U32(index);
            device.changed_notifications |= BIT_N(1);

            iap_send_tx();

            device.track_index = index;
        }
    }

    /* Chapter index */
    if (device.notifications & BIT_N(2))
    {
        uint32_t index;

        index = iap_get_trackindex();

        if (device.track_index != index)
        {
            IAP_TX_INIT(0x03, 0x09);
            IAP_TX_PUT(0x02);
            IAP_TX_PUT_U32(index);
            IAP_TX_PUT_U16(0);
            IAP_TX_PUT_U16(0xFFFF);
            device.changed_notifications |= BIT_N(2);

            iap_send_tx();

            device.track_index = index;
        }
    }

    /* Play status */
    if (device.notifications & BIT_N(3))
    {
        unsigned char play_status;

        play_status = audio_status();
        if (device.play_status != play_status)
        {
			/* If play_status = PAUSE/STOP we should mute else
			 * we should unmute
			 * 0 = Stopped
			 * 1 = Playing
			 * 2 = Pause
			 * 3 = Play/Pause
			 */
            IAP_TX_INIT(0x03, 0x09);
            IAP_TX_PUT(0x03);
            if (play_status & AUDIO_STATUS_PLAY) {
                /* Playing or paused */
                if (play_status & AUDIO_STATUS_PAUSE) {
                    /* Paused */
                    IAP_TX_PUT(0x02);
                } else {
                    /* Playing */
                    IAP_TX_PUT(0x01);
                }
            } else {
                IAP_TX_PUT(0x00);
            }
            device.changed_notifications |= BIT_N(3);

            iap_send_tx();

            device.play_status = play_status;
            /* The Radio Remote's tuner isn't switched here: the play
             * status is the music's, and only the radio screen powers the
             * tuner (radio.c), or music starting would turn it on */
        }
    }

    /* Power/Battery */
    if (device.notifications & BIT_N(5))
    {
        unsigned char power_state;
        unsigned char battery_l;

        power_state = charger_input_state;
        battery_l = battery_level();

        if ((device.power_state != power_state) || (device.battery_level != battery_l))
        {
            IAP_TX_INIT(0x03, 0x09);
            IAP_TX_PUT(0x05);

            iap_fill_power_state();
            device.changed_notifications |= BIT_N(5);

            iap_send_tx();

            device.power_state = power_state;
            device.battery_level = battery_l;
        }
    }

    /* Equalizer state
     * This is not handled yet.
     *
     * TODO: Fix equalizer handling
     */

    /* Shuffle */
    if (device.notifications & BIT_N(7))
    {
        unsigned char shuffle;

        shuffle = iap_shuffle_byte();

        if (device.shuffle != shuffle)
        {
            IAP_TX_INIT(0x03, 0x09);
            IAP_TX_PUT(0x07);
            IAP_TX_PUT(shuffle);
            device.changed_notifications |= BIT_N(7);

            iap_send_tx();

            device.shuffle = shuffle;
        }
    }

    /* Repeat */
    if (device.notifications & BIT_N(8))
    {
        unsigned char repeat;

        repeat = global_settings.repeat_mode;

        if (device.repeat != repeat)
        {
            IAP_TX_INIT(0x03, 0x09);
            IAP_TX_PUT(0x08);
            switch (repeat)
            {
                case REPEAT_OFF:
                {
                    IAP_TX_PUT(0x00);
                    break;
                }

                case REPEAT_ONE:
                {
                    IAP_TX_PUT(0x01);
                    break;
                }

                case REPEAT_ALL:
                {
                    IAP_TX_PUT(0x02);
                    break;
                }

                default:
                {
                    /* REPEAT_SHUFFLE and REPEAT_AB have no encoding of
                     * their own. Both continue over the whole playlist,
                     * so report "all" rather than leave out the data byte.
                     */
                    IAP_TX_PUT(0x02);
                    break;
                }
            }
            device.changed_notifications |= BIT_N(8);

            iap_send_tx();

            device.repeat = repeat;
        }
    }

    /* Date/Time */
    if (device.notifications & BIT_N(9))
    {
        struct tm* tm;

        tm = get_time();

        /* Only the fields that are sent: the seconds change every
         * second */
        if ((tm->tm_year != device.datetime.tm_year) ||
            (tm->tm_mon != device.datetime.tm_mon) ||
            (tm->tm_mday != device.datetime.tm_mday) ||
            (tm->tm_hour != device.datetime.tm_hour) ||
            (tm->tm_min != device.datetime.tm_min))
        {
            IAP_TX_INIT(0x03, 0x09);
            IAP_TX_PUT(0x09);
            /* tm_year counts from 1900, iAP wants the full year */
            IAP_TX_PUT_U16(tm->tm_year + 1900);

            /* Month */
            IAP_TX_PUT(tm->tm_mon+1);

            /* Day */
            IAP_TX_PUT(tm->tm_mday);

            /* Hour */
            IAP_TX_PUT(tm->tm_hour);

            /* Minute */
            IAP_TX_PUT(tm->tm_min);

            device.changed_notifications |= BIT_N(9);

            iap_send_tx();

            memcpy(&(device.datetime), tm, sizeof(struct tm));
        }
    }

    /* Alarm
     * This is not supported yet.
     *
     * TODO: Fix alarm handling
     */

    /* Backlight
     * This is not supported yet.
     *
     * TODO: Fix backlight handling
     */

    /* Hold switch */
    if (device.notifications & BIT_N(0x0C))
    {
        unsigned char hold;

        hold = button_hold();
        if (device.hold != hold) {
            IAP_TX_INIT(0x03, 0x09);
            IAP_TX_PUT(0x0C);
            IAP_TX_PUT(hold?0x01:0x00);

            device.changed_notifications |= BIT_N(0x0C);

            iap_send_tx();

            device.hold = hold;
        }
    }

    /* Sound check
     * This is not supported yet.
     *
     * TODO: Fix sound check handling
     */

    /* Audiobook check
     * This is not supported yet.
     *
     * TODO: Fix audiobook handling
     */
}

/* Change the current interface state.
 * On a change from IST_EXTENDED to IST_STANDARD, or from IST_STANDARD
 * to IST_EXTENDED, pause playback, if playing
 */
void iap_interface_state_change(const enum interface_state new)
{
    /* Settings changed with Restore on Exit last until the accessory
     * leaves the Extended Interface */
    if (interface_state == IST_EXTENDED && new != IST_EXTENDED &&
        (iap_saved_shuffle >= 0 || iap_saved_repeat >= 0))
        iap_restore_pending = true;

    if (((interface_state == IST_EXTENDED) && (new == IST_STANDARD)) ||
        ((interface_state == IST_STANDARD) && (new == IST_EXTENDED))) {
        /* Pause the engine directly: outside the WPS a synthetic Play
         * button would activate the selected item instead */
        if (audio_status() == AUDIO_STATUS_PLAY)
        {
            audio_pause();
        }
    }

    interface_state = new;
}

static void iap_handlepkt_mode5(const unsigned int len, const unsigned char *buf)
{
    /* The Accessory Power lingo only has BeginHighPower (0x02) and
     * EndHighPower (0x03), and both are sent by the iPod. An accessory
     * has nothing to send here, and the lingo has no acknowledgement,
     * so ignore whatever arrives.
     */
    (void) len;
    (void) buf;
}

void iap_handlepkt(void)
{
    int level;
    int length;
    unsigned int discards;

    if(!iap_setupflag) return;
    if(!iap_running) return;

    /* The number of queued IAP_EV_MSG_RCVD events does not reliably
     * match the number of complete packets in the RX buffer, since
     * the event queue can overflow during input bursts. Drain every
     * complete packet instead, they occupy the buffer from
     * iap_rxstart up to iap_rxpayload.
     */
    while (iap_rxpayload != iap_rxstart)
    {
        /* if we are waiting for a remote button to go out,
           delay the handling of the new packet */
        if(iap_repeatbtn)
        {
            iap_post_once(&msg_queued, IAP_EV_MSG_RCVD);
            sleep(1);
            return;
        }

        discards = iap_rx_discards;

        /* handle command by mode */
        length = get_u16(iap_rxstart);
#if defined(LOGF_ENABLE) && defined(ROCKBOX_HAS_LOGF)
        logf("R: %s", hexstring(iap_rxstart+2, (length)));
#endif

        /* A corrupt length would walk iap_rxpayload past the start of
         * the buffer, so stop draining and resynchronise instead.
         */
        if ((length + 2) > (iap_rxpayload - iap_rxstart))
        {
            level = disable_irq_save();
            iap_rxnext = iap_rxstart;
            iap_rxpayload = iap_rxstart;
            iap_rxlen = RX_BUFLEN+2;
            frame_state.state = ST_SYNC;
            restore_irq(level);
            return;
        }

        if (length != 0) {
            unsigned char mode = *(iap_rxstart+2);

            acclog_packet(ACCLOG_IN, ACCLOG_SERIAL, iap_rxstart+2, length);
            reply_stopped = false;
            switch (mode) {
            case 0: iap_handlepkt_mode0(length, iap_rxstart+2); break;
#ifdef HAVE_LINE_REC
            case 1: iap_handlepkt_mode1(length, iap_rxstart+2); break;
#endif
            case 2: iap_handlepkt_mode2(length, iap_rxstart+2); break;
            case 3: iap_handlepkt_mode3(length, iap_rxstart+2); break;
            case 4: iap_handlepkt_mode4(length, iap_rxstart+2); break;
            case 5: iap_handlepkt_mode5(length, iap_rxstart+2); break;
#if CONFIG_TUNER
            case 7: iap_handlepkt_mode7(length, iap_rxstart+2); break;
#endif
            }
        }

        /* Remove the handled packet from the RX buffer
         * This needs to be done with interrupts disabled, to make
         * sure the buffer and the pointers into it are handled
         * cleanly
         */
        level = disable_irq_save();
        if (discards != iap_rx_discards)
        {
            /* iap_reset_state() emptied the buffer while the packet
             * was being handled, there is nothing left to remove */
            restore_irq(level);
            continue;
        }
        /* Move only what is buffered: the complete packets still to
         * handle and the frame being received, up to iap_rxnext, rather
         * than the whole 64KB buffer with interrupts disabled. The check
         * above guarantees the length is not negative.
         */
        memmove(iap_rxstart, iap_rxstart+(length+2),
                (iap_rxnext - iap_rxstart) - (length+2));
        iap_rxnext -= (length+2);
        iap_rxpayload -= (length+2);
        iap_rxlen += (length+2);
        restore_irq(level);

        /* poke the poweroff timer */
        reset_poweroff_timer();
    }
}

int remote_control_rx(void)
{
    int btn = iap_remotebtn;
    if(iap_repeatbtn)
        iap_repeatbtn--;

    return btn;
}

const unsigned char *iap_get_serbuf(void)
{
    return iap_rxstart;
}

#ifdef IAP_MALLOC_DYNAMIC
static int iap_move_callback(int handle, void* current, void* new)
{
    (void) handle;
    (void) current;

    iap_txstart = new;
    iap_txpayload = iap_txstart+5;
    iap_txnext = iap_txpayload;
    iap_rxstart = iap_buffers+(TX_BUFLEN+6);

    return BUFLIB_CB_OK;
}
#endif

/* Shuffle set by an accessory: SHUFFLE_OFF, _SONGS or _ALBUMS, Songs with
 * Except Albums set already (iap_shuffle_asked()). A list in that order
 * already stays as it is, Songs on one Except Albums shuffled, and so does
 * a show's or a book's own but to sort it (playlist_reorder_asked()) */
void iap_shuffle_state(int mode)
{
    mode = iap_shuffle_asked(mode);
    if (mode == global_settings.playlist_shuffle)
        return;
    global_settings.playlist_shuffle = mode;
    settings_save();
    playlist_reorder_asked(mode, false);
}

/* Change the repeat state */
void iap_repeat_state(const unsigned char state)
{
    if (state != global_settings.repeat_mode)
    {
        global_settings.repeat_mode = state;
        settings_save();
        if (audio_status() & AUDIO_STATUS_PLAY)
            audio_flush_and_reload_tracks();
    }
}

void iap_repeat_next(void)
{
    switch (global_settings.repeat_mode)
    {
        case REPEAT_OFF:
        {
            iap_repeat_state(REPEAT_ALL);
            break;
        }
        case REPEAT_ALL:
        {
            iap_repeat_state(REPEAT_ONE);
            break;
        }
        case REPEAT_ONE:
        {
            iap_repeat_state(REPEAT_OFF);
            break;
        }
    }
}

/* This function puts the current power/battery state
 * into the TX buffer. The buffer is assumed to be initialized
 */
void iap_fill_power_state(void)
{
    unsigned char power_state;
    unsigned char battery_l;

    power_state = charger_input_state;
    battery_l = battery_level();

    if (power_state == NO_CHARGER) {
        if (battery_l < 30) {
            IAP_TX_PUT(0x00);
        } else {
            IAP_TX_PUT(0x01);
        }
        IAP_TX_PUT((char)((battery_l * 255)/100));
    } else {
        IAP_TX_PUT(0x04);
        IAP_TX_PUT(0x00);
    }
}

#include "lcd.h"
#include "font.h"
bool dbg_iap(void)
{
    lcd_setfont(FONT_SYSFIXED);

    while (1)
    {
        if (action_userabort(HZ/10))
            break;

        lcd_clear_display();

        /* show internal state of IAP subsystem */
        lcd_putsf(0, 0, "auth: %d acc: %d", device.auth.state, device.accinfo);
        lcd_putsf(0, 1, "lin: %08x", device.lingoes);
        lcd_putsf(0, 2, "notif: %08x", device.notifications);
        lcd_putsf(0, 3, "cap: %08x/%08x", device.capabilities, device.capabilities_queried);

        // frame_state.state
        // serial state

        lcd_update();
    }

    lcd_setfont(FONT_UI);
    return false;
}
