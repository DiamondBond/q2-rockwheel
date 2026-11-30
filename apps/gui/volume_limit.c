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
#include "radio.h"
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
#include "backlight.h"
#include "skin_engine/skin_engine.h"
#include "menus/exported_menus.h"
#include "volume_limit.h"

/* Settings > Volume Limit as a stock 5G has it (the 2.2.0 mockups' sheet 5
   v2): bold text in the middle of the upper half, Now Playing's volume bar
   in its own row, filled to the volume, and a triangle under it, the limit
   to be. It opens at the volume, not at the limit in force, which the
   screen doesn't show (Settings' row does), so that the first step is heard
   a step from the volume, never a jump. The wheel moves the triangle by the
   bar's own steps, 1% each, as it moves the volume in Now Playing, Play
   plays or pauses to listen, Select sets it, Menu leaves it as it was. The
   right end is no limit: there is no Off.
   No combination lock. From the wheel's first step the music is heard at the
   triangle's volume, up and down, so that a limit is heard before it is set,
   as a stock iPod lets one listen while choosing; until then nothing changes.
   It is the codec's alone (sound_set_volume_heard()): the volume itself
   (global_status.volume) stays as set, whoever sets it meanwhile, an
   accessory's mute stays one, and the setting changes only as Select keeps
   it. So nothing written meanwhile has the volume heard or the limit chosen.
   Select puts the volume back as it was, under the new limit; any other way
   out, the volume and the limit as they were.
   With Volume Number on (Settings > Appearance), the triangle's limit over
   the bar as Settings' row will show it once set, "62%" or Off: there is no
   room for it under the triangle in Classic and Modern. */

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
#define NUMBER_GAP    2     /* Volume Number's line's foot to the row's top */
#else
#define TEXT_MARGIN   15
#define TEXT_RAISE    6
#define CLASSIC_BAR_X 30
#define CLASSIC_BAR_W 254
#define PLAIN_X       16
#define PLAIN_Y       195
#define PLAIN_W       288
#define PLAIN_ROWS    8
#define NUMBER_GAP    4
#endif
#define CLASSIC_LEFT_GAP  8   /* from the left speaker to the bar */
#define CLASSIC_RIGHT_GAP 4   /* from the bar to the right speaker */
/* a bar's body: a taller one has its reflection under it, as Classic's
   (PB.bmp's rows 14-22), which the triangle stands on */
#define BODY_ROWS     14
#define MAX_LINES     6

static struct viewport vp;
static int limit;        /* the triangle's place, a step of the limit's: 1 to
                            VOLUME_LIMIT_NONE, the right end (misc.h) */
static bool moved;       /* the triangle moved since the screen opened */
static int seen_volume;  /* the volume as last drawn */

static bool classic(void)
{
    return global_settings.ui_theme == UI_THEME_CLASSIC;
}

/* the row as Now Playing has it: its bar there, its speakers ("v" and "V")
   at its ends; Classic's wider, Dieter's a plain bar (volume_limit.h) */
void volume_limit_row(struct volume_limit_row *r)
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
static unsigned triangle_colour(const struct volume_limit_row *r)
{
    unsigned colour;
    if (classic())
        return ui_theme_settings_value();
    if (!r->plain && skin_volume_bar_colour(&colour))
        return colour;
    return ui_colour(UI_COLOUR_SIGNAL);
}

/* the bar, Now Playing's, or a plain one in the theme's colours: Dieter's
   signal for its fill. In the whole screen's coordinates */
void volume_limit_bar(const struct volume_limit_row *r, int fill)
{
    struct screen *display = &screens[SCREEN_MAIN];
    if (r->plain || !skin_volume_bar_draw(r->x, r->y, r->width, r->rows, fill))
    {
        display->set_drawmode(DRMODE_SOLID);
        display->set_foreground(ui_colour(UI_COLOUR_SIGNAL));
        display->fillrect(r->x, r->y, fill, r->rows);
        display->set_foreground(ui_colour(UI_COLOUR_RING_TRACK));
        display->fillrect(r->x + fill, r->y, r->width - fill, r->rows);
    }
}

/* the row, made now, over its rows of the screen's width, cleared first:
   its pictures are in the skin's memory, which moves, taken again for it.
   With Volume Number on, its line over the row is the row's too */
static void draw_row(struct volume_limit_row *r)
{
    volume_limit_row(r);
    const int number_rows = global_settings.volume_number
                          ? font_get(vp.font)->height : 0;
    if (number_rows)
        r->top -= number_rows + NUMBER_GAP;
    const int number_y = r->top;
    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *last = display->set_viewport(&vp);
    display->set_drawmode(DRMODE_SOLID | DRMODE_INVERSEVID);
    display->fillrect(0, r->top - vp.y, vp.width, r->bottom - r->top);
    display->set_drawmode(DRMODE_SOLID);
    display->set_viewport(NULL);
    const unsigned fg = display->get_foreground();
    display->set_drawmode(DRMODE_SOLID);

    /* filled to the volume heard: the triangle's, once the wheel moved it;
       before, the volume, which the triangle is at */
    seen_volume = global_status.volume;
    const int share = moved ? limit * 10 : skin_volume_share();
    volume_limit_bar(r, (share * r->width + 500) / 1000);
    for (int i = 0; i < 2; i++)
    {
        const struct bitmap *bm = r->speaker[i];
        if (bm)
            display->bmp_part(bm, 0, 0, r->speaker_x[i], r->speaker_y[i],
                              bm->width, bm->height);
    }

    /* pointing up at the limit, the right end with none */
    const int cx = r->x + (limit * (r->width - 1) + 50) / 100;
    const int top = r->y + MIN(r->rows, BODY_ROWS) + 1;
    display->set_foreground(triangle_colour(r));
    for (int i = 0; i < (r->triangle + 1) / 2; i++)
        display->hline(cx - i, cx + i, top + i);
    display->set_foreground(fg);

    /* the triangle's limit, centred as the text is and in its font: last,
       as its glyphs may wait on the disk (draw()) */
    if (number_rows)
    {
        char buf[16];
        const char *text = format_volume_limit_step(buf, sizeof(buf), limit);
        int w, h;
        font_getstringsize((const unsigned char *)text, &w, &h, vp.font);
        display->set_viewport(&vp);
        display->set_drawmode(DRMODE_FG);
        display->set_foreground(ui_colour(UI_COLOUR_TEXT));
        display->putsxy((vp.width - w) / 2, number_y - vp.y, text);
        display->set_drawmode(DRMODE_SOLID);
    }
    display->set_viewport(last);
}

/* the row again as the limit or the volume changed, and only it put on the
   display */
static void update_row(void)
{
    struct volume_limit_row r;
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

/* the text in vp, which is set (volume_limit.h): in the middle of the room
   above the row, a little higher */
void volume_limit_text(const struct viewport *vp, const char *text,
                       const struct volume_limit_row *r)
{
    struct screen *display = &screens[SCREEN_MAIN];
    const int font = vp->font;
    const int line_h = font_get(font)->height;
    const char *line[MAX_LINES];
    int len[MAX_LINES];
    const int n = wrap(text, vp->width - 2 * TEXT_MARGIN, font, line, len);
    const int room = r->top - vp->y;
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
        display->putsxy((vp->width - w) / 2, y, buf);
    }
    display->set_drawmode(DRMODE_SOLID);
}

/* the screen whole: the text, then the row, put on the display at once */
static void draw(void)
{
    struct screen *display = &screens[SCREEN_MAIN];
    struct viewport *last = display->set_viewport(&vp);
    display->clear_viewport();

    struct volume_limit_row r;
    volume_limit_row(&r);
    volume_limit_text(&vp, str(LANG_VOLUME_LIMIT_PROMPT), &r);
    /* made again: the text's drawing may have waited on the disk for its
       glyphs, and the skin's memory moved meanwhile */
    draw_row(&r);
    display->set_viewport(&vp);
    display->update_viewport();
    display->set_viewport(last);
}

/* The limit at a step, and the music heard at its volume at once, louder or
   quieter than the volume set, the codec's alone */
static void preview(int step)
{
    limit = step;
    sound_set_volume_heard(volume_limit_volume(step));
}

/* the wheel's click, as a list's: none for a step past either end */
static bool click(int action, void *data)
{
    (void)data;
    switch (action)
    {
        case ACTION_STD_NEXT:
        case ACTION_STD_NEXTREPEAT:
            return limit < VOLUME_LIMIT_NONE;
        case ACTION_STD_PREV:
        case ACTION_STD_PREVREPEAT:
            return limit > 1;
        default:
            return true;
    }
}

/* the wheel's steps, up or down: false if it was at the end already */
static bool step(int steps)
{
    const int to = MAX(MIN(limit + steps, VOLUME_LIMIT_NONE), 1);
    if (to == limit)
        return false;
    moved = true;
    preview(to);
    return true;
}

/* the volume's step of the bar, the triangle's place before the wheel moves
   it: 1% at the least, as the lowest limit; the limit itself at it, which a
   bar of other than 100 steps would map back a step lower */
static int volume_place(void)
{
#ifdef HAVE_PERCEPTUAL_VOLUME
    if (volume_at_limit())
        return volume_limit_step();
    int count;
    const int step = volume_get_step(&count);
    return MAX(step * VOLUME_LIMIT_NONE / MAX(count, 1), 1);
#else
    return volume_limit_step(); /* no bar's steps to place it by */
#endif
}

/* the wheel's steps as Now Playing's volume takes them: its fine ones, six at
   most, those the screen was too busy for included; a button's one */
static int wheel_steps(void)
{
#ifdef HAVE_WHEEL_ACCELERATION
    const unsigned int data = get_action_data();
    if (wheel_data_is_wheel(data))
        return MIN(wheel_event_steps(data), 6);
#endif
    return 1;
}

void volume_limit_screen(void)
{
    limit = volume_place();
    moved = false;
    /* the wheel's steps half as far, as in Now Playing, and a remote's
       volume buttons this screen's while it's lit */
    action_volume_screen(true);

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
                dirty |= step(wheel_steps());
                break;
            case ACTION_STD_PREV:
            case ACTION_STD_PREVREPEAT:
                dirty |= step(-wheel_steps());
                break;
            /* a remote's volume buttons: the triangle, heard at once, two of
               the hundred steps a press as they set the volume elsewhere */
            case ACTION_SETTINGS_INC:
            case ACTION_SETTINGS_INCREPEAT:
                dirty |= step(2);
                break;
            case ACTION_SETTINGS_DEC:
            case ACTION_SETTINGS_DECREPEAT:
                dirty |= step(-2);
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
                /* to listen while choosing: what is loaded plays or pauses;
                   a remote's Play with the radio on, the radio, in place, as
                   in the lists (list.c) */
                if ((get_action_statuscode(NULL) & ACTION_REMOTE)
                    && radio_play_pause())
                    do_sbs_update_callback(0, NULL);
                else if (audio_status() & AUDIO_STATUS_PLAY)
                {
                    wps_do_playpause(false);
                    do_sbs_update_callback(0, NULL);
                }
                break;
            case ACTION_REDRAW:
                redraw = true;
                break;
            case ACTION_NONE:
#ifdef HAVE_BACKLIGHT
                /* the screen gone dark: out as by Menu, so that the volume
                   heard isn't left playing unseen, nor a press that wakes it
                   kept as a limit unseen */
                if (!is_backlight_on(false))
                {
                    done = true;
                    break;
                }
#endif
                /* the volume set meanwhile, as by Night Mode or an accessory:
                   the fill showing it, and the triangle at it if it wasn't
                   moved */
                if (global_status.volume != seen_volume)
                {
                    if (!moved)
                        limit = volume_place();
                    dirty = true;
                }
                break;
            default:
                done = default_event_handler(action) == SYS_USB_CONNECTED;
                break;
        }
    }

    /* kept by Select, the limit the triangle is at, moved or not: the one
       the screen shows. The volume as it was set again under it, which
       sound_set_volume() caps and keeps, before the one heard goes, so that a
       louder one is never heard for a moment. Any other way out, the volume
       and the limit as they were: the volume heard was the codec's alone */
    if (set && limit != volume_limit_step())
    {
        volume_limit_set(limit);
        settings_save();
        setvol();
    }
    sound_set_volume_heard(SOUND_VOLUME_AS_SET);
    action_volume_screen(false);
    viewportmanager_theme_undo(SCREEN_MAIN, false);
    pop_current_activity();
    if (!was_wide)
        menu_set_wide(false);
}
