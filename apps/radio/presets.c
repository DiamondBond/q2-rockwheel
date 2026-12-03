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
#include "config.h"
#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include "settings.h"
#include "rbpaths.h"
#include "general.h"
#include "radio.h"
#include "tuner.h"
#include "file.h"
#include "string-extra.h"
#include "misc.h"
#include "pathfuncs.h"
#include "dir.h"
#include "presets.h"
#include "core_alloc.h"

static int curr_preset = -1;

#define MAX_PRESETS 64
/* the file when Settings names none */
#define FAVORITES_NAME "Favorites"
static bool presets_changed = false;
static int preset_handle = 0;
static int num_presets = 0; /* The number of presets in the preset list */

struct fmstation
{
    int frequency; /* In Hz */
    char name[MAX_FMPRESET_LEN+1];
};
struct fmstation_buf /* Allocd on first use of presets */
{
    struct fmstation fmstation[MAX_PRESETS];
    char filepreset[MAX_PATH];
};


static struct fmstation_buf *presets_get(void)
{
    if (preset_handle <= 0)
    {
        preset_handle = core_alloc(sizeof(struct fmstation_buf));
    }
    if (preset_handle > 0)
    {
        return core_get_data_pinned(preset_handle);
    }
    return NULL;
}

static void presets_put(struct fmstation_buf *presets)
{
    if (presets != NULL)
    {
        core_put_data_pinned(presets);
    }
}

int radio_current_preset(void)
{
    return curr_preset;
}
int radio_preset_count(void)
{
    return num_presets;
}

bool presets_have_changed(void)
{
    return presets_changed;
}


/* Find a matching preset to freq */
int preset_find(int freq)
{
    int ret = -1;
    int i;
    if(num_presets < 1)
        return -1;
    struct fmstation_buf *presets = presets_get();
    if (presets != NULL)
    {
        for(i = 0;i < num_presets;i++)
        {
            if(freq == presets->fmstation[i].frequency)
            {
                ret = i;
                break;
            }
        }
        presets_put(presets);
    }
    return ret;
}

/* the stations in the order of their frequencies, as the dial has them */
static void presets_sort(struct fmstation *st, int count)
{
    for (int i = 1; i < count; i++)
    {
        struct fmstation one = st[i];
        int j = i;
        for (; j > 0 && st[j - 1].frequency > one.frequency; j--)
            st[j] = st[j - 1];
        st[j] = one;
    }
}

bool preset_next(int direction)
{
    if (num_presets < 1)
        return false;

    struct fmstation_buf *presets = presets_get();
    if (presets == NULL)
        return false;
    const int freq = radio_get_current_frequency();
    /* sorted: the first above it, or the last below it, else round */
    int next = direction > 0 ? 0 : num_presets - 1;
    if (direction > 0)
    {
        for (int i = 0; i < num_presets; i++)
            if (presets->fmstation[i].frequency > freq)
            {
                next = i;
                break;
            }
    }
    else
    {
        for (int i = num_presets - 1; i >= 0; i--)
            if (presets->fmstation[i].frequency < freq)
            {
                next = i;
                break;
            }
    }
    /* Must stay on the current grid for the region */
    const int tuned = snap_freq_to_grid(presets->fmstation[next].frequency);
    presets_put(presets);
    radio_tune(tuned);
    return true;
}

void preset_set_current(int preset)
{
    curr_preset = preset;
}

int preset_toggle(void)
{
    const int freq = radio_get_current_frequency();
    const int found = preset_find(freq);
    int ret = -1;
    struct fmstation_buf *presets = presets_get();
    if (presets == NULL)
        return -1;
    struct fmstation *st = presets->fmstation;
    if (found >= 0)
    {
        memmove(&st[found], &st[found + 1],
                (num_presets - found - 1) * sizeof(*st));
        num_presets--;
        memset(&st[num_presets], 0, sizeof(*st));
        ret = 0;
    }
    else if (num_presets < MAX_PRESETS)
    {
        st[num_presets].frequency = freq;
        st[num_presets].name[0] = '\0';
        num_presets++;
        presets_sort(st, num_presets);
        ret = 1;
    }
    presets_put(presets);
    if (ret >= 0)
        presets_changed = true;
    preset_set_current(preset_find(freq));
    return ret;
}

/* the file of the favourites: the one Settings names, or Favorites.fmr */
static void presets_file(char *path, const char *name)
{
    if (!name[0] || name[0] == '-')
        name = FAVORITES_NAME;
    if (name[0] != '/') /* a file of the presets' folder */
        snprintf(path, MAX_PATH, "%s/%s.fmr", FMPRESET_PATH, name);
    else
        strmemccpy(path, name, MAX_PATH);
}

void presets_save(void)
{
    if (!presets_changed)
        return;
    struct fmstation_buf *presets = presets_get();
    if (presets == NULL)
        return;
    char *filepreset = presets->filepreset;
    if (!filepreset[0])
        presets_file(filepreset, global_settings.fmr_file);
    if (!dir_exists(FMPRESET_PATH))
        mkdir(FMPRESET_PATH);
    int fd = creat(filepreset, 0666);
    if (fd >= 0)
    {
        for (int i = 0; i < num_presets; i++)
            fdprintf(fd, "%d:%s\n", presets->fmstation[i].frequency,
                     presets->fmstation[i].name);
        close(fd);
        presets_changed = false;
    }
    presets_put(presets);
}

/* a .fmr file opened in the file browser, or the favourites' */
void radio_load_presets(const char *filename)
{
    int fd;
    int rc;
    char buf[128];
    char *freq;
    char *name;
    bool done = false;
    int f;

    num_presets = 0;
    struct fmstation_buf *presets = presets_get();
    if (presets == NULL)
        return;

    memset(presets->fmstation, 0, sizeof(presets->fmstation));

    char *filepreset = presets->filepreset;
    presets_file(filepreset, filename);

    /* the browser's, inside the default folder, from now on */
    if (filename[0] == '/' && strcasestr(filepreset, FMPRESET_PATH))
        set_file(filepreset, global_settings.fmr_file);

    fd = open_utf8(filepreset, O_RDONLY);
    if(fd >= 0)
    {
        while(!done && num_presets < MAX_PRESETS)
        {
            rc = read_line(fd, buf, sizeof(buf));
            if(rc > 0)
            {
                if(settings_parseline(buf, &freq, &name))
                {
                    f = atoi(freq);
                    if(f) /* For backwards compatibility */
                    {
                        struct fmstation * const fms = &presets->fmstation[num_presets];
                        fms->frequency = f;
                        strmemccpy(fms->name, name, MAX_FMPRESET_LEN+1);
                        num_presets++;
                    }
                }
            }
            else
                done = true;
        }
        close(fd);
    }
    presets_sort(presets->fmstation, num_presets);

    presets_changed = false;
    presets_put(presets);
}

void presets_load(void)
{
    radio_load_presets(global_settings.fmr_file);
}

int radio_get_preset_freq(int preset)
{
    int freq = -1;
    struct fmstation_buf *presets = presets_get();
    if (presets != NULL)
    {
        if (preset < num_presets)
            freq = presets->fmstation[preset].frequency;

        presets_put(presets);
    }
    return freq;
}

const char* radio_get_preset_name(int preset, char *buffer, size_t buffer_len)
{
    buffer[0] = '\0'; /* skin_tokens.c get_radio_token() doesn't check for success */
    struct fmstation_buf *presets = presets_get();
    if (presets != NULL)
    {
        if (preset < num_presets)
            strmemccpy(buffer, presets->fmstation[preset].name, buffer_len);
        presets_put(presets);
        return buffer;
    }
    return NULL;
}

void preset_list_clear(void)
{
    if (preset_handle <= 0)
        return;
    struct fmstation_buf *presets = presets_get();
    if (presets != NULL)
    {
        memset(presets->fmstation, 0, sizeof(presets->fmstation));
        presets->filepreset[0] = '\0';
        num_presets = 0;
        curr_preset = -1;
        presets_changed = false;
        presets_put(presets);
    }
}
