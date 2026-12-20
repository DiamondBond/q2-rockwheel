/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 Daniel Stenberg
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
#ifndef _TREE_H_
#define _TREE_H_

#include <stdbool.h>
#include <applimits.h>
#include <file.h>
#include "config.h"
#include "icon.h"

/* keep this struct compatible (total size and name member)
 * with struct tagtree_entry (tagtree.h) */
struct entry {
    char *name;
    int attr; /* FAT attributes + file type flags */
    unsigned time_write; /* Last write time */
    #ifdef HAVE_TAGCACHE
    int customaction; /* db use */
    char* album_name; /* db use */
    #endif
};

#define BROWSE_SELECTONLY       0x0001  /* exit on selecting a file */
#define BROWSE_NO_CONTEXT_MENU  0x0002  /* disable context menu */
#define BROWSE_RUNFILE          0x0004  /* do ft_open() on the file instead of browsing */
#define BROWSE_DIRFILTER        0x0080  /* override global_settings.dirfilter with browse_context.dirfilter */
#define BROWSE_SELECTED         0x0100  /* this bit is set if user selected item */
#define BROWSE_ON_THE_GO        0x0200  /* the playlists' catalogue, viewed: On-The-Go
                                           last at its top, selected as its file */
#define BROWSE_PICK_FOLDER      0x0400  /* a folder of the catalogue picked, by its
                                           first row, Move Here */
#define BROWSE_PICK_PLAYLIST    0x0800  /* a playlist of the catalogue made on the
                                           iPod picked, or a new one */
#define BROWSE_PICK_PLACE       0x1000  /* a folder of Unsynced picked for
                                           something new, by its Create Here;
                                           ".." above it below the top */

/* A playlist of the catalogue without songs, as one just made on the iPod,
   in its entry's attributes: no chevron, and nothing to open. The volume's
   label's bit, which no file of a list has. */
#define ENTRY_EMPTY_PLAYLIST    ATTR_VOLUME_ID
/* One of Finder's smart playlists, as the import's list marks it, which the
   catalogue lists first: a bit past the attributes' and the file types' */
#define ENTRY_SMART_PLAYLIST    0x10000


struct tree_context;

struct tree_cache {
    /* A big buffer with plenty of entry structs, contains all files and dirs
     * in the current dir (with filters applied)
     * Note that they're buflib-allocated and can therefore possibly move
     * They need to be locked if used around yielding functions */
    int     entries_handle;         /* handle to the entry cache */
    int     name_buffer_handle;     /* handle to the name cache */
    int     max_entries;            /* Max entries in the cache */
    int     name_buffer_size;       /* in bytes */
};

struct browse_context {
    int dirfilter;
    unsigned flags;             /* ored BROWSE_* */
    bool (*callback_show_item)(char *name, int attr, struct tree_context *tc);
                                /* callback function to determine to show/hide
                                   the item for custom browser */
    char *title;                /* title of the browser. if set to NULL,
                                   directory name is used. */
    enum themable_icons icon;   /* title icon */
    const char *root;           /* full path of start directory */
    const char *selected;       /* name of selected file in the root */
    char *buf;                  /* buffer to store selected file */
    size_t bufsize;             /* size of the buffer */
};

/* browser context for file or db */
struct tree_context {
    /* The directory we are browsing */
    char currdir[MAX_PATH];
    /* the number of directories we have crossed from / */
    int dirlevel;
    /* The currently selected file/id3dbitem index (old dircursor+dirfile) */
    int selected_item;
    /* The selected item in each directory crossed
     * (used when we want to return back to a previouws directory)*/
    int selected_item_history[MAX_DIR_LEVELS];

    int *dirfilter; /* file use */
    int filesindir; /* The number of files in the dircache */
    int dirsindir; /* file use */
    int dirlength; /* total number of entries in dir, incl. those not loaded */
#ifdef HAVE_TAGCACHE
    int currtable; /* db use */
    int currextra; /* db use */
    int special_entry_count; /* db use */
#endif
    int sort_dir; /* directory sort order */
    int out_of_tree; /* shortcut from elsewhere */
    struct tree_cache cache;
    bool dirfull;
    bool is_browsing; /* valid browse context? */

    struct browse_context *browse;
};

/*
 * Call one of the two below after yields since the entrys may move inbetween */
struct entry* tree_get_entries(struct tree_context *t);
/* returns NULL on invalid index */
struct entry* tree_get_entry_at(struct tree_context *t, int index);

void tree_mem_init(void) INIT_ATTR;
/* The lists' room: its bytes; and made for rows and names_size, as the
   library's rooms are planned again (tagcache_rooms_plan()), no list kept,
   or as much as there is memory for. False in a browser, nothing changed */
size_t tree_room_bytes(void);
bool tree_room_resize(int rows, int names_size);
void tree_init(void) INIT_ATTR;
char* get_current_file(char* buffer, size_t buffer_len);
void set_dirfilter(int l_dirfilter);
void set_current_file(const char *path);
/* the cursor on this file or folder of the folder viewed, as the list is
   loaded again after it was made or renamed */
void tree_select_after_reload(const char *path);
/* Sort By in the menu a held Select opens on a row of a list with an order
   to choose, Music's or Playlists': the setting of the list's order while
   that menu is open, NULL otherwise; its value's name; and one chosen, the
   list loaded again in it with the row selected kept */
int *tree_sort_setting(void);
const char *tree_sort_value(void);
void tree_sort_chosen(int value);
/* Playlists' callback_show_item: at the catalogue's top the playlists and
   folders synced from the computer, and in Unsynced those that aren't */
bool tree_catalog_show_item(char *name, int attr, struct tree_context *c);
/* New Playlist, New Folder and New Smart Playlist in the menu of a held
   Select, at any place of Playlists: whether the list open is one; once
   they've shown, the hint of where they are no more; and one chosen, made
   where it goes, the list to be loaded again: 1 made, 0 not, also as USB
   leaves the browser, -1 for the main menu, by Menu held in the browser or
   USB as the name or the conditions are asked */
enum { CATALOG_NEW_PLAYLIST, CATALOG_NEW_SMART, CATALOG_NEW_FOLDER };
bool tree_catalog_makes(void);
void tree_catalog_new_shown(void);
int tree_catalog_new(int kind);
/* the playlist the catalogue, as Playlists shows it, gave back last was
   picked by Play, to be played at once rather than shown */
bool tree_picked_to_play(void);
/* Music's lists, as they open next, on the song playing if the list is the
   one the music is from: back from Now Playing by Menu; false: not after all */
void tree_select_playing(bool select);
#ifdef HAVE_TAGCACHE
/* Music's lists the screen under the Control Center, which they opened as
   they asked for a key: their place is the tree's own then, and changes
   to it wait until they have their key (tagtree_shown_cut()) */
bool tree_db_lists_shown(void);
#endif
int rockbox_browse(struct browse_context *browse);
int create_playlist(void);
void resume_directory(const char *dir);

void tree_lock_cache(struct tree_context *t);
void tree_unlock_cache(struct tree_context *t);

#ifdef WIN32
/* it takes an int on windows */
#define getcwd_size_t int
#else
#define getcwd_size_t size_t
#endif
#if defined(N3DS) || defined(SONY_PSP)
/* devkitarm and pspsdk already defines getcwd */
char *__wrap_getcwd(char *buf, getcwd_size_t size);
#else
char *getcwd(char *buf, getcwd_size_t size);
#endif
void reload_directory(void);
bool check_rockboxdir(void);
struct tree_context* tree_get_context(void);
void tree_flush(void);
void tree_restore(void);

/* album: the list is an album played as one, as the bookmark had it, which
   Except Albums plays in order (playlist_mark_album()); spread: its songs'
   shuffle spread each artist out (playlist_shuffle_ex()) */
bool bookmark_play(char* resume_file, int index, unsigned long elapsed,
                   unsigned long offset, int seed, char *filename, bool album,
                   bool spread);

#endif
