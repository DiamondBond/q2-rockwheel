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
#include "pcm-internal.h"
#include "pcm.h"
#include "pcm_mixer.h"
#include "pcm_sampr.h"
#include "pcm_sink.h"
#include "system.h"
#include "usb_drv.h"

#include "../usb_iap.h"
#include "usb_iap2.h"
#include "audio.h"
#include "buffer.h"
#include "libiap/iap.h"
#include "macros.h"
#include "platform.h"

static unsigned long samprs[] = {
    SAMPR_48,
    SAMPR_44,
    SAMPR_32,
};

struct StagingBuffer {
    uint8_t* ptr;
    uint16_t cursor;
};
static struct StagingBuffer staging_buffers[USB_BATCH_SLOTS];
static int                  staging_buffer_index;
/* sent while there is nothing to play or the rate is changing (buffer.c) */
static const uint8_t*       silent_packet;

/* Audio packets served from SDRAM were lost on the isochronous endpoint far
 * more often under codec and disk load, the controller fetching each one by
 * DMA only as the host asks for it; from IRAM almost none are. The silent
 * packet, rarely sent, stays in SDRAM. */
static uint8_t staging_iram[USB_BATCH_SLOTS][AS_PACKET_SIZE] IBSS_ATTR __attribute__((aligned(32)));

static const uint8_t* pulled_buf;
static size_t         pulled_buf_size;
static size_t         pulled_buf_cursor;
static int8_t         set_freq; /* requested freq from rockbox */
static int8_t         cur_freq; /* requested freq from accessory */
static uint8_t        packet_count;

static bool enabled;
static bool exhausted;
static bool track_attrs_sent;
/* held by the PCM lock (pcm_play_lock(), pcm_switch_sink()) */
static volatile unsigned int lock_count;

extern struct pcm_sink iap_pcm_sink;

static void sink_set_freq(uint16_t freq) {
    LOG("freq=%d", freq);

    track_attrs_sent = true;

    if(freq >= iap_pcm_sink.caps.num_samprs) {
        freq = 0;
    }
    set_freq = freq;
    cur_freq = freq;
    /* the rate an iAP2 car is told (DA01), and the car then sets */
    usb_iap2_sink_rate(samprs[freq]);

    struct IAPContext* ctx = _iap_acquire_ctx(true);
    check_act(iap_select_sampr(ctx, samprs[freq]), );
    _iap_release_ctx();
}

/* The rates the accessory takes, from its list (iap_platform_on_acc_samprs_received()).
 * A second list, after the accessory identified again, may come with this
 * sink already playing: then the rate played is kept, at its index in the
 * new list, and announced again, as the packets are sized by the index;
 * left at the old index, they were sized for another rate, set back to the
 * list's first. A rate the new list lacks gives way to the built-in sink
 * until the caller switches back, so that the mixer takes one of the new
 * list (after PodBox df287ce13f A-2.7). */
void iap_audio_configure_samprs(uint8_t sampr_mask) {
    unsigned long list[ARRAYLEN(samprs)];
    size_t        count = 0;
    if(sampr_mask & IAP_SAMPR_BIT_48) {
        list[count++] = SAMPR_48;
    }
    if(sampr_mask & IAP_SAMPR_BIT_44) {
        list[count++] = SAMPR_44;
    }
    if(sampr_mask & IAP_SAMPR_BIT_32) {
        list[count++] = SAMPR_32;
    }
    if(count == 0) {
        list[0] = SAMPR_48;
        list[1] = SAMPR_44;
        list[2] = SAMPR_32;
        count   = 3;
    }

    const bool   in_use = pcm_current_sink() == PCM_SINK_IAP;
    const size_t playing = iap_pcm_sink.configured_freq;
    int          keep    = -1; /* the rate played, at its index in list */
    if(in_use && playing < iap_pcm_sink.caps.num_samprs) {
        for(size_t i = 0; i < count; i += 1) {
            if(list[i] == samprs[playing]) {
                keep = i;
            }
        }
    }
    if(in_use && keep < 0) {
        mixer_switch_sink(PCM_SINK_BUILTIN);
    }

    /* the packets are sized from these in the USB interrupt */
    const int oldlevel = disable_irq_save();
    memcpy(samprs, list, count * sizeof(list[0]));
    iap_pcm_sink.caps.num_samprs   = count;
    iap_pcm_sink.caps.default_freq = 0;
    set_freq                       = keep >= 0 ? keep : 0;
    cur_freq                       = set_freq;
    if(keep >= 0) {
        iap_pcm_sink.pending_freq    = keep;
        iap_pcm_sink.configured_freq = keep;
    }
    restore_irq(oldlevel);

    track_attrs_sent = false;
    if(keep >= 0) {
        sink_set_freq(keep); /* told to the accessory again */
    }
}

static size_t calc_packet_size(uint8_t cur_sampr, uint8_t packet_count) {
    /* packet size calculation
     * (4 = sizeof(int16_t) * channels)
     * (1000 = usb frames per second)
     * 48000Hz:
     *   48000 * 4 / 1000 = 192.0
     *   => 192 + ...
     * 44100Hz:
     *   44100 * 4 / 1000 = 176.4
     *   => (9 * 176 + 180) + (...
     */
    const unsigned long rate = cur_sampr < iap_pcm_sink.caps.num_samprs ? samprs[cur_sampr] : SAMPR_48;
    if(rate == SAMPR_48) {
        /*48k*/
        return 192;
    } else if(rate == SAMPR_32) {
        /*32k*/
        return 128;
    } else {
        /*44.1k*/
        return packet_count % 10 == 0 ? 180 : 176;
    }
}

static void batch_get_more(const void** ptr, size_t* len) {
    const size_t packet_size = calc_packet_size(cur_freq, packet_count);
#if 0
    const int cur_frame = usb_drv_get_frame_number();
    LOG("ex=%d set=%d cur=%d", exhausted, set_freq, cur_freq);
#endif

start:
    if(lock_count || exhausted || cur_freq != set_freq) {
        *ptr = silent_packet;
        *len = packet_size;
        packet_count = (packet_count + 1) % 10;
        return;
    }

    if(pulled_buf_cursor == pulled_buf_size) {
        /* run out of previously pulled data.
         * let's start filling them, by requesting new data from upstream */
        if(!pcm_play_dma_complete_callback(PCM_DMAST_OK, (const void**)&pulled_buf, &pulled_buf_size)) {
            /* no more data, but we have to keep sending something as long as the audio stream interface is enabled */
            exhausted = true;
            goto start;
        }

        /* pushing_{buf,buf_size} are filled. reset cursor and continue filling */
        pcm_play_dma_status_callback(PCM_DMAST_STARTED);
        pulled_buf_cursor = 0;
    }

    /* fill this single packet */
    struct StagingBuffer* stage = &staging_buffers[staging_buffer_index];
    const size_t          copy  = MIN(packet_size - stage->cursor, pulled_buf_size - pulled_buf_cursor);
    memcpy(stage->ptr + stage->cursor, pulled_buf + pulled_buf_cursor, copy);
    pulled_buf_cursor += copy;
    stage->cursor += copy;
#define AUDIO_STAT 0
#if AUDIO_STAT == 1
    static int last_hz;
    static int sample;
#endif
    if(stage->cursor == packet_size) {
        *ptr                 = stage->ptr;
        *len                 = stage->cursor;
        stage->cursor        = 0;
        staging_buffer_index = (staging_buffer_index + 1) % USB_BATCH_SLOTS;
        packet_count = (packet_count + 1) % 10;
#if AUDIO_STAT == 1
        sample += packet_size / 4;
        if(current_tick >= last_hz + HZ) {
            logf("pushed %d %d", packet_size, sample);
            sample  = 0;
            last_hz = current_tick;
        }
#endif
    } else { /* pushing_buf_cursor == pushing_buf_size */
        goto start;
    }
}

static void sink_play(const void* addr, size_t size) {
    LOG("play");

    pulled_buf        = addr;
    pulled_buf_size   = size;
    pulled_buf_cursor = 0;
    exhausted         = false;

    /* resolve pending play request before sending TrackNewAudioAttributes (by sink_set_freq).
     * some accessories will get confused when receiving it while waiting for an ack */
    struct IAPContext* ctx = _iap_acquire_ctx(true);
    struct Platform*   plt = ctx->platform;
    if(plt->control_pending) {
        check_act(iap_control_response(ctx, plt->pending_control, true), );
        plt->control_pending = false;
    }
    _iap_release_ctx();

    /* rockbox only calls set_freq when changes occur, but we must call
     * set_freq(and iap_select_sampr) at least once per connection. */
    if(!track_attrs_sent) {
        sink_set_freq(iap_pcm_sink.configured_freq);
    }
}

static void sink_stop(void) {
    LOG("stop");
    /* we don't call usb_drv_batch_stop() here,
     * because we need to send something, even not playing.
     * The USB interrupt sends silence from now on: left to pull from the
     * mixer, it would go on feeding from it and stopping whichever sink is
     * current, the built-in one after a switch to it. */
    const int oldlevel = disable_irq_save();
    exhausted         = true;
    pulled_buf        = NULL;
    pulled_buf_size   = 0;
    pulled_buf_cursor = 0;
    staging_buffers[staging_buffer_index].cursor = 0;
    restore_irq(oldlevel);
}

/* While it is held the USB interrupt sends silence instead of taking from
 * the mixer, which a thread is changing. Interrupts stay on: the holder may
 * take the iAP mutex, for a rate change or a start, and wait for USB. */
static void sink_lock(void) {
    const int oldlevel = disable_irq_save();
    lock_count++;
    restore_irq(oldlevel);
}

static void sink_unlock(void) {
    const int oldlevel = disable_irq_save();
    /* one too many mustn't wrap the count and leave the car silent */
    const bool locked = lock_count > 0;
    if(locked) {
        lock_count--;
    }
    restore_irq(oldlevel);
    if(!locked) {
        LOG("unlock: not locked");
    }
}

static void sink_nop(void) {
}

struct pcm_sink iap_pcm_sink = {
    .caps = {
        .samprs       = samprs,
        .num_samprs   = ARRAYLEN(samprs),
        .default_freq = 0,
        .volume_type  = PCM_SINK_HWVOL,
    },
    .ops = {
        .init     = sink_nop,
        .postinit = sink_nop,
        .set_freq = sink_set_freq,
        .lock     = sink_lock,
        .unlock   = sink_unlock,
        .play     = sink_play,
        .stop     = sink_stop,
    },
};

bool iap_audio_init(void) {
    check_act(usb_drv_batch_init(AS_EP_IN, batch_get_more) == 0, return false);

    for(size_t i = 0; i < USB_BATCH_SLOTS; i += 1) {
        staging_buffers[i].ptr    = staging_iram[i];
        staging_buffers[i].cursor = 0;
    }
    staging_buffer_index = 0;
    silent_packet        = iap_silent_packet();

    set_freq         = -1;
    cur_freq         = -2; /* something <0 && !=set_freq */
    enabled          = false;
    exhausted        = true;
    track_attrs_sent = false;
    packet_count     = 0;

    return true;
}

bool iap_audio_deinit(void) {
    check_act(usb_drv_batch_deinit() == 0, );
    return true;
}

bool iap_audio_enable(void) {
    LOG("enabled=%d", enabled);
    check_act(enabled || usb_drv_batch_start() == 0, return false);
    enabled = true;
    return true;
}

bool iap_audio_disable(void) {
    LOG("enabled=%d", enabled);
    check_act(!enabled || usb_drv_batch_stop() == 0, return false);
    enabled = false;
    return true;
}

bool iap_audio_set_sampr(uint32_t sampr) {
    uint16_t freq = 0;
    for(; freq < iap_pcm_sink.caps.num_samprs; freq += 1) {
        if(samprs[freq] == sampr) {
            break;
        }
    }
    check_act(freq < iap_pcm_sink.caps.num_samprs, return false);

    if(set_freq >= 0 && freq != set_freq) {
        /* Accessories should only set the frequency we requested via
         * TrackNewAudioAttributes, but in some cases, USB control requests may arrive late,
         * breaking established cur_freq == set_freq.
         * Ignoring sets of frequencies that were not requested can work around this. */
        ERROR("wrong frequency set: expected=%d got=%d", set_freq, freq);
        return true;
    }

    cur_freq = freq;

    LOG("sampr=%lu, set_freq=%d cur_freq=%d", sampr, set_freq, cur_freq);

    return true;
}
