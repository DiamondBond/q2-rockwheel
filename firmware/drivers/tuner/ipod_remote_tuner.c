/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 * tuner for the ipod fm remote and other ipod remote tuners
 *
 * Copyright (C) 2009 Laurent Gautier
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
#include "config.h"
#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>
#include "kernel.h"
#include "iap.h"
#include "tuner.h" /* tuner abstraction interface */
#include "adc.h"
#include "settings.h"
#include "power.h"
#include "rds.h"
#include "acclog.h"

static unsigned char tuner_param = 0x00, old_tuner_param = 0xFF;
/* temp var for tests to avoid looping execution in submenus settings*/
static int mono_mode = -1, old_band = -1;

int radio_present = 0;

static int tuner_frequency = 0; /* the remote's last answer */
/* what the remote was last sent, or found by a seek, 0 while a seek runs:
 * a set is sent unless it is that, as an answer may come up to 0.4 s after
 * its set, and a late answer to an earlier set doesn't change it */
static int sent_freq = 0;
static int tuner_signal_power = 0;
static bool radio_tuned = false;

/* The tuner's power, as last sent. The remote can't mute: a pause turns it
 * off, as Apple's firmware does, but only once it has lasted, so that the
 * mute radio.c puts around a frequency step or a search doesn't power it
 * off and on (rmt_tuner_periodic()). */
static bool tuner_on = false;
static bool tuner_muted = false;
static long power_off_at = 0;   /* a pause's power off, 0 for none */
static bool seeking = false;    /* a search's step waits on the remote */
#define POWER_OFF_DELAY (HZ/2)

/* A frequency asked while the last went out less than FREQ_REST ago, as
 * the wheel turns, waits in pending_freq and goes once tuning rests
 * (rmt_tuner_periodic()). Nothing waits for the remote's answer: the
 * screen shows the asked frequency at once. */
static int wanted_freq = 0;     /* the last asked, sent again at power on */
static int pending_freq = 0;    /* to send, 0 for none */
static long last_freq_tick = 0;
static bool tune_unanswered = false; /* sent, and no RetTunerFreq yet */
#define FREQ_REST (HZ/10)

static void rmt_tuner_signal_power(unsigned char value)
{
    tuner_signal_power = (int)(value);
}

void rmt_tuner_freq(unsigned int len, const unsigned char *buf)
{
    /* length currently unused */
    (void)len;

    tune_unanswered = false;

    /* Widen before shifting, a top byte of 0x80 or more overflows an
     * int */
    unsigned int khz = ((unsigned int)buf[2] << 24) |
                       ((unsigned int)buf[3] << 16) |
                       ((unsigned int)buf[4] << 8) | buf[5];

    /* A seek that found no station reports 0xFFFFFFFF */
    if (khz == 0xFFFFFFFF)
    {
        radio_tuned = false;
        tuner_signal_power = 0;
        return;
    }

    tuner_frequency = khz *1000 ;
    /* TunerSeekDone: the seek moved it, with no set */
    if (buf[1] == 0x13)
        sent_freq = tuner_frequency;
    radio_tuned = true;
    rmt_tuner_signal_power(buf[6]);
}

static void rmt_tuner_set_freq(int curr_freq)
{
    last_freq_tick = current_tick;
    if (curr_freq != sent_freq)
    {
        radio_tuned = false;
        tuner_signal_power = 0;
        /* clear rds data */
        rds_reset();
        /* ex: 00 01 63 14 = 90.9MHz */
        unsigned char data[] = {0x07, 0x0B, 0x00, 0x01, 0x63, 0x14};

        if (curr_freq != 0)
        {
            unsigned int khz = curr_freq / 1000;
            data[2] = (khz >> 24) & 0xFF;
            data[3] = (khz >> 16) & 0xFF;
            data[4] = (khz >>  8) & 0xFF;
            data[5] = (khz >>  0) & 0xFF;
            iap_send_pkt(data, sizeof(data));
            sent_freq = curr_freq;
            tune_unanswered = true;
        }
    }
}

/* The band ID of SetTunerBand for a region's band, as libiap's spec has
 * them (spec/lingoes/rf-tuner/tuner-band.h): 0x00 AM, 0x01 FM Europe/US,
 * 0x02 FM Japan, 0x03 FM wide */
static unsigned char band_id(int band)
{
    return band == 2 ? 0x02 : 0x01;
}

static void rmt_tuner_sleep(int state)
{
    if (state == 0)
    {
        /* On again: the band, mode and frequency radio.c last set are sent
         * again, as radio.c sets them only when the radio starts from off,
         * not when it resumes from a pause that turned the tuner off */
        rds_init();
        tuner_frequency = 0;
        sent_freq = 0;
        radio_tuned = false;
        tuner_on = true;
        power_off_at = 0;

        /* mute flag off (play) */
        const unsigned char play[] = {0x03, 0x09, 0x03, 0x01};
        iap_send_pkt(play, sizeof(play));
        /* tuner HW on */
        const unsigned char data[] = {0x07, 0x05, 0x01};
        iap_send_pkt(data, sizeof(data));
        /* set rds on */
        const unsigned char data3[] = {0x07, 0x20, 0x40, 0x00, 0x00, 0x10 };
        iap_send_pkt(data3, sizeof(data3));
        /* boost gain */
        const unsigned char data1[] = {0x07, 0x24, 0x06 };
        iap_send_pkt(data1, sizeof(data1));
        if (old_band >= 0)
        {
            const unsigned char band[] = {0x07, 0x08, band_id(old_band)};
            iap_send_pkt(band, sizeof(band));
        }
        /* tuner mode */
        const unsigned char data4[] = {0x07, 0x0E, tuner_param };
        iap_send_pkt(data4, sizeof(data4));
        old_tuner_param = tuner_param;
        /* set volume */
        unsigned char data2[] = {0x03, 0x09, 0x04, 0x00, 0x00 };
        data2[4] = iap_volume_to_ui_byte(global_status.volume);
        iap_send_pkt(data2, sizeof(data2));
        if (wanted_freq)
            rmt_tuner_set_freq(wanted_freq);
        pending_freq = 0;
        acclog_note("tuner: on, %d kHz", wanted_freq / 1000);
    }
    else
    {
        tuner_on = false;
        power_off_at = 0;
        pending_freq = 0;
        tune_unanswered = false;
        tuner_frequency = 0;
        sent_freq = 0;
        radio_tuned = false;
        /* mute flag on (pause) */
        const unsigned char pause[] = {0x03, 0x09, 0x03, 0x02};
        iap_send_pkt(pause, sizeof(pause));
        /* unbooste gain */
        const unsigned char data[] = {0x07, 0x24, 0x00};
        iap_send_pkt(data, sizeof(data));
        /* set rds off */
        const unsigned char data1[] = {0x07, 0x20, 0x00, 0x00, 0x00, 0x00 };
        iap_send_pkt(data1, sizeof(data1));
        /* stop tuner HW */
        const unsigned char data2[] = {0x07, 0x05, 0x00};
        iap_send_pkt(data2, sizeof(data2));
        acclog_note("tuner: off");
    }
}

void rmt_tuner_scan(int param)
{
    const unsigned char data[] = {0x07, 0x11, 0x08};  /* RSSI level */
    unsigned char updown = 0x00;
    radio_tuned = false;
    /* where the seek leaves the remote is known only from TunerSeekDone:
     * a set after a seek that failed or went unanswered isn't skipped */
    sent_freq = 0;
    iap_send_pkt(data, sizeof(data));

    if (param == 1)
    {
        updown = 0x07;  /* scan up */
    }
    else if (param == -1)
    {
        updown = 0x08;  /* scan down */
    }
    else if (param == 10)
    {
        updown = 0x01;  /* scan up starting from beginning of the band */
    }
    unsigned char data1[] = {0x07, 0x12, updown};
    iap_send_pkt(data1, sizeof(data1));
}

static void rmt_tuner_mute(int value)
{
    /* The Apple Tuner does NOT appear to support muting. The Apple
     * firmware turns the power off when pressing pause on the iPod
     * or on the Tuner Remote. Here a mute turns it off once it has lasted
     * POWER_OFF_DELAY, and an unmute before then leaves it on.
     */
    tuner_muted = value;
    if (value)
    {
        if (tuner_on && !power_off_at)
            power_off_at = current_tick + POWER_OFF_DELAY;
    }
    else if (power_off_at)
        power_off_at = 0;
    else if (!tuner_on)
        rmt_tuner_sleep(0);
}

/* Ten times a second from the iAP thread: a pause's power off once it has
 * lasted, and a frequency once tuning rests */
void rmt_tuner_periodic(void)
{
    if (power_off_at && !seeking && TIME_AFTER(current_tick, power_off_at))
    {
        power_off_at = 0;
        if (tuner_on && tuner_muted)
            rmt_tuner_sleep(1);
    }

    if (pending_freq && TIME_AFTER(current_tick, last_freq_tick + FREQ_REST))
    {
        const int freq = pending_freq;
        pending_freq = 0;
        if (tuner_on)
            rmt_tuner_set_freq(freq);
    }
}

/* The accessory went, or another identified: the next remote's tuner is
 * off until set up, and gets the band, mode and frequency radio.c last set
 * at its power on (rmt_tuner_sleep()). Any context. */
void rmt_tuner_detached(void)
{
    tuner_on = false;
    tuner_muted = false;
    power_off_at = 0;
    pending_freq = 0;
    tune_unanswered = false;
    tuner_frequency = 0;
    sent_freq = 0;
    radio_tuned = false;
    old_tuner_param = 0xFF;
}

/* After an attach's setup, which powers the tuner on where it can switch
 * its power (RetTunerCaps, iap-lingo7.c): off again unless the radio plays,
 * so that a remote used for its buttons doesn't keep it on. With the radio
 * playing, as when a remote identifies again in the middle of it, it is set
 * up again as at a power on. */
void rmt_tuner_attached(bool power_ctrl, bool radio_playing)
{
    if (radio_playing)
    {
        tuner_on = false;
        rmt_tuner_sleep(0);
    }
    else if (power_ctrl)
    {
        const unsigned char data[] = {0x07, 0x05, 0x00};
        iap_send_pkt(data, sizeof(data));
        acclog_note("tuner: off after the attach");
    }
}

/* band: 0 for 87.5-108 MHz, 2 for Japan's 76-90 MHz, as RADIO_REGION
 * reads the region. Sent as the band's ID, see band_id(). */
static void rmt_tuner_region(int band)
{
    if (band != old_band)
    {
        unsigned char data[] = {0x07, 0x08, 0x00};
                /* Apple MFi Accessory Firmware Spec R46 now lists
                 * the following bands
                 * ID00 AM 520-1710Khz      Not Supported
                 * ID02 Japan 76-90Mkz 100Khz 50/75uS
                 * ID01 87.5-108Mhz US 200Khz 75uS, EU 100Kz 50uS
                 * ID03 76-108Mhz Wideband. Not Supported
         */
        data[2] = band_id(band);
        iap_send_pkt(data, sizeof(data));
        acclog_note("tuner: band 0x%02x for the region", data[2]);
        sleep(HZ/100);
        old_band = band;
    }
}

/* set stereo/mono, deemphasis, delta freq... */
static void rmt_tuner_set_param(unsigned char tuner_param)
{
    if(tuner_param != old_tuner_param)
    {
        unsigned char data[] = {0x07, 0x0E, 0x00};

        data[2] = tuner_param;
        iap_send_pkt(data, sizeof(data));
        old_tuner_param = tuner_param;
    }
}

static void set_deltafreq(int delta)
{
    tuner_param &= 0xFC;
    switch (delta)
    {
        case 1:
        {
            /* 100KHz */
            tuner_param |= 0x01;
            break;
        }
        case 2:
        {
            /* 50KHz */
            tuner_param |= 0x02;
        break;
        }

        default:
        {
            /* 200KHz */
            tuner_param |= 0x00;
            break;
        }
    }
}

static void set_deemphasis(int deemphasis)
{
    tuner_param &= 0xBF;
    switch (deemphasis)
    {
        case 1:
        {
            tuner_param |= 0x40;
            /* 50uS */
            break;
        }
        default:
        {
            tuner_param |= 0x00;
            /* 75uS */
            break;
        }
    }
}

static void set_mono(int value)
{
    if (value != mono_mode)
    {
        tuner_param &= 0xEF;
        if (value == 1)
            tuner_param |= 0x10;
        rmt_tuner_set_param(tuner_param);
        sleep(HZ/100);
        mono_mode = value;
    }
}

static bool reply_timeout(void)
{
    int timeout = 0;

    sleep(HZ/50);
    do
    {
        sleep(HZ/50);
        timeout++;
    }
    while((ipod_rmt_tuner_get(RADIO_TUNED) == 0) && (timeout < TIMEOUT_VALUE));

    return (timeout >= TIMEOUT_VALUE);
}

/* A search's tune: sent now, and the remote's answer waited for, at most
 * TIMEOUT_VALUE * 20 ms; false without one */
static bool tune_and_wait(int freq)
{
    rmt_tuner_set_freq(freq);
    return !reply_timeout();
}

void rmt_tuner_rds_data(unsigned int len, const unsigned char *buf)
{
    /* The data starts at buf+4, and rds_push_info() clamps the size
     * only to its destination, so never ask for more than arrived */
    if (len < 4)
        return;

    if (buf[2] == 0x1E)
    {
        rds_push_info(RDS_INFO_PS, (uintptr_t)(buf+4), MIN(len-4, 8u));
    }
    else if(buf[2] == 0x04)
    {
        rds_push_info(RDS_INFO_RT, (uintptr_t)(buf+4), len-4);
    }
}

/* RADIO_SCAN_FREQUENCY: a step of a search, which waits for the remote */
static int scan_frequency(int value)
{
    const struct fm_region_data * const fmr =
    &fm_region_data[global_settings.fm_region];

    /* A search starts from the remote's frequency, and waits for its
     * answers as it did: a frequency asked without waiting is sent, or its
     * answer waited for, first */
    if (pending_freq)
    {
        pending_freq = 0;
        tune_and_wait(wanted_freq);
    }
    else if (tune_unanswered)
        reply_timeout();
    if (value != wanted_freq)
        rds_reset();
    wanted_freq = value;

    /* case: scan for presets, back to beginning of the band */
    if (radio_tuned && (value == fmr->freq_min))
    {
        tune_and_wait(value);
    }

    /* scan through frequencies */
    if (radio_tuned)
    {
        /* Take the direction before a re-tune moves
           tuner_frequency to value */
        int dir = (value < tuner_frequency) ? -1 : 1;

        /* at or past either end of the band */
        if ((tuner_frequency <= fmr->freq_min)
            || (tuner_frequency >= fmr->freq_max))
        {
            tune_and_wait(value);
            /* A step that wrapped around the band lands on the
               other end: seek inwards from there */
            if (value <= fmr->freq_min)
                dir = 1;
            else if (value >= fmr->freq_max)
                dir = -1;
        }
        rmt_tuner_scan(dir);

        sleep(HZ/10);
        if (reply_timeout())
        {
            tune_and_wait(value);
            rmt_tuner_scan(1);
            if (reply_timeout() == true)
                return 0;
        }
        radio_tuned = false;
    }

    if (tuner_frequency == value)
    {
        radio_tuned = true;
        wanted_freq = value;
        return 1;
    }
    else
    {
        radio_tuned = false;
        return 0;
    }
}

/* tuner abstraction layer: set something to the tuner */
int ipod_rmt_tuner_set(int setting, int value)
{
    switch(setting)
    {
        case RADIO_SLEEP:
        {
            /* nothing to do if it is so already; awake, it is unmuted,
             * as radio.c unmutes after waking it */
            if (value ? !tuner_on : tuner_on)
                break;
            tuner_muted = false;
            rmt_tuner_sleep(value);
            sleep(HZ/10);
            break;
        }

        case RADIO_FREQUENCY:
        {
            /* At once, without waiting for the remote's answer; one that
             * follows another within FREQ_REST waits until tuning rests */
            if (value != wanted_freq)
                rds_reset();
            wanted_freq = value;
            if (!tuner_on)
                break; /* sent at power on */
            if (pending_freq
                || TIME_BEFORE(current_tick, last_freq_tick + FREQ_REST))
            {
                pending_freq = value;
                last_freq_tick = current_tick;
            }
            else
                rmt_tuner_set_freq(value);
            break;
        }

        case RADIO_SCAN_FREQUENCY:
        {
            /* radio.c mutes for a search, which here is no reason to turn
             * the tuner off while it lasts, as long as a step may wait */
            seeking = true;
            const int found = scan_frequency(value);
            seeking = false;
            if (power_off_at)
                power_off_at = current_tick + POWER_OFF_DELAY;
            return found;
        }

        case RADIO_MUTE:
        {
            /* mute flag sent to accessory */
            rmt_tuner_mute(value);
            break;
        }

        case RADIO_REGION:
        {
            /* The latest MFi Accessory Firmware Document I have lists the
             * following regions
             * US 87.5-108Mhz 200Khz 75uS
             * US/EU 87.5-108Mhz 100Khz 75/50uS
             * JP 76.0-90Mhz 100Mhz 50/75uS
             *
             * with the following bands
             * 0x00 AM WordlWide 520-1710Khz
             * 0x01 FM EU 87.5-108.0Mhz
             * 0x02 FM JP 76.0-90.0Mhz
             * 0x03 FM Wide 76.0-108.0Mhz
             *
             *
             * A 7G Classic with the latest Apple Firmware returns the following
                         * regions with the settings listed
             * Americas   87.5-108 200Khz 75uS
             * Asia       87.5-108 100Khz 75uS
             * Australia  87.5-108 200Khz 75uS
             * Europe     87.5-108 100Khz 75uS
             * Japan      76.0-90. 100Kz  75uS
             */
            const struct fm_region_data *rd = &fm_region_data[value];
            int band = (rd->freq_min == 76000000) ? 2 : 0;
            int spacing = (100000 / rd->freq_step);
            int deemphasis = (rd->deemphasis == 50) ? 1 : 0;

            rmt_tuner_region(band);
            set_deltafreq(spacing);
            set_deemphasis(deemphasis);
            rmt_tuner_set_param(tuner_param);
            break;
        }

        case RADIO_FORCE_MONO:
        {
            set_mono(value);
            break;
        }

        default:
            return -1;
    }
    return 1;
}

/* tuner abstraction layer: read something from the tuner */
int ipod_rmt_tuner_get(int setting)
{
    int val = -1; /* default for unsupported query */

    switch(setting)
    {
        case RADIO_PRESENT:
            val = radio_present;
#ifndef HAVE_IAP_ACCESSORY_POLL
            /* else the iAP thread's poll of the same reading ends the
             * session, radio_present with it, once it has lasted */
            if (val)
            {
                /* if accessory disconnected */
                if(adc_read(ADC_ACCESSORY) >= 10)
                {
                    radio_present = 0;
                    val = 0;
                }
            }
#endif
            break;

        /* radio tuned: yes no */
        case RADIO_TUNED:
            val = 0;
            if (radio_tuned)
                val = 1;
            break;

        /* radio is always stereo */
        /* we can't know when it's in mono mode, depending of signal quality */
        /* except if it is forced in mono mode */
        case RADIO_STEREO:
            val = true;
            break;
    }
    return val;
}
