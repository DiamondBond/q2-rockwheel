/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 by Stuart Martin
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
/* Define LOGF_ENABLE to enable logf output in this file */
/*#define LOGF_ENABLE*/
/*Define DEBUG_AVAIL_SETTINGS to get a list of all available settings and flags */
/*#define DEBUG_AVAIL_SETTINGS*/ /* Needs (LOGF_ENABLE) */
#include "logf.h"

#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <limits.h>
#include "inttypes.h"
#include "config.h"
#include "rbpaths.h"
#include "action.h"
#include "crc32.h"
#include "sound.h"
#include "settings.h"
#include "hang_text.h"
#include "gui/classic_power.h"
#include "gui/control_center.h"
#ifdef HAVE_COMPOSITE_VIDEO_OUT
#include "videoout.h"
#endif
#include "debug.h"
#include "usb.h"
#include "backlight.h"
#include "audio.h"
#include "talk.h"
#include "string-extra.h"
#include "rtc.h"
#include "power.h"
#include "ata_idle_notify.h"
#include "storage.h"
#include "screens.h"
#include "ctype.h"
#include "file.h"
#include "system.h"
#include "general.h"
#include "misc.h"
#include "night_mode.h"
#ifdef HAVE_TAGCACHE
#include "root_menu.h"
#include "tagtree.h"
#include "list_covers.h"
#endif
#include "gui/lyrics.h"
#include "icons.h"
#include "font.h"
#include "peakmeter.h"
#include "lang.h"
#include "language.h"
#include "powermgmt.h"
#include "keyboard.h"
#include "version.h"
#include "rbunicode.h"
#include "dircache.h"
#include "splash.h"
#include "list.h"
#include "settings_list.h"
#include "menus/eq_menu.h"
#include "eq_editor.h"
#include "filetypes.h"
#include "option_select.h"
#if CONFIG_TUNER
#include "radio.h"
#endif
#include "wps.h"
#include "skin_engine/skin_engine.h"
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
#include "skin_engine/cover_palette.h"
#endif
#include "skin_engine/menu_cover.h"
#include "viewport.h"
#include "statusbar-skinned.h"
#include "bootchart.h"
#include "scroll_engine.h"
#include "wheel_policy.h" /* button_wheel_sensitivity() */
#include "file_write.h"
#ifdef HAVE_GENERAL_PURPOSE_LED
#include "led-general-purpose.h"
#endif

#ifndef __PCTOOL__
#include "open_plugin.h"
struct user_settings global_settings;
struct system_status global_status;
static uint32_t user_settings_crc;
/* the settings' CRC whose write failed, as on a full disk: not worth a
   sleeping disk's spin-up again until they change */
static uint32_t failed_crc;
/* global_status.volume as .resume.cfg has it, had it at the boot, or as
   its write failed (as failed_crc) */
static int status_volume;
/* a settings_save() since flush_config_block_callback() last ran */
static bool config_pending;
static long next_status_update_tick;
static long lasttime = 0;
#endif

/* flush system_status more often for spinning harddisks as we may not be able
 * to spin up at shutdown in order to save so keep the gap minimal */
#if (CONFIG_STORAGE & STORAGE_ATA)
#define SYSTEM_STATUS_UPDATE_TICKS (HZ * 60 * 5) /* flush every 5 minutes */
#else
#define SYSTEM_STATUS_UPDATE_TICKS (HZ * 60 * 15) /* flush every 15 minutes */
#endif

#include "dsp_proc_settings.h"
#include "playback.h"
#include "scrobbler.h"
#include "listening_history.h"
#ifdef HAVE_RECORDING
#include "enc_config.h"
#endif
#include "pcm_sampr.h"

#ifdef HAVE_REMOTE_LCD
#include "lcd-remote.h"
#endif

#if defined(DX50) || defined(DX90)
#include "governor-ibasso.h"
#endif
#ifdef HAVE_CPU_OVERCLOCK
#include "overclock.h"
#endif

#ifdef LOGF_ENABLE
static char *debug_get_flags(uint32_t flags);
#undef DEBUGF /* allow DEBUGF or logf not both */
#define DEBUGF(...) do { } while(0)
#endif

#ifndef __PCTOOL__

/* A save of config.cfg or .resume.cfg goes to .new, promoted at the next
   boot if whole (settings_file_recover()): nothing is renamed while in use.
   Most saves are the storage thread's, at the disk's idle, whose 2 KB stack
   can't take the file system's rename under a commit's (file_write.h). */
#define CONFIGFILE_NEW CONFIGFILE".new"
#define RESUMEFILE_NEW RESUMEFILE".new"

static void debug_available_settings(void);

/* Not empty; ours also ends with a line break, which one cut short may
   lack, and is at most 64 KB. One edited on a computer may lack the break. */
static bool settings_file_whole(const char *path, bool ours)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return false;

    off_t size = ffilesize(fd);
    bool whole = size > 0;
    if (whole && ours)
    {
        char last;
        whole = size <= 0x10000 && lseek(fd, -1, SEEK_END) >= 0 &&
                read(fd, &last, 1) == 1 && last == '\n';
    }

    close(fd);
    return whole;
}

/* At boot, before it's read: the last save if whole, raised as FW_KEEP's
   .new is (fw_recover()), the file before kept as .old until it has the
   name. One cut short goes, and an empty file is none: the .old beside it
   if there is one (a cut's, or the copy an earlier firmware kept), else
   none, so that a first start asks its questions. */
static void settings_file_recover(const char *file, const char *new)
{
    if (file_exists(new) && !settings_file_whole(new, true))
        remove(new);
    if (file_exists(file) && !settings_file_whole(file, false))
        remove(file);
    fw_recover(file);
}

#endif // !__PCTOOL__

const char* setting_get_cfgvals(const struct settings_list *setting)
{
    if ((setting->flags & F_TABLE_SETTING) == F_TABLE_SETTING)
        return setting->table_setting->cfg_vals;
    else if ((setting->flags & F_CHOICE_SETTING) == F_CHOICE_SETTING)
        return setting->choice_setting->cfg_vals;
    else if ((setting->flags & F_BOOL_SETTING) == F_BOOL_SETTING)
    {
        logf("Setting: %s", setting->cfg_name);
        return setting->bool_setting->cfg_vals;
    }
    else if ((setting->flags & F_HAS_CFGVALS) == F_HAS_CFGVALS)
        return setting->cfg_vals;
    return NULL;
}

#ifndef __PCTOOL__

uint32_t settings_crc(void)
{
    char value[MAX_PATH];
    uint32_t custom_crc = 0xFFFFFFFF;
    for(int i=0; i<nb_settings; i++)
    {
        const struct settings_list *setting = &settings[i];
        if (!(setting->flags & F_CUSTOM_SETTING))
            continue;
        cfg_to_string(setting, value, sizeof(value));
        custom_crc = crc_32(value, strlen(value), custom_crc);
    }

    return crc_32(&global_settings, sizeof(global_settings), custom_crc);
}

/* calculates and stores crc of settings, returns true if settings have changed */
static bool settings_crc_changed(void)
{
    const uint32_t crc = settings_crc();
    if (crc != user_settings_crc)
    {
        user_settings_crc = crc;
        return true;
    }

    return false;
}

/** Reading from a config file **/
/*
 * load settings from disk
 */
static bool first_start = false;
bool settings_first_start(void)
{
    return first_start;
}

void settings_load(void)
{
    logf("\r\n%s()\r\n", __func__);
    debug_available_settings();

    settings_file_recover(RESUMEFILE, RESUMEFILE_NEW);
    settings_file_recover(CONFIGFILE, CONFIGFILE_NEW);
    first_start = !file_exists(CONFIGFILE);

    settings_load_config(CONFIGFILE, false); /* load user_settings items */
    settings_load_config(RESUMEFILE, false); /* load system_status items */

    /* fixed settings file has final say on user_settings AND system_status items */
    settings_load_config(FIXEDSETTINGSFILE, false);

    /* set initial CRC value - settings_save checks, if changed writes to disk */
    settings_crc_changed();
    status_volume = global_status.volume;
}

#endif // !__PCTOOL__

bool cfg_string_to_int(const struct settings_list *setting, int* out, const char* str)
{
    const char* ptr = setting_get_cfgvals(setting);
    size_t len = strlen(str);
    int index = 0;

    while (ptr)
    {
        if (!strncmp(ptr, str, len))
        {
            ptr += len;
            /* if the next character is not a comma or end of string,
             * it means the comparison was only a partial match. */
            if (*ptr == ',' || *ptr == '\0')
            {
                *out = index;
                return true;
            }
        }

        while (*ptr != ',')
        {
            if (!*ptr)
                return false;
            ptr++;
        }

        ptr++;
        index++;
    }
    logf("%s() bad setting\n", __func__);
    return false;
}

/**
 * Copy an input string to an output buffer, stripping the prefix and
 * suffix listed in the filename setting. Returns false if the output
 * string does not fit in the buffer or is longer than the setting's
 * max_len, and the output buffer will not be modified.
 *
 * Returns true if the setting was copied successfully. The input and
 * output buffers are allowed to alias.
 */
bool copy_filename_setting(char *buf, size_t buflen, const char *input,
                           const struct filename_setting *fs)
{
    size_t input_len = strlen(input);
    size_t len;

    if (fs->prefix)
    {
        len = strlen(fs->prefix);
        if (len <= input_len && !strncasecmp(input, fs->prefix, len))
        {
            input += len;
            input_len -= len;
        }
    }

    if (fs->suffix)
    {
        len = strlen(fs->suffix);
        if (len <= input_len &&
            !strcasecmp(input + input_len - len, fs->suffix))
        {
            input_len -= len;
        }
    }

    /* Make sure it fits the output buffer and repsects the setting's max_len.
     * Note that max_len is a buffer size and thus includes a null terminator */
    if (input_len >= (size_t)fs->max_len || input_len >= buflen)
        return false;

    /* Copy what remains into buf - use memmove in case of aliasing */
    memmove(buf, input, input_len);
    buf[input_len] = '\0';
    return true;
}

/* A value a setting no longer has, as a .cfg names it, read as the value
   that took its place: Classic (7G), whose look Classic took
   (gui/ui_theme.h UI_CLASSIC_7G); its Colour is a setting of its own
   (classic colour). Turn Off After Sleep's Auto, as its default, 24h.
   Only for a setting that keeps the value itself, not a table's index */
static const struct {
    const char *cfg_name;
    const char *was;
    int value;
} cfg_was[] = {
    { "ui theme", "classic 7g", UI_THEME_CLASSIC },
#ifdef HAVE_IDLE_SLEEP
    { "power off after sleep", "auto", SLEEP_POWEROFF_DEFAULT },
#endif
};

static bool cfg_was_value(const struct settings_list *setting, int *out,
                          const char *str)
{
    for (size_t i = 0; i < ARRAYLEN(cfg_was); i++)
    {
        if (!strcmp(setting->cfg_name, cfg_was[i].cfg_name)
            && !strcmp(str, cfg_was[i].was))
        {
            *out = cfg_was[i].value;
            return true;
        }
    }
    return false;
}

bool string_to_cfg(const char *name, char* value, bool *theme_changed)
{
    const struct settings_list *setting = find_setting_by_cfgname(name);
    if (!setting)
        return false;

    uint32_t flags = setting->flags;

    if (flags & F_THEMESETTING)
        *theme_changed = true;

    switch (flags & F_T_MASK)
    {
    case F_T_CUSTOM:
        setting->custom_setting->load_from_cfg(setting->setting, value);
        logf("Val: %s\r\n",value);
        break;
    case F_T_INT:
    case F_T_UINT:
#ifdef HAVE_LCD_COLOR
        if (flags & F_RGB)
        {
            hex_to_rgb(value, (int*)setting->setting);
            logf("Val: %s\r\n", value);
        }
        else
#endif
            if (setting_get_cfgvals(setting) == NULL)
            {
                int v = atoi(value);
                /* a value no menu gives, from a damaged or hand-made .cfg:
                   kept in its range, which some give high to low, as code
                   divides and loops by them */
                if (flags & F_INT_SETTING)
                {
                    const struct int_setting *info = setting->int_setting;
                    v = MIN(MAX(v, MIN(info->min, info->max)),
                            MAX(info->min, info->max));
                }
                *(int*)setting->setting = v;
                logf("Val: %s\r\n",value);
            }
            else
            {
                int temp, *v = (int*)setting->setting;
                bool found = cfg_string_to_int(setting, &temp, value);
                if (found)
                {
                    if (flags & F_TABLE_SETTING)
                        *v = setting->table_setting->values[temp];
                    else
                        *v = temp;
                    logf("Val: %d\r\n", *v);
                }
                else if (!(flags & F_TABLE_SETTING)
                         && cfg_was_value(setting, v, value))
                {
                    logf("Val: %s = %d\r\n", value, *v);
                }
                else if (flags & F_ALLOW_ARBITRARY_VALS)
                {
                    *v = atoi(value);
                    logf("Val: %s = %d\r\n", value, *v);
                }
                else if (flags & F_TABLE_SETTING)
                {
                    const struct table_setting *info = setting->table_setting;
                    temp = atoi(value);
                    *v = setting->default_val.int_;
                    if (info->values)
                    {
                        for(int i = 0; i < info->count; i++)
                        {
                            if (info->values[i] == temp)
                            {
                                *v = temp;
                                break;
                            }
                        }
                    }
                    logf("Val: %s", *v == temp ? "Found":"Error Not Found");
                    logf("Val: %s = %d\r\n", value, *v);
                }

                else
                {
                    logf("Error: %s: Not Found! [%s]\r\n",
                                      setting->cfg_name, value);
                    return false;
                }
            }
        break;
    case F_T_BOOL:
    {
        int temp;
        if (cfg_string_to_int(setting, &temp, value))
        {
            *(bool*)setting->setting = !!temp;
            logf("Val: %s\r\n", value);
            if (setting->bool_setting->option_callback)
            {
                setting->bool_setting->option_callback(!!temp);
            }
        }
        break;
    }
    /* these can be plain text, filenames, or dirnames */
    case F_T_CHARPTR:
    case F_T_UCHARPTR:
    {
        const struct filename_setting *fs = setting->filename_setting;
        copy_filename_setting((char*)setting->setting,
                              fs->max_len, value, fs);
        logf("Val: %s\r\n", value);
        break;
    }
    }
    return true;
}

#ifndef __PCTOOL__
static bool loading_config = false;

bool settings_loading_config(void)
{
    return loading_config;
}

bool settings_load_config(const char* file, bool apply)
{
    logf("%s()\r\n", __func__);
    int fd;
    /* the longest line, the status' "resume file": cut at 127 as it was, a
       longer path was read as another, and its end as a line of its own.
       Not on the stack, the main thread's, under the settings applied
       below: only that thread loads a file, at boot and from a list, and
       no line is read once they're applied */
    static char line[MAX_PATH + 16];
    bool theme_changed = false;
    bool import_open_plugins = false;
    fd = open_utf8(file, O_RDONLY);
    if (fd < 0)
        return false;

    const bool old_dark = global_settings.dark_theme;
    const int old_theme = global_settings.ui_theme;
#ifdef HAVE_CPU_OVERCLOCK
    const bool old_overclock = global_settings.overclock;
#endif
    if (apply)
        night_mode_settings_loading();

    /* its lines read: settings_loading_config() */
    const bool outer_loading = loading_config;
    loading_config = true;
    while (read_line(fd, line, sizeof line) > 0)
    {
        char *name, *value;
        if (!settings_parseline(line, &name, &value))
            continue;

        if (!string_to_cfg(name, value, &theme_changed))
        {
            /* if we are here then name was not a valid setting */
            if (strcmp(name, OPEN_PLUGIN_CFGNAME) == 0)
            {
                import_open_plugins = true;
                char ch;
                while (read(fd, &ch, 1) == 1 && ch != '\n'){};
            }
        }
    } /* while(...) */
    loading_config = outer_loading;

    close(fd);

#ifndef HAVE_LCD_COLOR
    /* a greyscale screen, the iPod 4G's, has Classic's sizes only, as its
       Appearance has no Theme to go back with: another theme named by a
       file, a colour iPod's config.cfg, is read as Classic */
    global_settings.ui_theme = UI_THEME_CLASSIC;
#endif

#ifndef __PCTOOL__
    if (import_open_plugins)
        open_plugin_import(file);
#else
        (void) import_open_plugins;
#endif

#ifdef HAVE_CPU_OVERCLOCK
    /* Overclock On only through its warning and its check: a .cfg the user
       loads may turn it Off, never On. The boot's config.cfg has it as the
       check that passed left it (apply false) */
    if (apply && !old_overclock)
        global_settings.overclock = false;
#endif

    if (apply)
    {
        night_mode_boot();
        settings_save();
#ifdef HAVE_TAGCACHE
        /* of a language or Use Sort Fields its caller sorts the library
           for, once for both after the skins: not the lines above, whose
           callbacks left it to the caller (settings_loading_config()) */
        library_language_stop_music();
        library_sort_fields_stop_music();
#endif
        /* another theme: all of it, the music stopped while it loads */
        if (global_settings.ui_theme != old_theme)
        {
            ui_theme_switch();
            return true;
        }
        /* its fonts too taken with the music stopped: under music each
           would start the track again */
        const bool skins = theme_changed
                           || global_settings.dark_theme != old_dark;
        if (skins)
            audio_reload_begin();
        settings_apply(true);
        if (skins)
        {
            settings_apply_skins();
            lyrics_forget(); /* wrapped again in the theme's fonts */
            audio_reload_end();
        }
    }
    return true;
}

/** Writing to a config file and saving settings **/

bool cfg_int_to_string(const struct settings_list *setting, int val, char* buf, int buf_len)
{
    const char* ptr = setting_get_cfgvals(setting);
    const int *values = NULL;
    int index = 0;

    if (setting->flags & F_TABLE_SETTING)
        values = setting->table_setting->values;

    while (ptr)
    {
        if ((values && values[index] == val) ||
            (!values && index == val))
        {
            char *buf_end = buf + buf_len - 1;
            while (*ptr && *ptr != ',' && buf != buf_end)
                *buf++ = *ptr++;

            *buf++ = '\0';
            return true;
        }

        while (*ptr != ',')
        {
            if (!*ptr)
                return false;
            ptr++;
        }

        ptr++;
        index++;
    }
    logf("%s() bad setting\n", __func__);
    return false;
}

void cfg_to_string(const struct settings_list *setting, char* buf, int buf_len)
{
    switch (setting->flags & F_T_MASK)
    {
        case F_T_CUSTOM:
            setting->custom_setting->write_to_cfg(setting->setting, buf, buf_len);
            break;
        case F_T_INT:
        case F_T_UINT:
#ifdef HAVE_LCD_COLOR
            if (setting->flags & F_RGB)
            {
                int colour = *(int*)setting->setting;
                snprintf(buf,buf_len,"%02x%02x%02x",
                            (int)RGB_UNPACK_RED(colour),
                            (int)RGB_UNPACK_GREEN(colour),
                            (int)RGB_UNPACK_BLUE(colour));
                break; /* we got a value */
            }
            else
#endif
            if (setting_get_cfgvals(setting) != NULL && cfg_int_to_string(
                setting, *(int*)setting->setting, buf, buf_len))
            {
                break; /* we got a value */
            }

            itoa_buf(buf, buf_len, *(int*)setting->setting);
            break;
        case F_T_BOOL:
            cfg_int_to_string(setting, *(bool*)setting->setting, buf, buf_len);
            break;
        case F_T_CHARPTR:
        case F_T_UCHARPTR:
        {
            char *value = setting->setting;
            const struct filename_setting *fs = setting->filename_setting;
            if (value[0] && fs->prefix)
            {
                if (value[0] == '-')
                {
                    buf[0] = '-';
                    buf[1] = '\0';
                }
                else
                {
                    snprintf(buf, buf_len, "%s%s%s",
                             fs->prefix, value, fs->suffix);
                }
            }
            else
            {
                strmemccpy(buf, value, buf_len);
            }
            break;
        }
    } /* switch () */
}


static bool is_changed(const struct settings_list *setting)
{
    switch (setting->flags&F_T_MASK)
    {
    case F_T_CUSTOM:
        return setting->custom_setting->is_changed(setting->setting,
                                            setting->default_val.custom);
        break;
    case F_T_INT:
    case F_T_UINT:
        if (setting->flags&F_DEF_ISFUNC)
        {
            if (*(int*)setting->setting == setting->default_val.func())
                return false;
        }
        else if (setting->flags&F_T_SOUND)
        {
            if (*(int*)setting->setting ==
                sound_default(setting->sound_setting->setting))
                return false;
        }
        else if (setting->flags & F_RESUMESETTING)
        {
            /* exclude resume settings they will get saved to '.resume.cfg' */
            return false;
        }
        else if (*(int*)setting->setting == setting->default_val.int_)
            return false;
        break;
    case F_T_BOOL:
        if (*(bool*)setting->setting == setting->default_val.bool_)
            return false;
        break;
    case F_T_CHARPTR:
    case F_T_UCHARPTR:
        /* the status' own are '.resume.cfg's, as its numbers above */
        if (setting->flags & F_RESUMESETTING)
            return false;
        if (!strcmp((char*)setting->setting, setting->default_val.charptr))
            return false;
        break;
    }
    return true;
}

static bool settings_write_config(const char* filename, int options)
{
    logf("%s\r\n", __func__);
    int i;
    int fd;
    char value[MAX_PATH];
    fd = open(filename,O_CREAT|O_TRUNC|O_WRONLY, 0666);
    if (fd < 0)
        return false;

    bool ok = true;
    if (options != SETTINGS_SAVE_RESUMEINFO)
    {
        int len = snprintf(value, sizeof(value), "# .cfg file created by "
                           "rockbox %s - http://www.rockbox.org\r\n\r\n",
                           rbversion);
        ok = write(fd, value, len) == len;
    }

    for(i=0; ok && i<nb_settings; i++)
    {
        const struct settings_list *setting = &settings[i];
        if (!setting->cfg_name || (setting->flags & F_DEPRECATED))
            continue;
        /* a theme's names, font and colours are the table's, not the file's:
           a firmware without the theme reads Classic's there */
        if (global_settings.ui_theme != UI_THEME_CLASSIC
            && ui_theme_owns(setting->setting))
            continue;

        switch (options)
        {
            case SETTINGS_SAVE_CHANGED:
                if (!is_changed(setting))
                    continue;
                break;
            case SETTINGS_SAVE_SOUND:
                if (!(setting->flags & F_SOUNDSETTING))
                    continue;
                break;
            case SETTINGS_SAVE_THEME:
                if (!(setting->flags & F_THEMESETTING))
                    continue;
                break;
#ifdef HAVE_RECORDING
            case SETTINGS_SAVE_RECPRESETS:
                if (!(setting->flags & F_RECSETTING))
                    continue;
                break;
#endif
            case SETTINGS_SAVE_EQPRESET:
                if (!(setting->flags & F_EQSETTING))
                    continue;
                break;
            case SETTINGS_SAVE_RESUMEINFO:
                if (!(setting->flags & F_RESUMESETTING))
                    continue;
                if (setting->setting == &global_status.browse_last_folder
                   && (!global_settings.keep_directory))
                {
                        continue;
                }
                break;
            case SETTINGS_SAVE_ALL:
            {
                /*only save sound settings (volume) from F_RESUMESETTING items */
                uint32_t exclude_flag = (F_RESUMESETTING|F_SOUNDSETTING);
                if ((setting->flags & exclude_flag) == F_RESUMESETTING)
                    continue;
                break;
            }
        }
        cfg_to_string(setting, value, MAX_PATH);
        logf("Written: '%s: %s'\r\n",setting->cfg_name, value);

        /* fdprintf() counts only the bytes that reached the file */
        ok = fdprintf(fd,"%s: %s\r\n",setting->cfg_name,value) ==
             (int)(strlen(setting->cfg_name) + strlen(value) + 4);
    } /* for(...) */
#ifndef __PCTOOL__
    if (options == SETTINGS_SAVE_ALL)
    {
        /* add openplugin entries to the open settings file */
        open_plugin_export(fd);
    }
#endif
    return close(fd) == 0 && ok;
}

/* One at a time: a second save, as the flush at a switch off or USB while
   the storage thread's is under way, would write the same .new over it. It
   waits for that one however long its write takes, a spin-up or a card's
   free-cluster scan: skipped, a flush with nothing written after it left
   .resume.cfg older than its own changes. The writer needs nothing the
   waiter holds: the callers are threads' top levels, and the drivers don't
   wait on the storage thread. Set and tested without a yield between, the
   threads on one core. */
static bool settings_save_new(const char *new, int options)
{
    static bool saving;
    while (saving)
        sleep(1);
    saving = true;
    /* a leftover .new under 64 KB would be overwritten in place, its old
       tail kept until closed */
    remove(new);
    const bool ok = settings_write_config(new, options);
    if (!ok)
        remove(new);
    saving = false;
    return ok;
}

static void flush_global_status_callback(void)
{
    if (TIME_AFTER(current_tick, next_status_update_tick))
    {
        next_status_update_tick = current_tick + SYSTEM_STATUS_UPDATE_TICKS;
        update_runtime();

        DEBUGF("Writing system_status to disk\n");
        logf("Writing system_status to disk");

        const int volume = global_status.volume;
        settings_save_new(RESUMEFILE_NEW, SETTINGS_SAVE_RESUMEINFO);
        status_volume = volume;
    }
}

static void flush_config_block_callback(void)
{
    config_pending = false;
    if (settings_crc_changed())
    {
        DEBUGF("Writing changed user_settings to disk\n");
        logf("Writing changed user_settings to disk");

        if (!settings_save_new(CONFIGFILE_NEW, SETTINGS_SAVE_CHANGED))
        {
            failed_crc = user_settings_crc;
            user_settings_crc = 0;
            DEBUGF("Error failed to write settings to disk\n");
            logf("Error failed to write settings to disk");
        }
    }
#ifdef LOGF_ENABLE
    else
        logf("No changes to user_settings");
#endif
#ifdef HAVE_CONTROL_CENTER
    control_center_flush();
#endif
    /* remove any outstanding status_cb and call it unconditionally */
    next_status_update_tick = current_tick - 1;
    unregister_storage_idle_func(flush_global_status_callback, true);
}

void reset_runtime(void)
{
    update_runtime(); /* in case this is > topruntimetime */
    zero_runtime();
    global_status.runtime = 0;
}

/*
 * update runtime and if greater topruntime as well
 */
void update_runtime(void)
{
    int elapsed_secs;

    elapsed_secs = (current_tick - lasttime) / HZ;
    global_status.runtime += elapsed_secs;
    lasttime += (elapsed_secs * HZ);

    if ( global_status.runtime > global_status.topruntime )
        global_status.topruntime = global_status.runtime;
}

void zero_runtime(void)
{
    lasttime = current_tick;
}

void status_save(bool force)
{
    if(force)
    {
        settings_save(); /* will force a status flush */
    }
    else
        register_storage_idle_func(flush_global_status_callback);
}

void status_save_at_flush(void)
{
    /* flush_config_block_callback(), pending, writes it then itself */
    if (config_pending)
        return;
    next_status_update_tick = current_tick - 1;
    register_storage_idle_func(flush_global_status_callback);
}

bool settings_save_now(void)
{
    if (!settings_crc_changed())
        return true;
    if (settings_save_new(CONFIGFILE_NEW, SETTINGS_SAVE_CHANGED))
        return true;
    failed_crc = user_settings_crc;
    user_settings_crc = 0; /* tried again by the next save */
    return false;
}

void settings_flush_first(void)
{
    if (!config_pending)
        return;
    settings_save_now();
#ifdef HAVE_CONTROL_CENTER
    control_center_flush();
#endif
}

/* flush_config_block_callback() has a change to write, worth a sleeping
   disk's spin-up: a setting, Control Center's rows or the volume; a save
   with none, as a pause's for the place, or with only changes whose write
   failed, waits for the disk's idle. On the storage thread
   (register_storage_idle_func_soon()) */
static bool settings_unsaved(void)
{
    if (global_status.volume != status_volume)
        return true;
#ifdef HAVE_CONTROL_CENTER
    if (control_center_unsaved())
        return true;
#endif
    const uint32_t crc = settings_crc();
    return crc != user_settings_crc && crc != failed_crc;
}

int settings_save(void)
{
    logf("%s", __func__);
    /* remove any oustanding status_cb we will call it in the config_block_cb */
    unregister_storage_idle_func(flush_global_status_callback, false);
    config_pending = true;
    /* soon, as a reset loses what isn't written */
    register_storage_idle_func_soon(flush_config_block_callback,
                                    settings_unsaved);
    return 0;
}

bool settings_save_config(int options)
{
    char filename[MAX_PATH];
    const char *folder, *namebase;
    switch (options)
    {
        case SETTINGS_SAVE_THEME:
            folder = THEME_DIR;
            namebase = "theme";
            break;
#ifdef HAVE_RECORDING
        case SETTINGS_SAVE_RECPRESETS:
            folder = RECPRESETS_DIR;
            namebase = "recording";
            break;
#endif
        case SETTINGS_SAVE_EQPRESET:
            folder = EQS_DIR;
            namebase = "eq";
            break;
        case SETTINGS_SAVE_SOUND:
            folder = ROCKBOX_DIR;
            namebase = "sound";
            break;
        default:
            folder = ROCKBOX_DIR;
            namebase = "config";
            break;
    }
    create_numbered_filename(filename, folder, namebase, ".cfg", 2
                             IF_CNFN_NUM_(, NULL));

    /* allow user to modify filename */
    while (true) {
        if (!kbd_input(filename, sizeof(filename), NULL)) {
            break;
        }
        else {
            return false;
        }
    }

    if (settings_write_config(filename, options))
        splash(HZ, ID2P(LANG_SETTINGS_SAVED));
    else
        splash(HZ, ID2P(LANG_FAILED));
    return true;
}

/** Apply and Reset settings **/

/*
 * Applies the range infos stored in global_settings to
 * the peak meter.
 */
void settings_apply_pm_range(void)
{
    int pm_min, pm_max;

    /* depending on the scale mode (dBfs or percent) the values
       of global_settings.peak_meter_dbfs have different meanings */
    if (global_settings.peak_meter_dbfs)
    {
        /* convert to dBfs * 100          */
        pm_min = -(((int)global_settings.peak_meter_min) * 100);
        pm_max = -(((int)global_settings.peak_meter_max) * 100);
    }
    else
    {
        /* percent is stored directly -> no conversion */
        pm_min = global_settings.peak_meter_min;
        pm_max = global_settings.peak_meter_max;
    }

    /* apply the range */
    peak_meter_init_range(global_settings.peak_meter_dbfs, pm_min, pm_max);
}

void sound_settings_apply(void)
{
#ifdef AUDIOHW_HAVE_BASS
    sound_set(SOUND_BASS, global_settings.bass);
#endif
#ifdef AUDIOHW_HAVE_TREBLE
    sound_set(SOUND_TREBLE, global_settings.treble);
#endif
    sound_set(SOUND_BALANCE, global_settings.balance);
#ifndef PLATFORM_HAS_VOLUME_CHANGE
    sound_set(SOUND_VOLUME, global_status.volume);
#endif
    sound_set(SOUND_CHANNELS, global_settings.channel_config);
    sound_set(SOUND_STEREO_WIDTH, global_settings.stereo_width);
#ifdef AUDIOHW_HAVE_BASS_CUTOFF
    sound_set(SOUND_BASS_CUTOFF, global_settings.bass_cutoff);
#endif
#ifdef AUDIOHW_HAVE_TREBLE_CUTOFF
    sound_set(SOUND_TREBLE_CUTOFF, global_settings.treble_cutoff);
#endif
#ifdef AUDIOHW_HAVE_DEPTH_3D
    sound_set(SOUND_DEPTH_3D, global_settings.depth_3d);
#endif
#ifdef AUDIOHW_HAVE_FILTER_ROLL_OFF
    sound_set(SOUND_FILTER_ROLL_OFF, global_settings.roll_off);
#endif
#ifdef AUDIOHW_HAVE_POWER_MODE
    sound_set(SOUND_POWER_MODE, global_settings.power_mode);
#endif
#ifdef AUDIOHW_HAVE_EQ
    int b;

    for (b = 0; b < AUDIOHW_EQ_BAND_NUM; b++)
    {
        int setting = sound_enum_hw_eq_band_setting(b, AUDIOHW_EQ_GAIN);
        sound_set(setting, global_settings.hw_eq_bands[b].gain);

#ifdef AUDIOHW_HAVE_EQ_FREQUENCY
        setting = sound_enum_hw_eq_band_setting(b, AUDIOHW_EQ_FREQUENCY);
        if (setting != -1)
            sound_set(setting, global_settings.hw_eq_bands[b].frequency);
#endif /* AUDIOHW_HAVE_EQ_FREQUENCY */
#ifdef AUDIOHW_HAVE_EQ_WIDTH
        setting = sound_enum_hw_eq_band_setting(b, AUDIOHW_EQ_WIDTH);
        if (setting != -1)
            sound_set(setting, global_settings.hw_eq_bands[b].width);
#endif /* AUDIOHW_HAVE_EQ_WIDTH */
    }
#endif
}

#ifdef HAVE_COMPOSITE_VIDEO_OUT
void settings_apply_videoout(int mode)
{
    if (mode < VIDEOOUT_OFF || mode > VIDEOOUT_ON)
        mode = VIDEOOUT_OFF;

    global_settings.composite_video_output = mode;
    videoout_set_mode((enum videoout_mode)mode, FBADDR(0, 0),
                      LCD_WIDTH, LCD_HEIGHT);
}
#endif

/* What the iPod settings don't offer: a config file can't leave one on
   where nothing would show it. Automatic resume is for every track; the
   podcasts and audiobooks resume without it. */
static void reset_hidden_settings(void)
{
    static void * const hidden[] = {
        &global_settings.stereo_width,
        &global_settings.pbe,
        &global_settings.compressor_settings.threshold,
#ifdef AUDIOHW_HAVE_BASS
        &global_settings.bass,
#endif
#ifdef AUDIOHW_HAVE_TREBLE
        &global_settings.treble,
#endif
        &global_settings.replaygain_settings.preamp,
        &global_settings.replaygain_settings.noclip,
        &global_settings.channel_config,
        &global_settings.playlist_viewer_indices,
        &global_settings.playlist_viewer_track_display,
#ifdef HAVE_PERCEPTUAL_VOLUME
        &global_settings.volume_adjust_mode,
        &global_settings.volume_adjust_norm_steps,
#endif
#ifdef HAVE_TAGCACHE
        &global_settings.autoresume_enable,
#endif
#ifdef HAVE_BACKLIGHT_FADING_INT_SETTING
        /* the Video's light comes on and goes out at once, as a stock
           iPod's: no fade */
        &global_settings.backlight_fade_in,
        &global_settings.backlight_fade_out,
#endif
    };
    for (size_t i = 0; i < ARRAYLEN(hidden); i++)
    {
        const struct settings_list *setting = find_setting(hidden[i]);
        if (setting)
            reset_setting(setting, hidden[i]);
    }
}

/* Glyphs the menus' font keeps at least: a list of names in Chinese or Korean
   has one of its own for nearly every character */
#define UI_FONT_GLYPHS 512

#ifdef HAVE_IDLE_SLEEP
void sleep_poweroff_apply(int choice)
{
    /* the hours of sleep, in the setting's order: 2h, ..., Never; 24 for
       a value it doesn't have */
    static const signed char hours[] = { 2, 6, 12, 24, 48, -1 };
    if ((unsigned)choice >= ARRAYLEN(hours))
        choice = SLEEP_POWEROFF_DEFAULT;
    set_sleep_poweroff(hours[choice]);
}
#endif

#if defined(HAVE_BACKLIGHT) && CONFIG_CHARGING
void settings_backlight_plugged(int timeout, bool always_on)
{
    global_settings.backlight_timeout_plugged = always_on ? 0 : timeout;
    backlight_set_timeout_plugged(global_settings.backlight_timeout_plugged);
}
#endif

void settings_apply(bool read_disk)
{
    logf("%s", __func__);
    int rc;
#ifndef HAVE_LCD_COLOR
    /* Classic only on a greyscale screen (settings_load_config()), whatever
       set another since: an apply shortcut's string_to_cfg() too, which
       calls no callback. Its settings_save() only asks for the write,
       which the storage thread makes later, so the other theme is never
       written: the settings are as they were, or written with Classic */
    global_settings.ui_theme = UI_THEME_CLASSIC;
#endif
    reset_hidden_settings();
#ifdef HAVE_CPU_OVERCLOCK
    /* Off: the clock held at 80 MHz at once; On is only ever the check's */
    overclock_apply();
#endif
    CHART(">set_codepage");
    set_codepage(global_settings.default_codepage);
    CHART("<set_codepage");

    sound_settings_apply();
#if CONFIG_KEYPAD == IPOD_4G_PAD && !defined(IPOD_MINI) && !defined(SIMULATOR)
    button_wheel_sensitivity(global_settings.wheel_sensitivity);
#endif

#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    /* at boot before music, so that the audio buffer has to give way to nothing */
    cover_palette_set_mode(ui_theme_cover_colours(global_settings.cover_colours));
#endif
#ifdef HAVE_SCROBBLER
    /* and Last.fm's log's, the same way */
    scrobbler_apply(global_settings.scrobbler);
#endif
#ifdef HAVE_LISTENING_HISTORY
    /* and Listening History's, only with the music stopped: switched on
       under music, at the next start from stopped (history_start()) or
       the next apply here without it, as after USB */
    history_apply(global_settings.listening_history);
#endif
#ifdef HAVE_CAR_SETTING
    /* and iPhone Mode's, the same way, before a car may connect */
    car_mode_apply(global_settings.car_mode);
#endif
    menu_cover_changed(global_settings.moving_cover);
#ifdef HAVE_TAGCACHE
    /* and the covers of lists' rows, as theirs; and Albums' rows, which a
       .cfg or a reset may have split by album artists or not */
    list_covers_apply();
    tagtree_album_rows_check();
#endif
#if defined(SHANLING_Q2) && !defined(SIMULATOR)
    shanlingq2_set_device_volume(global_settings.device_volume);
#endif

#ifdef HAVE_DISK_STORAGE
    audio_set_buffer_margin(global_settings.buffer_margin);
#endif

#ifdef HAVE_LCD_CONTRAST
    lcd_set_contrast(global_settings.contrast);
#endif
    lcd_scroll_speed(global_settings.scroll_speed);
#ifdef HAVE_REMOTE_LCD
    lcd_remote_set_contrast(global_settings.remote_contrast);
    lcd_remote_set_invert_display(global_settings.remote_invert);

#ifdef HAVE_LCD_FLIP
    lcd_remote_set_flip(global_settings.remote_flip_display);
#endif

    lcd_remote_scroll_speed(global_settings.remote_scroll_speed);
    lcd_remote_scroll_step(global_settings.remote_scroll_step);
    lcd_remote_scroll_delay(global_settings.remote_scroll_delay);
    lcd_remote_bidir_scroll(global_settings.remote_bidir_limit);
#ifdef HAVE_REMOTE_LCD_TICKING
    lcd_remote_emireduce(global_settings.remote_reduce_ticking);
#endif
    remote_backlight_set_timeout(global_settings.remote_backlight_timeout);
#if CONFIG_CHARGING
    remote_backlight_set_timeout_plugged(global_settings.remote_backlight_timeout_plugged);
#endif
#ifdef HAS_REMOTE_BUTTON_HOLD
    remote_backlight_set_on_button_hold(global_settings.remote_backlight_on_button_hold);
#endif
#endif /* HAVE_REMOTE_LCD */
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
    backlight_set_brightness(global_settings.brightness);
#endif
#ifdef HAVE_BACKLIGHT
    backlight_set_timeout(global_settings.backlight_timeout);
#if CONFIG_CHARGING
    settings_backlight_plugged(global_settings.backlight_timeout,
                               global_settings.backlight_always_on_charging);
#endif
#if    defined(HAVE_BACKLIGHT_FADING_INT_SETTING) \
    || defined(HAVE_BACKLIGHT_FADING_BOOL_SETTING)
    backlight_set_fade_in(global_settings.backlight_fade_in);
    backlight_set_fade_out(global_settings.backlight_fade_out);
#endif
#endif
#ifdef HAVE_BUTTONLIGHT_BRIGHTNESS
    buttonlight_set_brightness(global_settings.buttonlight_brightness);
#endif
#ifdef HAVE_BUTTON_LIGHT
    buttonlight_set_timeout(global_settings.buttonlight_timeout);
#endif
#ifdef HAVE_DISK_STORAGE
    storage_spindown(global_settings.disk_spindown);
#endif
    set_poweroff_timeout(global_settings.poweroff);
    if (global_settings.sleeptimer_on_startup)
        set_sleeptimer_duration(global_settings.sleeptimer_duration);
    set_keypress_restarts_sleep_timer(
        global_settings.keypress_restarts_sleeptimer);

#if BATTERY_CAPACITY_INC > 0
    /* only call if it's really exchangable */
    set_battery_capacity(global_settings.battery_capacity);
#endif
#ifdef HAVE_IDLE_SLEEP
    sleep_poweroff_apply(global_settings.sleep_poweroff);
#endif

#ifdef HAVE_LCD_INVERT
    lcd_set_invert_display(global_settings.invert);
#endif
#ifdef HAVE_LCD_FLIP
    lcd_set_flip(global_settings.flip_display);
    button_set_flip(global_settings.flip_display);
#endif
    lcd_update(); /* refresh after flipping the screen */
    settings_apply_pm_range();
    peak_meter_init_times(
        global_settings.peak_meter_release, global_settings.peak_meter_hold,
        global_settings.peak_meter_clip_hold);

#ifdef HAVE_SPEAKER
    audio_enable_speaker(global_settings.speaker_mode);
#endif

    if (read_disk)
    {
        char buf[MAX_PATH];
        /* fonts need to be loaded before the WPS */
        if (global_settings.font_file[0]
            && global_settings.font_file[0] != '-') {
            int font_ui = screens[SCREEN_MAIN].getuifont();
            snprintf(buf, sizeof buf, FONT_DIR "/%s.fnt",
                     global_settings.font_file);
            if (!font_filename_matches_loaded_id(font_ui, buf))
            {
                CHART2(">font_load ", global_settings.font_file);
                if (font_ui >= 0)
                    font_unload(font_ui);
                rc = font_load_ex(buf, 0, MAX(global_settings.glyphs_to_cache,
                                              UI_FONT_GLYPHS));
                CHART2("<font_load ", global_settings.font_file);
                screens[SCREEN_MAIN].setuifont(rc);
                screens[SCREEN_MAIN].setfont(rc);
            }
        }
#ifdef HAVE_REMOTE_LCD
        if ( global_settings.remote_font_file[0]
            && global_settings.remote_font_file[0] != '-') {
            int font_ui = screens[SCREEN_REMOTE].getuifont();
            snprintf(buf, sizeof buf, FONT_DIR "/%s.fnt",
                     global_settings.remote_font_file);
            if (!font_filename_matches_loaded_id(font_ui, buf))
            {
                CHART2(">font_load_remoteui ", global_settings.remote_font_file);
                if (font_ui >= 0)
                    font_unload(font_ui);
                rc = font_load(buf);
                CHART2("<font_load_remoteui ", global_settings.remote_font_file);
                screens[SCREEN_REMOTE].setuifont(rc);
                screens[SCREEN_REMOTE].setfont(rc);
            }
        }
#endif
        if ( global_settings.kbd_file[0]
             && global_settings.kbd_file[0] != '-') {
            snprintf(buf, sizeof buf, ROCKBOX_DIR "/%s.kbd",
                     global_settings.kbd_file);
            CHART(">load_kbd");
            load_kbd(buf);
            CHART("<load_kbd");
        }
        else
            load_kbd(NULL);
        if ( global_settings.lang_file[0]) {
            snprintf(buf, sizeof buf, LANG_DIR "/%s.lng",
                     global_settings.lang_file);
            CHART(">lang_core_load");
            lang_core_load(buf);
            CHART("<lang_core_load");
        }
        CHART(">talk_init");
        talk_init(); /* use voice of same language */
        CHART("<talk_init");

        /* load the icon set */
        CHART(">icons_init");
        icons_init();
        CHART("<icons_init");

        /* the HANG screen's in the language and font just loaded: a .cfg's
           language loads no skins, and doesn't come to settings_apply_skins() */
        hang_text_render();
        /* and Classic's Connect to Power's words, drawn when the disk may
           no longer be read */
        classic_power_prime();

#ifdef HAVE_LCD_COLOR
        CHART(">read_color_theme_file");
        read_color_theme_file();
        CHART("<read_color_theme_file");
#endif
    }
#ifdef HAVE_LCD_COLOR
    screens[SCREEN_MAIN].set_foreground(global_settings.fg_color);
    screens[SCREEN_MAIN].set_background(global_settings.bg_color);
#endif

    lcd_scroll_step(global_settings.scroll_step);
    lcd_bidir_scroll(global_settings.bidir_limit);
    lcd_scroll_delay(global_settings.scroll_delay);

#ifdef HAVE_ALBUMART
    /* covers always shown: no menu has the setting, and an Off read from
       an older or upstream .cfg hid them with no way back */
    global_settings.album_art = AA_PREFER_EMBEDDED;
    set_albumart_mode(global_settings.album_art);
#endif

#ifdef HAVE_PLAY_FREQ
    /* before crossfade */
    audio_set_playback_frequency(global_settings.play_frequency);
#endif
#ifdef HAVE_CROSSFADE
    audio_set_crossfade(global_settings.crossfade);
#endif
    replaygain_update();
    /* the EQ as it plays, its bands checked, before Crossfeed Delay's share
       of the precut is worked out from it: the user's presets read from the
       disk first, at boot and after USB */
    eq_update_preset(read_disk);
    crossfeed_apply();

    /* Configure software equalizer, hardware eq is handled in audio_init() */
    dsp_eq_enable(global_settings.eq_enabled);
    /* with Crossfeed Delay's share, as crossfeed_apply() set it */
    dsp_precuts_set(global_settings.eq_precut, dsp_crossfeed_precut());
    eq_makeup_now(global_settings.eq_enabled ? global_settings.eq_precut : 0);
    dsp_makeup_apply();
    for(int i = 0; i < EQ_NUM_BANDS; i++) {
        dsp_set_eq_coefs(i, &global_settings.eq_band_settings[i]);
    }

    dsp_dither_enable(global_settings.dithering_enabled);
    surround_apply();
    tape_apply();
#ifdef HAVE_CAR_SETTING
    /* the effects left out or not as the output and Effects in Car have it */
    car_effects_follow();
#endif
    /* Fatigue Reduction cut 3 and 8 kHz after the EQ, undoing the presets made for
       earphones there, at a cost for every sample: off, as it is no longer in
       Settings, even where an older config.cfg turned it on */
    dsp_afr_enable(0);
    dsp_pbe_precut(global_settings.pbe_precut);
    dsp_pbe_enable(global_settings.pbe);
#ifdef HAVE_PITCHCONTROL
    dsp_timestretch_enable(global_settings.timestretch_enabled);
#endif
    dsp_set_compressor(&global_settings.compressor_settings);

#ifdef HAVE_SPDIF_POWER
    spdif_power_enable(global_settings.spdif_enable);
#endif

#ifdef HAVE_BACKLIGHT
    set_backlight_filter_keypress(global_settings.bl_filter_first_keypress);
    set_selective_backlight_actions(global_settings.bl_selective_actions,
                                    global_settings.bl_selective_actions_mask,
                                    global_settings.bl_filter_first_keypress);
#ifdef HAVE_REMOTE_LCD
    set_remote_backlight_filter_keypress(global_settings.remote_bl_filter_first_keypress);
#endif
#ifdef HAS_BUTTON_HOLD
    /* Dark on Hold is Off or On: an older config's "on", lit all the time
       under Hold, is Off, under which Hold doesn't darken the screen either */
    if ((unsigned)global_settings.backlight_on_button_hold > 1)
        global_settings.backlight_on_button_hold = 0;
#endif
    backlight_set_on_button_hold(global_settings.backlight_on_button_hold);

#ifdef HAVE_LCD_SLEEP_SETTING
    lcd_set_sleep_after_backlight_off(global_settings.lcd_sleep_after_backlight_off);
#endif
#endif /* HAVE_BACKLIGHT */

#ifdef HAVE_COMPOSITE_VIDEO_OUT
    settings_apply_videoout(global_settings.composite_video_output);
#endif

#ifndef HAS_BUTTON_HOLD
    set_selective_softlock_actions(
                            global_settings.bt_selective_softlock_actions,
                            global_settings.bt_selective_softlock_actions_mask);
    action_autosoftlock_init();
#endif

#ifdef HAVE_TOUCHPAD_SENSITIVITY_SETTING
    touchpad_set_sensitivity(global_settings.touchpad_sensitivity);
#endif

#ifdef HAVE_TOUCHPAD_DEADZONE
    touchpad_set_deadzone(global_settings.touchpad_deadzone);
#endif

#ifdef HAVE_USB_CHARGING_ENABLE
    usb_charging_enable(global_settings.usb_charging);
#endif

#ifdef HAVE_TOUCHSCREEN
    touchscreen_set_mode(global_settings.touch_mode);
    memcpy(&calibration_parameters, &global_settings.ts_calibration_data, sizeof(struct touchscreen_parameter));
#endif

#if (!defined(SIMULATOR) && !defined(USB_NONE) && (defined(HAVE_USB_ADB) || defined(HAVE_USB_POWER))) \
    || defined(HAVE_USB_ASK)
    usb_set_mode(global_settings.usb_mode);
#endif
#if defined(USB_ENABLE_AUDIO) || defined(HAVE_HOST_USB_AUDIO)
    usb_set_audio(global_settings.usb_audio);
#endif
#if defined(HAVE_GENERAL_PURPOSE_LED)
    led_hw_on();
#endif
#if defined(DX50) || defined(DX90)
    ibasso_set_governor(global_settings.governor);
#endif

#ifdef HAVE_TAGCACHE
    /* Artists as Group by Album Artist has it, after Reset Settings too,
       which calls no setting's callback; and as Music Menu > Compilations
       has them, the places in Artists from their top if that changed */
    root_menu_artists_grouping_changed(global_settings.artists_by_album_artist);
    root_menu_compilations_check();
#endif

    /* This should stay last */
#if defined(HAVE_RECORDING)
    enc_global_settings_apply();
#endif
    /* already called with THEME_STATUSBAR in settings_apply_skins() */
    CHART(">viewportmanager_theme_changed");
    viewportmanager_theme_changed(THEME_UI_VIEWPORT|THEME_LANGUAGE|THEME_BUTTONBAR);
    CHART("<viewportmanager_theme_changed");
}

/*
 * reset all settings to their default value
 */
void reset_setting(const struct settings_list *setting, void *var)
{
    switch (setting->flags&F_T_MASK)
    {
    case F_T_CUSTOM:
        setting->custom_setting->set_default(setting->setting,
                                             setting->default_val.custom);
        break;
    case F_T_INT:
    case F_T_UINT:
        if (setting->flags&F_DEF_ISFUNC)
            *(int*)var = setting->default_val.func();
        else if (setting->flags&F_T_SOUND)
            *(int*)var = sound_default(setting->sound_setting->setting);
        else *(int*)var = setting->default_val.int_;
        break;
    case F_T_BOOL:
        *(bool*)var = setting->default_val.bool_;
        break;
    case F_T_CHARPTR:
    case F_T_UCHARPTR:
        strmemccpy((char*)var, setting->default_val.charptr,
                   setting->filename_setting->max_len);
        break;
    }
}

void settings_reset(void)
{
    for(int i=0; i<nb_settings; i++)
        reset_setting(&settings[i], settings[i].setting);
#if defined (HAVE_RECORDING)
    enc_global_settings_reset();
#endif
    FOR_NB_SCREENS(i)
    {
        if (screens[i].getuifont() > FONT_SYSFIXED)
        {
            font_unload(screens[i].getuifont());
            screens[i].setuifont(FONT_SYSFIXED);
            screens[i].setfont(FONT_SYSFIXED);
        }
    }
}

/** Changing setting values **/
const struct settings_list* find_setting(const void* variable)
{
    for(int i = 0; i < nb_settings; i++)
    {
        const struct settings_list *setting = &settings[i];
        if (setting->setting == variable)
            return setting;
    }

    return NULL;
}
#endif /* __PCTOOL__ */

const struct settings_list* find_setting_by_cfgname(const char* name)
{
    logf("Searching for Setting: '%s'",name);
    for(int i = 0; i < nb_settings; i++)
    {
        const struct settings_list *setting = &settings[i];
        if (setting->cfg_name && !strcasecmp(setting->cfg_name, name))
        {
#ifdef LOGF_ENABLE
            name = debug_get_flags(settings[i].flags);
            logf("Found, %s", name);
#endif
            return setting;
        }
    }
    logf("Setting: '%s' Not Found!",name);

    return NULL;
}

#ifndef __PCTOOL__
bool set_bool(const char* string, const bool* variable )
{
    return set_bool_options(string, variable,
                            (char *)STR(LANG_SET_BOOL_YES),
                            (char *)STR(LANG_SET_BOOL_NO),
                            NULL);
}


bool set_bool_options(const char* string, const bool* variable,
                      const char* yes_str, int yes_voice,
                      const char* no_str, int no_voice,
                      void (*function)(bool))
{
    struct opt_items names[] = {
        {(unsigned const char *)no_str, no_voice},
        {(unsigned const char *)yes_str, yes_voice}
    };
    bool result;

    result = set_option(string, variable, RB_BOOL, names, 2,
                        (void (*)(int))(void (*)(void))function);
    return result;
}

bool set_int(const unsigned char* string,
             const char* unit,
             int voice_unit,
             const int* variable,
             void (*function)(int),
             int step,
             int min,
             int max,
             const char* (*formatter)(char*, size_t, int, const char*) )
{
    return set_int_ex(string, unit, voice_unit, variable, function,
                      step, min, max, formatter, NULL);
}

bool set_int_ex(const unsigned char* string,
                const char* unit,
                int voice_unit,
                const int* variable,
                void (*function)(int),
                int step,
                int min,
                int max,
                const char* (*formatter)(char*, size_t, int, const char*),
                int32_t (*get_talk_id)(int, int))
{
    (void)unit;
    struct settings_list item;
    const struct int_setting data = {
        .option_callback = function,
        .unit = voice_unit,
        .step = step,
        .min = min,
        .max = max,
        .formatter = formatter,
        .get_talk_id = get_talk_id,
    };
    item.int_setting = &data;
    item.flags = F_INT_SETTING|F_T_INT;
    item.lang_id = -1;
    item.setting = (void *)variable;
    return option_screen(&item, NULL, false, string);
}


static const struct opt_items *set_option_options;
static const char* set_option_formatter(char* buf, size_t size, int item, const char* unit)
{
    (void)buf, (void)unit, (void)size;
    return P2STR(set_option_options[item].string);
}

static int32_t set_option_get_talk_id(int value, int unit)
{
    (void)unit;
    return set_option_options[value].voice_id;
}

bool set_option(const char* string, const void* variable, enum optiontype type,
                const struct opt_items* options,
                int numoptions, void (*function)(int))
{
    int temp;
    struct settings_list item;
    const struct int_setting data = {
        .option_callback = function,
        .unit = UNIT_INT,
        .step = 1,
        .min = 0,
        .max = numoptions-1,
        .formatter = set_option_formatter,
        .get_talk_id = set_option_get_talk_id
    };
    memset(&item, 0, sizeof(struct settings_list));
    set_option_options = options;
    item.int_setting = &data;
    item.flags = F_INT_SETTING|F_T_INT;
    item.lang_id = -1;
    item.setting = &temp;
    if (type == RB_BOOL)
        temp = *(bool*)variable? 1: 0;
    else
        temp = *(int*)variable;
    if (!option_screen(&item, NULL, false, string))
    {
        if (type == RB_BOOL)

            *(bool*)variable = (temp == 1);
        else
            *(int*)variable = temp;
        return false;
    }
    return true;
}

int confirm_option(const char *title, const unsigned char *action, int32_t voice_id)
{
    const struct opt_items items[] = {
        { STR(LANG_CANCEL_0) }, { action, voice_id },
    };
    int choice = 0;
    if (set_option(title, &choice, RB_INT, items, ARRAYLEN(items), NULL))
        return -1;
    return choice;
}

/*
 * Takes filename, removes the directory and the extension,
 * and then copies the basename into setting, unless the basename exceeds maxlen
 **/
void set_file(const char* filename, char* setting)
{
    const int maxlen = MAX_FILENAME;
    const char* fptr = strrchr(filename,'/');
    const char* extptr;
    int len;
    int extlen = 0;

    if (!fptr)
        return;

    fptr++;

    extptr = strrchr(fptr, '.');

    if (!extptr || extptr < fptr)
        extlen = 0;
    else
        extlen = strlen(extptr);

    len = strlen(fptr) - extlen + 1;

    /* error later if filename isn't in ROCKBOX_DIR */
    if (len > maxlen || !file_exists(filename))
    {
        DEBUGF("%s Error %s\n", __func__, filename);
        return;
    }

    strmemccpy(setting, fptr, len);
    settings_save();
}

#ifdef LOGF_ENABLE
static char *debug_get_flags(uint32_t flags)
{
    static char buf[256];
    uint32_t ftype = flags & F_T_MASK; /* the variable type for the setting */
    flags &= ~F_T_MASK;
    uint32_t flags_rem = flags;
    switch (ftype)
    {
        case F_T_CUSTOM:
            strlcpy(buf, "Type: [CUSTOM]   Flags: ", sizeof(buf));
            break;
        case F_T_INT:
            strlcpy(buf, "Type: [INT]      Flags: ", sizeof(buf));
            break;
        case F_T_UINT:
            strlcpy(buf, "Type: [UINT]     Flags: ", sizeof(buf));
            break;
        case F_T_BOOL:
            strlcpy(buf, "Type: [BOOL]     Flags: ", sizeof(buf));
            break;
        case F_T_CHARPTR:
            strlcpy(buf, "Type: [CHARPTR]  Flags: ", sizeof(buf));
            break;
        case F_T_UCHARPTR:
            strlcpy(buf, "Type: [UCHARPTR] Flags: ", sizeof(buf));
            break;
        default:
            snprintf(buf, sizeof(buf),
                     "Type: [!UNKNOWN TYPE! (0x%lx)] Flags: ", (long)ftype);
            break;
    }

#define SETTINGFLAGS(n)                 \
        if(flags_rem & n) {             \
           flags_rem &= ~n;             \
    strlcat(buf, "["#n"]", sizeof(buf));}

    SETTINGFLAGS(F_RESUMESETTING);
    SETTINGFLAGS(F_THEMESETTING);
    SETTINGFLAGS(F_RECSETTING);
    SETTINGFLAGS(F_EQSETTING);
    SETTINGFLAGS(F_SOUNDSETTING);
    SETTINGFLAGS(F_NEEDAPPLY);
    SETTINGFLAGS(F_CHOICE_SETTING);
    SETTINGFLAGS(F_CHOICETALKS);
    SETTINGFLAGS(F_TABLE_SETTING);
    SETTINGFLAGS(F_CUSTOM_SETTING);
    SETTINGFLAGS(F_TIME_SETTING);

    SETTINGFLAGS(F_FILENAME);
    SETTINGFLAGS(F_INT_SETTING);
    SETTINGFLAGS(F_T_SOUND);
    SETTINGFLAGS(F_RGB);
    SETTINGFLAGS(F_BOOL_SETTING);

    SETTINGFLAGS(F_MIN_ISFUNC);
    SETTINGFLAGS(F_MAX_ISFUNC);
    SETTINGFLAGS(F_DEF_ISFUNC);
    SETTINGFLAGS(F_ALLOW_ARBITRARY_VALS);
    SETTINGFLAGS(F_CB_ON_SELECT_ONLY);
    SETTINGFLAGS(F_CB_ONLY_IF_CHANGED);
    SETTINGFLAGS(F_TEMPVAR);
    SETTINGFLAGS(F_PADTITLE);
    SETTINGFLAGS(F_NO_WRAP);
    SETTINGFLAGS(F_BANFROMQS);
    SETTINGFLAGS(F_DEPRECATED);

    SETTINGFLAGS(F_HAS_CFGVALS);
#undef SETTINGFLAGS

    /* anything left is unknown */
    if (flags_rem)
    {
        strlcat(buf, "[!UNKNOWN FLAGS!]", sizeof(buf));
        size_t len = strlen(buf);
        if (len < sizeof(buf))
            snprintf(buf + len, sizeof(buf) - len - 1, "[0x%lx]", flags_rem);
    }
    /* no flags set */
    if (flags == 0)
        strlcat(buf, "[0x0]", sizeof(buf));
    return buf;
}
#endif
static void debug_available_settings(void)
{
#if defined(DEBUG_AVAIL_SETTINGS) && defined(LOGF_ENABLE)
    static char namebuf[128];

    logf("\r\nAvailable Settings:");
    for (int i=0; i<nb_settings; i++)
    {
        uint32_t flags = settings[i].flags;
        const char *name;
        if (settings[i].cfg_name)
        {
            snprintf(namebuf, sizeof(namebuf), "'%s'", settings[i].cfg_name);
            name = namebuf;
        }
        else if (settings[i].RESERVED == NULL)
        {
            name = "SYS";
        }
        else
        {
            name = "?? UNKNOWN NAME ?? ";
        }

        logf("%-45s %s",name, debug_get_flags(flags));
    }
    logf("End Available Settings\r\n");
#endif
}
#endif /* __PCTOOL__ */
