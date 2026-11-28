/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2003 Linus Nielsen Feltzing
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

#include <stdio.h>
#include "config.h"
#include "menu.h"
#include "icon.h"
#include "radio.h"
#include "tuner.h"
#include "lang.h"
#include "settings.h"
#include "action.h"
#include "exported_menus.h"

/* Settings > Radio Region, as a stock iPod has it with the Radio Remote: its
   five regions, each the tuner's region of the same band and steps
   (firmware/tuner.c). Asia is the region Rockbox calls Other, whose steps
   are Europe's; Australia's 200 kHz are Korea's. */
static const struct {
    int lang;
    int region;
} radio_regions[] = {
    { LANG_FM_AMERICAS,  REGION_US_CANADA },
    { LANG_FM_ASIA,      REGION_OTHER },
    { LANG_FM_AUSTRALIA, REGION_KOREA },
    { LANG_FM_EUROPE,    REGION_EUROPE },
    { LANG_FM_JAPAN,     REGION_JAPAN },
};
#define RADIO_REGIONS ((int)ARRAYLEN(radio_regions))
#define RADIO_REGION_EUROPE 3

/* the row of a region; Rockbox's Italy, from a setting it saved, Europe's */
static int region_row(int region)
{
    for (int i = 0; i < RADIO_REGIONS; i++)
        if (radio_regions[i].region == region)
            return i;
    return RADIO_REGION_EUROPE;
}

static int radio_region_list(void)
{
    struct opt_items items[RADIO_REGIONS];
    for (int i = 0; i < RADIO_REGIONS; i++)
    {
        items[i].string = ID2P(radio_regions[i].lang);
        items[i].voice_id = radio_regions[i].lang;
    }
    const int row = region_row(global_settings.fm_region);
    int choice = row;
    set_option(str(LANG_RADIO_REGION), &choice, RB_INT, items, RADIO_REGIONS,
               NULL);
    /* by the region, not the row: Rockbox's Italy, shown as Europe, becomes
       Europe as that is chosen */
    if (radio_regions[choice].region != global_settings.fm_region)
    {
        global_settings.fm_region = radio_regions[choice].region;
        set_radio_region(global_settings.fm_region);
        settings_save();
    }
    return 0;
}

/* "Radio Region" and the region */
static char *radio_region_name(int selected_item, void *data,
                               char *buffer, size_t buffer_len)
{
    (void)selected_item;
    (void)data;
    snprintf(buffer, buffer_len, "%s\t%s", str(LANG_RADIO_REGION),
             str(radio_regions[region_row(global_settings.fm_region)].lang));
    return buffer;
}

/* only while a tuner is there, the Radio Remote's */
static int radio_region_callback(int action,
                                 const struct menu_item_ex *this_item,
                                 struct gui_synclist *this_list)
{
    (void)this_item;
    (void)this_list;
    if (action == ACTION_REQUEST_MENUITEM && !radio_hardware_present())
        return ACTION_EXIT_MENUITEM;
    return action;
}

MENUITEM_FUNCTION_DYNTEXT(radio_region_item, 0, radio_region_list,
                          radio_region_name, NULL, NULL,
                          radio_region_callback, Icon_NOICON);
