/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 by Alan Korr
 * Copyright (C) 2026 Sergei Sarkisian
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
/* What a drive's IDENTIFY words say of flash, and its time after power-on:
   the rules are in ata_flash.h */
#include "ata_flash.h"

/* the model's ith letter: 20 words from 27, two letters each, high first */
#define ATA_ID_MODEL_LEN 40
static int ata_id_model_char(const unsigned short *id, int i)
{
    const unsigned short w = id[27 + i / 2];
    return (i & 1) ? (w & 0xff) : (w >> 8);
}

static int ata_id_model_has(const unsigned short *id, const char *s)
{
    for (int at = 0; at < ATA_ID_MODEL_LEN; at++)
    {
        int i = 0;
        while (s[i] && at + i < ATA_ID_MODEL_LEN
               && ata_id_model_char(id, at + i) == (unsigned char)s[i])
            i++;
        if (!s[i])
            return 1;
    }
    return 0;
}

/* a word of the model that is the letters and then a digit, as MK3008GAL */
static int ata_id_model_word(const unsigned short *id, const char *s)
{
    for (int at = 0; at < ATA_ID_MODEL_LEN; at++)
    {
        if (at && ata_id_model_char(id, at - 1) != ' ')
            continue;
        int i = 0;
        while (s[i] && at + i < ATA_ID_MODEL_LEN
               && ata_id_model_char(id, at + i) == (unsigned char)s[i])
            i++;
        if (!s[i] && at + i < ATA_ID_MODEL_LEN)
        {
            const int c = ata_id_model_char(id, at + i);
            if (c >= '0' && c <= '9')
                return 1;
        }
    }
    return 0;
}

/* a model a drive would give: printable, with a letter or digit, not a
   blank or unread one */
static int ata_id_model_readable(const unsigned short *id)
{
    int letters = 0;
    for (int i = 0; i < ATA_ID_MODEL_LEN; i++)
    {
        const int c = ata_id_model_char(id, i);
        if (c && (c < ' ' || c > '~'))
            return 0;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z')
            || (c >= 'a' && c <= 'z'))
            letters++;
    }
    return letters > 0;
}

/* a disk's model: MK, HS, HTC or HTS and a digit, at a word's start */
static int ata_id_disk_model(const unsigned short *id)
{
    return ata_id_model_word(id, "MK") || ata_id_model_word(id, "HS")
        || ata_id_model_word(id, "HTC") || ata_id_model_word(id, "HTS");
}

/* a disk's model or a disk maker's name */
static int ata_id_hard_disk_model(const unsigned short *id)
{
    return ata_id_model_has(id, "TOSHIBA") || ata_id_model_has(id, "SAMSUNG")
        || ata_id_model_has(id, "HITACHI") || ata_id_disk_model(id);
}

/* 217, the nominal rotation rate, a speed */
static int ata_id_speed(const unsigned short *id)
{
    return id[217] >= 0x0401 && id[217] <= 0xfffe;
}

/* 160 bit 15, CF+ power level 1, which microdrives set */
static int ata_id_cf_power_level_1(const unsigned short *id)
{
    return id[160] & (1 << 15);
}

int ata_identify_says_flash(const unsigned short *id,
                            int unknown_model_is_flash)
{
    const unsigned short rate = id[217];
    const int speed = ata_id_speed(id);
    const int cf_power_level_1 = ata_id_cf_power_level_1(id);

    return rate == 0x0001 || rate == 0x0100      /* "solid state" */
        || (id[168] & 0x0f) >= 0x06              /* flash form factors */
        || (id[169] & (1 << 0))                  /* TRIM supported */
        || id[163] > 0                           /* CF advanced timing */
        || ((id[83] & 0xc004) == 0x4004          /* CFA, the word valid, */
            && !cf_power_level_1)                /* not a microdrive */
        || ((id[0] == 0x848a || id[0] == 0x844a) /* CF signature */
            && !cf_power_level_1 && !speed)
        || ata_id_model_has(id, "iFlash")
        || (unknown_model_is_flash && !speed && !cf_power_level_1
            && ata_id_model_readable(id) && !ata_id_hard_disk_model(id));
}

int ata_identify_says_disk(const unsigned short *id)
{
    return ata_id_speed(id) || ata_id_cf_power_level_1(id)
        || ata_id_disk_model(id);
}

int ata_power_on_says_flash(const unsigned short *id, unsigned int ms)
{
    return ms && ms < ATA_FLASH_POWER_ON_MS && !ata_identify_says_disk(id);
}

unsigned int ata_power_on_fastest(unsigned int fastest, int ms)
{
    if (ms < ATA_POWER_ON_LEAST_MS || (fastest && (unsigned int)ms >= fastest))
        return fastest;
    return ms < 0xffff ? (unsigned int)ms : 0xffff;
}
