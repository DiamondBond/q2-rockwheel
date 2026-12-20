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
#ifndef RADIO_H
#define RADIO_H

#include "config.h"
#ifndef FMRADIO_H
#include "fmradio.h"
#endif
#include "screen_access.h"
#include "bmp.h"

/* What the strip under the frequency shows, Select switching (%tv) */
enum radio_view {
    RADIO_VIEW_DIAL = 1,    /* the dial: the wheel tunes */
    RADIO_VIEW_RDS,         /* the station's text: the wheel is the volume */
};

#if CONFIG_TUNER
void radio_load_presets(const char *filename);
void radio_init(void) INIT_ATTR;
void radio_screen(void);
void radio_start(void);
void radio_pause(void);
void radio_stop(void);
/* the radio on, playing or paused: paused or played on in place, as its
   screen's Play does, for a remote's Play on another screen; false with the
   radio off */
bool radio_play_pause(void);
bool radio_hardware_present(void);
bool in_radio_screen(void);
bool radio_is_stereo(void);

enum radio_view radio_get_view(void);

/* the frequency tuned, or to be tuned when the radio starts */
int radio_get_current_frequency(void);
void radio_set_current_frequency(int freq);
/* to a frequency of the region's grid: shown at once, the tuner's own set
   when the wheel rests (the driver's), and kept for the next start */
void radio_tune(int freq);
/* tuned, by any step, a favourite or the search, within the last so many
   ticks, or searching now (%tu) */
bool radio_tuned_within(long ticks);
int snap_freq_to_grid(int freq);

int radio_current_preset(void);
int radio_preset_count(void);

/* callbacks for the radio settings */
void set_radio_region(int region);
void toggle_mono_mode(bool mono);

#define MAX_FMPRESET_LEN 27

int radio_get_preset_freq(int preset);
/* the favourite's own name, empty if it has none */
const char* radio_get_preset_name(int preset, char *buffer, size_t buffer_len);

#ifdef HAVE_ALBUMART
void radioart_init(bool entering_screen);
int radio_get_art_hid(struct dim *requested_dim);
#endif

void next_station(int direction);

/* the radio screen's frequency and dial, and the main menu's pane for Radio,
   drawn into the skins' viewports of those names as they are cleared
   (radio_skin.c); radio_screen: the radio screen's skin */
struct gui_wps;
struct skin_viewport;
void radio_skin_draw(struct gui_wps *gwps, struct skin_viewport *svp,
                     const char *label, bool radio_screen);


enum fms_exiting {
    FMS_EXIT,
    FMS_ENTER
};

/* only radio.c should be using these! */
int fms_do_button_loop(bool update_screen);
void fms_fix_displays(enum fms_exiting toggle_state);

#else
static inline bool radio_play_pause(void) { return false; }
#endif /* CONFIG_TUNER */

#endif /* RADIO_H */
