/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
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
#include "control_center.h"

#ifdef HAVE_CONTROL_CENTER
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "file_write.h"
#include "lcd.h"
#include "font.h"
#include "button.h"
#include "backlight.h"
#include "action.h"
#include "settings.h"
#include "settings_list.h"
#include "lang.h"
#include "language.h"
#include "misc.h"
#include "list.h"
#include "menu.h"
#include "line.h"
#include "screen_access.h"
#include "viewport.h"
#include "statusbar-skinned.h"
#include "ui_theme.h"
#include "transition.h"
#include "wheel_policy.h"
#include "skin_engine/skin_engine.h"
#include "skin_engine/menu_cover.h"
#include "volume_limit.h"
#include "audio.h"
#include "sound.h"
#include "onplay.h"
#include "splash.h"
#include "plugin.h"
#include "appevents.h"
#include "night_mode.h"
#include "menus/exported_menus.h"
#include "health_log.h"
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
#include "brightness_strip.h"
#include "brightness_glyphs.h"
#endif
#if defined(UI_CLASSIC_7G) && defined(USB_IPOD_IDENTITY) \
    && defined(UI_CLASSIC_5G_POWER)
#include "classic5g_power.h"
#include "control_center_glyphs.h"
#include "classic7g_glyphs.h"
/* Classic (7G)'s page 1 of its own (cc7g_*) */
#define CC_7G
#endif

extern void lcd_alpha_bitmap_part(const unsigned char *src, int src_x,
                                  int src_y, int stride, int x, int y,
                                  int width, int height);
extern const struct menu_item_ex main_menu_;

#define CC_FILE ROCKBOX_DIR "/control_center.txt"

/** page 2's rows: Settings' own items and folders, by their config names **/

/* as many as two screens of rows; a key of the file at most so long */
#define CC_ROWS 16
#define CC_KEY 48

/* the rows of Settings that aren't a setting of their own, a folder or a
   screen with a value beside its name: by the config name of the setting
   they show (Night Mode's, Backlight's timer), or a name of their own where
   that is none (the sleep timer's, which counts down) */
static const struct {
    const struct menu_item_ex *item;
    const char *key;
} named_rows[] = {
    { &ipod_eq_row, "eq enabled" },
    { &night_menu, "night mode" },
#ifdef HAVE_BACKLIGHT
    { &backlight_folder, "backlight timeout" },
#endif
    { &sleep_timer_item, "sleep timer" },
#if CONFIG_TUNER
    { &radio_region_item, "fm_region" },
#endif
    /* Menus' rows, which open their lists from a function (settings_menu.c
       open_rows()), whose rows don't come one by one: what the main menu
       and the others show. Named with a colon, as a folder's key is
       (folder_key()) */
#ifdef HAVE_TAGCACHE
    { &main_menu_row, "menu: main" },
    { &music_menu_row, "menu: music" },
#endif
    { &wps_menu_row, "menu: now playing" },
};

/* Settings' rows that don't come here: those whose change reloads fonts or
   skins and so stops the music a moment, a gap over Now Playing: the theme,
   and Large Lyrics, which loads its font (gui/lyrics.c); and the
   brightness, page 1's */
static bool key_kept_out(const char *key)
{
    return !strcmp(key, "ui theme") || !strcmp(key, "large lyrics")
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
        || !strcmp(key, "brightness")
#endif
        ;
}

/* the six rows that left Now Playing's menu, as it opens first */
static const char *const default_keys[] = {
    "volume limit", "eq enabled", "replaygain type",
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    "cover colours",
#endif
    "dark theme", "night mode",
};

/* and Add Setting…'s row after them, while page 2 shows */
static const struct menu_item_ex *rows[CC_ROWS + 1];
static int row_count;
/* changed since the file was written: written with the settings */
static bool rows_dirty;
/* the change's write failed, as on a full disk: tried again with the
   settings, but not worth a sleeping disk's spin-up until they change */
static bool rows_failed;

/* a row of Settings that is a folder: its rows, NULL for another */
static const struct menu_item_ex *folder_rows(const struct menu_item_ex *item)
{
    return (item->flags & MENU_TYPE_MASK) == MT_MENU ? item : NULL;
}

/* as deep as Settings' folders are looked in, Settings' own rows the first */
#define CC_DEPTH 5

/* a row's setting, one with a config name */
static const struct settings_list *row_setting(const struct menu_item_ex *item)
{
    const int type = item->flags & MENU_TYPE_MASK;
    if (type != MT_SETTING && type != MT_SETTING_W_TEXT)
        return NULL;
    const struct settings_list *s = find_setting(item->variable);
    return s && s->cfg_name ? s : NULL;
}

/* the key of a row that is a setting or named_rows[]' one; NULL for others */
static const char *setting_key(const struct menu_item_ex *item)
{
    for (unsigned i = 0; i < ARRAYLEN(named_rows); i++)
        if (named_rows[i].item == item)
            return named_rows[i].key;
    const struct settings_list *s = row_setting(item);
    if (!s || key_kept_out(s->cfg_name))
        return NULL;
    return s->cfg_name;
}

/* the first row in menu, its folders' too, of a setting kept out of page 2
   (key_kept_out()): a folder that has one doesn't come there either */
static const struct menu_item_ex *kept_out_in(const struct menu_item_ex *menu,
                                              int depth)
{
    const int count = MENU_GET_COUNT(menu->flags);
    for (int i = 0; i < count; i++)
    {
        const struct menu_item_ex *item = menu->submenus[i];
        const struct settings_list *s = row_setting(item);
        if (s && key_kept_out(s->cfg_name))
            return item;
        const struct menu_item_ex *sub = folder_rows(item);
        if (sub && depth + 1 < CC_DEPTH)
        {
            const struct menu_item_ex *out = kept_out_in(sub, depth + 1);
            if (out)
                return out;
        }
    }
    return NULL;
}

/* the first row of a setting in menu, its folders' first, how far down
   (1: in menu itself) */
static const struct menu_item_ex *first_setting(const struct menu_item_ex *menu,
                                                int depth, int *down)
{
    const int count = MENU_GET_COUNT(menu->flags);
    for (int i = 0; i < count; i++)
    {
        const struct menu_item_ex *item = menu->submenus[i];
        if (row_setting(item))
        {
            *down = depth;
            return item;
        }
        const struct menu_item_ex *sub = folder_rows(item);
        if (sub && depth + 1 < CC_DEPTH)
        {
            const struct menu_item_ex *first = first_setting(sub, depth + 1, down);
            if (first)
                return first;
        }
    }
    return NULL;
}

/* Settings' first row of a setting, by its variable or else its config
   name, and the rows down to it, path[0] in Settings itself: at, its own */
static bool setting_path(const struct menu_item_ex *menu, const void *variable,
                         const char *cfg, const struct menu_item_ex **path,
                         int depth, int *at)
{
    const int count = MENU_GET_COUNT(menu->flags);
    for (int i = 0; i < count; i++)
    {
        const struct menu_item_ex *item = menu->submenus[i];
        path[depth] = item;
        const int type = item->flags & MENU_TYPE_MASK;
        if (type == MT_SETTING || type == MT_SETTING_W_TEXT)
        {
            const struct settings_list *s;
            if (variable ? item->variable == variable
                         : (s = row_setting(item)) && !strcmp(s->cfg_name, cfg))
            {
                *at = depth;
                return true;
            }
        }
        const struct menu_item_ex *sub = folder_rows(item);
        if (sub && depth + 1 < CC_DEPTH
            && setting_path(sub, variable, cfg, path, depth + 1, at))
            return true;
    }
    return false;
}

/* A folder's key: "folder: crossfade", the folder Crossfade's row is in,
   wherever in it; "folder 2: crossfade", the one that one is in. Written
   by the folder's first setting, read by the one named: a setting put
   before it in a later build leaves the row as it was. A setting moved to
   another folder takes the row with it, to that one; one gone, or now in
   Settings itself, leaves it out, as a name the file has that the firmware
   doesn't. By a config name, as a setting's row: the same in every
   language and build. No config name has a colon (a line of config.cfg is
   "name: value"), so none is a folder's; a firmware without folders
   leaves the line out (control_center_init()) */
#define FOLDER_KEY "folder"

static const struct menu_item_ex *folder_of_key(const char *key)
{
    const size_t len = strlen(FOLDER_KEY);
    if (strncmp(key, FOLDER_KEY, len))
        return NULL;
    const char *p = key + len;
    int up = 1;
    if (*p == ' ')
    {
        up = atoi(p + 1);
        p = strchr(p, ':');
        if (!p)
            return NULL;
    }
    if (p[0] != ':' || p[1] != ' ' || up < 1)
        return NULL;
    const struct menu_item_ex *path[CC_DEPTH];
    int at;
    if (!setting_path(&main_menu_, NULL, p + 2, path, 0, &at) || at - up < 0)
        return NULL;
    return folder_rows(path[at - up]) ? path[at - up] : NULL;
}

static const char *folder_key(const struct menu_item_ex *folder, char *buf,
                              size_t size)
{
    int down = 0;
    const struct menu_item_ex *first = first_setting(folder_rows(folder), 1, &down);
    if (!first)
        return NULL;
    const char *cfg = row_setting(first)->cfg_name;
    const int len = down == 1 ? snprintf(buf, size, FOLDER_KEY ": %s", cfg)
                              : snprintf(buf, size, FOLDER_KEY " %d: %s", down, cfg);
    if (len < 0 || (size_t)len >= size)
        return NULL;
    /* read back as this folder: not where that setting comes earlier in
       another */
    const struct menu_item_ex *path[CC_DEPTH];
    int at;
    if (!setting_path(&main_menu_, first->variable, NULL, path, 0, &at)
        || at - down < 0 || path[at - down] != folder)
        return NULL;
    return buf;
}

/* a row's key: its setting's config name, named_rows[]'s, or a folder's
   (in buf); NULL for one that can't come here */
static const char *row_key(const struct menu_item_ex *item, char *buf, size_t size)
{
    const char *key = setting_key(item);
    if (key)
        return key;
    const struct menu_item_ex *sub = folder_rows(item);
    if (!sub || kept_out_in(sub, 1))
        return NULL;
    return folder_key(item, buf, size);
}

/* Settings' rows from menu down, its folders' and theirs, for each of keys
   still not found: its item where its key is one. named_rows[]' first, as
   a folder's key is the setting in it too (Backlight's timer) */
static void find_rows(const struct menu_item_ex *menu, const char *const *keys,
                      int n, const struct menu_item_ex **found, int depth)
{
    const int count = MENU_GET_COUNT(menu->flags);
    for (int i = 0; i < count; i++)
    {
        const struct menu_item_ex *item = menu->submenus[i];
        const char *key = setting_key(item);
        if (key)
        {
            for (int k = 0; k < n; k++)
                if (!found[k] && !strcmp(key, keys[k]))
                    found[k] = item;
        }
        const struct menu_item_ex *sub = folder_rows(item);
        if (sub && depth + 1 < CC_DEPTH)
            find_rows(sub, keys, n, found, depth + 1);
    }
}

static bool row_addable(const struct menu_item_ex *item);

static void resolve(const char *const *keys, int n)
{
    const struct menu_item_ex *found[CC_ROWS];
    n = MIN(n, CC_ROWS);
    memset(found, 0, sizeof(found));
    for (int k = 0; k < n; k++)
    {
        const struct menu_item_ex *folder = folder_of_key(keys[k]);
        if (folder && row_addable(folder))
            found[k] = folder;
    }
    for (unsigned i = 0; i < ARRAYLEN(named_rows); i++)
        for (int k = 0; k < n; k++)
            if (!found[k] && !strcmp(named_rows[i].key, keys[k]))
                found[k] = named_rows[i].item;
    find_rows(&main_menu_, keys, n, found, 0);
    row_count = 0;
    for (int k = 0; k < n; k++)
    {
        if (!found[k])
            continue;
        bool twice = false;
        for (int j = 0; j < row_count; j++)
            twice |= rows[j] == found[k];
        if (!twice)
            rows[row_count++] = found[k];
    }
}

/* the item of Settings the row's key names, as the file is read: the same
   row, for a row that can come here. A setting's, the first of its rows,
   found by its variable: a walk of Settings without a search of the
   settings' list at each row, once for each row the picker shows */
static bool row_addable(const struct menu_item_ex *item)
{
    char buf[CC_KEY];
    const char *key = row_key(item, buf, sizeof(buf));
    if (!key)
        return false;
    /* a folder's, read back as it was made */
    if (key == buf)
        return true;
    for (unsigned i = 0; i < ARRAYLEN(named_rows); i++)
        if (!strcmp(named_rows[i].key, key))
            return named_rows[i].item == item;
    const struct menu_item_ex *path[CC_DEPTH];
    int at;
    return setting_path(&main_menu_, item->variable, NULL, path, 0, &at)
           && path[at] == item;
}

static int row_index(const struct menu_item_ex *item)
{
    for (int i = 0; i < row_count; i++)
        if (rows[i] == item)
            return i;
    return -1;
}

/* The file: a config name a line, in page 2's order. None: the defaults, the
   file not written until the rows change. One that can be read: of its
   first sixteen lines with a name, the names that this firmware has, in
   their order, the others and a name twice left out; empty, or none of its
   names known, page 2 empty, as after every row was removed. What a cut in
   its writing left beside it put right first (fw_recover()) */
void control_center_init(void)
{
    static char buf[CC_ROWS * CC_KEY + 64];
    const char *keys[CC_ROWS];
    int n = 0;
    fw_recover(CC_FILE);
    const int fd = open(CC_FILE, O_RDONLY);
    if (fd < 0)
    {
        for (unsigned i = 0; i < ARRAYLEN(default_keys); i++)
            keys[n++] = default_keys[i];
        resolve(keys, n);
        rows_dirty = false;
        return;
    }
    const ssize_t got = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    buf[got > 0 ? got : 0] = '\0';
    char *save = NULL;
    for (char *line = strtok_r(buf, "\r\n", &save); line && n < CC_ROWS;
         line = strtok_r(NULL, "\r\n", &save))
    {
        while (*line == ' ' || *line == '\t')
            line++;
        char *end = line + strlen(line);
        while (end > line && (end[-1] == ' ' || end[-1] == '\t'))
            *--end = '\0';
        if (*line && *line != '#')
            keys[n++] = line;
    }
    resolve(keys, n);
    rows_dirty = false;
}

void control_center_reset(void)
{
    const char *keys[CC_ROWS];
    int n = 0;
    for (unsigned i = 0; i < ARRAYLEN(default_keys); i++)
        keys[n++] = default_keys[i];
    resolve(keys, n);
    rows_dirty = true;
    rows_failed = false;
}

/* The text whole before the first write: nothing else runs on this core
   until the write yields, the rows' changes included. Written beside the
   file, which it replaces once whole (FW_KEEP): the rows are chosen, not
   made again, and a file cut short would be read as fewer of them, an empty
   one as none. On the storage thread (flush_config_block_callback()), as
   the marks' save (itunesdb_save_flags()): w static, off its stack; or on
   the UI's at a flush (settings_flush_first()), which waits for the other's
   write to end */
void control_center_flush(void)
{
    static char text[CC_ROWS * CC_KEY + 16];
    static struct fw w;
    static bool writing;
    while (writing)
        sleep(1);
    if (!rows_dirty)
        return;
    writing = true;
    rows_dirty = false;
    size_t len = 0;
    for (int i = 0; i < row_count && len < sizeof(text); i++)
    {
        char buf[CC_KEY];
        const char *key = row_key(rows[i], buf, sizeof(buf));
        if (key)
            len += snprintf(text + len, sizeof(text) - len, "%s\n", key);
    }
    len = MIN(len, sizeof(text) - 1);
    const bool ok = fw_open(&w, CC_FILE, FW_KEEP, NULL, 0)
                    && fw_put(&w, text, len);
    if (!fw_close(&w, ok))
    {
        rows_failed = !rows_dirty;
        rows_dirty = true;
    }
    writing = false;
}

bool control_center_unsaved(void)
{
    return rows_dirty && !rows_failed;
}

static void rows_changed(void)
{
    rows_dirty = true;
    rows_failed = false;
    settings_save();
}

/** drawing: the pieces of either look **/

static bool showing;
static struct viewport cv; /* the whole screen, its font as each text needs */

static unsigned mix(unsigned a, unsigned b, int pct)
{
    const int ar = RGB_UNPACK_RED(a), ag = RGB_UNPACK_GREEN(a), ab = RGB_UNPACK_BLUE(a);
    return LCD_RGBPACK(ar + ((int)RGB_UNPACK_RED(b) - ar) * pct / 100,
                       ag + ((int)RGB_UNPACK_GREEN(b) - ag) * pct / 100,
                       ab + ((int)RGB_UNPACK_BLUE(b) - ab) * pct / 100);
}

static int text_w(const char *s, int font)
{
    int w, h;
    font_getstringsize((const unsigned char *)s, &w, &h, font);
    return w;
}

static int font_h(int font)
{
    return font_get(font)->height;
}

/* x of something w wide from the left, mirrored in a language written from
   the right */
static int place(int x, int w)
{
    return lang_is_rtl() ? LCD_WIDTH - x - w : x;
}

static void text_at(int x, int y, const char *s, int font, unsigned colour)
{
    cv.font = font;
    lcd_set_viewport(&cv);
    lcd_set_foreground(colour);
    lcd_set_drawmode(DRMODE_FG);
    lcd_putsxy(place(x, text_w(s, font)), y, (const unsigned char *)s);
    lcd_set_drawmode(DRMODE_SOLID);
}

/* text fitted to room, an ellipsis where it's cut */
static void text_fit(int x, int y, const char *s, int font, int room, unsigned colour)
{
    char fitted[MAX_PATH];
    const char *t = line_fit(s, font, room, fitted, sizeof(fitted));
    if (t)
        text_at(x, y, t, font, colour);
}

static void fill(int x, int y, int w, int h, unsigned colour)
{
    lcd_set_viewport(&cv);
    lcd_set_drawmode(DRMODE_SOLID);
    lcd_set_foreground(colour);
    lcd_fillrect(place(x, w), y, w, h);
}

/* the values, in the words Now Playing and Settings have */
static const char *volume_text(char *buf, size_t size)
{
    const int percent = volume_percent();
    if (volume_limit_step() < VOLUME_LIMIT_NONE)
    {
        char limit[16];
        snprintf(buf, size, "%d/%s", percent, format_volume_limit(limit, sizeof(limit)));
    }
    else
        snprintf(buf, size, "%d%%", percent);
    return buf;
}

static int volume_fill(int width)
{
    return (skin_volume_share() * width + 500) / 1000;
}

#ifdef HAVE_BACKLIGHT_BRIGHTNESS
static const char *bright_text(char *buf, size_t size)
{
    snprintf(buf, size, "%d%%", brightness_percent(global_settings.brightness));
    return buf;
}

static int bright_fill(int width)
{
    return (global_settings.brightness * width + MAX_BRIGHTNESS_SETTING / 2)
           / MAX_BRIGHTNESS_SETTING;
}
#endif

/* Page 1's Shuffle and Repeat. Their callbacks reorder the list playing,
   its control file written, or load its next songs again, each time they
   run: so a tile shows the value the wheel turns it to at once, and the
   setting takes it later with its callback, once, where it then differs
   from the one in force (mode_set()); a turn there and back changes
   nothing. Repeat as page 2 opens (modes_page2()), else as the Control
   Center closes (modes_apply()); Shuffle as it closes. While page 1 shows
   the music goes on in the modes it had, a song that ends followed as they
   had it. Set alone, Repeat let the list step by the new mode while the
   songs loaded after the one playing came by the old one: one was skipped
   or the wrong one repeated. Nothing steps by Shuffle. Page 2's rows show
   and set the tiles' values */
static int *const modes[] = {
    &global_settings.playlist_shuffle, &global_settings.repeat_mode,
};
#define MODES ((int)ARRAYLEN(modes))
enum { M_SHUFFLE, M_REPEAT };
/* the tiles' values, and those in force, which the settings have but while
   page 2 shows; and whether one was set since it opened */
static int mode_tile[MODES], mode_in_force[MODES];
static bool modes_set;

static void modes_open(void)
{
    modes_set = false;
    for (int i = 0; i < MODES; i++)
        mode_tile[i] = mode_in_force[i] = *modes[i];
}

/* one to its tile's value with its callback, where that isn't in force */
static void mode_set(int i)
{
    if (mode_tile[i] == mode_in_force[i])
        return;
    *modes[i] = mode_in_force[i] = mode_tile[i];
    const struct settings_list *s = find_setting(modes[i]);
    if (s && s->choice_setting->option_callback)
        s->choice_setting->option_callback(*modes[i]);
    modes_set = true;
}

/* one set meanwhile by another, as a car's Shuffle, with what it does: in
   force, and shown */
static void modes_follow(void)
{
    for (int i = 0; i < MODES; i++)
        if (*modes[i] != mode_in_force[i])
            mode_tile[i] = mode_in_force[i] = *modes[i];
}

/* Page 2 shows the tiles' values in its rows, its folders' too. Repeat's is
   set first, its callback only asking for the songs after the one playing
   to be loaded again: a song that ends there, or a row's reorder there,
   follows it. Shuffle's stays to be done as it closes, a reorder that page
   2 would wait on. A row's Select sets one with its own callback: in force
   then, where taken. Not after a USB connection's screen there, which
   leaves a list of values as it was turned, without the callback: still to
   be done. Page 1 again, the settings as they are in force */
static void modes_page2(bool shows, bool taken)
{
    if (shows)
    {
        modes_follow();
        mode_set(M_REPEAT);
    }
    for (int i = 0; i < MODES; i++)
    {
        if (shows)
        {
            *modes[i] = mode_tile[i];
            continue;
        }
        /* the tile's value the one page 2 showed */
        if (taken && *modes[i] != mode_tile[i])
            mode_in_force[i] = *modes[i];
        mode_tile[i] = *modes[i];
        *modes[i] = mode_in_force[i];
    }
}

/* as it closes: the settings as the tiles have them, and saved */
static void modes_apply(void)
{
    modes_follow();
    for (int i = 0; i < MODES; i++)
        mode_set(i);
    if (modes_set)
        settings_save();
}

static const char *shuffle_text(void)
{
    switch (mode_tile[M_SHUFFLE])
    {
        case SHUFFLE_SONGS:         return str(LANG_SONGS);
        case SHUFFLE_ALBUMS:        return str(LANG_ALBUMS);
        case SHUFFLE_EXCEPT_ALBUMS: return str(LANG_EXCEPT_ALBUMS);
        default:                    return str(LANG_OFF);
    }
}

static const char *repeat_text(void)
{
    switch (mode_tile[M_REPEAT])
    {
        case REPEAT_ALL: return str(LANG_ALL);
        case REPEAT_ONE: return str(LANG_REPEAT_ONE);
        default:         return str(LANG_OFF);
    }
}

/** page 1's controls **/

enum {
    C_VOLUME,
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
    C_BRIGHTNESS,
#endif
    C_SHUFFLE,
    C_REPEAT,
    C_COUNT
};
/* the bars' rows over the tiles' one */
#define BAR_ROWS (C_SHUFFLE)

/* a choice to its next value or the one before, along order */
static bool step_choice(int *value, const int *order, int n, int steps)
{
    int i = 0;
    while (i < n - 1 && order[i] != *value)
        i++;
    const int to = MAX(MIN(i + (steps > 0 ? 1 : -1), n - 1), 0);
    if (to == i)
        return false;
    *value = order[to];
    return true;
}

static bool step(int control, int steps)
{
    switch (control)
    {
        case C_VOLUME:
        {
            /* by the bar's step too: steps next to each other can have one
               dB (volume_of_step()), and each is drawn and clicked, as in
               Now Playing, up to the limit's */
            const int old = global_status.volume, old_percent = volume_percent();
            adjust_volume(steps);
            return global_status.volume != old || volume_percent() != old_percent;
        }
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
        case C_BRIGHTNESS:
        {
            const int value = MAX(MIN(global_settings.brightness + steps,
                                      MAX_BRIGHTNESS_SETTING), MIN_BRIGHTNESS_SETTING);
            if (value == global_settings.brightness)
                return false;
            global_settings.brightness = value;
            backlight_set_brightness(value);
            return true;
        }
#endif
        case C_SHUFFLE:
        {
            static const int order[] = { SHUFFLE_OFF, SHUFFLE_SONGS, SHUFFLE_ALBUMS,
                                         SHUFFLE_EXCEPT_ALBUMS };
            return step_choice(&mode_tile[M_SHUFFLE], order, ARRAYLEN(order),
                               steps);
        }
        case C_REPEAT:
        {
            static const int order[] = { REPEAT_OFF, REPEAT_ALL, REPEAT_ONE };
            return step_choice(&mode_tile[M_REPEAT], order, ARRAYLEN(order),
                               steps);
        }
    }
    return false;
}

/* what page 1 shows, to draw it again when anything of it changed under it,
   as the volume by a remote or Night Mode's hour */
struct shown {
    int volume, percent, limit, brightness, shuffle, repeat, bar;
};

static void shown_now(struct shown *s)
{
    s->volume = global_status.volume;
    /* the bar's step, which a step of the same dB changes alone */
    s->percent = volume_percent();
    s->limit = volume_limit_step();
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
    s->brightness = global_settings.brightness;
#else
    s->brightness = 0;
#endif
    s->shuffle = mode_tile[M_SHUFFLE];
    s->repeat = mode_tile[M_REPEAT];
#ifdef CC_7G
    s->bar = classic5g_title_bar_state();
#else
    s->bar = 0;
#endif
}

/** page dots **/

/* the dots, 6 px, 12.5 apart, as Smart Mixes' (smart_mix.c) */
#define PAGE_DOT 6
static const unsigned char page_dot[PAGE_DOT][PAGE_DOT] = {
    {   6, 146, 241, 241, 146,   6 },
    { 146, 255, 255, 255, 255, 146 },
    { 241, 255, 255, 255, 255, 241 },
    { 241, 255, 255, 255, 255, 241 },
    { 146, 255, 255, 255, 255, 146 },
    {   6, 146, 241, 241, 146,   6 },
};

/* the theme's two dots in the middle of rows top to top + h, over its
   ground, the page's darker; a language written from the right has page 1
   at the right */
static void theme_dots(int top, int h, int page)
{
    const unsigned gr = ui_colour(UI_COLOUR_GROUND);
    fill(0, top, LCD_WIDTH, h, gr);
    const unsigned on = mix(gr, ui_colour(UI_COLOUR_TEXT), 80);
    const unsigned off = mix(gr, ui_colour(UI_COLOUR_TEXT), 25);
    const int y0 = top + (h - PAGE_DOT) / 2;
    lcd_set_viewport(NULL);
    for (int i = 0; i < 2; i++)
    {
        const int cx10 = LCD_WIDTH * 10 / 2 + (2 * i - 1) * 125 / 2;
        const int left = place((cx10 - 10 * PAGE_DOT / 2 + 5) / 10, PAGE_DOT);
        const unsigned ink = i == page ? on : off;
        for (int y = 0; y < PAGE_DOT; y++)
            for (int x = 0; x < PAGE_DOT; x++)
            {
                if (!page_dot[y][x])
                    continue;
                lcd_set_foreground(mix(gr, ink, page_dot[y][x] * 100 / 255));
                lcd_drawpixel(left + x, y0 + y);
            }
    }
}

/** the themes' page 1: their list's look **/

/* the screen under the status line, a list's row, the dots' row */
struct geom {
    int top, height, row_h, dots_top, dots_h;
};

static const char *no_name(int i, void *d, char *b, size_t n)
{
    (void)i; (void)d; (void)n;
    b[0] = '\0';
    return b;
}

static void geom_get(struct geom *g, const struct viewport *vp)
{
    struct gui_synclist l;
    gui_synclist_init(&l, no_name, NULL, false, 1, NULL);
    g->row_h = l.line_height[SCREEN_MAIN];
    g->top = vp->y;
    g->height = vp->height;
    const int rows = MAX(g->height / g->row_h - 1, 3);
    g->dots_top = g->top + rows * g->row_h;
    g->dots_h = g->top + g->height - g->dots_top;
}

/* Settings' own selection where the theme has one (Modern's pale row, its
   name in the accent): the Control Center's are settings */
static bool sel_settings(void)
{
    return ui_metric(UI_METRIC_SETTINGS_SELECTION);
}

/* the theme's selected row over the rectangle, as line.c draws a list's */
static void selection(int x, int y, int w, int h)
{
    if (sel_settings())
    {
        fill(x, y, w, h, ui_colour(UI_COLOUR_SETTINGS_SELECTOR));
        return;
    }
    struct viewport vp = cv;
    vp.x = place(x, w);
    vp.y = y;
    vp.width = w;
    vp.height = h;
    vp.font = FONT_UI;
    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *last = display->set_viewport(&vp);
    display->set_background(ui_colour(UI_COLOUR_GROUND));
    struct line_desc ld = LINE_DESC_DEFINIT;
    ld.height = h;
    ld.style = STYLE_GRADIENT;
    ld.line_color = global_settings.lss_color;
    ld.line_end_color = global_settings.lse_color;
    ld.text_color = global_settings.lst_color;
    display->put_line(0, 0, &ld, "");
    display->set_viewport(last);
}

static unsigned sel_text(void)
{
    return sel_settings() ? (unsigned)ui_colour(UI_COLOUR_ACCENT)
                          : (unsigned)global_settings.lst_color;
}

static unsigned name_colour(bool selected)
{
    return selected ? sel_text() : ui_colour(UI_COLOUR_TEXT);
}

static unsigned value_colour(bool selected)
{
    return selected && !sel_settings() ? sel_text() : ui_theme_settings_value();
}

static int value_font(void)
{
    const int f = font_find(ui_font_file(UI_FONT_MENU_VALUE));
    return f < 0 ? FONT_UI : f;
}

/* a list's hairline under a row, where the theme has them, else a faint one */
static unsigned rule_colour(void)
{
    return ui_metric(UI_METRIC_ROW_RULE) ? ui_colour(UI_COLOUR_ROW_RULE)
           : mix(ui_colour(UI_COLOUR_GROUND), ui_colour(UI_COLOUR_TEXT), 14);
}

/* a sign drawn in one colour by its alpha, from the top row's colour to the
   foot's */
static void alpha_sign(const unsigned char *alpha, int w, int h, int x, int y,
                       unsigned top, unsigned foot)
{
    lcd_set_viewport(NULL);
    lcd_set_drawmode(DRMODE_FG);
    x = place(x, w);
    for (int row = 0; row < h; row++)
    {
        lcd_set_foreground(mix(top, foot, h > 1 ? row * 100 / (h - 1) : 0));
        lcd_alpha_bitmap_part(alpha, 0, row, w, x, y + row, w, 1);
    }
    lcd_set_drawmode(DRMODE_SOLID);
}

#ifdef HAVE_BACKLIGHT_BRIGHTNESS
/* a sun as the brightness slider's (brightness_strip.c): Classic's in its
   speakers' greys, another theme's in its grey, the selection's text's on
   the selection */
static void theme_sun(const unsigned char *alpha, int size, int x, int y, bool on_sel)
{
    unsigned top, foot;
    if (on_sel && !sel_settings())
        top = foot = sel_text();
    else if (ui_theme_classic_family())
    {
        const bool dark = ui_theme_dark();
        top = dark ? LCD_RGBPACK(0xf2, 0xf2, 0xf6) : LCD_RGBPACK(0x5a, 0x5d, 0x63);
        foot = dark ? LCD_RGBPACK(0xb8, 0xbc, 0xc4) : LCD_RGBPACK(0x1e, 0x20, 0x24);
    }
    else
        top = foot = ui_colour(UI_COLOUR_GROUP_TEXT);
    alpha_sign(alpha, size, size, x, y, top, foot);
}
#endif

/* a colour's luminance, 0 to 255 */
static int lum_of(unsigned p)
{
    return ((int)RGB_UNPACK_RED(p) * 30 + (int)RGB_UNPACK_GREEN(p) * 59
            + (int)RGB_UNPACK_BLUE(p) * 11) / 100;
}

/* Now Playing's speakers, "v" and "V", where its skin has them */
static const struct bitmap *speaker(int i)
{
    int x, y;
    return skin_volume_image(i ? "V" : "v", &x, &y);
}

/* a speaker at x, y: as Now Playing has it, or on the selection in the
   selection's text, by its alpha where it has one, else by how far each
   pixel is from its ground's, its corner's (white in a light look, black in
   a dark one), the ground and the transparent colour left out */
static void theme_speaker(const struct bitmap *bm, int x, int y, bool on_sel)
{
    x = place(x, bm->width);
    if (!on_sel || sel_settings())
    {
        struct screen *display = &screens[SCREEN_MAIN];
        struct viewport *last = display->set_viewport(NULL);
        display->bmp_part(bm, 0, 0, x, y, bm->width, bm->height);
        display->set_viewport(last);
        return;
    }
    const unsigned ink = sel_text();
    lcd_set_viewport(NULL);
    if (bm->alpha_offset > 0)
    {
        lcd_set_drawmode(DRMODE_FG);
        lcd_set_foreground(ink);
        lcd_alpha_bitmap_part(bm->data + bm->alpha_offset, 0, 0,
                              ALIGN_UP(bm->width, 2), x, y, bm->width, bm->height);
        lcd_set_drawmode(DRMODE_SOLID);
        return;
    }
    const fb_data *src = (const fb_data *)bm->data;
    const unsigned corner = FB_UNPACK_SCALAR_LCD(src[0]);
    const int ground = corner == (unsigned)TRANSPARENT_COLOR ? 255 : lum_of(corner);
    /* a skin's picture, of any size: clipped as bmp_part() clips it */
    for (int r = MAX(-y, 0); r < MIN(bm->height, LCD_HEIGHT - y); r++)
        for (int c = MAX(-x, 0); c < MIN(bm->width, LCD_WIDTH - x); c++)
        {
            const unsigned p = FB_UNPACK_SCALAR_LCD(src[r * bm->width + c]);
            if (p == (unsigned)TRANSPARENT_COLOR)
                continue;
            const int pct = abs(lum_of(p) - ground) * 100 / 255;
            if (pct <= 0)
                continue;
            fb_data *d = FBADDR(x + c, y + r);
            *d = FB_SCALARPACK_LCD(mix(FB_UNPACK_SCALAR_LCD(*d), ink, pct));
        }
}

static int colour_dist(unsigned a, unsigned b)
{
    return abs((int)RGB_UNPACK_RED(a) - (int)RGB_UNPACK_RED(b))
           + abs((int)RGB_UNPACK_GREEN(a) - (int)RGB_UNPACK_GREEN(b))
           + abs((int)RGB_UNPACK_BLUE(a) - (int)RGB_UNPACK_BLUE(b));
}

static unsigned px(int x, int y)
{
    return FB_UNPACK_SCALAR_LCD(*FBADDR(x, y));
}

/* the bar's fill just drawn from x on a selected row, where it is of the
   selection's colour (Neo's red on its red): the track drawn whole, and its
   first filled columns in the selection's text, each pixel as much as the
   track's is apart from the ground there */
static void fill_on_selection(int x, int y, int w, int rows, int filled)
{
    if (filled <= 0 || y < 1)
        return;
    const int mid = y + rows / 2;
    if (colour_dist(px(x + filled / 2, mid), px(x + filled / 2, y - 1)) > 48)
        return;
    theme_bar_draw(x, y, w, rows, 0);
    const unsigned ink = sel_text();
    for (int c = x; c < x + filled; c++)
    {
        const unsigned ground = px(c, y - 1);
        const int track = MAX(colour_dist(px(x + w / 2, mid), ground), 1);
        /* a distance * 100 / track by a multiply, ceil(2^32 / track): exact,
           as both are 765 at most, their product under 2^32 / 100 */
        const uint64_t per_track = 0xffffffffu / (unsigned)track + 1ull;
        for (int r = y; r < y + rows; r++)
        {
            const uint64_t n = (uint64_t)(colour_dist(px(c, r), ground) * 100);
            const int pct = MIN((int)((n * per_track) >> 32), 100);
            *FBADDR(c, r) = FB_SCALARPACK_LCD(mix(ground, ink, pct));
        }
    }
}

/* the pixels from x, y, w by h, the other way round: the theme's bar, which
   fills from the left, filled from the right as the rest is mirrored */
static void mirror_rect(int x, int y, int w, int h)
{
    for (int r = y; r < y + h; r++)
        for (int a = x, b = x + w - 1; a < b; a++, b--)
        {
            const fb_data t = *FBADDR(a, r);
            *FBADDR(a, r) = *FBADDR(b, r);
            *FBADDR(b, r) = t;
        }
}

/* a bar's row: its name and value on top, the bar under them between its
   two signs, the theme's bar (theme_bar_draw()) */
static void theme_bar_row(int control, int y, int h, bool selected)
{
    const int w = LCD_WIDTH;
    const int inset = MAX(ui_metric(UI_METRIC_TEXT_INSET), 6) + 2;
    if (selected)
        selection(0, y, w, h);
    else
        fill(0, y, w, h, ui_colour(UI_COLOUR_GROUND));
    char buf[24];
    const char *name, *value;
    int left_w, right_w;
    const struct bitmap *spk[2] = { NULL, NULL };
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
    if (control == C_BRIGHTNESS)
    {
        name = str(LANG_BRIGHTNESS);
        value = bright_text(buf, sizeof(buf));
        left_w = BRIGHTNESS_SUN_SMALL;
        right_w = BRIGHTNESS_SUN_LARGE;
    }
    else
#endif
    {
        (void)control;
        name = str(LANG_VOLUME);
        value = volume_text(buf, sizeof(buf));
        spk[0] = speaker(0);
        spk[1] = speaker(1);
        left_w = spk[0] ? spk[0]->width : 0;
        right_w = spk[1] ? spk[1]->width : 0;
    }
    const int nf = FONT_UI, vf = value_font();
    const int text_top = y + (h / 2 - font_h(nf)) / 2 + 3;
    const int value_w = text_w(value, vf);
    text_fit(inset, text_top, name, nf, w - 2 * inset - value_w - 8,
             name_colour(selected));
    text_at(w - inset - value_w, text_top + font_h(nf) - font_h(vf) - 1, value, vf,
            value_colour(selected));
    const int gap = 8;
    const int bx = inset + left_w + gap;
    const int bw = w - 2 * inset - left_w - right_w - 2 * gap;
    const int rows = theme_bar_rows(bw);
    const int mid = y + h / 2 + (h / 2) / 2;
    int filled = volume_fill(bw);
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
    if (control == C_BRIGHTNESS)
        filled = bright_fill(bw);
#endif
    lcd_set_viewport(NULL);
    theme_bar_draw(place(bx, bw), mid - rows / 2, bw, rows, filled);
    if (selected && !sel_settings())
        fill_on_selection(place(bx, bw), mid - rows / 2, bw, rows, filled);
    if (lang_is_rtl())
        mirror_rect(place(bx, bw), mid - rows / 2, bw, rows);
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
    if (control == C_BRIGHTNESS)
    {
        theme_sun(brightness_sun_small_alpha, BRIGHTNESS_SUN_SMALL, inset,
                  mid - BRIGHTNESS_SUN_SMALL / 2, selected);
        theme_sun(brightness_sun_large_alpha, BRIGHTNESS_SUN_LARGE,
                  w - inset - right_w, mid - BRIGHTNESS_SUN_LARGE / 2, selected);
        return;
    }
#endif
    if (spk[0])
        theme_speaker(spk[0], inset, mid - spk[0]->height / 2, selected);
    if (spk[1])
        theme_speaker(spk[1], w - inset - right_w, mid - spk[1]->height / 2, selected);
}

/* the tiles' names, and every value they can show */
static const int tile_names[] = { LANG_SHUFFLE, LANG_REPEAT };
static const int tile_values[] = { LANG_OFF, LANG_SONGS, LANG_ALBUMS,
                                   LANG_EXCEPT_ALBUMS, LANG_ALL, LANG_REPEAT_ONE };

static bool tile_fits(int font, const int *ids, int n, int room)
{
    for (int i = 0; i < n; i++)
        if (text_w(str(ids[i]), font) > room)
            return false;
    return true;
}

/* the tiles' font for their names, or for their values: the theme's, or
   where one of them doesn't fit a tile in it, any value they can show (the
   iPod photo's tiles, in a long language), the largest of the theme's
   smaller ones that they all fit, its rows' second lines' or its hints', or
   else the smallest. Both tiles alike, and as the values change */
static int tile_font(int font, const int *ids, int n, int room)
{
    if (tile_fits(font, ids, n, room))
        return font;
    const int smaller[] = {
        font_find(ui_font_file(UI_FONT_SUBLINE)),
        font_find(ui_font_file(UI_FONT_HINT)),
    };
    int best = -1, smallest = font;
    for (unsigned i = 0; i < ARRAYLEN(smaller); i++)
    {
        const int f = smaller[i];
        if (f < 0 || font_h(f) >= font_h(font))
            continue;
        if (font_h(f) < font_h(smallest))
            smallest = f;
        if (tile_fits(f, ids, n, room) && (best < 0 || font_h(f) > font_h(best)))
            best = f;
    }
    return best >= 0 ? best : smallest;
}

/* a tile's name, in font, in room: where Shuffle doesn't fit, the
   language's shorter word for it (German's Zufall for Zufallswiedergabe)
   rather than one cut short */
static const char *tile_name(int control, int font, int room)
{
    if (control != C_SHUFFLE)
        return str(LANG_REPEAT);
    const char *name = str(LANG_SHUFFLE), *shorter = str(LANG_SHUFFLE_ITEM);
    const int w = text_w(name, font);
    return w > room && text_w(shorter, font) < w ? shorter : name;
}

/* a tile: its name over its value, each in the middle, cut short with "…"
   if it doesn't fit even so */
static void theme_tile(int control, int x, int y, int w, int h, bool selected)
{
    if (selected)
        selection(x, y, w, h);
    else
        fill(x, y, w, h, ui_colour(UI_COLOUR_GROUND));
    const char *value = control == C_SHUFFLE ? shuffle_text() : repeat_text();
    const int room = LCD_WIDTH / 2 - 4;
    const int nf = tile_font(FONT_UI, tile_names, ARRAYLEN(tile_names), room);
    const int vf = tile_font(value_font(), tile_values, ARRAYLEN(tile_values), room);
    const char *name = tile_name(control, nf, room);
    const int ty = y + (h - font_h(nf) - font_h(vf)) / 2;
    char fitted[MAX_PATH];
    const char *n = line_fit(name, nf, room, fitted, sizeof(fitted));
    if (n)
        text_at(x + (w - text_w(n, nf)) / 2, ty, n, nf, name_colour(selected));
    const char *v = line_fit(value, vf, room, fitted, sizeof(fitted));
    if (v)
        text_at(x + (w - text_w(v, vf)) / 2, ty + font_h(nf), v, vf,
                value_colour(selected));
}

/* the rows' tops, each h high, evenly in the room from top to foot: three,
   or two without the brightness */
static int row_top(int top, int foot, int h, int row)
{
    const int n = BAR_ROWS + 1;
    const int gap = (foot - top - n * h) / (n + 1);
    return n == 3 ? top + row * h : top + gap + row * (h + gap);
}

/* a control's rectangle on page 1, from the left as place() takes it */
struct cc_rect {
    int x, y, w, h;
};

/* a control of the themes' page 1 over what is there: its row or its tile,
   and the rule in it, which the selection leaves out; where it is */
static void theme_control(const struct geom *g, int control, int sel,
                          struct cc_rect *r)
{
    const int h = (g->dots_top - g->top) / 3;
    r->h = h;
    if (control < BAR_ROWS)
    {
        r->x = 0;
        r->y = row_top(g->top, g->dots_top, h, control);
        r->w = LCD_WIDTH;
        theme_bar_row(control, r->y, h, sel == control);
        if (sel != control && sel != control + 1)
            fill(0, r->y + h - 1, LCD_WIDTH, 1, rule_colour());
        return;
    }
    r->y = row_top(g->top, g->dots_top, h, BAR_ROWS);
    r->x = control == C_SHUFFLE ? 0 : LCD_WIDTH / 2;
    r->w = control == C_SHUFFLE ? LCD_WIDTH / 2 : LCD_WIDTH - LCD_WIDTH / 2;
    theme_tile(control, r->x, r->y, r->w, h, sel == control);
    /* the rule between the tiles, in Repeat's first column */
    if (control == C_REPEAT && sel != C_SHUFFLE && sel != C_REPEAT)
        fill(LCD_WIDTH / 2, r->y + 6, 1, h - 12, rule_colour());
}

static void theme_page1(const struct geom *g, int sel)
{
    fill(0, g->top, LCD_WIDTH, g->height, ui_colour(UI_COLOUR_GROUND));
    for (int c = 0; c < C_COUNT; c++)
    {
        struct cc_rect r;
        theme_control(g, c, sel, &r);
    }
    theme_dots(g->dots_top, g->dots_h, 0);
}

#ifdef CC_7G
/** Classic (7G)'s page 1, as stock 2.0.5's screens of Settings on a ground
    of their own, Brightness's and Volume Limit's: each control in
    Brightness's dark box, glossy above and black below, at its size
    (control_center_glyphs.h, from the theme's models). The volume and the
    brightness alike, their name and value in white over the gloss, each
    Brightness's track between the box's signs, Volume Limit's speakers or
    Brightness's moon and sun. Shuffle and Repeat each in a box of its own,
    as GlossySlate's tiles: Now Playing's sign over the name, white while
    it's on, Repeat One's with its 1, the value under them smaller, the
    selected tile's chevrons at its ends. The selected box in the theme's
    selection, its lists' blue. Page 2 is the theme's list. Page 1 is drawn
    whole as it opens; a step then draws only what it changes, over the
    box's face, and a new selection only its two boxes, the ground under
    their edges first **/

#define CC7G_TOP        CLASSIC7G_SETTINGS_TOP
/* page 1's boxes: from CC7G_X, CC7G_W wide, CC7G_H high, CC7G_GAP apart,
   between CC7G_TOP + 4 and CC7G_FOOT */
#define CC7G_X          8
#define CC7G_W          (LCD_WIDTH - 2 * CC7G_X)
#define CC7G_H          58
#define CC7G_GAP        4
#define CC7G_FOOT       208
/* in a box: the name from CC7G_NAME_X, the value ending as far from its
   right, their capitals' foot CC7G_NAME_FOOT down, in the gloss; the
   track's middle row CC7G_TRACK_MID down, in the black. In a tile: the
   sign's middle row CC7G_TILE_SIGN down, in the gloss; the name's
   capitals' foot CC7G_TILE_NAME down and the value's CC7G_TILE_VALUE, in
   the black; both CC7G_TILE_ROOM in from its ends at least, clear of the
   chevrons, which are CC7G_TILE_CHEVRON in */
#define CC7G_NAME_X     12
#define CC7G_NAME_FOOT  18
#define CC7G_TRACK_MID  37
#define CC7G_TILE_SIGN    12
#define CC7G_TILE_NAME    36
#define CC7G_TILE_VALUE   50
#define CC7G_TILE_ROOM    22
#define CC7G_TILE_CHEVRON 8
/* a box's columns at either end that its outline's rounding and its rim
   make of the ground; inside them its face fills each row */
#define CC7G_EDGE       CC_BOX_RADIUS
/* About's dots */
#define CC7G_DOT        6
#define CC7G_DOT_PITCH  13
#define CC7G_DOT_Y      220

#if CC7G_H < CC_BOX_MIN_H
#error "page 1's boxes are lower than Brightness's head and foot"
#endif

static int font_7g(void)
{
    const int font = font_find(ui_font_file(UI_FONT_HEADER_ARTIST));
    return font >= 0 ? font : FONT_UI;
}

static unsigned rgb(int r, int g, int b)
{
    return LCD_RGBPACK(r, g, b);
}

/* a colour of control_center_glyphs.h's, in RGB565 */
static unsigned c565(unsigned c)
{
    return LCD_RGBPACK((c >> 11) * 255 / 31, ((c >> 5) & 63) * 255 / 63,
                       (c & 31) * 255 / 31);
}

static unsigned get_px(int x, int y)
{
    return FB_UNPACK_SCALAR_LCD(*FBADDR(x, y));
}

static void put_px(int x, int y, unsigned c)
{
    *FBADDR(x, y) = FB_SCALARPACK_LCD(c);
}

/* under moved a sixteenths of the way to over */
static unsigned blend(unsigned under, unsigned over, int a)
{
    if (a >= 16)
        return over;
    if (a <= 0)
        return under;
    return mix(under, over, a * 100 / 16);
}

/* How much of the pixel at px, py, from a rectangle's top left, is inside
   it: w by h, its corners rounded to r8 eighths of a pixel; in sixteenths,
   by 4x4 points of the pixel (About's) */
static int cover(int px, int py, int w, int h, int r8)
{
    if (px < 0 || py < 0 || px >= w || py >= h)
        return 0;
    const int w8 = 8 * w, h8 = 8 * h;
    r8 = MIN(r8, 4 * MIN(w, h));
    if ((8 * px >= r8 && 8 * (px + 1) <= w8 - r8)
        || (8 * py >= r8 && 8 * (py + 1) <= h8 - r8))
        return 16;
    /* a radius of whole pixels: the corners', by the same points of the
       pixel, mirrored into the top left one, which no other overlaps */
    if (r8 > 0 && !(r8 & 7))
    {
        const int r = r8 / 8;
        return line_corner_cover(r, px < r ? px : w - 1 - px,
                                 py < r ? py : h - 1 - py);
    }
    int n = 0;
    for (int k = 0; k < 16; k++)
    {
        const int sx = 8 * px + 2 * (k & 3) + 1;
        const int sy = 8 * py + 2 * (k >> 2) + 1;
        const int dx = sx - MAX(r8, MIN(sx, w8 - r8));
        const int dy = sy - MAX(r8, MIN(sy, h8 - r8));
        n += dx * dx + dy * dy <= r8 * r8;
    }
    return n;
}

/* a box, its place as in a language written from the left */
struct box_7g {
    int x, y, w, h;
};

/* a box's face's colour on its row of its h, and its rim's: Brightness's
   box's, or the theme's selection's, its top line on the top rim's row,
   its foot line on the foot rim's and its gradient between, the rim as
   much whiter as Brightness's */
static void box_colours(int row, int h, bool sel, unsigned *face, unsigned *rim)
{
    unsigned f, r;
    int share;
    if (row < CC_BOX_HEAD)
    {
        f = cc_box_head_face[row];
        r = cc_box_head_rim[row];
        share = cc_box_head_share[row];
    }
    else if (row >= h - CC_BOX_FOOT)
    {
        const int i = row - (h - CC_BOX_FOOT);
        f = cc_box_foot_face[i];
        r = cc_box_foot_rim[i];
        share = cc_box_foot_share[i];
    }
    else
    {
        f = CC_BOX_BODY_FACE;
        r = CC_BOX_BODY_RIM;
        share = CC_BOX_BODY_SHARE;
    }
    if (!sel)
    {
        *face = c565(f);
        *rim = c565(r);
        return;
    }
    if (row <= 1)
        *face = ui_colour(UI_COLOUR_SELECTOR_TOP_LINE);
    else if (row >= h - 2)
        *face = ui_colour(UI_COLOUR_SELECTOR_FOOT_LINE);
    else
        *face = mix(global_settings.lss_color, global_settings.lse_color,
                    (row - 2) * 100 / MAX(h - 5, 1));
    *rim = mix(*face, LCD_WHITE, share * 100 / 256);
}

/* the box's shadow, Brightness's, on the ground in columns x0 to x1 - 1 of
   rows y0 to y1 - 1 */
static void shadow_7g(const struct box_7g *b, int x0, int y0, int x1, int y1)
{
    const int bx = place(b->x, b->w);
    for (int r = 0; r < CC_BOX_SHADE_ROWS; r++)
    {
        const int y = b->y + b->h + r;
        if (y < y0 || y >= y1 || y >= LCD_HEIGHT)
            continue;
        for (int x = MAX(bx, x0); x < MIN(bx + b->w, x1); x++)
        {
            const int s = cc_box_shade[r] * MIN(MIN(x - bx + 1, bx + b->w - x),
                                                CC_BOX_SHADE_RAMP)
                          / CC_BOX_SHADE_RAMP;
            const unsigned g = get_px(x, y);
            put_px(x, y, LCD_RGBPACK(RGB_UNPACK_RED(g) * (256 - s) >> 8,
                                     RGB_UNPACK_GREEN(g) * (256 - s) >> 8,
                                     RGB_UNPACK_BLUE(g) * (256 - s) >> 8));
        }
    }
}

/* one of a box's pixels, px, py from its top left, over the ground g
   there: its outline the ground darkened, the rim and the face inside it,
   each as much as its rounded rectangle covers of the pixel
   (classic7g_settings.py box_picture()) */
static unsigned box_px(int px, int py, int w, int h, unsigned g,
                       unsigned face, unsigned rim)
{
    const int o = cover(px, py, w, h, 8 * CC_BOX_RADIUS);
    if (!o)
        return g;
    const int i = cover(px - 1, py - 1, w - 2, h - 2, 8 * CC_BOX_FACE_RADIUS);
    const int c = cover(px - 2, py - 2, w - 4, h - 4, 8 * CC_BOX_FACE_RADIUS);
    int a = py == 0 ? CC_BOX_OUTLINE_TOP
            : py == h - 1 ? CC_BOX_OUTLINE_FOOT : CC_BOX_OUTLINE_SIDE;
    if ((px == 0 || px == w - 1) && py >= 4 && py < 8)
        a = a * cc_box_side_fade[py - 4] / 256;
    /* in 1/4096: the ground where the outline isn't, the outline's ground
       darkened, the face, the rim */
    const int kg = 256 * (16 - o) + (256 - a) * (o - i);
    const int kf = 256 * c, kr = 256 * (i - c);
#define CH(u) (((int)u(g) * kg + (int)u(face) * kf + (int)u(rim) * kr + 2048) / 4096)
    return LCD_RGBPACK(CH(RGB_UNPACK_RED), CH(RGB_UNPACK_GREEN), CH(RGB_UNPACK_BLUE));
#undef CH
}

/* A box at its place over the ground, selected or not; ground() first
   under its edges where it's drawn over itself (a new selection), the
   ground there of those that are drawn over the ground already */
static void box_draw_7g(const struct box_7g *b, bool sel,
                        void (*ground)(int x0, int y0, int x1, int y1))
{
    const int x = place(b->x, b->w), w = b->w, h = b->h;
    if (ground)
    {
        ground(x, b->y, x + w, b->y + 1);
        ground(x, b->y + h - 1, x + w, b->y + h);
        ground(x, b->y + 1, x + CC7G_EDGE, b->y + h - 1);
        ground(x + w - CC7G_EDGE, b->y + 1, x + w, b->y + h - 1);
    }
    for (int py = 0; py < h; py++)
    {
        unsigned face, rim;
        box_colours(py, h, sel, &face, &rim);
        fb_data *p = FBADDR(x, b->y + py);
        const fb_data f = FB_SCALARPACK_LCD(face);
        const bool edge = py == 0 || py == h - 1;
        for (int px = 0; px < w; px++)
        {
            if (!edge && px >= CC7G_EDGE && px < w - CC7G_EDGE)
                p[px] = f;
            else
                p[px] = FB_SCALARPACK_LCD(box_px(px, py, w, h, FB_UNPACK_SCALAR_LCD(p[px]),
                                                 face, rim));
        }
    }
}

/* the box's face again over its rows from y0 to y1 - 1, between its edges:
   under the parts of it that change */
static void face_7g(const struct box_7g *b, bool sel, int y0, int y1)
{
    const int x = place(b->x, b->w) + CC7G_EDGE, w = b->w - 2 * CC7G_EDGE;
    for (int y = MAX(y0, b->y + 1); y < MIN(y1, b->y + b->h - 1); y++)
    {
        unsigned face, rim;
        box_colours(y - b->y, b->h, sel, &face, &rim);
        const fb_data f = FB_SCALARPACK_LCD(face);
        fb_data *p = FBADDR(x, y);
        for (int i = 0; i < w; i++)
            p[i] = f;
    }
}

/* Brightness's track, w wide, from x of the screen and row y, over the
   box's face: filled to filled from its start, its left or its right in a
   language written from the right, its ends rounded (bright_box()) */
static void track_7g(const struct box_7g *b, bool sel, int x, int y, int w, int filled)
{
    const bool rtl = lang_is_rtl();
    const int cap = (CC_TRACK_ROWS + 1) / 2;
    for (int r = 0; r < CC_TRACK_ROWS; r++)
    {
        unsigned face, rim;
        box_colours(y + r - b->y, b->h, sel, &face, &rim);
        const unsigned empty = c565(cc_track_empty[r]), full = c565(cc_track_fill[r]);
        fb_data *p = FBADDR(x, y + r);
        for (int c = 0; c < w; c++)
        {
            const int along = rtl ? w - 1 - c : c;
            const unsigned grey = along < filled ? full : empty;
            const int a = c < cap || c >= w - cap
                          ? cover(c, r, w, CC_TRACK_ROWS, 4 * CC_TRACK_ROWS) : 16;
            p[c] = FB_SCALARPACK_LCD(blend(face, grey, a));
        }
    }
}

/* text in colour, its capitals' foot at foot */
static void text_7g(int x, int foot, const char *s, int font, unsigned colour)
{
    text_at(x, foot + 1 - (int)font_get(font)->ascent, s, font, colour);
}

static void text_7g_fit(int x, int foot, const char *s, int room, unsigned colour)
{
    char fitted[MAX_PATH];
    const char *t = line_fit(s, font_7g(), room, fitted, sizeof(fitted));
    if (t)
        text_7g(x, foot, t, font_7g(), colour);
}

/* a value's colour, light on the dark box, white on the selection's */
static unsigned value_7g(bool sel)
{
    return sel ? LCD_WHITE : rgb(0xdd, 0xe6, 0xf0);
}

static void dots_7g(int page)
{
    const int x0 = (LCD_WIDTH - CC7G_DOT_PITCH - CC7G_DOT) / 2;
    for (int i = 0; i < 2; i++)
    {
        const unsigned c = i == page ? LCD_WHITE : rgb(33, 40, 41);
        const int x = place(x0 + i * CC7G_DOT_PITCH, CC7G_DOT);
        for (int py = 0; py < CC7G_DOT; py++)
            for (int px = 0; px < CC7G_DOT; px++)
            {
                const int a = cover(px, py, CC7G_DOT, CC7G_DOT, 4 * CC7G_DOT);
                if (a)
                    put_px(x + px, CC7G_DOT_Y + py,
                           blend(get_px(x + px, CC7G_DOT_Y + py), c, a));
            }
    }
}

static void bar_7g(void)
{
    lcd_set_viewport(NULL);
    classic7g_settings_bar(str(LANG_CONTROL_CENTER), FONT_UI);
}

static int box_top_7g(int row)
{
    const int n = BAR_ROWS + 1;
    const int room = CC7G_FOOT - (CC7G_TOP + 4);
    const int used = n * CC7G_H + (n - 1) * CC7G_GAP;
    return CC7G_TOP + 4 + (room - used) / 2 + row * (CC7G_H + CC7G_GAP);
}

/* a control's box on page 1: a bar's across the screen, the tiles' side by
   side under them */
static void box_of_7g(int control, struct box_7g *b)
{
    b->h = CC7G_H;
    if (control < BAR_ROWS)
    {
        b->x = CC7G_X;
        b->y = box_top_7g(control);
        b->w = CC7G_W;
        return;
    }
    const int half = (CC7G_W - CC7G_GAP) / 2;
    b->y = box_top_7g(BAR_ROWS);
    b->w = half;
    b->x = control == C_SHUFFLE ? CC7G_X : CC7G_X + CC7G_W - half;
}

/* page 1's ground, its boxes' shadows on it: columns x0 to x1 - 1 of rows
   y0 to y1 - 1 */
static void ground_7g(int x0, int y0, int x1, int y1)
{
    classic7g_settings_ground(x0, y0, x1, y1, CLASSIC7G_GROUND_PLAIN);
    for (int c = 0; c < C_COUNT; c++)
    {
        struct box_7g b;
        box_of_7g(c, &b);
        shadow_7g(&b, x0, y0, x1, y1);
    }
}

/* a bar's name and value, its signs, its share filled of 1000 */
struct bar_7g {
    const char *name, *value;
    const unsigned char *small, *large;
    int small_w, small_h, small_dy, large_w, large_h, large_dy;
    int filled;
};

static void bar_of_7g(int control, struct bar_7g *k, char *buf, size_t size)
{
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
    if (control == C_BRIGHTNESS)
    {
        k->name = str(LANG_BRIGHTNESS);
        k->value = bright_text(buf, size);
        k->small = cc_moon_alpha;
        k->small_w = CC_MOON_W;
        k->small_h = CC_MOON_H;
        k->small_dy = CC_MOON_DY;
        k->large = cc_sun_alpha;
        k->large_w = CC_SUN_W;
        k->large_h = CC_SUN_H;
        k->large_dy = CC_SUN_DY;
        k->filled = bright_fill(1000);
        return;
    }
#endif
    (void)control;
    k->name = str(LANG_VOLUME);
    k->value = volume_text(buf, size);
    k->small = cc_quiet_alpha;
    k->small_w = CC_QUIET_W;
    k->small_h = CC_QUIET_H;
    k->small_dy = CC_QUIET_DY;
    k->large = cc_loud_alpha;
    k->large_w = CC_LOUD_W;
    k->large_h = CC_LOUD_H;
    k->large_dy = CC_LOUD_DY;
    k->filled = volume_fill(1000);
}

/* a bar's name and value; the rows of their line */
static void bar_line_7g(const struct box_7g *b, const struct bar_7g *k, bool sel)
{
    const int font = font_7g();
    const int right = b->x + b->w - CC7G_NAME_X;
    const int value_w = text_w(k->value, font);
    text_7g_fit(b->x + CC7G_NAME_X, b->y + CC7G_NAME_FOOT, k->name,
                right - value_w - 10 - b->x - CC7G_NAME_X, LCD_WHITE);
    text_7g(right - value_w, b->y + CC7G_NAME_FOOT, k->value, font, value_7g(sel));
}

static int line_top_7g(const struct box_7g *b)
{
    return b->y + CC7G_NAME_FOOT + 1 - (int)font_get(font_7g())->ascent;
}

/* the track as far from the box's ends as Brightness's, the signs beside
   it as its moon and sun are, on its middle row as theirs */
static void bar_track_7g(const struct box_7g *b, const struct bar_7g *k, bool sel)
{
    const int x = b->x + CC_TRACK_LEFT, w = b->w - CC_TRACK_LEFT - CC_TRACK_RIGHT;
    track_7g(b, sel, place(x, w), b->y + CC7G_TRACK_MID - CC_TRACK_ROWS / 2, w,
             (k->filled * w + 500) / 1000);
}

static void bar_signs_7g(const struct box_7g *b, const struct bar_7g *k)
{
    const int mid = b->y + CC7G_TRACK_MID;
    alpha_sign(k->small, k->small_w, k->small_h, b->x + CC_SIGN_LEFT,
               mid + k->small_dy, LCD_WHITE, LCD_WHITE);
    alpha_sign(k->large, k->large_w, k->large_h,
               b->x + b->w - CC_SIGN_RIGHT - k->large_w, mid + k->large_dy,
               LCD_WHITE, LCD_WHITE);
}

/* the value's font in a tile, smaller than its name's */
static int font_small_7g(void)
{
    const int font = font_find(ui_font_file(UI_FONT_HEADER_COUNTS));
    return font >= 0 ? font : font_7g();
}

/* Classic (7G)'s lists' chevron, pointing out from the end of a box it's
   at, the right's or the left's, in colour */
static void chevron_7g(int x, int y, bool left, unsigned colour)
{
    const int w = CLASSIC7G_CHEVRON_W, h = CLASSIC7G_CHEVRON_H;
    x = place(x, w);
    if (lang_is_rtl())
        left = !left;
    for (int r = 0; r < h; r++)
        for (int c = 0; c < w; c++)
        {
            /* the alpha as an anti-aliased font's glyphs have it, a row's
               width the stride; the left one's from its right column */
            const int i = r * w + (left ? w - 1 - c : c);
            const int a = 15 - ((classic7g_chevron_alpha[i >> 1] >> (4 * (i & 1))) & 15);
            if (a)
                put_px(x + c, y + r, blend(get_px(x + c, y + r), colour, (a * 16 + 7) / 15));
        }
}

/* text in the middle of a box, its capitals' foot at foot, cut short with
   "…" if it doesn't fit in room */
static void centred_7g(const struct box_7g *b, int foot, const char *s, int font,
                       int room, unsigned colour)
{
    char fitted[MAX_PATH];
    const char *t = line_fit(s, font, room, fitted, sizeof(fitted));
    if (t)
        text_7g(b->x + (b->w - text_w(t, font)) / 2, foot, t, font, colour);
}

/* A tile as GlossySlate's (the owner's choice A, 2026-12-09), each part in
   its middle: Now Playing's sign at its top, white while it's on and grey
   while it's off, Repeat One's with its 1; the name under it, and the value
   under that, smaller; the selected tile's chevrons at its ends, its value
   the wheel's. A name too long its shorter word (tile_name()), or else cut
   short with "…", as a stock iPod's are */
static void tile_7g(const struct box_7g *b, int control, bool sel)
{
    const bool shuffle = control == C_SHUFFLE;
    const bool on = shuffle ? mode_tile[M_SHUFFLE] != SHUFFLE_OFF
                            : mode_tile[M_REPEAT] != REPEAT_OFF;
    const unsigned char *sign = shuffle ? cc_shuffle_alpha
                                : mode_tile[M_REPEAT] == REPEAT_ONE
                                ? cc_repeat_one_alpha : cc_repeat_alpha;
    const int sw = shuffle ? CC_SHUFFLE_W : CC_REPEAT_W;
    const int sh = shuffle ? CC_SHUFFLE_H : CC_REPEAT_H;
    unsigned ink = LCD_WHITE;
    if (!on)
    {
        unsigned face, rim;
        box_colours(CC7G_TILE_SIGN, b->h, sel, &face, &rim);
        ink = mix(face, LCD_WHITE, 45);
    }
    alpha_sign(sign, sw, sh, b->x + (b->w - sw) / 2, b->y + CC7G_TILE_SIGN - sh / 2,
               ink, ink);
    const int font = font_7g();
    const int room = b->w - 2 * CC7G_TILE_ROOM;
    centred_7g(b, b->y + CC7G_TILE_NAME, tile_name(control, font, room), font, room,
               LCD_WHITE);
    centred_7g(b, b->y + CC7G_TILE_VALUE, shuffle ? shuffle_text() : repeat_text(),
               font_small_7g(), room, value_7g(sel));
    if (sel)
    {
        const int y = b->y + (b->h - CLASSIC7G_CHEVRON_H) / 2;
        chevron_7g(b->x + CC7G_TILE_CHEVRON, y, true, LCD_WHITE);
        chevron_7g(b->x + b->w - CC7G_TILE_CHEVRON - CLASSIC7G_CHEVRON_W, y, false,
                   LCD_WHITE);
    }
}

/* how much of a control page 1 draws: its box and all in it, over the
   ground, or over itself (a new selection), or only what its value
   changes, over its box's face */
enum { CONTROL_WHOLE, CONTROL_ANEW, CONTROL_VALUE };

static void control_7g(int control, bool sel, int how)
{
    struct box_7g b;
    box_of_7g(control, &b);
    if (how != CONTROL_VALUE)
        box_draw_7g(&b, sel, how == CONTROL_ANEW ? ground_7g : NULL);
    if (control >= BAR_ROWS)
    {
        if (how == CONTROL_VALUE)
            face_7g(&b, sel, b.y + 1, b.y + b.h - 1);
        tile_7g(&b, control, sel);
        return;
    }
    char buf[24];
    struct bar_7g k;
    bar_of_7g(control, &k, buf, sizeof(buf));
    if (how == CONTROL_VALUE)
    {
        const int top = line_top_7g(&b);
        face_7g(&b, sel, top, top + font_h(font_7g()));
    }
    bar_line_7g(&b, &k, sel);
    bar_track_7g(&b, &k, sel);
    if (how != CONTROL_VALUE)
        bar_signs_7g(&b, &k);
}

static void page1_7g(int sel)
{
    lcd_set_viewport(NULL);
    bar_7g();
    ground_7g(0, CC7G_TOP, LCD_WIDTH, LCD_HEIGHT);
    for (int c = 0; c < C_COUNT; c++)
        control_7g(c, c == sel, CONTROL_WHOLE);
    dots_7g(0);
}

#endif /* CC_7G */

static bool look_7g(void)
{
#ifdef CC_7G
    return global_settings.ui_theme == UI_THEME_CLASSIC;
#else
    return false;
#endif
}

/** page 1's loop **/

enum {
    CC_CLOSE = -1,  /* Menu */
    CC_PAGE1 = -2,
    CC_PAGE2 = -3,
    CC_ROW_MENU = -4,
    CC_AGAIN = -5,
};

/* the click wheel's buttons held, not its turns */
static int buttons_down(void)
{
    return button_status() & ~(BUTTON_SCROLL_BACK | BUTTON_SCROLL_FWD);
}

/* a system event, which closes it and goes on to the screen under it */
static bool system_event(int button)
{
    return button != BUTTON_REDRAW && (button & (SYS_EVENT | BUTTON_MULTIMEDIA));
}

static void click(int button)
{
    keyclick_click(true, button);
}

static int page1_sel;
/* what page 1 shows: its selected control, -1 before it's drawn whole, and
   its values */
static int page1_drawn_sel = -1;
static struct shown page1_drawn;

/* page 1 drawn whole, and shown */
static void page1_draw(const struct geom *g)
{
    /* the values before they're drawn: one changed meanwhile, by another
       thread, is drawn again next */
    shown_now(&page1_drawn);
    if (look_7g())
    {
#ifdef CC_7G
        page1_7g(page1_sel);
#endif
    }
    else
        theme_page1(g, page1_sel);
    page1_drawn_sel = page1_sel;
    lcd_set_viewport(NULL);
    lcd_update();
}

/* a control's new value under the same selection, over its old one (in
   Classic (7G) over its box's face), and only its box, row or tile put on
   the screen, as Now Playing's volume is (skin_update_volume()): a step of
   the wheel costs what it changes */
static void page1_value(const struct geom *g, int control)
{
    struct cc_rect r;
#ifdef CC_7G
    if (look_7g())
    {
        struct box_7g b;
        box_of_7g(control, &b);
        control_7g(control, control == page1_sel, CONTROL_VALUE);
        r = (struct cc_rect){ b.x, b.y, b.w, b.h };
    }
    else
#endif
        theme_control(g, control, page1_sel, &r);
    lcd_set_viewport(NULL);
    lcd_update_rect(place(r.x, r.w), r.y, r.w, r.h);
}

/* page 1 again for a step, a new selection or a change of a value under
   it: under the same selection only the controls whose values changed
   (page1_value()). A new selection: in Classic (7G) its two boxes, the
   values that changed and the title bar whole where its play, pause or
   battery changed, and all of the screen shown; in the other themes all
   of it, its rules too */
static void page1_redraw(const struct geom *g)
{
    const bool own = look_7g();
    if (page1_drawn_sel < 0 || (!own && page1_drawn_sel != page1_sel))
    {
        page1_draw(g);
        return;
    }
    struct shown now;
    shown_now(&now);
    const bool changed[C_COUNT] = {
        [C_VOLUME] = now.volume != page1_drawn.volume
                     || now.percent != page1_drawn.percent
                     || now.limit != page1_drawn.limit,
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
        [C_BRIGHTNESS] = now.brightness != page1_drawn.brightness,
#endif
        [C_SHUFFLE] = now.shuffle != page1_drawn.shuffle,
        [C_REPEAT] = now.repeat != page1_drawn.repeat,
    };
    const int from = page1_drawn_sel;
    const bool bar = now.bar != page1_drawn.bar;
    page1_drawn_sel = page1_sel;
    page1_drawn = now;
#ifdef CC_7G
    if (own && (from != page1_sel || bar))
    {
        lcd_set_viewport(NULL);
        if (from != page1_sel)
        {
            control_7g(from, false, CONTROL_ANEW);
            control_7g(page1_sel, true, CONTROL_ANEW);
        }
        for (int c = 0; c < C_COUNT; c++)
            if (changed[c] && (from == page1_sel
                               || (c != from && c != page1_sel)))
                control_7g(c, c == page1_sel, CONTROL_VALUE);
        if (bar)
            bar_7g();
        lcd_set_viewport(NULL);
        lcd_update();
        return;
    }
#else
    (void)from;
    (void)bar;
#endif
    for (int c = 0; c < C_COUNT; c++)
        if (changed[c])
            page1_value(g, c);
}

static void page1_theme_drawn(unsigned short id, void *data, void *g)
{
    (void)id;
    (void)data;
    page1_draw(g);
}

/* held, the buttons down as it came, their repeats and releases taken
   too; frame, as it opens: its first frame, drawn with the display held,
   taken there to come down over the screen under it, in under. An event,
   or what's next */
static int page1_run(int *held, const fb_data *under, fb_data *frame)
{
    struct viewport vp;
    struct geom g;
    const bool own = look_7g();
    /* the first frame boosted, as the slide after it; braced, as
       cpu_boost() is nothing where the CPU's speed is fixed (the
       simulator's), and the if's body would be empty */
    if (frame)
    {
        cpu_boost(true);
    }
    /* the theme's status line with the title, in the themes that draw it */
    sb_set_persistent_title(str(LANG_CONTROL_CENTER), Icon_NOICON, SCREEN_MAIN);
    viewportmanager_theme_enable(SCREEN_MAIN, !own, &vp);
    geom_get(&g, &vp);
    struct shown was;
    shown_now(&was);
    page1_draw(&g);
    /* the page again over the theme drawn whole, which clears the screen
       under its status line, as a list is (list.c) */
    if (!own)
        add_event_ex(GUI_EVENT_NEED_UI_UPDATE, false, page1_theme_drawn, &g);
    if (frame)
    {
        /* the theme's part of it too, then all of it down over the
           screen under it */
        if (!own)
            send_event(GUI_EVENT_ACTIONUPDATE, NULL);
        cpu_boost(false);
        lcd_set_viewport(NULL);
        memcpy(frame, FBADDR(0, 0), LCD_WIDTH * LCD_HEIGHT * sizeof(fb_data));
        transition_shade(frame, under, true);
    }
    int pressed = 0;
    int ret = CC_CLOSE;
    while (true)
    {
        /* the status line's clock and battery, as get_action() has them */
        if (!own)
            send_event(GUI_EVENT_ACTIONUPDATE, NULL);
#ifdef HAVE_WHEEL_ACCELERATION
        /* the volume's steps as Now Playing's, half as far */
        button_wheel_fine(page1_sel == C_VOLUME);
#endif
        const int button = button_get_w_tmo(HZ / 2);
        modes_follow();
        struct shown now;
        shown_now(&now);
        if (memcmp(&now, &was, sizeof(now)))
        {
            was = now;
            page1_redraw(&g);
        }
        if (button == BUTTON_NONE)
            continue;
        if (button == BUTTON_REDRAW)
        {
            page1_draw(&g);
            continue;
        }
        if (system_event(button))
        {
            ret = button;
            break;
        }
        const int keys = button & ~(BUTTON_REL | BUTTON_REPEAT);
        if (keys & (BUTTON_SCROLL_BACK | BUTTON_SCROLL_FWD))
        {
            const unsigned int data = button_get_data();
            int steps = wheel_event_steps(data);
            /* the volume's as Now Playing takes them, six at most; the
               others a value a step */
            if (page1_sel == C_VOLUME)
                steps = MIN(steps, 6);
            if (step(page1_sel, keys & BUTTON_SCROLL_FWD ? steps : -steps))
            {
                click(button);
                shown_now(&was);
                const unsigned long since = health_usec();
                page1_redraw(&g);
                health_step_time(own ? "Control Center's steps drawn, Classic (7G)"
                                     : "Control Center's steps drawn", since);
            }
            continue;
        }
#if defined(BUTTON_RC_VOL_UP) && defined(BUTTON_RC_VOL_DOWN)
        if ((keys == BUTTON_RC_VOL_UP || keys == BUTTON_RC_VOL_DOWN)
            && !(button & BUTTON_REL))
        {
            step(C_VOLUME, keys == BUTTON_RC_VOL_UP ? 2 : -2);
            shown_now(&was);
            page1_redraw(&g);
            continue;
        }
#endif
        if (button & BUTTON_REPEAT)
        {
            /* Menu held, as a list's: out */
            if (keys == BUTTON_MENU && !(*held & BUTTON_MENU))
                break;
            continue;
        }
        if (!(button & BUTTON_REL))
        {
            pressed |= keys;
            continue;
        }
        /* a release: of a press of its own; one held as it came lets go */
        if (*held & keys)
        {
            *held &= ~keys;
            continue;
        }
        if (!(pressed & keys))
            continue;
        pressed &= ~keys;
        click(keys);
        if (keys == BUTTON_SELECT)
        {
            page1_sel = (page1_sel + 1) % C_COUNT;
            page1_redraw(&g);
        }
        else if (keys == BUTTON_MENU)
            break;
        else if (keys == (lang_is_rtl() ? BUTTON_LEFT : BUTTON_RIGHT))
        {
            ret = CC_PAGE2;
            break;
        }
        else if (keys == BUTTON_PLAY)
        {
            if (audio_status() & AUDIO_STATUS_PAUSE)
                audio_resume();
            else if (audio_status() & AUDIO_STATUS_PLAY)
                audio_pause();
        }
    }
    if (!own)
        remove_event_ex(GUI_EVENT_NEED_UI_UPDATE, page1_theme_drawn, &g);
    viewportmanager_theme_undo(SCREEN_MAIN, false);
    return ret;
}

/** page 2 **/

static int p2_exit;
static int p2_event;
static int p2_row;          /* the row whose menu held Select asked for */
static int p2_moving = -1;  /* the row being moved, its index in rows[] */
static int p2_moved_from;   /* where it was, in */
static const struct menu_item_ex *p2_was[CC_ROWS + 1]; /* the order before it */
static struct geom p2_geom;
/* page 2's do_menu() list, its folders' too, while it's open */
static struct gui_synclist *p2_list;

static int p2_callback(int action, const struct menu_item_ex *this_item,
                       struct gui_synclist *list);
static struct menu_callback_with_desc p2_desc = { p2_callback, NULL, Icon_NOICON };
static struct menu_item_ex p2_menu = {
    MT_MENU | MENU_HAS_DESC, { .submenus = rows }, { .callback_and_desc = &p2_desc }
};

/* Add Setting…, the last row, after the sixteen at most: the picker */
static int p2_add_open(void);
static const struct menu_callback_with_desc p2_add_desc = {
    NULL, ID2P(LANG_CONTROL_CENTER_ADD), Icon_NOICON
};
static const struct menu_func p2_add_func = { p2_add_open };
static const struct menu_item_ex p2_add = {
    MT_FUNCTION_CALL | MENU_HAS_DESC | MENU_FUNC_CHECK_RETVAL,
    { .function = &p2_add_func }, { .callback_and_desc = &p2_add_desc }
};

/* the rows and Add Setting… after them, as the list is made of them */
static void p2_rows_set(void)
{
    rows[row_count] = &p2_add;
    p2_menu.flags = MT_MENU | MENU_HAS_DESC | MENU_ITEM_COUNT((row_count + 1));
}

bool control_center_menu(const struct menu_item_ex *menu)
{
    return menu == &p2_menu;
}

bool control_center_shows(void)
{
    return showing;
}

int control_center_list_band(const struct gui_synclist *list)
{
    return showing && list == p2_list && list->data == &p2_menu ? p2_geom.dots_h : 0;
}

void control_center_draw_band(const struct viewport *band)
{
    struct viewport *last = lcd_set_viewport(NULL);
    theme_dots(band->y, band->height, 1);
    lcd_set_viewport(last);
}

/* the visible rows' positions in rows[]: those whose callback doesn't hide
   them, as init_menu_lists() asks (Cover Colours in a theme without it) */
static bool row_shown(const struct menu_item_ex *item)
{
    menu_callback_type cb = (item->flags & (MENU_HAS_DESC | MENU_DYNAMIC_DESC))
                            ? item->callback_and_desc->menu_callback
                            : item->menu_callback;
    return !cb || cb(ACTION_REQUEST_MENUITEM, item, NULL) != ACTION_EXIT_MENUITEM;
}

/* the shown row after (dir 1) or before (-1) the one at index in rows[],
   -1 for none */
static int shown_next(int index, int dir)
{
    for (int i = index + dir; i >= 0 && i < row_count; i += dir)
        if (row_shown(rows[i]))
            return i;
    return -1;
}

static int p2_callback(int action, const struct menu_item_ex *this_item,
                       struct gui_synclist *list)
{
    (void)this_item;
    if (!list)
        return action;
    if (action == ACTION_ENTER_MENUITEM)
    {
        p2_list = list;
        return action;
    }
    const int sel = list->nb_items ? menu_selected_row(list) : -1;
    if (p2_moving >= 0)
    {
        const int m = p2_moving;
        int to = -1;
        switch (action)
        {
            case ACTION_STD_NEXT: case ACTION_STD_NEXTREPEAT:
                to = shown_next(m, 1);
                break;
            case ACTION_STD_PREV: case ACTION_STD_PREVREPEAT:
                to = shown_next(m, -1);
                break;
            /* not ACTION_REDRAW: do_menu() would then do the button too,
               the selection a row on, or the row opened */
            case ACTION_STD_OK:
                p2_moving = -1;
                rows_changed();
                return ACTION_NONE;
            case ACTION_STD_CANCEL:
                /* back where it was */
                memcpy(rows, p2_was, sizeof(rows));
                p2_moving = -1;
                p2_exit = CC_AGAIN;
                p2_row = p2_moved_from;
                return ACTION_STD_CANCEL;
            default:
                if (system_event(action))
                {
                    p2_moving = -1;
                    rows_changed();
                    break;
                }
                return action;
        }
        if (p2_moving < 0)
            goto events;
        if (to >= 0)
        {
            const struct menu_item_ex *t = rows[m];
            rows[m] = rows[to];
            rows[to] = t;
            p2_moving = to;
            const int pos = gui_synclist_get_sel_pos(list)
                            + (to > m ? 1 : -1);
            gui_synclist_select_item(list, pos);
            gui_synclist_draw(list);
        }
        return ACTION_NONE;
    }
events:
    if (action != ACTION_REDRAW && system_event(action))
    {
        p2_event = action;
        p2_exit = CC_CLOSE;
        return ACTION_STD_CANCEL;
    }
    switch (action)
    {
        case ACTION_LIST_SKIPPREV:
        case ACTION_LIST_SKIPNEXT:
            if (action == (lang_is_rtl() ? ACTION_LIST_SKIPNEXT : ACTION_LIST_SKIPPREV))
            {
                p2_exit = CC_PAGE1;
                return ACTION_STD_CANCEL;
            }
            return ACTION_NONE;
        case ACTION_STD_OK:
            return sel >= 0 ? action : ACTION_NONE;
        case ACTION_STD_CONTEXT:
            /* none for Add Setting… */
            if (sel < 0 || sel >= row_count)
                return ACTION_NONE;
            p2_exit = CC_ROW_MENU;
            p2_row = sel;
            return ACTION_STD_CANCEL;
        /* Play held, which goes to Now Playing from a menu: not from here */
        case ACTION_TREE_STOP:
        case ACTION_TREE_WPS:
            return ACTION_NONE;
        case ACTION_STD_CANCEL:
            if (!p2_exit)
                p2_exit = CC_CLOSE;
            break;
    }
    return action;
}

/* a row's name, as Settings shows it, for its menu's title */
static const char *row_name(const struct menu_item_ex *item, char *buf, size_t size)
{
    const int type = item->flags & MENU_TYPE_MASK;
    buf[0] = '\0';
    if ((item->flags & MENU_DYNAMIC_DESC) && type != MT_SETTING_W_TEXT)
    {
        const char *n = item->menu_get_name_and_icon->list_get_name(-1,
            item->menu_get_name_and_icon->list_get_name_data, buf, size);
        if (n && n != buf)
            snprintf(buf, size, "%s", P2STR((const unsigned char *)n));
    }
    else if (type == MT_SETTING || type == MT_SETTING_W_TEXT)
    {
        if (type == MT_SETTING_W_TEXT)
            snprintf(buf, size, "%s", P2STR(item->callback_and_desc->desc));
        else
        {
            const struct settings_list *s = find_setting(item->variable);
            if (s && s->lang_id >= 0)
                snprintf(buf, size, "%s", str(s->lang_id));
        }
    }
    else if (item->flags & MENU_HAS_DESC)
        snprintf(buf, size, "%s", P2STR(item->callback_and_desc->desc));
    char *tab = strchr(buf, '\t');
    if (tab)
        *tab = '\0';
    return buf;
}

/* a menu of strings under a row's name, as a held Select's: what's chosen,
   or GO_TO_PREVIOUS */
static int strings_menu(const struct menu_item_ex *row, const char **strings, int n)
{
    static char name[64];
    row_name(row, name, sizeof(name));
    static struct menu_callback_with_desc desc;
    desc.menu_callback = onplay_cancel_callback;
    desc.desc = (unsigned char *)name;
    desc.icon_id = Icon_NOICON;
    static struct menu_item_ex m;
    m.flags = MT_RETURN_ID | MENU_HAS_DESC | MENU_ITEM_COUNT(n);
    m.strings = strings;
    m.callback_and_desc = &desc;
    return do_menu(&m, NULL, NULL, false);
}

/* page 2's list, the theme's as its Settings' lists are, in Classic (7G)
   too: under its title, the dots in the band under its rows where a list
   has its hints */
static int page2_run(int *selected)
{
    /* the keys that came here let go first: the list acts on releases */
    while (buttons_down())
    {
        const int button = button_get_w_tmo(HZ / 10);
        if (system_event(button))
            return button;
    }
    struct viewport vp;
    viewportmanager_theme_enable(SCREEN_MAIN, true, &vp);
    geom_get(&p2_geom, &vp);
    viewportmanager_theme_undo(SCREEN_MAIN, false);
    p2_desc.desc = ID2P(LANG_CONTROL_CENTER);
    p2_rows_set();
    p2_exit = 0;
    p2_event = 0;
    const int r = do_menu(&p2_menu, selected, NULL, false);
    /* the list gone: another made where it was isn't it */
    p2_list = NULL;
    if (r == MENU_ATTACHED_USB)
        return SYS_USB_CONNECTED;
    if (p2_event)
        return p2_event;
    if (r == GO_TO_PREVIOUS_MUSIC || r == GO_TO_WPS)
        return ACTION_TREE_WPS;
    return p2_exit ? p2_exit : CC_CLOSE;
}

/* held Select's on a row of page 2: Remove, Move, Cancel, as Up Next's */
static int row_menu(int index)
{
    static const char *strings[3];
    strings[0] = (const char *)ID2P(LANG_REMOVE);
    strings[1] = (const char *)ID2P(LANG_MOVE);
    strings[2] = (const char *)ID2P(LANG_CANCEL_0);
    const int r = strings_menu(rows[index], strings, 3);
    if (r == MENU_ATTACHED_USB)
        return SYS_USB_CONNECTED;
    if (r == 0)
    {
        for (int i = index; i + 1 < row_count; i++)
            rows[i] = rows[i + 1];
        row_count--;
        rows_changed();
    }
    else if (r == 1)
    {
        memcpy(p2_was, rows, sizeof(rows));
        p2_moving = p2_moved_from = index;
    }
    return 0;
}

/** Add Setting…'s picker **/

/* Settings' own rows as Settings has them, those that can come to page 2
   and the folders that have one, a folder opening into its own: Select on
   a row puts it on page 2 or takes it off, a check at its end while it's
   there. A folder that can come has This Folder first, for itself; one
   that can't, as Appearance with the theme in it, only its rows. The rows
   are in the levels' arrays below, static: the Control Center opens while
   the music plays, and nothing is allocated for it. Every level's row of
   a kind is one item, the level's; which row Select was on its callback
   keeps */

/* Settings, Appearance, Theme in it: as deep as one goes with a row for it */
#define PICK_LEVELS 4
/* a level's rows at most, its groups' names among them: Settings has 26 */
#define PICK_ROWS 40

struct pick_level {
    /* the row of Settings it opened from; NULL for Settings itself */
    const struct menu_item_ex *folder;
    /* each row's row of Settings: the folder's own for This Folder */
    const struct menu_item_ex *from[PICK_ROWS];
    /* do_menu()'s: a group's name Settings' own, else toggle or open */
    const struct menu_item_ex *items[PICK_ROWS];
    int count;
    struct menu_item_ex menu, toggle, open;
    struct menu_get_name_and_icon name;
};
static struct pick_level pick[PICK_LEVELS];
/* the level and its row Select was pressed on */
static int pick_at, pick_row;
/* page 2's rows changed in it */
static bool picked;

/* Add Setting… without its dots, and a space before them, for the
   picker's title */
static char *pick_title(char *buf, size_t size)
{
    strlcpy(buf, str(LANG_CONTROL_CENTER_ADD), size);
    size_t len = strlen(buf);
    if (len >= 3 && (!strcmp(buf + len - 3, "\xe2\x80\xa6")
                     || !strcmp(buf + len - 3, "...")))
        buf[len -= 3] = '\0';
    while (len > 0 && buf[len - 1] == ' ')
        buf[--len] = '\0';
    return buf;
}

static char *pick_name(int i, void *data, char *buf, size_t size)
{
    const struct pick_level *level = data;
    if (i < 0)
    {
        if (!level->folder)
            return pick_title(buf, size);
        row_name(level->folder, buf, size);
        return buf;
    }
    if (i >= level->count)
        return "";
    const struct menu_item_ex *from = level->from[i];
    char name[64];
    if (from == level->folder)
        strlcpy(name, str(LANG_CONTROL_CENTER_THIS_FOLDER), sizeof(name));
    else
        row_name(from, name, sizeof(name));
    if (level->items[i] == &level->toggle && row_index(from) >= 0)
        snprintf(buf, size, "%s\t%c", name, MENU_CHECK);
    else
        strlcpy(buf, name, size);
    return buf;
}

static int pick_callback(int action, const struct menu_item_ex *this_item,
                         struct gui_synclist *list)
{
    (void)this_item;
    /* Play held, as on page 2 */
    if (action == ACTION_TREE_STOP || action == ACTION_TREE_WPS)
        return ACTION_NONE;
    if (action == ACTION_ENTER_MENUITEM && list)
    {
        for (int k = 0; k < PICK_LEVELS; k++)
            if (list->data == &pick[k].menu)
            {
                pick_at = k;
                pick_row = menu_selected_row(list);
            }
    }
    return action;
}

/* a folder with a row for page 2, its own or in a folder of its */
static bool pick_has(const struct menu_item_ex *menu, int depth)
{
    const int count = MENU_GET_COUNT(menu->flags);
    for (int i = 0; i < count; i++)
    {
        const struct menu_item_ex *item = menu->submenus[i];
        if (!row_shown(item))
            continue;
        if (row_addable(item))
            return true;
        const struct menu_item_ex *sub = folder_rows(item);
        if (sub && depth + 1 < PICK_LEVELS && pick_has(sub, depth + 1))
            return true;
    }
    return false;
}

static void pick_add(struct pick_level *level, const struct menu_item_ex *from,
                     const struct menu_item_ex *item)
{
    if (level->count >= PICK_ROWS)
        return;
    level->from[level->count] = from;
    level->items[level->count] = item;
    level->count++;
}

static int pick_toggle(void);
static int pick_open(void);
static const struct menu_func pick_toggle_func = { pick_toggle };
static const struct menu_func pick_open_func = { pick_open };

/* level k's rows, of folder (NULL: Settings) */
static void pick_fill(int k, const struct menu_item_ex *folder)
{
    struct pick_level *level = &pick[k];
    const struct menu_item_ex *menu = folder ? folder_rows(folder) : &main_menu_;
    level->folder = folder;
    level->count = 0;
    level->name.menu_callback = pick_callback;
    level->name.list_get_name = pick_name;
    level->name.list_speak_item = NULL;
    level->name.list_get_name_data = level;
    level->name.icon_id = Icon_NOICON;
    /* a row that changes here, opening nothing: no chevron (menu.c) */
    level->toggle.flags = MT_FUNCTION_CALL | MENU_DYNAMIC_DESC | MENU_EXITAFTERTHISMENU;
    level->toggle.function = &pick_toggle_func;
    level->toggle.menu_get_name_and_icon = &level->name;
    level->open.flags = MT_FUNCTION_CALL | MENU_DYNAMIC_DESC | MENU_FUNC_CHECK_RETVAL;
    level->open.function = &pick_open_func;
    level->open.menu_get_name_and_icon = &level->name;
    if (folder && row_addable(folder))
        pick_add(level, folder, &level->toggle);
    /* a group's name, Settings' own, left out with no row under it */
    int group = -1;
    const int count = MENU_GET_COUNT(menu->flags);
    for (int i = 0; i < count; i++)
    {
        const struct menu_item_ex *item = menu->submenus[i];
        if (!row_shown(item))
            continue;
        if ((item->flags & MENU_TYPE_MASK) == MT_GROUP)
        {
            if (group >= 0 && group == level->count - 1)
                level->count--;
            group = level->count;
            pick_add(level, item, item);
            continue;
        }
        const struct menu_item_ex *sub = folder_rows(item);
        if (sub && k + 1 < PICK_LEVELS
            && (row_addable(item) || pick_has(sub, k + 1)))
            pick_add(level, item, &level->open);
        else if (!sub && row_addable(item))
            pick_add(level, item, &level->toggle);
    }
    if (group >= 0 && group == level->count - 1)
        level->count--;
    level->menu.flags = MT_MENU | MENU_DYNAMIC_DESC | MENU_ITEM_COUNT(level->count);
    level->menu.submenus = level->items;
    level->menu.menu_get_name_and_icon = &level->name;
}

/* Menu held in the list: out of all its levels, and page 2, as from a
   folder of page 2 */
static bool pick_root;

/* level k open, of folder, without a slide, as page 2's folders open inside
   the Control Center (transition_begin()); Now Playing or a USB connection
   asked for in it, out of them all, and Menu held as open_rows() has it */
static int pick_run(int k, const struct menu_item_ex *folder)
{
    pick_fill(k, folder);
    const int r = do_menu(&pick[k].menu, NULL, NULL, false);
    if (r == GO_TO_ROOT)
    {
        pick_root = true;
        menu_request_root();
    }
    return r == GO_TO_PREVIOUS_MUSIC || r == MENU_ATTACHED_USB ? r : 0;
}

static int pick_open(void)
{
    const struct pick_level *level = &pick[pick_at];
    if (pick_at + 1 >= PICK_LEVELS || pick_row < 0 || pick_row >= level->count)
        return 0;
    return pick_run(pick_at + 1, level->from[pick_row]);
}

/* the row on page 2, at its end, or off it; full, as Settings' held Select
   says it is */
static int pick_toggle(void)
{
    const struct pick_level *level = &pick[pick_at];
    if (pick_row < 0 || pick_row >= level->count)
        return 0;
    const struct menu_item_ex *item = level->from[pick_row];
    const int at = row_index(item);
    if (at >= 0)
    {
        for (int i = at; i + 1 < row_count; i++)
            rows[i] = rows[i + 1];
        row_count--;
    }
    else if (row_count >= CC_ROWS)
    {
        splashf(HZ * 2, "%s", str(LANG_CONTROL_CENTER_FULL));
        return 0;
    }
    else
        rows[row_count++] = item;
    rows_changed();
    picked = true;
    return 0;
}

/* Add Setting…: back on page 2 on it, where the rows added are just over
   it; page 2 made again for that (CC_AGAIN), whose rows changed. Menu held
   in it closes the Control Center, the rows as they were left */
static int p2_add_open(void)
{
    picked = false;
    pick_root = false;
    const int r = pick_run(0, NULL);
    p2_rows_set();
    if (r)
        return r;
    if (!picked || pick_root)
        return 0;
    p2_exit = CC_AGAIN;
    p2_row = row_count;
    return MENU_SELECTED_EXIT;
}

/** Settings' held Select **/

bool control_center_settings_context(const struct menu_item_ex *item)
{
    if (!item || showing)
        return false;
    if (!row_addable(item))
    {
        /* a setting kept out (key_kept_out()): that it can't come, at once */
        const struct settings_list *s = row_setting(item);
        if (s && key_kept_out(s->cfg_name))
        {
            splashf(HZ * 2, "%s", str(LANG_CONTROL_CENTER_KEPT_OUT));
            return true;
        }
        /* a folder with one in it: which */
        const struct menu_item_ex *sub = folder_rows(item);
        const struct menu_item_ex *out = sub && !setting_key(item)
                                         ? kept_out_in(sub, 1) : NULL;
        if (!out)
            return false;
        char name[64];
        splashf(HZ * 2, str(LANG_CONTROL_CENTER_HOLDS),
                row_name(out, name, sizeof(name)));
        return true;
    }
    const int at = row_index(item);
    /* page 2 full: said, as Smart Mixes says it is */
    if (at < 0 && row_count >= CC_ROWS)
    {
        splashf(HZ * 2, "%s", str(LANG_CONTROL_CENTER_FULL));
        return true;
    }
    static const char *strings[2];
    /* ID2P() doesn't bracket its argument */
    const int id = at >= 0 ? LANG_REMOVE_FROM_CONTROL_CENTER
                           : LANG_ADD_TO_CONTROL_CENTER;
    strings[0] = (const char *)ID2P(id);
    strings[1] = (const char *)ID2P(LANG_CANCEL_0);
    if (strings_menu(item, strings, 2) != 0)
        return true;
    if (at >= 0)
    {
        for (int i = at; i + 1 < row_count; i++)
            rows[i] = rows[i + 1];
        row_count--;
    }
    else
        rows[row_count++] = item;
    rows_changed();
    return true;
}

/** the whole **/

/* a setting changed on page 2 over a browser's list: loaded again as it
   closes (tree.c); over the main menu, its rows made again (menu.c) */
static bool list_stale, main_menu_stale;

bool control_center_settings_changed(void)
{
    const bool was = list_stale;
    list_stale = false;
    return was;
}

bool control_center_main_menu_changed(void)
{
    const bool was = main_menu_stale;
    main_menu_stale = false;
    return was;
}

int control_center_run(int held, int context)
{
    fb_data *spare;
    fb_data *keep = transition_lend(&spare);
    if (!keep)
        return ACTION_NONE;
    showing = true;
#ifdef HAVE_WHEEL_POSITION
    /* its lists and page 1 go by the wheel's events, which the screen under
       it may have off, reading the wheel itself (Cover Flow's covers) */
    const bool wheel_events = wheel_sends_events();
    wheel_send_events(true);
#endif
    viewport_set_fullscreen(&cv, SCREEN_MAIN);
    /* place() mirrors in a language written from the right: the viewport
       doesn't again */
    cv.flags &= ~VP_FLAG_ALIGNMENT_MASK;
    /* a list's rule for its clicks, set for the list's own wheel, isn't
       the Control Center's */
    keyclick_set_callback(NULL, NULL);
    if (held)
        click(held);
    /* the pane's cover, a frame on its way to the display from the COP */
    menu_cover_wait();
    struct viewport *last_vp = lcd_set_viewport(NULL);
    memcpy(keep, FBADDR(0, 0), LCD_WIDTH * LCD_HEIGHT * sizeof(fb_data));
    /* the display as it is while the first frame is drawn, which then
       comes down over it from the top (page1_run()), where there's the
       memory for it */
    bool opening = spare != NULL;
    if (opening)
        transition_shade_hold();
    /* the whole screen's viewport as the screen under it left it, which the
       drawing here changes (classic7g_settings_bar()'s font): a plugin draws
       on in it, as Cover Flow its caption */
    const int vp_font = lcd_getfont(), vp_mode = lcd_get_drawmode();
    const unsigned vp_fg = lcd_get_foreground(), vp_bg = lcd_get_background();
    fb_data *const backdrop = lcd_get_backdrop();
    const unsigned int theme = night_mode_theme_serial();
    const unsigned int sessions = usb_session_count();
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
    const int brightness = global_settings.brightness;
#endif
    /* the title and its icon as they were */
    static char title[80];
    const char *const title_now = sb_get_title(SCREEN_MAIN);
    const bool title_persistent = sb_get_persistent_title(SCREEN_MAIN) != NULL;
    const int icon = sb_get_icon(SCREEN_MAIN) - 2;
    if (title_persistent)
        strlcpy(title, title_now, sizeof(title));
    /* a theme changed in it as on the screen under it, where that can: else
       once that screen, or another that can, shows. Its colours change at
       once anywhere (night_mode_colours_changed()) */
    const bool theme_waits = plugin_is_running()
                             || !night_mode_theme_can_change(context);
    night_mode_hold_theme(theme_waits);
    sb_skin_keep_info_vp();
    /* the screen under it on its own: its scrolling lines and the pane's
       cover stopped, as for a plugin's screen; its list, which the theme
       drawn whole would draw again, title and all, left alone */
    viewportmanager_theme_enable(SCREEN_MAIN, false, NULL);
    gui_synclist_skin_redraw_off();
    const bool was_wide = menu_wide();
    menu_set_wide_later(true);
    menu_state_save();

    int ret = ACTION_REDRAW;
    int page = 1, sel2 = 0;
    bool p2_changed = false;
    modes_open();
    page1_sel = C_VOLUME;
    p2_moving = -1;
    while (true)
    {
        if (page == 1)
        {
            /* the first frame down over the screen under it as it opens */
            const int r = page1_run(&held, keep, opening ? spare : NULL);
            opening = false;
            if (r == CC_PAGE2)
            {
                page = 2;
                continue;
            }
            if (r != CC_CLOSE)
                ret = r;
            break;
        }
        modes_page2(true, false);
        /* what page 2 changed, not page 1's Repeat set as it opened */
        const uint32_t crc = settings_crc();
        const unsigned int p2_sessions = usb_session_count();
        const int r = page2_run(&sel2);
        p2_changed |= settings_crc() != crc;
        modes_page2(false, usb_session_count() == p2_sessions);
        if (r == CC_PAGE1)
        {
            page = 1;
            continue;
        }
        if (r == CC_ROW_MENU)
        {
            const int m = row_menu(p2_row);
            if (m)
            {
                ret = m;
                break;
            }
            sel2 = MAX(MIN(p2_row, row_count - 1), 0);
            continue;
        }
        if (r == CC_AGAIN)
        {
            sel2 = p2_row;
            continue;
        }
        if (r != CC_CLOSE)
            ret = r;
        break;
    }
    p2_moving = -1;

    /* the theme or its colours changed meanwhile: the screen under it drawn
       anew in them where it draws itself again (night_mode_theme_can_change()),
       else given back as it was, and the theme's part of it drawn again */
    const bool changed = night_mode_theme_serial() != theme;
    const bool as_it_was = !changed || theme_waits;
    /* closed by its own keys, not for an event or for Now Playing: the
       frame shown goes back up off the screen under it, taken into the
       second, or into the first where that screen draws itself again; the
       display held while that screen is given back */
    const bool slide = spare && ret == ACTION_REDRAW
                       && usb_session_count() == sessions;
    if (slide)
    {
        lcd_set_viewport(NULL);
        memcpy(as_it_was ? spare : keep, FBADDR(0, 0),
               LCD_WIDTH * LCD_HEIGHT * sizeof(fb_data));
        transition_shade_hold();
    }
    menu_state_restore();
    if (!was_wide)
        menu_set_wide_later(false);
    /* the lists' viewport beside the pane, Music's or the main menu's, which
       the theme drawn in the whole width meanwhile chose otherwise: else the
       list under it, drawn next, took the whole width, and the pane drawn
       over its end then, without its title */
    if (as_it_was)
        sb_skin_restore_info_vp();
    viewportmanager_theme_undo(SCREEN_MAIN, false);
    /* the screen under it as it was, or else drawn in the new theme by its
       own redraw */
    lcd_set_viewport(NULL);
    if (as_it_was)
    {
        memcpy(FBADDR(0, 0), keep, LCD_WIDTH * LCD_HEIGHT * sizeof(fb_data));
        lcd_set_backdrop(backdrop);
    }
    if (changed && viewportmanager_theme_enabled(SCREEN_MAIN))
    {
        /* given back in colours changed meanwhile: round its lists in them
           (toggle_theme()), as a change of them elsewhere does
           (ui_theme_set_colour()), and its list drawn again whole */
        if (as_it_was)
            viewportmanager_theme_changed(THEME_STATUSBAR);
        /* the lists' viewport as the theme chooses it now, before the screen
           under it draws itself in it, and the theme's own parts that the
           screen doesn't draw again (the rule under the bar over a list in
           the whole width): the theme drawn so at once (as photos.rock
           does), twice. The first drawing's change of the viewport turns the
           theme off and on inside it (sb_skin_get_info_vp()), which stops the
           pane's slideshow it has just placed; the second places it again,
           for good */
        menu_set_wide(was_wide);
        menu_set_wide(was_wide);
    }
    lcd_set_viewport(NULL);
    if (as_it_was)
    {
        lcd_setfont(vp_font);
        lcd_set_drawmode(vp_mode);
        lcd_set_foreground(vp_fg);
        lcd_set_background(vp_bg);
    }
    lcd_update();
    if (slide && as_it_was)
    {
        /* that screen as given back, from under the frame going up */
        memcpy(keep, FBADDR(0, 0), LCD_WIDTH * LCD_HEIGHT * sizeof(fb_data));
        transition_shade(spare, keep, false);
    }
    if (title_persistent)
        sb_set_persistent_title(title, icon, SCREEN_MAIN);
    else
        sb_set_title_text(title_now, icon, SCREEN_MAIN);
    lcd_set_viewport(last_vp);
    /* or from the screen drawn next, as it draws itself again */
    if (slide && !as_it_was)
        transition_give_back_shade();
    else
        transition_give_back();
    night_mode_hold_theme(false);
    showing = false;
#ifdef HAVE_BACKLIGHT_BRIGHTNESS
    /* as the Brightness slider saves it */
    if (global_settings.brightness != brightness)
        settings_save();
#endif
    /* the list under it, as Covers in Lists changes its rows; kept until
       tree.c takes it */
    const int activity = get_current_activity();
    list_stale |= p2_changed && (activity == ACTIVITY_DATABASEBROWSER
                                 || activity == ACTIVITY_FILEBROWSER
                                 || activity == ACTIVITY_PLAYLISTBROWSER);
    main_menu_stale |= p2_changed && activity == ACTIVITY_MAINMENU;

    /* a USB connection's screen on page 2 (a row's own, or its list's): the
       screen under it leaves as after one of its own */
    if (usb_session_count() != sessions)
    {
        usb_session_handled_inside();
        ret = SYS_USB_CONNECTED;
    }
#ifdef HAVE_WHEEL_POSITION
    /* the events as the screen under it had them, before the turns that
       came as it closed are dropped below */
    wheel_send_events(wheel_events);
#endif
    /* the buttons still down let go before anything else is read: their
       repeats and releases go nowhere */
    while (!system_event(ret) && (buttons_down() || !button_queue_empty()))
    {
        const int button = buttons_down() ? button_get_w_tmo(HZ / 10)
                                          : button_get(false);
        if (system_event(button))
            ret = button;
    }
    /* page 1's Shuffle and Repeat done to the list playing, on every way
       out: after the screen under it is given back, its slide shown, so
       that a reorder's writing doesn't hold the frames up (where that
       screen draws itself again in a new theme, before its slide); and
       after the buttons that closed it are let go, so that a button pressed
       while a reorder writes comes to that screen, not to the loop above */
    modes_apply();
    return ret;
}

#endif /* HAVE_CONTROL_CENTER */
