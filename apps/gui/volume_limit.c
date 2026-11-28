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
#include <string.h>
#include "system.h"
#include "kernel.h"
#include "lcd.h"
#include "font.h"
#include "rbunicode.h"
#include "action.h"
#include "audio.h"
#include "sound.h"
#include "settings.h"
#include "lang.h"
#include "language.h"
#include "misc.h"
#include "menu.h"
#include "screen_access.h"
#include "viewport.h"
#include "statusbar-skinned.h"
#include "ui_theme.h"
#include "wheel_policy.h"
#include "wps.h"
#include "list.h"
#include "usb.h"
#include "skin_engine/skin_engine.h"
#include "menus/exported_menus.h"

/* Settings > Volume Limit as a stock 5G has it (the 2.2.0 mockups' sheet 5
   v2): bold text in the middle of the upper half, Now Playing's volume bar
   in its own row, filled to the volume, and a triangle under it at the
   limit. The wheel moves the triangle a step of the limit's (volume_steps,
   5% of the bar each) at a time, Play plays or pauses to listen, Select sets
   it, Menu leaves it as it was. The right end is no limit: there is no Off.
   No combination lock. The setting changes only as Select keeps it: until
   then the limit chosen is heard as a cap on the codec's volume alone, the
   volume itself (global_status.volume) staying its user's, so that nothing
   written meanwhile, by whatever writes the settings or the volume, has the
   limit or the volume it caps (preview()). */

#ifdef UI_220X176
#define TEXT_MARGIN   10
#define TEXT_RAISE    4     /* over the middle of the room above the row */
/* Classic's bar wider than Now Playing's, its speakers nearer it, as the
   mockup has it on the Video (CLASSIC_BAR_*) */
#define CLASSIC_BAR_X 26
#define CLASSIC_BAR_W 168
/* a theme with no bar in Now Playing (Dieter's knob): a plain one in the
   row of its progress window */
#define PLAIN_X       4
#define PLAIN_Y       146
#define PLAIN_W       212
#define PLAIN_ROWS    6
#else
#define TEXT_MARGIN   15
#define TEXT_RAISE    6
#define CLASSIC_BAR_X 30
#define CLASSIC_BAR_W 254
#define PLAIN_X       16
#define PLAIN_Y       195
#define PLAIN_W       288
#define PLAIN_ROWS    8
#endif
#define CLASSIC_LEFT_GAP  8   /* from the left speaker to the bar */
#define CLASSIC_RIGHT_GAP 4   /* from the bar to the right speaker */
/* a bar's body: a taller one has its reflection under it, as Classic's
   (PB.bmp's rows 14-22), which the triangle stands on */
#define BODY_ROWS     14
#define MAX_LINES     6

/* the row: the bar, its speakers, the triangle under it */
struct row {
    int x, y, width, rows;
    bool plain;
    const struct bitmap *speaker[2];
    int speaker_x[2], speaker_y[2];
    int top, bottom;     /* all of it, in the screen's rows */
    int triangle;        /* the triangle's width, its rows half of it */
};

static struct viewport vp;
static int limit;        /* the triangle's place, volume_steps[]'s index */
static bool moved;       /* the triangle moved since the screen opened */
static int seen_limit;   /* the setting as last seen, which Night Mode may change */
static int user_volume;  /* the volume, its user's, as last seen */
static int heard;        /* the codec's volume: its user's, capped by the limit chosen */

static bool classic(void)
{
    return global_settings.ui_theme == UI_THEME_CLASSIC;
}

/* the row as Now Playing has it: its bar there, its speakers ("v" and "V")
   at its ends; Classic's wider, Dieter's a plain bar */
static void make_row(struct row *r)
{
    int np_x, np_width;
    memset(r, 0, sizeof(*r));
    r->plain = !skin_volume_bar_place(&np_x, &r->y, &np_width, &r->rows);
    if (r->plain)
    {
        r->x = PLAIN_X;
        r->y = PLAIN_Y;
        r->width = PLAIN_W;
        r->rows = PLAIN_ROWS;
    }
    else if (classic())
    {
        r->x = CLASSIC_BAR_X;
        r->width = CLASSIC_BAR_W;
    }
    else
    {
        r->x = np_x;
        r->width = np_width;
    }
    r->top = r->y;
    r->triangle = r->rows > BODY_ROWS ? 9 : 7;
    r->bottom = r->y + MIN(r->rows, BODY_ROWS) + 1 + (r->triangle + 1) / 2;
    r->bottom = MAX(r->bottom, r->y + r->rows);
    static const char *const labels[2] = { "v", "V" };
    for (int i = 0; i < 2; i++)
    {
        int x, y;
        const struct bitmap *bm = skin_volume_image(labels[i], &x, &y);
        if (!bm)
            continue;
        if (classic() && !r->plain)
            x = i ? r->x + r->width + CLASSIC_RIGHT_GAP
                  : r->x - CLASSIC_LEFT_GAP - bm->width;
        r->speaker[i] = bm;
        r->speaker_x[i] = x;
        r->speaker_y[i] = y;
        r->top = MIN(r->top, y);
        r->bottom = MAX(r->bottom, y + bm->height);
    }
}

/* the triangle's colour: Classic's blue, or its user's colour, as Settings'
   values have it; another theme's bar's fill's, Dieter's signal */
static unsigned triangle_colour(const struct row *r)
{
    unsigned colour;
    if (classic())
        return ui_theme_settings_value();
    if (!r->plain && skin_volume_bar_colour(&colour))
        return colour;
    return ui_colour(UI_COLOUR_SIGNAL);
}

/* the row, made now, over its rows of the screen's width, cleared first:
   its pictures are in the skin's memory, which moves, taken again for it */
static void draw_row(struct row *r)
{
    make_row(r);
    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *last = display->set_viewport(&vp);
    display->set_drawmode(DRMODE_SOLID | DRMODE_INVERSEVID);
    display->fillrect(0, r->top - vp.y, vp.width, r->bottom - r->top);
    display->set_drawmode(DRMODE_SOLID);
    display->set_viewport(NULL);
    const unsigned fg = display->get_foreground();
    display->set_drawmode(DRMODE_SOLID);

    /* filled to the volume heard: capped, to the triangle */
    const int share = heard < user_volume ? (100 - 5 * limit) * 10 : skin_volume_share();
    const int fill = (share * r->width + 500) / 1000;
    if (r->plain || !skin_volume_bar_draw(r->x, r->y, r->width, r->rows, fill))
    {
        display->set_foreground(ui_colour(UI_COLOUR_SIGNAL));
        display->fillrect(r->x, r->y, fill, r->rows);
        display->set_foreground(ui_colour(UI_COLOUR_RING_TRACK));
        display->fillrect(r->x + fill, r->y, r->width - fill, r->rows);
    }
    for (int i = 0; i < 2; i++)
    {
        const struct bitmap *bm = r->speaker[i];
        if (bm)
            display->bmp_part(bm, 0, 0, r->speaker_x[i], r->speaker_y[i],
                              bm->width, bm->height);
    }

    /* pointing up at the limit, the right end with none */
    const int percent = 100 - 5 * limit;
    const int cx = r->x + (percent * (r->width - 1) + 50) / 100;
    const int top = r->y + MIN(r->rows, BODY_ROWS) + 1;
    display->set_foreground(triangle_colour(r));
    for (int i = 0; i < (r->triangle + 1) / 2; i++)
        display->hline(cx - i, cx + i, top + i);

    display->set_foreground(fg);
    display->set_viewport(last);
}

/* the row again as the limit or the volume changed, and only it put on the
   display */
static void update_row(void)
{
    struct row r;
    draw_row(&r);
    screens[SCREEN_MAIN].update_rect(0, r.top, LCD_WIDTH, r.bottom - r.top);
}

/* the text in lines that fit, broken at spaces, or anywhere in a word too
   long for a line, as the lyrics are: their starts and lengths; how many */
static int wrap(const char *text, int width, int font,
                const char *line[MAX_LINES], int len[MAX_LINES])
{
    int n = 0;
    const char *p = text, *pend = text + strlen(text);
    while (p < pend && n < MAX_LINES)
    {
        const char *q = p + font_measurestring((const unsigned char *)p, pend - p,
                                               width, NULL, NULL, font);
        const char *space = NULL, *e, *next;
        if (q < pend && *q == ' ')
            space = q; /* all before it fits */
        else if (q < pend)
        {
            for (const char *c = q; c > p; c--)
            {
                if (c[-1] == ' ')
                {
                    space = c - 1;
                    break;
                }
            }
        }
        if (q >= pend)
            e = next = pend;
        else if (space && space > p)
        {
            e = space;
            next = space + 1;
        }
        else /* a long word, but at least a character a line */
            e = next = q > p ? q : p + utf8seek((const unsigned char *)p, 1);
        line[n] = p;
        len[n++] = e - p;
        p = next;
        while (p < pend && *p == ' ')
            p++;
    }
    return n;
}

/* the screen whole: the text, then the row, put on the display at once */
static void draw(void)
{
    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *last = display->set_viewport(&vp);
    display->clear_viewport();

    struct row r;
    make_row(&r);
    const int font = vp.font;
    const int line_h = font_get(font)->height;
    const char *line[MAX_LINES];
    int len[MAX_LINES];
    const int n = wrap(str(LANG_VOLUME_LIMIT_PROMPT), vp.width - 2 * TEXT_MARGIN,
                       font, line, len);
    /* in the middle of the room above the row, a little higher */
    const int room = r.top - vp.y;
    int y = MAX((room - n * line_h) / 2 - TEXT_RAISE, 0);
    display->set_drawmode(DRMODE_FG);
    display->set_foreground(ui_colour(UI_COLOUR_TEXT));
    for (int i = 0; i < n; i++, y += line_h)
    {
        char buf[256];
        const int l = MIN(len[i], (int)sizeof(buf) - 1);
        memcpy(buf, line[i], l);
        buf[l] = '\0';
        int w, h;
        font_getstringsize((const unsigned char *)buf, &w, &h, font);
        display->putsxy((vp.width - w) / 2, y, buf);
    }
    display->set_drawmode(DRMODE_SOLID);
    /* made again: the text's drawing may have waited on the disk for its
       glyphs, and the skin's memory moved meanwhile */
    draw_row(&r);
    display->set_viewport(&vp);
    display->update_viewport();
    display->set_viewport(last);
}

/* the codec at the volume heard, the volume itself left its user's, as
   iap_set_mute() does: sound_set_volume() sets both, and nothing of it is
   queued to be written */
static void hear(int volume)
{
    heard = volume;
    sound_set_volume(volume);
    global_status.volume = user_volume;
}

/* The limit at volume_steps[index] heard at once: the volume is its user's
   capped by it, so that a lower limit is heard as it is chosen and a higher
   one brings the volume back up to its user's at the most, never past it.
   The setting stays as it was, which caps the volume as well */
static void preview(int index)
{
    /* set meanwhile elsewhere, as by a remote's buttons or Night Mode */
    user_volume = global_status.volume;
    limit = index;
    const int volume = MIN(user_volume, volume_steps[index]);
    /* a cap again too, as a setvol() elsewhere may have taken it off */
    if (volume != heard || volume < user_volume)
        hear(volume);
}

/* the codec at the volume as its user has it, capped by the setting, as
   the screen leaves */
static void restore(void)
{
    if (heard != global_status.volume)
        setvol();
    heard = global_status.volume;
}

/* A system event, handed on: the volume a power-off, a reboot, the sleep's
   flush or USB writes is its user's, as it always is here. True if it ends
   the screen, as USB does. Its handling may have set the volume, or the
   codec to it (a setvol()): the cap again */
static bool system_event(int action)
{
    if (default_event_handler(action) == SYS_USB_CONNECTED)
        return true;
    preview(limit);
    return false;
}

/* the wheel's click, as a list's: none for a step past either end */
static bool click(int action, void *data)
{
    (void)data;
    switch (action)
    {
        case ACTION_STD_NEXT:
        case ACTION_STD_NEXTREPEAT:
            return limit > 0;
        case ACTION_STD_PREV:
        case ACTION_STD_PREVREPEAT:
            return limit < VOLUME_STEPS - 1;
        default:
            return true;
    }
}

/* a step of the wheel, up or down: false if it was at the end already */
static bool step(int steps)
{
    const int index = MAX(MIN(limit - steps, VOLUME_STEPS - 1), 0);
    if (index == limit)
        return false;
    moved = true;
    preview(index);
    return true;
}

static int index_of(int volume)
{
    const int nearest = volume_step_nearest(volume);
    for (int i = 0; i < VOLUME_STEPS; i++)
    {
        if (volume_steps[i] == nearest)
            return i;
    }
    return 0;
}

void volume_limit_screen(void)
{
    /* a limit of a dB off the table, as an old config.cfg may have, at its
       step, which it is once one is set here */
    limit = index_of(global_settings.volume_limit);
    seen_limit = global_settings.volume_limit;
    moved = false;
    user_volume = heard = global_status.volume;

    const bool was_wide = menu_wide();
    if (!was_wide)
        menu_set_wide(true);
    push_current_activity(ACTIVITY_OPTIONSELECT);
    sb_set_persistent_title(str(LANG_VOLUME_LIMIT), Icon_NOICON, SCREEN_MAIN);
    viewportmanager_theme_enable(SCREEN_MAIN, true, &vp);
    /* the text centred and the bar left to right in every language, as Now
       Playing's is */
    vp.flags &= ~VP_FLAG_ALIGNMENT_MASK;

    bool done = false, set = false, redraw = true, dirty = false;
    while (!done)
    {
        if (redraw)
        {
            draw();
            redraw = dirty = false;
        }
        /* the wheel's next steps first, then the row once */
        else if (dirty && button_queue_empty())
        {
            update_row();
            dirty = false;
        }
        keyclick_set_callback(click, NULL);
        const int action = get_action(CONTEXT_TREE | ALLOW_SOFTLOCK, HZ / 2);
        /* the music's previous and next, as in the list of values it
           replaces */
        if (gui_list_skip_track(action))
            continue;
        switch (action)
        {
            case ACTION_STD_NEXT:
            case ACTION_STD_NEXTREPEAT:
                dirty |= step(wheel_event_steps(get_action_data()));
                break;
            case ACTION_STD_PREV:
            case ACTION_STD_PREVREPEAT:
                dirty |= step(-wheel_event_steps(get_action_data()));
                break;
            case ACTION_STD_OK:
                set = done = true;
                break;
            case ACTION_STD_CANCEL:
                done = true;
                break;
            case ACTION_STD_MENU:
                menu_request_root();
                done = true;
                break;
            case ACTION_LIST_PLAYPAUSE:
                /* to listen while choosing: what is loaded plays or pauses */
                if (audio_status() & AUDIO_STATUS_PLAY)
                {
                    wps_do_playpause(false);
                    do_sbs_update_callback(0, NULL);
                }
                break;
            case ACTION_REDRAW:
                redraw = true;
                break;
            case ACTION_NONE:
                /* the limit set meanwhile by Night Mode starting or ending:
                   the triangle at it, if it wasn't moved */
                if (global_settings.volume_limit != seen_limit)
                {
                    seen_limit = global_settings.volume_limit;
                    if (!moved)
                        limit = index_of(seen_limit);
                    preview(limit);
                    dirty = true;
                }
                /* the volume set meanwhile, as by a remote's buttons: its
                   user's, capped as chosen, the fill showing it */
                else if (global_status.volume != user_volume)
                {
                    preview(limit);
                    dirty = true;
                }
                break;
            default:
                done = system_event(action);
                break;
        }
    }

    /* kept, a limit moved to: one not moved is the setting as it is now */
    if (set && moved && volume_steps[limit] != global_settings.volume_limit)
    {
        global_settings.volume_limit = volume_steps[limit];
        settings_save();
    }
    /* the codec at the volume, capped by the setting as it is now */
    restore();
    viewportmanager_theme_undo(SCREEN_MAIN, false);
    pop_current_activity();
    if (!was_wide)
        menu_set_wide(false);
}
