/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright © 2008 Rafaël Carré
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
#include "powermgmt.h"
#include "pmu-target.h"
#include "power.h"
#include "audiohw.h"
#include "adc-target.h"
#ifndef BOOTLOADER
#include <string.h>
#include "system.h"
#include "usb.h"
#endif

unsigned short battery_level_disksafe = 3500;

unsigned short battery_level_shutoff = 3300;

/* voltages (millivolt) of 0%, 10%, ... 100% when charging disabled */
unsigned short percent_to_volt_discharge[11] =
{
    3500, 3670, 3720, 3750, 3770, 3800, 3860, 3920, 3980, 4070, 4170
};

#if CONFIG_CHARGING
/* voltages (millivolt) of 0%, 10%, ... 100% when charging enabled: the
   discharge table's, as the iPod Video's and the photo's. The level shown on
   a power input rises no faster than a charge can raise it (powermgmt.c);
   upstream's charge table, 3700 to 4200 mV, read 25 to 30 % under the level
   shown on battery as the classic's 330 to 340 mA charge began */
unsigned short percent_to_volt_charge[11] =
{
    3500, 3670, 3720, 3750, 3770, 3800, 3860, 3920, 3980, 4070, 4170
};
#endif /* CONFIG_CHARGING */

/* Returns battery voltage from ADC [millivolts] */
int _battery_voltage(void)
{
    return adc_read_battery_voltage();
}

#ifdef HAVE_ACCESSORY_SUPPLY
void accessory_supply_set(bool enable)
{
    if (enable)
    {
        /* Accessory voltage supply on */
        pmu_ldo_power_on(6);
    }
    else
    {
        /* Accessory voltage supply off */
        pmu_ldo_power_off(6);
    }
}
#endif

#ifdef HAVE_LINEOUT_POWEROFF
void lineout_set(bool enable)
{
    /* Call audio hardware driver implementation */
    audiohw_enable_lineout(enable);
}
#endif

#ifndef BOOTLOADER
/* Battery Capacity's default (settings_list.c): Apple's model number in the
   SysCfg tells the thick 160 GB of 2007, MB145 and MB150, whose battery is
   850 mAh, from the thin ones, whose is 550; its first letter, M or another,
   isn't looked at. One that can't be read is taken as thin. A bigger battery
   put in is set by hand, as on the Video. */
int battery_default_capacity(void)
{
    char model[17];
    if (usb_storage_ipod_syscfg_text("Mod#", model, sizeof(model))
        && strlen(model) >= 5
        && (!memcmp(model + 1, "B145", 4) || !memcmp(model + 1, "B150", 4)))
        return BATTERY_CAPACITY_DEFAULT_THICK;
    return BATTERY_CAPACITY_DEFAULT_THIN;
}
#endif
