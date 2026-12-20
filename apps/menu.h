/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 Robert E. Hak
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

#ifndef __MENU_H__
#define __MENU_H__

#include <stdbool.h>
#include "icon.h"
#include "icons.h"
#include "root_menu.h" /* needed for MENU_* return codes */
#include "settings_list.h"
#include "gui/list.h"


enum menu_item_type {
    MT_MENU = 0,
    MT_SETTING,
    MT_SETTING_W_TEXT, /* same as setting, but uses different
                          text for the setting title,
                          ID2P() or "literal" for the str param */
    MT_FUNCTION_CALL, /* call a function from the menus */
    MT_FUNCTION_CALL_W_PARAM, /* call a function from the menus */
    MT_RETURN_ID, /* returns the position of the selected item (starting at 0)*/
    MT_RETURN_VALUE, /* returns a value associated with an item */
    MT_GROUP, /* the name of the items after it, only shown */
};
#define MENU_TYPE_MASK 0xF /* MT_* type */

struct menu_func_param {
    union {
        int (*function_w_param)(void* param); /* intptr_t instead of void*
                                                    for 64bit systems */
        int (*function)(void);
    };
    void *param; /* passed to function_w_param */
};

struct menu_func {
    int (*function)(void);
};

/* these next two are mutually exclusive */
#define MENU_HAS_DESC   0x10
#define MENU_DYNAMIC_DESC 0x20 /* the name of this menu item is set by the  \
                                  list_get_name callback */

#define MENU_EXITAFTERTHISMENU 0x40 /* do_menu() will exiting out of any    \
                                       menu item with this flag set */

/* Flags for MT_FUNCTION_CALL */
#define MENU_FUNC_USEPARAM 0x80
#define MENU_FUNC_CHECK_RETVAL 0x100
#define MENU_FUNC_OPENS_SCREEN 0x200 /* stays open with MENU_EXITAFTERTHISMENU, \
                                        but still leads to more */

/* the rows one menu shows at most, the rest not: the EQ's lists have as many
   as 256 of the user's presets in one, beside their own few rows */
#define MENU_MAX_ROWS 272
#define MENU_COUNT_MASK 0xFFF
#define MENU_COUNT_SHIFT 12
#define MENU_ITEM_COUNT(c) ((c&MENU_COUNT_MASK)<<MENU_COUNT_SHIFT)
#define MENU_GET_COUNT(flags) ((flags>>MENU_COUNT_SHIFT)&MENU_COUNT_MASK)

struct menu_item_ex {
    unsigned int flags; /* above defines */
    union {
        const struct menu_item_ex **submenus; /* used with MT_MENU */
        void *variable; /* used with MT_SETTING,
                           must be in the settings_list.c list */
        const struct menu_func *function; /* MT_FUNCTION_* */
        const struct menu_func_param *function_param; /* MT_FUNCTION_*_W_PARAM */
        const char **strings; /* used with MT_RETURN_ID */
        int value; /* MT_RETURN_VALUE */
    };
    union {
        /* For settings */
        int (*menu_callback)(int action, const struct menu_item_ex *this_item,
                             struct gui_synclist *this_list);
        /* For everything else, except if the text is dynamic */
        const struct menu_callback_with_desc {
            int (*menu_callback)(int action,
                                 const struct menu_item_ex *this_item,
                                 struct gui_synclist *this_list);
            unsigned char *desc; /* string or ID */
            int icon_id; /* from icons_6x8 in icons.h */
        } *callback_and_desc;
        /* For when the item text is dynamic */
        const struct menu_get_name_and_icon {
            int (*menu_callback)(int action, 
                                 const struct menu_item_ex *this_item,
                                 struct gui_synclist *this_list);
            char *(*list_get_name)(int selected_item, void * data,
                                   char *buffer, size_t buffer_len);
            int (*list_speak_item)(int selected_item, void * data);
            void *list_get_name_data;
            int icon_id;
        } *menu_get_name_and_icon;
    };
};

typedef int (*menu_callback_type)(int action,
                                  const struct menu_item_ex *this_item,
                                  struct gui_synclist *this_list);
void do_setting_from_menu(const struct menu_item_ex *temp,
                          struct viewport parent[NB_SCREENS]);
void do_setting_screen(const struct settings_list *setting, const char * title,
                        struct viewport parent[NB_SCREENS]);

/* 
   int do_menu(const struct menu_item_ex *menu, int *start_selected)
    
   Return value - usually one of the GO_TO_* values from root_menu.h,
   however, some of the following defines can cause this to 
   return a different value.
   
   *menu - The menu to run, can be a pointer to a MAKE_MENU() variable,
            MENUITEM_STRINGLIST() or MENUITEM_RETURNVALUE() variable.
            
   *start_selected - the item to select when the menu is first run.
                     When do_menu() returns, this will be set to the 
                     index of the selected item at the time of the exit.
                     This is always set, even if the menu was cancelled.
                     If NULL it is ignored and the firs item starts selected
*/
/* The row of the main menu that's selected, as far as it has a panel of its own beside
   it. These numbers are also the order of the options of %LS in a skin. */
enum menu_panel {
    MENU_PANEL_SETTINGS = 1,
    MENU_PANEL_EXTRAS,
    MENU_PANEL_PHOTOS,
    MENU_PANEL_RADIO,   /* a skin of four options shows its last, the music's */
    /* Music and Shuffle Songs: a skin of five options shows its last for
       them, as for a row without a panel */
    MENU_PANEL_MUSIC,
    MENU_PANEL_SHUFFLE,
    MENU_PANEL_NONE,
};
enum menu_panel menu_selected_panel(void);
/* For a screen that isn't a menu and keeps a row's panel beside it, as Photos'
   own menu: the theme has it when it's next drawn, and it isn't drawn here.
   MENU_PANEL_NONE after it, as a menu leaves it. */
void menu_set_selected_panel(enum menu_panel panel);
/* Whether a screen is taking the whole width, with nothing of the theme beside it */
bool menu_wide(void);
#ifdef HAVE_CAR_SETTING
/* a value of Car's, its hint (menu.c) */
const char *car_value_hint(int value);
#endif
/* a value of Shuffle's, its hint (menu.c) */
const char *shuffle_value_hint(int value);
#ifdef HAVE_USB_ASK
/* a value of USB's, its hint (menu.c) */
const char *usb_value_hint(int value);
#endif
/* and as the theme lays it out (%LW, a wide backdrop): every screen in a
   theme without the pane (UI_METRIC_NO_PANE); on the iPod photo the main
   menu too with Cover Beside Menu off */
bool menu_theme_wide(void);
void menu_set_wide(bool wide);
/* the same, the theme drawn so when it next is: for Now Playing next, which
   has the screen without it. Drawn at once, it took 110-230 ms then. */
void menu_set_wide_later(bool wide);
void menu_draw_value_line(struct list_putlineinfo_t *info);
/* the same, the value beside the name drawn as a setting's whatever the
   list, in the theme's colour for them, or the text's where that is no
   colour beside the grey, and on a bar of colour in the name's; or else grey
   as another value: a smart playlist's conditions, set and at their
   defaults (smart_editor.c) */
void menu_draw_value_line_as(struct list_putlineinfo_t *info, bool setting);
/* the colour of a value under its name in Settings' rows of two lines, not
   selected: grey; in the lists of settings, Settings' own and those of the
   menu over Now Playing, the theme's for them (ui_theme_settings_value()). A
   value beside its name goes by row_is_setting() (menu_draw_value_line()) */
unsigned menu_value_colour(const struct gui_synclist *list);
/* in a row's text for that, before a lighter text drawn right after the
   name, as an album's artist in Search's list */
#define MENU_LIGHT_SEP '\x1f'
/* before a row's value that is one of On and Off and changes in place: a
   theme with switches draws one for it, another the text after it */
#define MENU_SWITCH_OFF '\x1d'
#define MENU_SWITCH_ON  '\x1e'
#define MENU_SWITCH(on) ((on) ? MENU_SWITCH_ON : MENU_SWITCH_OFF)
/* a row's value: a check mark at its end, for the one chosen among the rows,
   as the EQ's active preset; the themes' fonts have no ✓, so it's drawn */
#define MENU_CHECK      '\x1c'
/* From a screen a menu has opened: Menu has been held, so leave for the main menu */
void menu_request_root(void);
/* Whether Settings is open: the outermost menu open is it, and whatever is
   made now is in its tree, its folders' lists and the lists of values opened
   from them */
bool menu_in_settings(void);
/* Whether the menu over Now Playing is open, as menu_in_settings(), and
   none of the screens its rows open (menu_now_playing_away()) is */
bool menu_in_now_playing(void);
/* a screen a row of the menu over Now Playing opens over it, as Chapters,
   Add to Playlist's catalogue or a hotkey's, opened (true) and closed
   (false): its own menus aren't that menu's */
void menu_now_playing_away(bool away);
/* The Control Center's lists, opened inside another list's get_action()
   (control_center.c): what this file keeps of the lists open (the rows the
   list on the screen shows, the tree, the menu over Now Playing's, the
   panel) kept aside, and no list open, until it's given back. One at a
   time */
void menu_state_save(void);
void menu_state_restore(void);
struct gui_synclist;
/* the item of its menu the row selected in a list of do_menu()'s is: its
   index in the menu, its hidden rows counted */
int menu_selected_row(struct gui_synclist *lists);
int do_menu(const struct menu_item_ex *menu, int *start_selected,
            struct viewport parent[NB_SCREENS], bool hide_theme);

/* In all the following macros the argument names are as follows:
    - name: The name for the variable (so it can be used in a MAKE_MENU()
    - str:  the string to display for this menu item. use ID2P() for LANG_* id's
    - callback: The callback function to call for this menu item.
*/

/*  Use this to put a setting into a menu.
    The setting must appear in settings_list.c.
    If the setting is not configured properly, the menu will display "Not Done yet!"
    When the user selects this item the setting select screen will load,
    when that screen exits the user wll be back in the menu */
#define MENUITEM_SETTING(name,var,callback)                  \
    static const struct menu_item_ex name =                  \
        {MT_SETTING, {.variable = (void*)var},{callback}};

/*  Like MENUITEM_SETTING, for an item that menus of other files use too,
    see menus/exported_menus.h */
#define MENUITEM_SETTING_SHARED(name,var,callback)              \
    const struct menu_item_ex name =                            \
        {MT_SETTING, {.variable = (void*)var},{callback}};

/*  Use this for settings which have a differnt title in their
    setting screen than in the menu (e.g scroll options */
#define MENUITEM_SETTING_W_TEXT(name, var, str, callback )              \
    static const struct menu_callback_with_desc name##__ =              \
                {callback,str, Icon_NOICON};                            \
    static const struct menu_item_ex name =                             \
        {MT_SETTING_W_TEXT|MENU_HAS_DESC, {.variable = (void*)var },    \
            {.callback_and_desc = & name##__}};

/*  Use this To create a list of Strings (or ID2P()'s )
    When the user enters this list and selects one, the menu will exit
    and do_menu() will return value the index of the chosen item.
    if the user cancels, GO_TO_PREVIOUS will be returned */
#define MENUITEM_STRINGLIST(name, str, callback, ... )                  \
    static const char *name##_[] = {__VA_ARGS__};                       \
    static const struct menu_callback_with_desc name##__ =              \
            {callback,str, Icon_NOICON};                                \
    static const struct menu_item_ex name =                             \
        {MT_RETURN_ID|MENU_HAS_DESC|                                    \
         MENU_ITEM_COUNT(sizeof( name##_)/sizeof(*name##_)),            \
            { .strings = name##_},{.callback_and_desc = & name##__}};

            
#define MENUITEM_GROUP(name, str)                                           \
     static const struct menu_callback_with_desc name##_ =                  \
         {NULL,str,Icon_NOICON};                                            \
     static const struct menu_item_ex name   =                              \
         { MT_GROUP|MENU_HAS_DESC, { .value = 0},                           \
         {.callback_and_desc = & name##_}};

/* causes do_menu() to return a value associated with the item */
#define MENUITEM_RETURNVALUE(name, str, val, cb, icon)                      \
     static const struct menu_callback_with_desc name##_ = {cb,str,icon};   \
     static const struct menu_item_ex name   =                              \
         { MT_RETURN_VALUE|MENU_HAS_DESC, { .value = val},                  \
         {.callback_and_desc = & name##_}};
         
/* same as above, except the item name is dynamic */
#define MENUITEM_RETURNVALUE_DYNTEXT(name, val, cb, text_callback,          \
                                     voice_callback, text_cb_data, icon)    \
     static const struct menu_get_name_and_icon name##_                     \
         = {cb,text_callback,voice_callback,text_cb_data,icon};             \
     static const struct menu_item_ex name   =                              \
        { MT_RETURN_VALUE|MENU_DYNAMIC_DESC, { .value = val},               \
        {.menu_get_name_and_icon = & name##_}};
        
/*  Use this to put a function call expecting no arguments into the menu.
    When the user selects this item the function will be run,
    if MENU_FUNC_CHECK_RETVAL is set, the return value
    will be checked, returning 1 will exit do_menu(); */
#define MENUITEM_FUNCTION(name, flags, str, func, callback, icon)              \
    static const struct menu_callback_with_desc name##_ = {callback,str,icon}; \
    static const struct menu_func name##__ = {(void*)func};                    \
    /* should be const, but recording_settings wont let us do that */          \
    const struct menu_item_ex name   =                                         \
        { MT_FUNCTION_CALL|MENU_HAS_DESC|flags,                                \
         { .function = & name##__}, {.callback_and_desc = & name##_}};

/* As above, except the text is dynamic */
#define MENUITEM_FUNCTION_DYNTEXT(name, flags, func,                        \
                                  text_callback, voice_callback,            \
                                  text_cb_data, callback, icon)             \
    static const struct menu_get_name_and_icon name##_                      \
        = {callback,text_callback,voice_callback,text_cb_data,icon};        \
    static const struct menu_func name##__ = {(void*)func};                 \
    const struct menu_item_ex name   =                                      \
        { MT_FUNCTION_CALL|MENU_DYNAMIC_DESC|flags,                         \
         { .function = & name##__}, {.menu_get_name_and_icon = & name##_}};

/*  Use this to put a function call into the menu.
    When the user selects this item the function will be run,
    if MENU_FUNC_CHECK_RETVAL is set, the return value
    will be checked, returning 1 will exit do_menu();
    param will be passed to the function */
#define MENUITEM_FUNCTION_W_PARAM(name, flags, str, func, param,               \
                              callback, icon)                                  \
    static const struct menu_callback_with_desc name##_ = {callback,str,icon}; \
    static const struct menu_func_param name##__ = {{(void*)func}, param};     \
    /* should be const, but recording_settings wont let us do that */          \
    const struct menu_item_ex name   =                                         \
        { MT_FUNCTION_CALL_W_PARAM|MENU_HAS_DESC|MENU_FUNC_USEPARAM|flags,     \
         { .function_param = & name##__}, {.callback_and_desc = & name##_}};

/* As above, except the text is dynamic */
#define MENUITEM_FUNCTION_DYNTEXT_W_PARAM(name, flags, func, param,         \
                                  text_callback, voice_callback,            \
                                  text_cb_data, callback, icon)             \
    static const struct menu_get_name_and_icon name##_                      \
        = {callback,text_callback,voice_callback,text_cb_data,icon};        \
    static const struct menu_func_param name##__ = {{(void*)func}, param};  \
    const struct menu_item_ex name   =                                      \
        { MT_FUNCTION_CALL_W_PARAM|MENU_DYNAMIC_DESC|flags,                 \
         { .function_param = & name##__}, {.menu_get_name_and_icon = & name##_}};

/*  Use this to actually create a menu. the ... argument is a list of pointers 
    to any of the above macro'd variables. 
    (It can also have other menus in the list.) */
#define MAKE_MENU( name, str, callback, icon, ... )                            \
    static const struct menu_item_ex *name##_[]  = {__VA_ARGS__};              \
    static const struct menu_callback_with_desc name##__ = {callback,str,icon};\
    const struct menu_item_ex name =                                           \
        {MT_MENU|MENU_HAS_DESC|                                                \
         MENU_ITEM_COUNT(sizeof( name##_)/sizeof(*name##_)),                   \
            { (void*)name##_},{.callback_and_desc = & name##__}};

/* As above, except the text is dynamic: a folder whose row shows a value
   beside its name, as Settings' Backlight ("Backlight\t10 s"); it opens and
   closes with a slide as any folder. text_callback gets -1 for the folder's
   title, which is its name alone */
#define MAKE_MENU_DYNTEXT( name, text_callback, callback, icon, ... )          \
    static const struct menu_item_ex *name##_[]  = {__VA_ARGS__};              \
    static const struct menu_get_name_and_icon name##__ =                      \
        {callback, text_callback, NULL, NULL, icon};                           \
    const struct menu_item_ex name =                                           \
        {MT_MENU|MENU_DYNAMIC_DESC|                                            \
         MENU_ITEM_COUNT(sizeof( name##_)/sizeof(*name##_)),                   \
            { (void*)name##_},{.menu_get_name_and_icon = & name##__}};


#endif /* End __MENU_H__ */
