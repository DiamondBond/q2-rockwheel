/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2025 by Sho Tanimoto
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
#include "acclog.h"
#include "audio.h"
#include "panic.h"
#include "pcm_mixer.h"
#include "pcm_sink.h"
#include "playback.h"
#include "powermgmt.h"
#include "timefuncs.h"
#include "usb_core.h"
#include "usb_drv.h"

#include "iap/audio.h"
#include "iap/libiap/iap.h"
#include "iap/libiap/platform.h"
#include "iap/macros.h"
#include "iap/platform-macros.h"
#include "iap/platform.h"
#include "usb_audio_def.h"
#include "usb_class_driver.h"
#include "usb_hid_def.h"
#include "usb_iap.h"
#include "usb_iap2.h"

struct usb_class_driver_ep_allocation usb_iap_ep_allocs[2] = {
    /* uac input */
    {.type = USB_ENDPOINT_XFER_ISOC, .dir = DIR_IN, .optional = false, .mps = 1024},
    /* hid input */
    {.type = USB_ENDPOINT_XFER_INT, .dir = DIR_IN, .optional = false, .mps = 64},
};

/* interface 0 (audio control) */
static struct usb_interface_descriptor ipod_audio_control_desc = {
    .bLength            = USB_DT_INTERFACE_SIZE,
    .bDescriptorType    = USB_DT_INTERFACE,
    .bInterfaceNumber   = -1, /* dynamic */
    .bAlternateSetting  = 0,
    .bNumEndpoints      = 0,
    .bInterfaceClass    = USB_CLASS_AUDIO,
    .bInterfaceSubClass = USB_SUBCLASS_AUDIO_CONTROL,
};

static struct usb_ac_header ipod_audio_control_uac_header = {
    .bLength            = USB_AC_SIZEOF_HEADER(1),
    .bDescriptorType    = USB_DT_CS_INTERFACE,
    .bDescriptorSubType = USB_AC_HEADER,
    .bcdADC             = 0x0100, /* 1.00 */
    .wTotalLength       = -1,     /* dynamic */
    .bInCollection      = 1,
    .baInterfaceNr      = {-1}, /* dynamic */
};

static struct usb_ac_input_terminal ipod_audio_control_uac_input_terminal = {
    .bLength            = sizeof(struct usb_ac_input_terminal),
    .bDescriptorType    = USB_DT_CS_INTERFACE,
    .bDescriptorSubType = USB_AC_INPUT_TERMINAL,
    .bTerminalId        = 1,
    .wTerminalType      = USB_AC_INPUT_TERMINAL_MICROPHONE,
    .bAssocTerminal     = 2, /* ipod_audio_control_uac_output_terminal */
    .bNrChannels        = 2,
    .wChannelConfig     = USB_AC_CHANNELS_LEFT_RIGHT_FRONT,
};

static struct usb_ac_output_terminal ipod_audio_control_uac_output_terminal = {
    .bLength            = sizeof(struct usb_ac_output_terminal),
    .bDescriptorType    = USB_DT_CS_INTERFACE,
    .bDescriptorSubType = USB_AC_OUTPUT_TERMINAL,
    .bTerminalId        = 2,
    .wTerminalType      = USB_AC_TERMINAL_STREAMING,
    .bAssocTerminal     = 1, /* ipod_audio_control_uac_input_terminal */
    .bSourceId          = 1,
};

/* interface 1 (audio stream) */
/* interface 1 alt 0 */
static struct usb_interface_descriptor ipod_audio_stream_0_desc = {
    .bLength            = USB_DT_INTERFACE_SIZE,
    .bDescriptorType    = USB_DT_INTERFACE,
    .bInterfaceNumber   = -1, /* dynamic */
    .bAlternateSetting  = 0,
    .bNumEndpoints      = 0,
    .bInterfaceClass    = USB_CLASS_AUDIO,
    .bInterfaceSubClass = USB_SUBCLASS_AUDIO_STREAMING,
};

/* interface 1 alt 1 */
static struct usb_interface_descriptor ipod_audio_stream_1_desc = {
    .bLength            = USB_DT_INTERFACE_SIZE,
    .bDescriptorType    = USB_DT_INTERFACE,
    .bInterfaceNumber   = -1, /* dynamic */
    .bAlternateSetting  = 1,
    .bNumEndpoints      = 1,
    .bInterfaceClass    = USB_CLASS_AUDIO,
    .bInterfaceSubClass = USB_SUBCLASS_AUDIO_STREAMING,
};

static struct usb_as_interface ipod_audio_stream_1_uac_header = {
    .bLength            = sizeof(struct usb_as_interface),
    .bDescriptorType    = USB_DT_CS_INTERFACE,
    .bDescriptorSubType = USB_AS_GENERAL,
    .bTerminalLink      = 2, /* ipod_audio_control_uac_output_terminal */
    .bDelay             = 1,
    .wFormatTag         = USB_AS_FORMAT_TYPE_I_PCM,
};

static struct usb_as_format_type_i_discrete ipod_audio_stream_1_uac_discrete = {
    .bLength            = USB_AS_SIZEOF_FORMAT_TYPE_I_DISCRETE(3),
    .bDescriptorType    = USB_DT_CS_INTERFACE,
    .bDescriptorSubType = USB_AS_FORMAT_TYPE,
    .bFormatType        = USB_AS_FORMAT_TYPE_I,
    .bNrChannels        = 2,
    .bSubframeSize      = 2, /* bBitResolution / 8 */
    .bBitResolution     = 16,
    .bSamFreqType       = 3,
    .tSamFreq           = {
        {0x00, 0x7D, 0x00}, /* 32000 */
        {0x44, 0xAC, 0x00}, /* 44100 */
        {0x80, 0xBB, 0x00}, /* 48000 */
    },
};

/* interface 1 endpoint 0 */
static struct usb_as_iso_audio_endpoint ipod_audio_stream_1_endpoint = {
    .bLength          = USB_DT_ENDPOINT_AUDIO_SIZE,
    .bDescriptorType  = USB_DT_ENDPOINT,
    .bEndpointAddress = -1, /* dynamic */
    .bmAttributes     = USB_ENDPOINT_XFER_ISOC,
    .wMaxPacketSize   = AS_PACKET_SIZE,
    .bInterval        = -1, /* dynamic */
    .bRefresh         = 0,
    .bSynchAddress    = 0,
};

static struct usb_as_iso_ctrldata_endpoint ipod_audio_stream_1_endpoint_uac = {
    .bLength            = sizeof(struct usb_as_iso_ctrldata_endpoint),
    .bDescriptorType    = USB_DT_CS_ENDPOINT,
    .bDescriptorSubType = USB_AS_EP_GENERAL,
    .bmAttributes       = USB_AS_EP_CS_SAMPLING_FREQ_CTL,
    .bLockDelayUnits    = 0,
    .wLockDelay         = 0,
};

/* interface 2 (hid) */
static struct usb_interface_descriptor ipod_hid_desc = {
    .bLength            = USB_DT_INTERFACE_SIZE,
    .bDescriptorType    = USB_DT_INTERFACE,
    .bInterfaceNumber   = -1, /* dynamic */
    .bAlternateSetting  = 0,
    .bNumEndpoints      = 1,
    .bInterfaceClass    = USB_CLASS_HID,
    .bInterfaceSubClass = 0,
};

#define INPUT_REPORT(id, count) 0x09, 0x01,      /* Usage 0x01 */   \
                                0x85, id,        /* Report ID */    \
                                0x95, count,     /* Report Count */ \
                                0x82, 0x02, 0x01 /* Input 0x0102 (Data,Var,Abs,No Wrap,Linear,Preferred State,No Null Position,Buffered Bytes) */

#define OUTPUT_REPORT(id, count) 0x09, 0x01,      /* Usage 0x01 */   \
                                 0x85, id,        /* Report ID */    \
                                 0x95, count,     /* Report Count */ \
                                 0x92, 0x02, 0x01 /* Output 0x0102 (...) */

#define INPUT_REPORT2(id, count1, count2) 0x09, 0x01,           /* Usage 0x01 */   \
                                          0x85, id,             /* Report ID */    \
                                          0x96, count1, count2, /* Report Count */ \
                                          0x82, 0x02, 0x01      /* Input 0x0102 (...) */

#define OUTPUT_REPORT2(id, count1, count2) 0x09, 0x01,           /* Usage 0x01 */   \
                                           0x85, id,             /* Report ID */    \
                                           0x96, count1, count2, /* Report Count */ \
                                           0x92, 0x02, 0x01      /* Output 0x0102 (...) */

// clang-format off
static const uint8_t ipod_hid_report_fs[] = {
    0x06, 0x00, 0xFF, /* Usage Page 0xFF00 (Vendor-defined) */
    0x09, 0x01,       /* Usage 0x01 */
    0xA1, 0x01,       /* Collection 0x01 (Application) */
    0x75, 0x08,       /* Report Size 0x08 */
    0x26, 0x80, 0x00, /* Logical Maximum 0x0081 (128) */
    0x15, 0x00,       /* Logical Minumum 0x0000 (0) */

    INPUT_REPORT(0x01, 0x0C),
    INPUT_REPORT(0x02, 0x0E),
    INPUT_REPORT(0x03, 0x14),
    INPUT_REPORT(0x04, 0x3F),

    OUTPUT_REPORT(0x05, 0x08),
    OUTPUT_REPORT(0x06, 0x0A),
    OUTPUT_REPORT(0x07, 0x0E),
    OUTPUT_REPORT(0x08, 0x14),
    OUTPUT_REPORT(0x09, 0x3F),

    0xC0, /* End Collection */
};

static const uint8_t ipod_hid_report_hs[] = {
    0x06, 0x00, 0xFF, /* Usage Page 0xFF00 (Vendor-defined) */
    0x09, 0x01,       /* Usage 0x01 */
    0xA1, 0x01,       /* Collection 0x01 (Application) */
    0x75, 0x08,       /* Report Size 0x08 */
    0x26, 0x80, 0x00, /* Logical Maximum 0x0081 (128) */
    0x15, 0x00,       /* Logical Minumum 0x0000 (0) */

    INPUT_REPORT(0x01, 0x05),
    INPUT_REPORT(0x02, 0x09),
    INPUT_REPORT(0x03, 0x0D),
    INPUT_REPORT(0x04, 0x11),
    INPUT_REPORT(0x05, 0x19),
    INPUT_REPORT(0x06, 0x31),
    INPUT_REPORT(0x07, 0x5F),
    INPUT_REPORT(0x08, 0xC1),
    INPUT_REPORT2(0x09, 0x01, 0x01),
    INPUT_REPORT2(0x0A, 0x81, 0x01),
    INPUT_REPORT2(0x0B, 0x01, 0x02),
    INPUT_REPORT2(0x0C, 0xFF, 0x02),

    OUTPUT_REPORT(0x0D, 0x05),
    OUTPUT_REPORT(0x0E, 0x09),
    OUTPUT_REPORT(0x0F, 0x0D),
    OUTPUT_REPORT(0x10, 0x11),
    OUTPUT_REPORT(0x11, 0x19),
    OUTPUT_REPORT(0x12, 0x31),
    OUTPUT_REPORT(0x13, 0x5F),
    OUTPUT_REPORT(0x14, 0xC1),
    OUTPUT_REPORT(0x15, 0xFF),

    0xC0, /* End Collection */
};
// clang-format on

static struct usb_hid_descriptor ipod_hid_hid_desc = {
    .bLength            = sizeof(struct usb_hid_descriptor),
    .bDescriptorType    = USB_DT_HID,
    .wBcdHID            = 0x0111, /* 1.11 */
    .bCountryCode       = 0,
    .bNumDescriptors    = 1,
    .bDescriptorType0   = USB_DT_REPORT,
    .wDescriptorLength0 = -1, /* dynamic */
};

/* interface 2 endpoint 0 */
static struct usb_endpoint_descriptor ipod_hid_endpoint = {
    .bLength          = USB_DT_ENDPOINT_SIZE,
    .bDescriptorType  = USB_DT_ENDPOINT,
    .bEndpointAddress = -1, /* dynamic */
    .bmAttributes     = USB_ENDPOINT_XFER_INT,
    .wMaxPacketSize   = -1, /* dynamic */
    .bInterval        = 1,
};

static struct {
    int interface;
} ctrl;

static struct {
    uint32_t sample_rate;
    int      interface;
    int8_t   alt;
} stream;

static struct {
    int interface;
} hid;

static struct mutex    iap_ctx_mutex;
static struct Platform platform;
static struct timeout  tick_tmo;

struct IAPContext* _iap_acquire_ctx(bool lock) {
    static struct IAPContext ctx;
    if(lock) {
        mutex_lock(&iap_ctx_mutex);
    }
    return &ctx;
}

void _iap_release_ctx() {
    mutex_unlock(&iap_ctx_mutex);
}

/* the session is live: from init_connection() to disconnect(), on the USB
 * thread; the playback threads' notifications look at it */
bool iap_initialized;

/* ---- the worker ------------------------------------------------------
 *
 * libiap runs on a thread of its own, not on the USB thread: an
 * accessory's request may read the disk (a playlist, a file's tags) or wait
 * for the database, and meanwhile the USB thread goes on answering the
 * host's control requests and bus resets. The USB thread only copies each
 * HID report into a ring and sets flags; the worker, woken, takes them in
 * order under the context's lock. The thread is made at the first
 * SET_CONFIG(2), never for a computer, and stays.
 *
 * A session is counted by session_gen, odd while it is open: the USB thread
 * counts it on at init_connection() and at disconnect(), and the worker
 * closes the one it had and opens the new one as it sees the count change.
 * Each report carries the session it came in, so none goes to another. */

#define WORKER_STACK_SIZE (DEFAULT_STACK_SIZE * 8)
static long               worker_stack[WORKER_STACK_SIZE / sizeof(long)];
static const char         worker_name[] = "iap usb";
static unsigned int       worker_id;
static struct event_queue worker_queue;
static volatile bool      worker_woken; /* a wake posted, not yet taken */

static volatile unsigned int session_gen;    /* by the USB thread */
static unsigned int          worker_gen;     /* the worker's open session, 0 for none */
static volatile unsigned int identified_gen; /* the session whose accessory identified */
static bool                  session_highspeed;
static bool                  ctx_ok; /* libiap's context made for the open session */

/* The HID reports as they came: a length of two bytes, the session's low
 * byte, the report. Written by the USB thread and read by the worker, each
 * step of either done without a yield, as the scheduler switches threads
 * only at one. */
#define RX_RING_SIZE 2048 /* a power of two */
static uint8_t         rx_ring[RX_RING_SIZE];
static volatile size_t rx_head;
static volatile size_t rx_tail;
static uint8_t         rx_report[256]; /* usb_core.c's control data, at most */
static volatile unsigned int rx_dropped; /* reports the full ring had no room for */

static volatile bool sent_pending; /* the HID report sent */
static volatile bool tick_pending; /* the 100 ms tick came */

/* the music paused by a session's end: resumed if the accessory's next
 * session of the same connection comes, as after a bus reset at engine
 * start (usb_iap_init() forgets it at a new connection) */
static bool paused_by_detach;

void iap_worker_wake(void) {
    if(!worker_woken) {
        worker_woken = true;
        queue_post(&worker_queue, 0, 0);
    }
}

/* a tick for the worker now, as the 100 ms one: iAP2's timed answers */
void iap_worker_tick(void) {
    tick_pending = true;
    iap_worker_wake();
}

void iap_worker_identified(void) {
    identified_gen = worker_gen;
}

unsigned int iap_worker_session(void) {
    return worker_gen;
}

bool iap_session_live(unsigned int gen) {
    return iap_initialized && gen != 0 && gen == session_gen;
}

/* the music due to resume as an accessory's session begins: at the
 * connection's first, or after a bus reset's end of a session paused it, as
 * iap_platform_tick() has it for iAP1; told once */
bool iap_worker_autoplay_due(void) {
    const bool first       = !platform.autoplay_done;
    platform.autoplay_done = true;
    return iap_worker_take_detach_pause() || first;
}

bool iap_worker_take_detach_pause(void) {
    const bool was   = paused_by_detach;
    paused_by_detach = false;
    return was;
}

enum iap_usb_state iap_usb_state(void) {
    if(!iap_initialized) {
        return IAP_USB_NONE;
    }
    return identified_gen == session_gen ? IAP_USB_IDENTIFIED : IAP_USB_CONFIGURED;
}

static bool rx_push(const uint8_t* data, size_t len) {
    if(len > sizeof(rx_report) || RX_RING_SIZE - (rx_head - rx_tail) < len + 3) {
        return false;
    }
    size_t h                          = rx_head;
    rx_ring[h++ & (RX_RING_SIZE - 1)] = len & 0xff;
    rx_ring[h++ & (RX_RING_SIZE - 1)] = len >> 8;
    rx_ring[h++ & (RX_RING_SIZE - 1)] = (uint8_t)session_gen;
    for(size_t i = 0; i < len; i++) {
        rx_ring[h++ & (RX_RING_SIZE - 1)] = data[i];
    }
    rx_head = h;
    return true;
}

/* the oldest report into rx_report: its length, and its session's byte */
static size_t rx_pop(uint8_t* gen) {
    size_t       t   = rx_tail;
    const size_t len = rx_ring[t & (RX_RING_SIZE - 1)] | rx_ring[(t + 1) & (RX_RING_SIZE - 1)] << 8;
    *gen             = rx_ring[(t + 2) & (RX_RING_SIZE - 1)];
    t += 3;
    for(size_t i = 0; i < len; i++) {
        rx_report[i] = rx_ring[t++ & (RX_RING_SIZE - 1)];
    }
    rx_tail = t;
    return len;
}

static void worker_open(unsigned int gen) {
    struct IAPContext* ctx = _iap_acquire_ctx(true);
    iap_arena_reset();
    const struct IAPOpts opts = {
        .usb_highspeed         = session_highspeed,
        .ignore_hid_report_id  = iap_true,
        .artwork_single_report = iap_false,
#ifdef IAP_TRACE
        .enable_packet_dump    = iap_true,
#else
        .enable_packet_dump    = iap_false,
#endif
    };
    ctx_ok = iap_init_ctx(ctx, opts, &platform);
    iap_platform_session_open(&platform);
    _iap_release_ctx();
    worker_gen = gen;
    iap_debug_reset_timestamp();
    if(!ctx_ok) {
        acclog_note("iap usb: no memory for the session");
    }
    /* iAP2's too, with Car's iPhone Mode: it takes over at the car's probe */
    usb_iap2_connect();
}

static void worker_close(void) {
    usb_iap2_disconnect();
    struct IAPContext* ctx = _iap_acquire_ctx(true);
    if(ctx_ok) {
        check_act(iap_deinit_ctx(ctx), );
    }
    ctx_ok = false;
    _iap_release_ctx();
    /* without the lock: what it puts back may reorder the playlist */
    iap_platform_session_close(&platform);
    worker_gen = 0;
}

/* one call into libiap under the lock, and the work it left after it */
enum worker_call {
    CALL_REPORT,
    CALL_SENT,
    CALL_TICK,
    CALL_NONE,
};

static void worker_call(enum worker_call call, size_t len) {
    struct IAPContext* ctx = _iap_acquire_ctx(true);
    switch(call) {
    case CALL_REPORT:
        if(!iap_feed_hid_report(ctx, rx_report, len)) {
            ERROR("iap_feed_hid_report failed len=%u", (unsigned)len);
            acclog_note("iap usb: a report of %u bytes not taken", (unsigned)len);
            iap_trace_hex("iap RX-FAIL", rx_report, len);
        }
        break;
    case CALL_SENT:
        check_act(iap_notify_send_complete(ctx), );
        break;
    case CALL_TICK:
        iap_platform_tick(ctx);
        break;
    case CALL_NONE:
        break;
    }
    iap_platform_after_event(ctx);
    _iap_release_ctx();
    iap_platform_run_job();
}

static void worker_step(void) {
    const unsigned int gen = session_gen;
    if(worker_gen != 0 && worker_gen != gen) {
        worker_close();
    }
    if(worker_gen == 0 && (gen & 1)) {
        worker_open(gen);
    }
    if(worker_gen == 0 || !ctx_ok) {
        rx_tail = rx_head; /* no session to take them */
        return;
    }
    if(rx_dropped != 0) {
        acclog_note("iap usb: %u reports dropped, the worker behind", rx_dropped);
        rx_dropped = 0;
    }

    /* iAP2's, once the car's probe is answered, outside libiap's lock and
     * never into libiap (usb_iap2.h) */
    if(sent_pending) {
        sent_pending = false;
        if(!usb_iap2_sent()) {
            worker_call(CALL_SENT, 0);
        }
    }
    while(rx_tail != rx_head) {
        uint8_t      report_gen;
        const size_t len = rx_pop(&report_gen);
        if(report_gen == (uint8_t)worker_gen && !usb_iap2_report(rx_report, len)) {
            worker_call(CALL_REPORT, len);
        }
        if(session_gen != worker_gen) {
            /* the session ended while that was answered */
            iap_worker_wake();
            return;
        }
        if(sent_pending) {
            sent_pending = false;
            if(!usb_iap2_sent()) {
                worker_call(CALL_SENT, 0);
            }
        }
    }
    if(tick_pending) {
        tick_pending = false;
        if(!usb_iap2_tick()) {
            worker_call(CALL_TICK, 0);
        }
    } else if(usb_iap2_engaged()) {
        /* libiap quiet */
    } else {
        worker_call(CALL_NONE, 0); /* the UI thread's resume, perhaps */
    }
}

static void NORETURN_ATTR iap_worker(void) {
    struct queue_event ev;
    while(1) {
        queue_wait(&worker_queue, &ev);
        if(ev.id == SYS_USB_CONNECTED) {
            /* A computer takes the disk, the iAP session already closed, as
             * another configuration was chosen first: told only between the
             * worker's steps, so none of its writes, the playlist's control
             * file's, goes on under the handover, and none is made until the
             * disk is back. The wakes meanwhile are of no session.
             * The handover waits for this, with no time limit
             * (usb_request_exclusive_storage()): a step waiting on the
             * playlist's lock, held by a shown Resume Playback that is
             * itself in the USB screen, holds the mount until unplugged. That
             * needs Resume Playback pressed on the iPod while a car polls,
             * then a computer within its load; a write under the handover
             * would be worse. */
            usb_acknowledge(SYS_USB_CONNECTED_ACK, ev.data);
            usb_wait_for_disconnect(&worker_queue);
        }
        worker_woken = false;
        worker_step();
    }
}

static bool worker_start(void) {
    if(worker_id != 0) {
        return true;
    }
    mutex_init(&iap_ctx_mutex);
    /* one of the threads a computer's connection waits for (iap_worker()) */
    queue_init(&worker_queue, true);
    worker_id = create_thread(iap_worker, worker_stack, sizeof(worker_stack), 0, worker_name IF_PRIO(, PRIORITY_SYSTEM) IF_COP(, CPU));
    return worker_id != 0;
}

static int tick_callback(struct timeout* tmo) {
    (void)tmo;
    tick_pending = true;
    iap_worker_wake();
    return HZ / 10;
}

static int usb_iap_set_first_interface(int interface) {
    ctrl.interface   = interface + 0;
    stream.interface = interface + 1;
    hid.interface    = interface + 2;
    return interface + 3;
}

#define PACK_DESC(desc) pack_data(&dest, &desc, ((struct usb_descriptor_header*)&desc)->bLength)

static int usb_iap_get_config_descriptor(unsigned char* dest, int max_packet_size) {
    (void)max_packet_size;

    unsigned char* orig_dest = dest;

    ipod_audio_control_desc.bInterfaceNumber = ctrl.interface;
    PACK_DESC(ipod_audio_control_desc);
    ipod_audio_control_uac_header.baInterfaceNr[0] = stream.interface;
    ipod_audio_control_uac_header.wTotalLength =
        /* sizeof omits the flexible baInterfaceNr array. */
        ipod_audio_control_uac_header.bLength +
        sizeof(ipod_audio_control_uac_input_terminal) +
        sizeof(ipod_audio_control_uac_output_terminal);
    PACK_DESC(ipod_audio_control_uac_header);
    PACK_DESC(ipod_audio_control_uac_input_terminal);
    PACK_DESC(ipod_audio_control_uac_output_terminal);

    ipod_audio_stream_0_desc.bInterfaceNumber     = stream.interface;
    ipod_audio_stream_1_desc.bInterfaceNumber     = stream.interface;
    ipod_audio_stream_1_endpoint.bEndpointAddress = AS_EP_IN;
    ipod_audio_stream_1_endpoint.bInterval        = usb_drv_port_speed() ? 4 : 1;
    PACK_DESC(ipod_audio_stream_0_desc);
    PACK_DESC(ipod_audio_stream_1_desc);
    PACK_DESC(ipod_audio_stream_1_uac_header);
    PACK_DESC(ipod_audio_stream_1_uac_discrete);
    PACK_DESC(ipod_audio_stream_1_endpoint);
    PACK_DESC(ipod_audio_stream_1_endpoint_uac);

    ipod_hid_desc.bInterfaceNumber     = hid.interface;
    ipod_hid_endpoint.bEndpointAddress = HID_EP_IN;
    if(usb_drv_port_speed()) {
        ipod_hid_hid_desc.wDescriptorLength0 = sizeof(ipod_hid_report_hs);
        ipod_hid_endpoint.wMaxPacketSize     = 64;
    } else {
        ipod_hid_hid_desc.wDescriptorLength0 = sizeof(ipod_hid_report_fs);
        ipod_hid_endpoint.wMaxPacketSize     = 64;
    }
    PACK_DESC(ipod_hid_desc);
    PACK_DESC(ipod_hid_hid_desc);
    PACK_DESC(ipod_hid_endpoint);

    return dest - orig_dest;
}

static int usb_iap_init_connection(void) {
    /* Car's USB Drive, as this connection began (usb_iap_answers()): a
       host that chose this configuration is a car that plays iPods, which
       is shown the plain drive at once (usb.c's RECONNECT_FALLBACK,
       usb_fallback.h). Refused here, the driver is in
       error for the moment until then: its interface's requests STALLed,
       its endpoints never armed, no session, sink or artwork, so that the
       car neither identifies the iPod nor gets its audio, and nothing of
       the player is taken for a connection about to go. */
    if(!usb_iap_answers())
        return -1;
    stream.sample_rate = 48000;
    stream.alt         = 0;

    /* init audio sink */
    check_act(iap_audio_init(), return -1);
    if(!worker_start()) {
        ERROR("no thread for iap");
        iap_audio_deinit();
        return -1;
    }

    /* prepare artwork */
    struct dim dim   = {IAP_ARTWORK_WIDTH, IAP_ARTWORK_HEIGHT};
    platform.aa_slot = playback_claim_aa_slot(&dim);
    if(platform.aa_slot < 0) {
        ERROR("failed to claim albumart slot");
    }

    session_highspeed = usb_drv_port_speed();
    sent_pending      = false;
    tick_pending      = false;
    session_gen += 1; /* odd: open */
    iap_initialized = true;
    timeout_register(&tick_tmo, tick_callback, HZ / 10, 0);
    iap_worker_wake();

    iap_trace_logf("iap init iface=%d,%d,%d", ctrl.interface, stream.interface, hid.interface);
    LOG("initialized");
    return 0;
}

static int usb_iap_set_interface(int intf, int alt) {
    LOG("set interface interface=%d alt=%d", intf, alt);
    iap_trace_logf("iap set_if %d alt=%d", intf, alt);
    if(intf == ctrl.interface || intf == hid.interface)
        return alt == 0 ? 0 : -1;
    check_act(intf == stream.interface, return -1);
    if(alt == 0) {
        check_act(iap_audio_disable(), return -1);
    } else if(alt == 1) {
        check_act(iap_audio_enable(), return -1);
    } else {
        ERROR("invalid alt %d", alt);
        return -1;
    }
    stream.alt = alt;
    return 0;
}

static int usb_iap_get_interface(int intf) {
    LOG("get interface interface=%d", intf);
    if(intf == ctrl.interface || intf == hid.interface)
        return 0;
    check_act(intf == stream.interface, return -1);
    return stream.alt;
}

/* at every connection, as the USB stack starts: what lasts for one
 * connection, not for one of its sessions, which a bus reset ends */
static void usb_iap_init(void) {
    platform.autoplay_done = false;
    paused_by_detach       = false;
}

static void usb_iap_disconnect(void) {
    iap_initialized = false;
    session_gen += 1; /* even: closed */
    timeout_cancel(&tick_tmo);
    /* as an iPod taken off its dock */
    const int st = audio_status();
    if((st & AUDIO_STATUS_PLAY) && !(st & AUDIO_STATUS_PAUSE)) {
        paused_by_detach = true;
    }
    audio_pause();
    mixer_switch_sink(PCM_SINK_BUILTIN);
    if(platform.aa_slot >= 0) {
        playback_release_aa_slot(platform.aa_slot);
        platform.aa_slot = -1;
    }
    check_act(iap_audio_deinit(), );
    iap_worker_wake();
    acclog_note("iap usb: disconnected");
    LOG("disconnected");
}

static void usb_iap_transfer_complete(int ep, int dir, int status, int length) {
    (void)length;

    if((ep | dir) == HID_EP_IN) {
        /* iAP2's link is told a failed report has gone too, to send on */
        check_act(status == 0 || usb_iap2_engaged(), return);
#if DEBUG_DUMP_TX
        LOG("ep=%d dir=%d state=%d length=%d", ep, dir, status, length);
#endif
        sent_pending = true;
        iap_worker_wake();
    }
}

static bool usb_iap_fast_transfer_complete(int ep, int dir, int status, int length) {
    (void)status;
    (void)length;
    return (ep | dir) == AS_EP_IN;
}

static void respond_zero(struct usb_ctrlrequest* req, uint8_t* reqdata, size_t reqdata_size) {
    if(req->wLength > reqdata_size) {
        ERROR("required data too long %u > %u", req->wLength, reqdata_size);
        usb_core_control_response(USB_CONTROL_STALL, NULL, 0);
    } else {
        memset(reqdata, 0, req->wLength);
        usb_core_control_response(USB_CONTROL_ACK, reqdata, req->wLength);
    }
}

static bool control_request_if_std(struct usb_ctrlrequest* req, uint8_t* reqdata, size_t reqdata_size) {
    const void* src = NULL;
    size_t      size;
    switch(req->bRequest) {
    case USB_REQ_GET_DESCRIPTOR: {
        const uint8_t desc_type  = req->wValue >> 8;
        const uint8_t desc_index = req->wValue & 0xff;
        LOG("descriptor request type=%x index=%x", desc_type, desc_index);
        (void)desc_index;
        switch(desc_type) {
        case USB_DT_HID:
            src  = &ipod_hid_hid_desc;
            size = sizeof(ipod_hid_hid_desc);
            break;
        case USB_DT_REPORT:
            if(usb_drv_port_speed()) {
                src  = &ipod_hid_report_hs;
                size = sizeof(ipod_hid_report_hs);
            } else {
                src  = &ipod_hid_report_fs;
                size = sizeof(ipod_hid_report_fs);
            }
            break;
        }
        if(src != NULL) {
            if(size > reqdata_size) {
                LOG("descriptor size too large");
                usb_core_control_response(USB_CONTROL_STALL, NULL, 0);
            } else {
                size = MIN(size, req->wLength);
                memcpy(reqdata, src, size);
                usb_core_control_response(USB_CONTROL_ACK, reqdata, size);
            }
            return true;
        }
    } break;
    }
    return false;
}

static bool control_request_if_class(struct usb_ctrlrequest* req, uint8_t* reqdata, size_t reqdata_size) {
    const uint8_t recip_interface = req->wIndex & 0xff;
    if(recip_interface == hid.interface) {
        switch(req->bRequest) {
        case USB_HID_GET_REPORT:
        case USB_HID_GET_IDLE:
        case USB_HID_GET_PROTOCOL:
            respond_zero(req, reqdata, reqdata_size);
            return true;
        case USB_HID_SET_REPORT: {
#if DEBUG_DUMP_RX == 1
            logf("==== acc: %u bytes ====", req->wLength);
            iap_platform_dump_hex(reqdata, req->wLength);
#endif
            /* for the worker; ACKed at once, as protocol errors are
             * answered over iAP */
            if(!rx_push(reqdata, req->wLength)) {
                ERROR("report dropped len=%u", req->wLength);
                rx_dropped += 1;
            }
            iap_worker_wake();
            usb_core_control_response(USB_CONTROL_ACK, NULL, 0);
            return true;
        }
        case USB_HID_SET_IDLE:
        case USB_HID_SET_PROTOCOL:
            usb_core_control_response(USB_CONTROL_ACK, NULL, 0);
            return true;
        }
    } else if(recip_interface == ctrl.interface ||
              recip_interface == stream.interface) {
        if(req->bRequestType & USB_DIR_IN) {
            respond_zero(req, reqdata, reqdata_size);
        } else {
            usb_core_control_response(USB_CONTROL_ACK, NULL, 0);
        }
        return true;
    }
    return false;
}

static bool control_request_if_endpoint(struct usb_ctrlrequest* req, uint8_t* reqdata, size_t reqdata_size) {
    LOG("ctrl to endpoint %x (stream=%x, hid=%x)", req->wIndex, AS_EP_IN, HID_EP_IN);
    if((req->wIndex & 0x7f) == (AS_EP_IN & 0x7f)) {
        const uint8_t recip_entity     = req->wIndex >> 8;
        const uint8_t control_selector = req->wValue >> 8;
        (void)recip_entity;
        switch(req->bRequest) {
        case USB_AC_SET_CUR:
            LOG("audio ctrl to stream endpoint entity=0x%02X request=0x%02X length=%u", recip_entity, req->bRequest, req->wLength);
            switch(control_selector) {
            case USB_AS_EP_CS_SAMPLING_FREQ_CTL:
                check_act(req->wLength == 3, goto stall);
                uint32_t sample_rate = reqdata[0] | (reqdata[1] << 8) | (reqdata[2] << 16);
                check_act(iap_audio_set_sampr(sample_rate), goto stall);
                stream.sample_rate = sample_rate;
                LOG("audio stream sampling rate %lu", stream.sample_rate);
                break;
            }
            usb_core_control_response(USB_CONTROL_ACK, NULL, 0);
            return true;
        case USB_AC_GET_CUR:
            switch(control_selector) {
            case USB_AS_EP_CS_SAMPLING_FREQ_CTL:
                check_act(req->wLength == 3, goto stall);
                reqdata[2] = (stream.sample_rate >> 16) & 0xff;
                reqdata[1] = (stream.sample_rate >> 8) & 0xff;
                reqdata[0] = (stream.sample_rate & 0xff);
                usb_core_control_response(USB_CONTROL_ACK, reqdata, 3);
                return true;
            }
            /* fallthrough */
        case USB_AC_GET_MIN:
        case USB_AC_GET_MAX:
        case USB_AC_GET_RES:
            respond_zero(req, reqdata, reqdata_size);
            return true;
        stall:
            usb_core_control_response(USB_CONTROL_STALL, NULL, 0);
            return true;
        }
    }
    return false;
}

static bool usb_iap_control_request(struct usb_ctrlrequest* req, uint8_t* reqdata, size_t reqdata_size) {
    const uint8_t req_recipient = req->bRequestType & USB_RECIP_MASK;
    const uint8_t req_type      = req->bRequestType & USB_TYPE_MASK;
#if 0
    LOG("bRequestType=%x, bRequest=%x, wValue=%x, wIndex=%x, wLength=%x", req->bRequestType, req->bRequest, req->wValue, req->wIndex, req->wLength);
    LOG("recip=%x type=%x", req_recipient, req_type);
#endif
    if(req_recipient == USB_RECIP_INTERFACE && req_type == USB_TYPE_STANDARD) {
        return control_request_if_std(req, reqdata, reqdata_size);
    } else if(req_recipient == USB_RECIP_INTERFACE && req_type == USB_TYPE_CLASS) {
        return control_request_if_class(req, reqdata, reqdata_size);
    } else if(req_recipient == USB_RECIP_ENDPOINT && req_type == USB_TYPE_CLASS) {
        return control_request_if_endpoint(req, reqdata, reqdata_size);
    }
    return false;
}

struct usb_class_driver usb_cdrv_iap = {
    .needs_exclusive_storage = false,
    .needs_cpu_boost         = true,
    .config                  = 2,
    .ep_allocs_size          = ARRAYLEN(usb_iap_ep_allocs),
    .ep_allocs               = usb_iap_ep_allocs,
    .set_first_interface     = usb_iap_set_first_interface,
    .get_config_descriptor   = usb_iap_get_config_descriptor,
    .init_connection         = usb_iap_init_connection,
    .init                    = usb_iap_init,
    .disconnect              = usb_iap_disconnect,
    .transfer_complete       = usb_iap_transfer_complete,
    .fast_transfer_complete  = usb_iap_fast_transfer_complete,
    .control_request         = usb_iap_control_request,
    .set_interface           = usb_iap_set_interface,
    .get_interface           = usb_iap_get_interface,
};
