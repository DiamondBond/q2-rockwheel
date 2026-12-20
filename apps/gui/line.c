/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2013 Thomas Martitz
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

#include <ctype.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include "string-extra.h"

#include "scroll_engine.h"
#include "system.h"
#include "line.h"
#include "stepped_div.h"
#include "gcc_extensions.h"
#include "icon.h"
#include "screens.h"
#include "settings.h"
#include "debug.h"
#include "viewport.h"
#include "language.h"
#include "debug.h"
#include "list.h"
#include "font.h"
#include "rbunicode.h"
#include "bidi.h"
#include "skin_engine/skin_engine.h"
#include "skin_engine/cover_palette.h"

#ifdef HAVE_REMOTE_LCD
#define MAX_LINES (LCD_SCROLLABLE_LINES + LCD_REMOTE_SCROLLABLE_LINES)
#else
#define MAX_LINES  LCD_SCROLLABLE_LINES
#endif


static void style_line(struct screen *display, int x, int y, struct line_desc *line);

static void put_text(struct screen *display, int x, int y, struct line_desc *line,
                      const char *text, bool prevent_scroll, int text_skip_pixels,
                      int badge_at);
static void draw_chevron(struct screen *display, int y, struct line_desc *line);
static void draw_speaker(struct screen *display, int y, struct line_desc *line);
static void draw_value(struct screen *display, int y, struct line_desc *line);
static bool has_value(struct screen *display, const struct line_desc *line);
static int value_right(struct screen *display, const struct line_desc *line);
static int decoration_width(struct screen *display, const struct line_desc *line);
static bool glyph_ink(int font, ucschar_t ch, int *top, int *bottom);
/* the explicit badge (line_desc.badge) for the text of a viewport */
struct badge {
    const unsigned char *alpha;
    unsigned char cap, w, gap;
};
static const struct badge *badge_for(int screen, int font, int *cap_top);
/* the theme's speaker after a text (line_desc.speaker), as a badge */
static const struct badge *speaker_badge(int screen, int font, int *cap_top);
/* the columns left blank between a badge and the thumb of a list's
   scrollbar line (line_bar), or the edge of its scrollbar beside the rows
   (line_set_bar_edge()) */
#define BADGE_BAR_CLEAR 3
static int ink_right_blank(int font, const char *text, size_t len);
static int badge_text_ink(const char *text, int font);
static void draw_badge(struct screen *display, const struct badge *badge,
                       int x, int y, const struct line_desc *line);

struct line_desc_scroll {
    struct line_desc desc;
    int rtl_cut; /* right to left, the viewport's end cut off for the text */
    /* of a part of a taller row, or of a row with something at its end right
       to left (end_width): the row's viewport, the line's top in it, its
       whole width and the columns at its start cut off for the text, which
       scrolls in part_vps. NULL for another line */
    struct viewport *row_vp;
    int part_top, full_width, left_cut;
    /* the explicit badge's column after a text that scrolls, where its
       first draw put it (put_text()), which the scroller's draws keep; 0
       for none */
    int badge_at;
    /* the list's scrollbar that is a line, which the row is under */
    struct line_bar bar;
    bool has_bar;
    bool used;
};

static struct line_bar list_bar;
static bool list_bar_set;
static int list_bar_edge = -1;

void line_set_bar(const struct line_bar *bar)
{
    list_bar_set = bar != NULL;
    if (bar)
        list_bar = *bar;
}

void line_set_bar_edge(int x)
{
    list_bar_edge = x;
}

void line_draw_bar(struct screen *display, const struct line_bar *bar,
                   int y, int height)
{
#ifdef HAVE_LCD_COLOR
    const struct viewport *vp = *display->current_viewport;
    const int x = bar->x - vp->x;
    const int last = y + height - 1;
    const unsigned fg = display->get_foreground();
    display->set_drawmode(DRMODE_SOLID);
    if (MAX(y, bar->top) <= MIN(last, bar->bottom))
    {
        display->set_foreground(ui_colour(UI_COLOUR_SCROLLBAR_LINE));
        display->vline(x, MAX(y, bar->top) - vp->y, MIN(last, bar->bottom) - vp->y);
    }
    /* the thumb across the line, as wide as the theme has it */
    const int thumb_w = MAX(ui_metric(UI_METRIC_SCROLLBAR_THUMB_W), 1);
    if (MAX(y, bar->thumb_top) <= MIN(last, bar->thumb_bottom))
    {
        display->set_foreground(ui_colour(UI_COLOUR_SCROLLBAR_THUMB));
        if (thumb_w > 1)
            display->fillrect(x - (thumb_w - 1) / 2, MAX(y, bar->thumb_top) - vp->y,
                              thumb_w, MIN(last, bar->thumb_bottom) - MAX(y, bar->thumb_top) + 1);
        else
            display->vline(x, MAX(y, bar->thumb_top) - vp->y,
                           MIN(last, bar->thumb_bottom) - vp->y);
    }
    /* over the selected row: its bar again in the track's place, and the
       thumb in its text's colour */
    const int sel_top = MAX(MAX(y, bar->top), bar->sel_top);
    const int sel_bottom = MIN(MIN(last, bar->bottom), bar->sel_bottom);
    if (sel_top <= sel_bottom)
    {
        display->set_foreground(bar->sel_ground);
        display->vline(x, sel_top - vp->y, sel_bottom - vp->y);
        if (MAX(sel_top, bar->thumb_top) <= MIN(sel_bottom, bar->thumb_bottom))
        {
            display->set_foreground(bar->sel_ink);
            display->vline(x, MAX(sel_top, bar->thumb_top) - vp->y,
                           MIN(sel_bottom, bar->thumb_bottom) - vp->y);
        }
    }
    display->set_foreground(fg);
#else
    (void)display; (void)bar; (void)y; (void)height;
#endif
}

/* The rows of a part of a taller row as a viewport of the row's, which the
   part's text is drawn in: its font's cell is taller than the part, and what
   it would draw past it, scrolling, nothing would paint over again. One for
   each screen, where the selected row's name scrolls alone */
static struct viewport part_vps[NB_SCREENS];

void line_scroll_stop_parts(struct screen *display)
{
    display->scroll_stop_viewport(&part_vps[display->screen_type]);
}

/* The second line of the row whose name scrolls in part_vps, when its cell
   starts in the name's part (line_draw_subline()'s top_dy < 0): each step of
   the name's paints the part's rows again, and the accents over the second
   line's capitals there with them; the scroller then draws its runs again
   as they were drawn, in those rows alone. One for each screen, as
   part_vps */
static struct part_subline {
    struct line_desc_scroll *line; /* the name's, which scrolls; or NULL */
    bool kept;                     /* its second line's runs are below */
    int font;
    int form; /* the whole text's forms, or -1 where each run's are its own */
    int first_x, text_x, y;        /* the runs' left and top on the screen */
    unsigned first_colour, text_colour;
    char first[64], text[MAX_PATH]; /* "" for none */
} part_sublines[NB_SCREENS];

/* where putsxy() puts a text w wide at x of vp, from the screen's left */
static int text_left(const struct viewport *vp, int x, int w)
{
    if (vp->flags & VP_FLAG_ALIGN_CENTER)
        return vp->x + MAX((vp->width - w) / 2 + x, 0);
    if (vp->flags & VP_FLAG_ALIGNMENT_MASK)
        return vp->x + vp->width - w - x;
    return vp->x + x;
}

/* In the part's viewport, current and as wide as the row: the second line's
   runs again, in the rows and columns style_line() painted from x */
static void part_subline_redraw(struct screen *display,
                                const struct line_desc_scroll *line, int x)
{
    const struct part_subline *ps = &part_sublines[display->screen_type];
    const int style = line->desc.style & _STYLE_DECO_MASK;
    if (!ps->kept || ps->line != line || style == STYLE_NONE)
        return;
    struct viewport *part = *display->current_viewport;
    struct viewport clip = *part;
    clip.flags &= ~VP_FLAG_ALIGNMENT_MASK;
    clip.x += x;
    clip.width -= x;
    /* a rounded selection's ends short of the gutter at the right */
    if (style == STYLE_GRADIENT && ui_metric(UI_METRIC_SELECTION_RADIUS) > 0
        && display->screen_type == SCREEN_MAIN)
        clip.width -= ui_metric(UI_METRIC_SELECTION_INSET_X);
    if (clip.width <= 0)
        return;
    clip.font = ps->font;
    display->set_viewport(&clip);
    display->set_drawmode(DRMODE_FG);
    if (ps->form >= 0)
        font_set_text_form(ps->form);
    if (ps->first[0])
    {
#if LCD_DEPTH > 1
        display->set_foreground(ps->first_colour);
#endif
        display->putsxy(ps->first_x - clip.x, ps->y - clip.y, ps->first);
    }
    if (ps->text[0])
    {
#if LCD_DEPTH > 1
        display->set_foreground(ps->text_colour);
#endif
        display->putsxy(ps->text_x - clip.x, ps->y - clip.y, ps->text);
    }
    if (ps->form >= 0)
        font_set_text_form(-1);
    display->set_viewport(part);
}

/* Allocate MAX_LINES+1 because at the time get_line_desc() is called
 * the scroll engine did not yet determine that it ran out of lines
 * (because puts_scroll_func() wasn't called yet. Therefore we can
 * run out of lines before setting the used field. By allocating
 * one item more we can survive that point and set used to false
 * if the scroll engine runs out of lines */
static struct line_desc_scroll lines[MAX_LINES+1];

static struct line_desc_scroll *get_line_desc(void)
{
    static unsigned line_index;
    struct line_desc_scroll *this;

    do
    {
        this = &lines[line_index++];
        if (line_index >= ARRAYLEN(lines))
            line_index = 0;
    } while (this->used);

    return this;
}

static void scroller(struct scrollinfo *s, struct screen *display)
{
    /* style_line() expects the entire line rect, including padding, to
     * draw selector properly across the text+padding. however struct scrollinfo
     * has only the rect for the text itself, which is off depending on the
     * line padding. this needs to be corrected for calling style_line().
     * The alternative would be to really redraw only the text area,
     * but that would complicate the code a lot */ 
    struct line_desc_scroll *line = s->userdata;
    if (!s->line)
    {
        line->used = false;
        struct part_subline *ps = &part_sublines[display->screen_type];
        if (ps->line == line)
        {
            ps->line = NULL;
            ps->kept = false;
        }
    }
    else if (line->row_vp)
    {
        /* the text in its own viewport, current now, as wide as the row's
           but for what's before it right to left: its bar from the row's
           start, the text cut off again (put_text()); then what's at the
           ends, in the row's middle, in the row's */
        struct viewport *vp = *display->current_viewport;
        const int x = vp->x, width = vp->width;
        vp->x -= line->left_cut;
        vp->width = line->full_width - line->rtl_cut;
        style_line(display, s->x, 0, &line->desc);
        put_text(display, s->x, s->y, &line->desc, s->line, true, s->offset,
                 line->badge_at);
        part_subline_redraw(display, line, s->x);
        vp->x = x;
        vp->width = width;
        struct viewport *part = display->set_viewport(line->row_vp);
        if (line->desc.style & STYLE_PLAYING)
            draw_speaker(display, line->part_top, &line->desc);
        draw_value(display, line->part_top, &line->desc);
        if (line->desc.style & STYLE_CHEVRON)
            draw_chevron(display, line->part_top, &line->desc);
        if (line->desc.draw_end)
            line->desc.draw_end(display, line->part_top, &line->desc);
        if (line->has_bar)
            line_draw_bar(display, &line->bar, line->row_vp->y,
                          line->row_vp->height);
        display->set_viewport(part);
    }
    else
    {
        int y = s->y - (line->desc.height/2 - display->getcharheight()/2)
                - line->desc.text_dy;
        /* the text's bar again, short of what's before it right to left */
        struct viewport *vp = *display->current_viewport;
        vp->width -= line->rtl_cut;
        style_line(display, s->x, y, &line->desc);
        put_text(display, s->x, s->y, &line->desc, s->line, true, s->offset,
                 line->badge_at);
        vp->width += line->rtl_cut;
        if (line->desc.style & STYLE_PLAYING)
            draw_speaker(display, y, &line->desc);
        draw_value(display, y, &line->desc);
        if (line->desc.style & STYLE_CHEVRON)
            draw_chevron(display, y, &line->desc);
        if (line->desc.draw_end)
            line->desc.draw_end(display, y, &line->desc);
        if (line->has_bar)
            line_draw_bar(display, &line->bar, vp->y + y, line->desc.height);
    }
}

static void scroller_main(struct scrollinfo *s)
{
    scroller(s, &screens[SCREEN_MAIN]);
}

#ifdef HAVE_REMOTE_LCD
static void scroller_remote(struct scrollinfo *s)
{
    scroller(s, &screens[SCREEN_REMOTE]);
}
#endif

static void (*scrollers[NB_SCREENS])(struct scrollinfo *s) = {
    scroller_main,
#ifdef HAVE_REMOTE_LCD
    scroller_remote,
#endif
};

static void put_icon(struct screen *display, int x, int y,
                     struct line_desc *line,
                     enum themable_icons icon)
{
    unsigned drmode = DRMODE_FG;
    /* Need to change the drawmode:
     * mono icons should behave like text, inverted on the selector bar
     * native (colored) icons should be drawn as-is */
    if (get_icon_format(display->screen_type) == FORMAT_MONO && (line->style & STYLE_INVERT))
        drmode = DRMODE_SOLID | DRMODE_INVERSEVID;

    display->set_drawmode(drmode);
    screen_put_iconxy(display, x, y, icon);
}


/* text in width, ending in "…" if it is wider: its buffer in a frame of
   its own, which only the UI's draws have. Returns the column after its
   ink, from x */
static NO_INLINE int put_fitted(struct screen *display, int x, int y,
                                const char *text, int font, int width)
{
    char fitted[MAX_PATH];
    /* cut short in the form of the whole, as when it isn't */
    font_set_text_form(font_text_form((const unsigned char *)text, -1));
    const char *shown = line_fit(text, font, width, fitted, sizeof(fitted));
    display->putsxy_scroll_func(x, y, shown ? shown : "", NULL, NULL, 0);
    font_set_text_form(-1);
    return shown ? font_getstringsize(shown, NULL, NULL, font)
                   - ink_right_blank(font, shown, (size_t)-1) : 0;
}

/* put_fitted()'s column after the ink, without drawing: on the UI's draws
   only, for the same reason */
static NO_INLINE int fitted_ink(const char *text, int font, int width)
{
    char fitted[MAX_PATH];
    font_set_text_form(font_text_form((const unsigned char *)text, -1));
    const char *shown = line_fit(text, font, width, fitted, sizeof(fitted));
    font_set_text_form(-1);
    return shown ? font_getstringsize(shown, NULL, NULL, font)
                   - ink_right_blank(font, shown, (size_t)-1) : 0;
}

/* put_text() of the text's first keep bytes, on the UI's draws only: their
   copy in a frame of its own, as put_fitted()'s */
static NO_INLINE void put_unspaced(struct screen *display, int x, int y,
                                   struct line_desc *line, const char *text,
                                   size_t keep, int text_skip_pixels)
{
    char unspaced[MAX_PATH];
    memcpy(unspaced, text, keep);
    unspaced[keep] = '\0';
    put_text(display, x, y, line, unspaced, false, text_skip_pixels, 0);
}

/* badge_at: the scroller's, of a text that scrolls with a badge after it
   (line_desc_scroll); 0 for the other draws */
static void put_text(struct screen *display,
                      int x, int y, struct line_desc *line,
                      const char *text, bool prevent_scroll,
                      int text_skip_pixels, int badge_at)
{
    /* set drawmode because put_icon() might have changed it */
    unsigned drmode = DRMODE_FG;
    if (line->style & STYLE_INVERT)
        drmode = DRMODE_SOLID | DRMODE_INVERSEVID;

    display->set_drawmode(drmode);

    /* The text short of a speaker or a chevron at the right end, on their strip
       of background: as wide as the line, a title that ended under them didn't
       scroll and lost its end, and one that did never showed it */
    struct viewport *vp = *display->current_viewport;
    const int vp_x = vp->x, vp_width = vp->width;
    /* and short of what the list draws at the row's end (end_width): right
       to left at its start, the viewport's start moved past it */
    const bool rtl = VP_IS_RTL(vp);
    const int end = line->end_width > 0 && line->end_width < vp->width - x ?
                    line->end_width : 0;
    const int deco = MAX(decoration_width(display, line), rtl ? 0 : end);
    if (deco > 0 && deco < vp->width - x)
        vp->width -= deco;
    const int left_cut = rtl ? end : 0;
    vp->x += left_cut;
    vp->width -= left_cut;
    /* The explicit badge after the text, a gap after its ink, clear of the
       list's scrollbar (a line drawn over the rows' end or a box beside
       them, BADGE_BAR_CLEAR) and, in a list's row, of the screen's edge. A
       text that doesn't fit with it has the room left of it: cut short, it
       ends in "…" and the badge comes after that. A line that scrolls, as
       the selected row cut short, has the badge where its first draw put
       it and scrolls short of it: the scroller's draws take that place
       (badge_at) and work nothing out again, as they can't fit a text on
       their stack and their copy of the line (line_desc_scroll) has a
       height where a skin's line has none. The speaker after a title
       (line_desc.speaker) goes as the badge does */
    const struct badge *badge = NULL;
    int badge_x = 0, badge_y = 0;
    bool badge_cuts = false;
    if ((line->badge || line->speaker) && !rtl && *text
        && (badge_at > 0 || !prevent_scroll))
    {
        int cap_top;
        badge = line->speaker ? speaker_badge(display->screen_type, vp->font, &cap_top)
                              : badge_for(display->screen_type, vp->font, &cap_top);
        const int room = badge ? badge->gap + badge->w : 0;
        int limit = vp->width;
        if (list_bar_set && display->screen_type == SCREEN_MAIN)
        {
            const int thumb_w = MAX(ui_metric(UI_METRIC_SCROLLBAR_THUMB_W), 1);
            limit = MIN(limit, list_bar.x - vp->x - (thumb_w - 1) / 2
                               - BADGE_BAR_CLEAR);
        }
        if (list_bar_edge >= 0 && display->screen_type == SCREEN_MAIN)
            limit = MIN(limit, list_bar_edge - vp->x - BADGE_BAR_CLEAR);
        /* and a list's row's as far from the screen's edge as its text is
           from the other, where the theme has no place at the rows' end of
           its own (UI_METRIC_ROW_RIGHT); a skin's line (height -1) fits to
           its viewport, as write_line and title_wrap_make measure it */
        if (display->screen_type == SCREEN_MAIN && line->height > 0
            && !ui_metric(UI_METRIC_ROW_RIGHT))
            limit = MIN(limit, display->lcdwidth - ui_metric(UI_METRIC_TEXT_INSET)
                               - vp->x);
        if (badge && badge_at > 0)
        {
            badge_y = y + cap_top;
            badge_x = badge_at;
            vp->width = badge_x - badge->gap;
        }
        else if (badge && limit - x > room)
        {
            /* after the ink of the whole text but the spaces at its end
               (badge_text_ink()), drawn from text_skip_pixels on */
            const int ink = badge_text_ink(text, vp->font);
            badge_y = y + cap_top;
            if (ink + room <= limit - x)
                badge_x = x + ink - text_skip_pixels + badge->gap;
            else
            {
                badge_cuts = true;
                vp->width = limit - room;
                /* at the room's end, unless the "…" moves it (below) */
                badge_x = vp->width + badge->gap;
                if (line->scroll && !prevent_scroll)
                {
                    const int fitted = fitted_ink(text, vp->font, vp->width - x);
                    if (fitted > 0)
                    {
                        badge_x = x + fitted + badge->gap;
                        vp->width = x + fitted;
                    }
                }
            }
        }
        else
            badge = NULL;
    }
    /* A line that fits with its badge but for the spaces at its end, which
       MP4, Vorbis and APE tags keep, goes without them: they alone would
       have it scroll. Its copy in a frame of its own (put_unspaced()), on
       the UI's draws only, as put_fitted()'s */
    if (badge && !badge_cuts && !prevent_scroll)
    {
        const size_t len = strlen(text);
        size_t keep = len;
        while (keep > 0 && text[keep - 1] == ' ')
            keep--;
        if (keep > 0 && keep < len && keep < MAX_PATH)
        {
            vp->x = vp_x;
            vp->width = vp_width;
            put_unspaced(display, x, y, line, text, keep, text_skip_pixels);
            return;
        }
    }
    /* Right to left, the text runs leftwards from x short of the right end,
       where there may be something before it, as an album's year: the
       viewport ends at x for it. Its scrolling, which the scroll engine
       doesn't mirror, then has the text's area, and leaves that alone */
    int rtl_cut = 0;
    if (VP_IS_RTL(vp) && x > 0 && x < vp->width)
    {
        rtl_cut = x;
        vp->width -= x;
        x = 0;
    }
    /* of a part of a taller row, in the part's rows alone: in a viewport of
       them, the scroller's when it scrolls (part_vps); so too a row cut off
       at its start, whose scrolling has the viewport it was put in, which
       the list's isn't */
    struct viewport part;
    struct viewport *part_vp = NULL;
    int part_top = 0;
    if ((line->row_height > 0 || left_cut) && !prevent_scroll)
    {
        const int height = line->height == -1 ? display->getcharheight()
                                              : line->height;
        part_top = y - (height/2 - display->getcharheight()/2) - line->text_dy;
        part_vp = line->scroll ? &part_vps[display->screen_type] : &part;
        *part_vp = *vp;
        part_vp->y += part_top;
        part_vp->height = height;
        y -= part_top;
        display->set_viewport(part_vp);
    }

    if (line->scroll && !prevent_scroll)
    {
        bool scrolls;
        struct line_desc_scroll *line_data = get_line_desc();
        line_data->desc = *line;
        /* precalculate to avoid doing it in the scroller, it's save to
         * do this on the copy of the original line_desc*/
        if (line_data->desc.height == -1)
            line_data->desc.height = display->getcharheight();
        line_data->rtl_cut = rtl_cut;
        line_data->row_vp = part_vp ? vp : NULL;
        line_data->part_top = part_top;
        line_data->full_width = vp_width;
        line_data->left_cut = left_cut;
        line_data->badge_at = badge ? badge_x : 0;
        line_data->has_bar = list_bar_set && display->screen_type == SCREEN_MAIN;
        if (line_data->has_bar)
            line_data->bar = list_bar;
        scrolls = display->putsxy_scroll_func(x, y, text,
            scrollers[display->screen_type], line_data, text_skip_pixels);
        if (scrolls && line->pace && display->screen_type == SCREEN_MAIN)
            lcd_scroll_set_pace(x, y, line->pace);
        line_data->used = scrolls;
        if (part_vp == &part_vps[display->screen_type])
        {
            struct part_subline *ps = &part_sublines[display->screen_type];
            ps->line = scrolls ? line_data : NULL;
            ps->kept = false;
        }
    }
    /* A row's name too long for its place ends in "…" in a theme with a
       place at every row's right end (UI_METRIC_ROW_RIGHT), and before what
       a list draws at a row's end (end_width) or the explicit badge in any:
       cut bare before a chevron or the badge it read as a fault. Not the
       scroller's draws of the row that scrolls (prevent_scroll), which show
       the text's parts as they are, on a thread with a small stack */
    else if (!prevent_scroll && line->height > 0 && text_skip_pixels == 0
             && vp->width > x
             && (end || badge_cuts
                 || (display->screen_type == SCREEN_MAIN
                     && ui_metric(UI_METRIC_ROW_RIGHT) && !rtl)))
    {
        const int ink = put_fitted(display, x, y, text, vp->font, vp->width - x);
        if (badge_cuts)
            badge_x = x + ink + badge->gap;
    }
    else
        display->putsxy_scroll_func(x, y, text, NULL, NULL, text_skip_pixels);
    if (part_vp)
        display->set_viewport(vp);
    vp->x = vp_x;
    vp->width = vp_width;
    if (badge)
    {
        draw_badge(display, badge, badge_x, badge_y, line);
        display->set_drawmode(drmode);
    }
}

/* A line consists of:
 * |[Ss]|[i]|[Ss]|[t]|, where s is empty space (pixels), S is empty space
 * (n space characters), i is an icon and t is the text.
 *
 * All components are optional. However, even if none are specified the whole
 * line will be cleared and redrawn.
 *
 * For empty space with the width of an icon use i and pass Icon_NOICON as
 * corresponding argument.
 */
static void print_line(struct screen *display,
                      int x, int y, struct line_desc *line,
                      const char *fmt, va_list ap)
{
    const char *str;
    bool num_is_valid;
    int ch, num, height;
    int xpos = x;
    int icon_y, icon_h, icon_w;
    enum themable_icons icon;
    char tempbuf[MAX_PATH+32];
    unsigned int tempbuf_idx;
    int max_width = display->getwidth();

    height = line->height == -1 ? display->getcharheight() : line->height;
    icon_h = get_icon_height(display->screen_type);
    icon_w = get_icon_width(display->screen_type);
    tempbuf_idx = 0;
    /* For the icon use a differnet calculation which to round down instead.
     * This tends to align better with the font's baseline for small heights.
     * A proper aligorithm would take the baseline into account but this has
     * worked sufficiently well for us (fix this if needed) */
    icon_y = y + (height - icon_h)/2;
    /* vertically center string on the line
     * x/2 - y/2 rounds up compared to (x-y)/2 if one of x and y is odd */
    y += height/2 - display->getcharheight()/2 + line->text_dy;

    /* parse format string */
    while (xpos < max_width)
    {
        ch = *fmt++;
        /* need to check for escaped '$' */
        if (ch == '$' && *fmt != '$')
        {
            /* extra flag as num == 0 can be valid */
            num_is_valid = false;
            num = 0;
            if (tempbuf_idx)
            {   /* flush pending inline text */
                tempbuf_idx = tempbuf[tempbuf_idx] = 0;
                put_text(display, xpos, y, line, tempbuf, false, 0, 0);
                line->badge = line->speaker = false; /* after the first text alone */
                xpos += display->getstringsize(tempbuf, NULL, NULL);
                if (xpos >= max_width)
                    return;
            }
next:
            ch = *fmt++;
            switch(ch)
            {
                case '*': /* num from parameter list */
                    num = va_arg(ap, int);
                    num_is_valid = true;
                    goto next;

                case 'i': /* icon (without pad) */
                case 'I': /* icon with pad */
                    if (ch == 'i')
                        num = 0;
                    else /* 'I' */
                        if (!num_is_valid)
                            num = 1;
                    icon = va_arg(ap, int);
                    /* draw it, then skip over */
                    if (icon != Icon_NOICON)
                        put_icon(display, xpos + num, icon_y, line, icon);
                    xpos += icon_w + num*2;
                    break;

                case 'S':
                    if (!num_is_valid)
                        num = 1;
                    xpos += num * display->getcharwidth();
                    break;

                case 's':
                    if (!num_is_valid)
                        num = 1;
                    xpos += num;
                    break;

                case 't':
                    str = va_arg(ap, const char *);
                    put_text(display, xpos, y, line, str, false, num, 0);
                    if (*str)
                        line->badge = line->speaker = false;
                    xpos += display->getstringsize(str, NULL, NULL);
                    break;

                default:
                    if (LIKELY(isdigit(ch)))
                    {
                        num_is_valid = true;
                        num = 10*num + ch - '0';
                        goto next;
                    }
                    else
                    {
                        /* any other character here is an erroneous format string */
                        display->putsxyf(xpos, y, "<E:%c>", ch);
                        /* Don't consider going forward, fix the caller */
                        return;
                    }
            }
        }
        else
        {   /* handle string constant in format string */
            if (tempbuf_idx < sizeof(tempbuf)-1)
            {
                tempbuf[tempbuf_idx++] = ch;
            }
            else if (tempbuf_idx == sizeof(tempbuf)-1)
            {
                tempbuf[tempbuf_idx++] = '\0';
                DEBUGF("%s ", ch ? "put_line: String truncated" : "");
            }
            if (!ch)
            {   /* end of format string. flush pending inline string, if any */
                if (tempbuf[0])
                    put_text(display, xpos, y, line, tempbuf, false, 0, 0);
                return;
            }
            else if (ch == '$')
                fmt++; /* escaped '$', display just once */
        }
    }
}

/* The line ends its row at the bottom, as a part of a taller one may not:
   the bevel's dark edge and the separator are under the whole row */
static bool ends_row(const struct line_desc *line, int height)
{
    return line->row_height <= 0 || line->row_top + height >= line->row_height;
}

#if !defined(HAVE_LCD_COLOR) && LCD_DEPTH > 1
/* c1 moved pct percent of the way to c2: a greyscale screen's values are
   its levels of brightness, a rounded corner's edge in its greys
   (line_fill_rounded()) */
static unsigned mix_color(unsigned c1, unsigned c2, int pct)
{
    return (int)c1 + ((int)c2 - (int)c1) * pct / 100;
}
#endif

#ifdef HAVE_LCD_COLOR
/* c1 moved pct percent of the way to c2 */
static unsigned mix_color(unsigned c1, unsigned c2, int pct)
{
    /* signed, the unpacked components are unsigned */
    int r = RGB_UNPACK_RED(c1), g = RGB_UNPACK_GREEN(c1), b = RGB_UNPACK_BLUE(c1);
    r += ((int)RGB_UNPACK_RED(c2) - r) * pct / 100;
    g += ((int)RGB_UNPACK_GREEN(c2) - g) * pct / 100;
    b += ((int)RGB_UNPACK_BLUE(c2) - b) * pct / 100;
    return LCD_RGBPACK(r, g, b);
}

/* The look's bevel on a gradient selection bar (Dieter's): its top row
   bevel[0] percent of the way to white, its last two bevel[1] and bevel[2]
   to black, by the look's values. A bar right under the status line has no
   lit top row: the line's hairline is its edge, and a lit row between them
   read as a gap */
static void draw_bevel(struct screen *display, int x, int y, int width,
                       int height, struct line_desc *line,
                       const signed char *bevel)
{
    unsigned fg = display->get_foreground();
    if (line->line == 0 && line->row_top == 0
        && (*display->current_viewport)->y + y != ui_metric(UI_METRIC_STATUS_ROWS))
    {
        display->set_foreground(mix_color(line->line_color, LCD_WHITE, bevel[0]));
        display->hline(x, x + width - 1, y);
    }
    if (line->line == line->nlines - 1 && height > 3
        && ends_row(line, line->height))
    {
        if (bevel[1])
        {
            display->set_foreground(mix_color(line->line_end_color, LCD_BLACK, bevel[1]));
            display->hline(x, x + width - 1, y + height - 2);
        }
        display->set_foreground(mix_color(line->line_end_color, LCD_BLACK, bevel[2]));
        display->hline(x, x + width - 1, y + height - 1);
    }
    display->set_foreground(fg);
}

#if LCD_DEPTH == 16
/* classic_power.c's dither565(): a 4x4 ordered dither */
static const unsigned char gradient_bayer[16] = { 0, 8, 2, 10, 12, 4, 14, 6,
                                                  3, 11, 1, 9, 15, 7, 13, 5 };

/* The rows of lcd_gradient_fillrect_part() dithered, with
   UI_METRIC_SELECTION_DITHER: each row's colour in sixteenths of a level,
   its pixels in RGB565 by their place on the screen, so that a strip of it
   drawn again, as under a scrolling name, is the same. A row is a picture
   of a pixel's height from the screen's column 0, its four colours in
   turn */
static void gradient_dithered(struct screen *display, int x, int y, int width,
                              int height, unsigned start, unsigned end,
                              int src_height, int skip)
{
    static fb_data row[LCD_WIDTH + 1];
    const struct viewport *vp = *display->current_viewport;
    const int from[3] = { RGB_UNPACK_RED(start) * 16,
                          RGB_UNPACK_GREEN(start) * 16,
                          RGB_UNPACK_BLUE(start) * 16 };
    const int to[3] = { RGB_UNPACK_RED(end) * 16, RGB_UNPACK_GREEN(end) * 16,
                        RGB_UNPACK_BLUE(end) * 16 };
    /* a column past the width, as the gradient's rows */
    const int sx = vp->x + x;
    const int w = MIN(width + 1, LCD_WIDTH - sx);
    if (height <= 0 || src_height <= 0 || w <= 0 || sx < 0)
        return;
    /* each channel's (from * src_height + (to - from) * k + src_height / 2)
       / src_height at row k, rounded down: the same as C has it once
       clamped at 0 */
    struct stepped_div at[3];
    for (int j = 0; j < 3; j++)
        stepped_div_start(&at[j], from[j] * src_height + (to[j] - from[j]) * skip
                                  + src_height / 2,
                          to[j] - from[j], src_height);
    for (int i = 0; i < height; i++)
    {
        const int sy = vp->y + y + i;
        int c[3];
        for (int j = 0; j < 3; j++)
        {
            c[j] = MIN(MAX((int)at[j].q, 0), 4080);
            stepped_div_next(&at[j]);
        }
        fb_data four[4];
        for (int q = 0; q < 4; q++)
        {
            const int d = (2 * gradient_bayer[((sy & 3) << 2) | q] + 1) * 4080;
            four[q] = FB_RGBPACK_LCD(MIN((c[0] * 992 + d) / 130560, 31),
                                     MIN((c[1] * 2016 + d) / 130560, 63),
                                     MIN((c[2] * 992 + d) / 130560, 31));
        }
        for (int j = 0; j < w; j++)
            row[sx + j] = four[(sx + j) & 3];
        display->bitmap_part(row, sx, 0, STRIDE(SCREEN_MAIN, LCD_WIDTH + 1, 1),
                             x, y + i, w, 1);
    }
}
#endif

/* A gradient selection bar's rows from y, height of them, those of an item
   src_height high from its row skip, as lcd_gradient_fillrect_part() has
   them, dithered in a theme that has it (gradient_dithered()). With
   list_selector_bevel: the look's bevel, or, for a look without one
   (Classic's), a stock iPod's top line: its top row a line of the
   gradient's dark end, the gradient from its start on the row under it to
   its end on the last, and no edge at the foot; or a stock iPod classic's
   two lines (UI_METRIC_SELECTION_LINES): the top row in
   UI_COLOUR_SELECTOR_TOP_LINE, the last in UI_COLOUR_SELECTOR_FOOT_LINE,
   the gradient on the rows between. Without it (Modern's, Neo's) the plain
   gradient */
static void selection_gradient(struct screen *display, int x, int y,
                               int width, int height, int src_height,
                               int skip, struct line_desc *line)
{
    const signed char *bevel = global_settings.list_selector_bevel
        ? ui_theme_look(global_settings.dark_theme)->bevel : NULL;
    if (bevel && !bevel[0] && !bevel[1] && !bevel[2])
    {
        bevel = NULL;
        const bool lines = ui_metric(UI_METRIC_SELECTION_LINES);
        if (src_height > (lines ? 3 : 2))
        {
            const unsigned fg = display->get_foreground();
            /* the foot's line where these rows reach it, as wide as the
               top's; the gradient's rows end over it */
            if (lines && skip + height >= src_height)
            {
                display->set_foreground(ui_colour(UI_COLOUR_SELECTOR_FOOT_LINE));
                display->hline(x, x + width, y + src_height - 1 - skip);
                height = src_height - 1 - skip;
            }
            if (skip == 0)
            {
                display->set_foreground(lines ? ui_colour(UI_COLOUR_SELECTOR_TOP_LINE)
                                              : line->line_end_color);
                /* as wide as the gradient's rows, which go a column past
                   the width */
                display->hline(x, x + width, y);
                y++;
                height--;
            }
            else
                skip--;
            display->set_foreground(fg);
            /* the gradient's steps one fewer than its rows, so that its
               last row is the end colour: lcd_gradient_fillrect_part()
               goes on a row past src_height */
            src_height -= lines ? 3 : 2;
            if (height <= 0)
                return;
        }
    }
#if LCD_DEPTH == 16
    if (display->screen_type == SCREEN_MAIN
        && ui_metric(UI_METRIC_SELECTION_DITHER))
        gradient_dithered(display, x, y, width, height, line->line_color,
                          line->line_end_color, src_height, skip);
    else
#endif
    display->gradient_fillrect_part(x, y, width, height, line->line_color,
                                    line->line_end_color, src_height, skip);
    if (bevel)
        draw_bevel(display, x, y, width, height, line, bevel);
}
#endif

/* How much of a pixel of a corner rounded to radius r is inside the
   rounding, in sixteenths, by 4x4 points of it: column and edge from the
   corner's outer side and outer edge, 0 to r - 1 */
static int corner_points(int r, int column, int edge)
{
    int cover = 0;
    for (int k = 0; k < 16; k++)
    {
        const int dx = 8 * r - (8 * column + 2 * (k & 3) + 1);
        const int dy = 8 * r - (8 * edge + 2 * (k >> 2) + 1);
        cover += dx * dx + dy * dy <= 64 * r * r;
    }
    return cover;
}

/* corner_points() of each radius up to CORNER_TABLE_R, made the first time
   it's asked for: the same across the corner's diagonal, each pair once */
#define CORNER_TABLE_R 16
static uint8_t corner_table[CORNER_TABLE_R * (CORNER_TABLE_R + 1)
                            * (CORNER_TABLE_R + 2) / 6];
static uint32_t corner_made; /* bit r - 1 */

static int corner_cover(int r, int column, int edge)
{
    if (r < 1 || r > CORNER_TABLE_R || (unsigned)column >= (unsigned)r
        || (unsigned)edge >= (unsigned)r)
        return corner_points(r, column, edge);
    uint8_t *table = &corner_table[(r - 1) * r * (r + 1) / 6];
    if (!(corner_made & (1u << (r - 1))))
    {
        for (int a = 0; a < r; a++)
            for (int b = 0; b <= a; b++)
                table[a * (a + 1) / 2 + b] = corner_points(r, a, b);
        corner_made |= 1u << (r - 1);
    }
    const int a = MAX(column, edge), b = MIN(column, edge);
    return table[a * (a + 1) / 2 + b];
}

int line_corner_cover(int r, int column, int edge)
{
    return corner_cover(r, column, edge);
}

/* The selection as a rounded rectangle in colour, on the ground: the rows
   top to top + height of one row_h high, from clip_x to the right, the rest
   of it left alone. Its corners' pixels are the colour mixed with the ground
   by how much of each is inside the rounding, set rather than blended, so
   that drawing a strip of it again gives the same. */
#ifdef HAVE_LCD_COLOR
static void selection_rounded(struct screen *display, int clip_x, int y,
                              int top, int height, int row_h, int inset_y,
                              unsigned colour)
{
    const int r = ui_metric(UI_METRIC_SELECTION_RADIUS);
    const int x0 = ui_metric(UI_METRIC_SELECTION_INSET_X);
    const int x1 = display->getwidth() - x0; /* past its last column */
    const int h = row_h - 2 * inset_y;
    const unsigned ground = display->get_background();
    const unsigned fg = display->get_foreground();
    display->set_drawmode(DRMODE_SOLID);
    for (int row = MAX(top, inset_y); row < MIN(top + height, row_h - inset_y); row++)
    {
        const int edge = MIN(row - inset_y, h - 1 - (row - inset_y));
        const int yy = y + row - top;
        int in = 0; /* the columns of a corner in this row */
        if (edge < r)
        {
            in = r;
            for (int i = 0; i < r; i++)
            {
                const int cover = corner_cover(r, i, edge);
                if (!cover)
                    continue;
                display->set_foreground(mix_color(ground, colour, cover * 100 / 16));
                if (x0 + i >= clip_x)
                    display->drawpixel(x0 + i, yy);
                if (x1 - 1 - i >= clip_x)
                    display->drawpixel(x1 - 1 - i, yy);
            }
        }
        display->set_foreground(colour);
        if (MAX(x0 + in, clip_x) <= x1 - 1 - in)
            display->hline(MAX(x0 + in, clip_x), x1 - 1 - in, yy);
    }
    display->set_foreground(fg);
}
#endif

void line_fill_rounded(struct screen *display, int x, int y, int w, int h,
                       int r, unsigned colour)
{
    const unsigned ground = display->get_background();
    const unsigned fg = display->get_foreground();
    display->set_drawmode(DRMODE_SOLID);
    r = MIN(r, MIN(w, h) / 2);
    for (int row = 0; row < h; row++)
    {
        const int edge = MIN(row, h - 1 - row);
        int in = 0;
        if (edge < r)
        {
            in = r;
            for (int i = 0; i < r; i++)
            {
                const int cover = corner_cover(r, i, edge);
                if (!cover)
                    continue;
                display->set_foreground(mix_color(ground, colour, cover * 100 / 16));
                display->drawpixel(x + i, y + row);
                display->drawpixel(x + w - 1 - i, y + row);
            }
        }
        display->set_foreground(colour);
        if (x + in <= x + w - 1 - in)
            display->hline(x + in, x + w - 1 - in, y + row);
    }
    display->set_foreground(fg);
}

unsigned line_selection_bar(struct screen *display, int x, int y, int width,
                            int height)
{
#ifdef HAVE_LCD_COLOR
    if (display->depth >= 16)
    {
        struct line_desc line = LINE_DESC_DEFINIT;
        line.height = height;
        line.line_color = global_settings.lss_color;
        line.line_end_color = line.line_color;
        if (global_settings.cursor_style == SYNCLIST_CURSOR_GRADIENT)
            line.line_end_color = global_settings.lse_color;
        display->set_drawmode(DRMODE_FG);
        selection_gradient(display, x, y, width, height, height, 0, &line);
        return global_settings.lst_color;
    }
#endif
    display->set_drawmode(DRMODE_SOLID);
    display->fillrect(x, y, width, height);
    return display->get_background();
}

#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
#include "dieter_glyphs.h"
extern void lcd_alpha_bitmap_part(const unsigned char *src, int src_x,
                                  int src_y, int stride, int x, int y,
                                  int width, int height);
#endif

static void style_line(struct screen *display,
                       int x, int y, struct line_desc *line)
{
    int style = line->style;
    int width = display->getwidth();
    int height = line->height == -1 ? display->getcharheight() : line->height;
    int bar_height = height;

    /* mask out gradient and colorbar styles for non-color displays */
    if (display->depth < 16 && (style & (STYLE_COLORBAR|STYLE_GRADIENT)))
    {
        style &= ~(STYLE_COLORBAR|STYLE_GRADIENT);
        style |= STYLE_INVERT;
    }

    if (line->separator_height > 0 && (line->line == line->nlines-1)
        && ends_row(line, height))
    {
        int sep_height = MIN(line->separator_height, height);
        display->set_drawmode(DRMODE_FG);
#ifdef HAVE_LCD_COLOR
        display->set_foreground(global_settings.list_separator_color);
#endif
        display->fillrect(x, y + height - sep_height, width, sep_height);
        bar_height -= sep_height;
#ifdef HAVE_LCD_COLOR
        display->set_foreground(global_settings.fg_color);
#endif
    }

    /* mask out gradient and colorbar styles for non-color displays */
    if (display->depth < 16)
    {
        if (style & (STYLE_COLORBAR|STYLE_GRADIENT))
        {
            style &= ~(STYLE_COLORBAR|STYLE_GRADIENT);
            style |= STYLE_INVERT;
        }
        style &= ~STYLE_COLORED;
    }

    switch (style & _STYLE_DECO_MASK)
    {
#ifdef HAVE_LCD_COLOR
        case STYLE_GRADIENT:
        {
            /* of a part, the whole row's gradient from the part's top */
            const int row = line->row_height > 0 ? line->row_height : height;
            if (ui_metric(UI_METRIC_SELECTION_RADIUS) > 0
                && display->screen_type == SCREEN_MAIN)
            {
                /* the ground under it first, as the default style has it,
                   but the gutter right of it, where the scrollbar is */
                display->set_drawmode(DRMODE_BG | DRMODE_INVERSEVID);
                display->fillrect(x, y, width - x
                                  - ui_metric(UI_METRIC_SELECTION_INSET_X), bar_height);
                /* an item of several lines is one rectangle over them all */
                selection_rounded(display, x, y,
                                  row * line->line + line->row_top, bar_height,
                                  row * line->nlines,
                                  line->row_height > 0 || line->bar_whole ? 0
                                  : ui_metric(UI_METRIC_SELECTION_INSET_Y),
                                  line->line_color);
                break;
            }
            display->set_drawmode(DRMODE_FG);
            selection_gradient(display, x, y, width, bar_height,
                               row*line->nlines, row*line->line + line->row_top,
                               line);
            break;
        }
        case STYLE_COLORBAR:
            /*display->set_drawmode(DRMODE_FG);*/
            display->set_foreground(line->line_color);
            /*display->fillrect(x, y, width - x, bar_height);*/
            /* Fall through */
#endif
        case STYLE_INVERT:
            display->set_drawmode(DRMODE_FG);
            display->fillrect(x, y, width - x, bar_height);
            break;
        case STYLE_DEFAULT: default:
            display->set_drawmode(DRMODE_BG | DRMODE_INVERSEVID);
            display->fillrect(x, y, width - x, bar_height);
            break;
        case STYLE_NONE:
            break;
    }
#if (LCD_DEPTH > 1 || (defined(LCD_REMOTE_DEPTH) && LCD_REMOTE_DEPTH > 1))
    /* prepare fg and bg colors for text drawing, be careful to not
     * override any previously set colors unless mandated by the style */
    if (display->depth > 1)
    {
        if (style & STYLE_COLORED)
        {
            if (style & STYLE_INVERT)
                display->set_background(line->text_color);
            else
                display->set_foreground(line->text_color);
        }
        else if (style & (STYLE_GRADIENT|STYLE_COLORBAR))
            display->set_foreground(line->text_color);
    }
#endif
}

/* The strip of the line's background from x to the right end, under what's
   drawn there: of a part of a taller row, the whole row's, as what's on it is
   in the row's middle and goes over into the other part. Drawn again with
   what's on it, rather than over it, which would darken its edges */
static void style_strip(struct screen *display, int x, int y,
                        struct line_desc *line)
{
    if (line->row_height <= 0)
    {
        style_line(display, x, y, line);
        return;
    }
    struct line_desc row = *line;
    row.height = line->row_height;
    row.row_top = 0;
    style_line(display, x, y - line->row_top, &row);
}

/* the top of something h high in the middle of the line at y, or of its row */
static int line_middle(struct screen *display, int y,
                       const struct line_desc *line, int h)
{
    if (line->row_height > 0)
        return y - line->row_top + (line->row_height - h) / 2;
    const int height = line->height == -1 ? display->getcharheight() : line->height;
    return y + (height - h) / 2;
}

/* The chevron at the right end of a line of an item that leads to more, as
   on a stock iPod. It goes over whatever text scrolled there, on a strip of
   the line's own background. */
#define CHEVRON_MARGIN ui_metric(UI_METRIC_CHEVRON_MARGIN)
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
/* drawn like anti-aliased glyphs, in Rockbox' alpha format (4 bits from 0
   opaque to 15 transparent, low nibble first, rows run on without
   padding): Classic's chevron, a stock iPod classic's (Classic (7G)'s, whose
   look Classic took, ui_theme.h UI_CLASSIC_7G) */
#include "classic7g_glyphs.h"
#ifdef UI_THEME_HAS_CLASSIC_5G
/* Classic (5G)'s chevron, a stock 5G's */
#include "classic5g_glyphs.h"
#endif
/* the speaker of the song playing, in the same format: made by
   themes/tools/make_list_glyphs.py */
static const unsigned char speaker_alpha[] = {
    0xff, 0xff, 0xff, 0xdf, 0xff, 0xbf, 0xfe, 0xff, 0xff, 0xff, 0x6f, 0xf7,
    0xef, 0x40, 0xff, 0xff, 0xff, 0x4e, 0x70, 0xef, 0xaf, 0x80, 0xff, 0xff,
    0x3e, 0x00, 0xe7, 0x70, 0x5f, 0xf1, 0x07, 0x00, 0x00, 0x70, 0x6f, 0xd0,
    0x0b, 0x7b, 0x00, 0x00, 0x00, 0xf7, 0x0d, 0xe9, 0x90, 0x07, 0x00, 0x00,
    0x70, 0xdf, 0x90, 0x0e, 0x79, 0x00, 0x00, 0x00, 0xf7, 0x06, 0xbd, 0xb0,
    0xff, 0xef, 0x03, 0x70, 0x0e, 0xf7, 0x15, 0xff, 0xff, 0xef, 0x04, 0xf7,
    0xfe, 0x0a, 0xf8, 0xff, 0xff, 0xff, 0x76, 0xff, 0x0e, 0xf4, 0xff, 0xff,
    0xff, 0xff, 0xfd, 0xff, 0xeb, 0xff,
};
/* the marks of the catalogue's playlists and folders, by the same tool */
static const unsigned char playlist_alpha[] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0x10, 0x0d, 0x00, 0x00, 0x00, 0xff, 0x0f,
    0x10, 0x00, 0x00, 0x00, 0xf0, 0xff, 0x40, 0xf1, 0xff, 0xff, 0xff, 0xff,
    0x0f, 0xb6, 0x00, 0x00, 0x00, 0xf0, 0xff, 0x60, 0x0f, 0x00, 0x00, 0x00,
    0xff, 0x0f, 0xf6, 0xff, 0xff, 0xff, 0xff, 0xff, 0x60, 0x0f, 0x00, 0xf0,
    0xff, 0x6d, 0x02, 0xf6, 0x00, 0x00, 0xff, 0x2f, 0x00, 0x60, 0xff, 0xff,
    0xff, 0xef, 0x00, 0x10, 0xfe, 0xff, 0xff, 0xff, 0x8f, 0x53, 0xfc, 0xff,
};
static const unsigned char folder_alpha[] = {
    0x03, 0x00, 0x70, 0xff, 0xff, 0xff, 0x0f, 0x00, 0x00, 0x70, 0xff, 0xff,
    0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x60, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x60,
};
/* the mark of Finder's smart playlists, as Music marks them: a gear, by the
   same tool */
static const unsigned char smart_gear_alpha[] = {
    0xff, 0xff, 0x08, 0xf8, 0xff, 0xff, 0x3a, 0x7e, 0x70, 0x3e, 0xfa, 0x3f,
    0x10, 0x00, 0x10, 0x30, 0xff, 0x1e, 0x00, 0x00, 0x10, 0xfe, 0x78, 0x00,
    0xf8, 0x08, 0x70, 0x08, 0x00, 0xf0, 0xff, 0x00, 0x00, 0x78, 0x00, 0xf8,
    0x08, 0x70, 0xf8, 0x1e, 0x00, 0x00, 0x10, 0xfe, 0x3f, 0x10, 0x00, 0x10,
    0x30, 0xff, 0x3a, 0x7e, 0x70, 0x3e, 0xfa, 0xff, 0xff, 0x08, 0xf8, 0xff,
    0xff,
};
/* the note on the tile in place of a cover in an album's row, the one of an
   album's header (album_header.c) smaller, by the same tool */
static const unsigned char small_note_alpha[] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xef, 0x7a, 0xa3, 0xff, 0xff, 0xff, 0xdf,
    0x6a, 0x02, 0x00, 0x90, 0xff, 0xff, 0x6d, 0x02, 0x00, 0x00, 0x00, 0x90,
    0xff, 0xff, 0x0b, 0x00, 0x00, 0x00, 0x00, 0x90, 0xff, 0xff, 0x0b, 0x00,
    0x00, 0x73, 0xca, 0x90, 0xff, 0xff, 0x0b, 0x74, 0xeb, 0xff, 0xdf, 0x90,
    0xff, 0xff, 0x0b, 0xfd, 0xff, 0xff, 0xdf, 0x90, 0xff, 0xff, 0x0b, 0xfd,
    0xff, 0xff, 0xdf, 0x90, 0xff, 0xff, 0x0b, 0xfd, 0xff, 0xff, 0xdf, 0x90,
    0xff, 0xff, 0x0b, 0xfd, 0xff, 0xff, 0xdf, 0x90, 0xff, 0xff, 0x0b, 0xfd,
    0xff, 0xff, 0xdf, 0x90, 0xff, 0xff, 0x0b, 0xfd, 0xff, 0xff, 0xdf, 0x90,
    0xff, 0xff, 0x0b, 0xfd, 0xff, 0xef, 0x9a, 0x90, 0xef, 0x48, 0x04, 0xfd,
    0xff, 0x08, 0x00, 0x90, 0x2d, 0x00, 0x00, 0xfd, 0x9f, 0x00, 0x00, 0x90,
    0x04, 0x00, 0x00, 0xfd, 0x4f, 0x00, 0x00, 0xd0, 0x01, 0x00, 0x40, 0xff,
    0x6f, 0x00, 0x00, 0xf9, 0x08, 0x00, 0xe5, 0xff, 0xff, 0x68, 0xc7, 0xff,
    0xdf, 0xdb, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
};
/* the marks of a podcast's episodes, new and begun, by the same tool */
static const unsigned char dot_alpha[] = {
    0xaf, 0x02, 0xa2, 0xaf, 0x00, 0x00, 0xa0, 0x02, 0x00, 0x00, 0x02, 0x00,
    0x00, 0x00, 0x02, 0x00, 0x00, 0xa2, 0x00, 0x00, 0xa0, 0xaf, 0x02, 0xa2,
    0xff,
};
static const unsigned char half_dot_alpha[] = {
    0xaf, 0x02, 0xa2, 0xaf, 0x00, 0x76, 0xa0, 0x02, 0x70, 0x7f, 0x02, 0x00,
    0xf7, 0x0b, 0x02, 0x70, 0x7f, 0xa2, 0x00, 0x76, 0xa0, 0xaf, 0x02, 0xa2,
    0xff,
};
extern void lcd_alpha_bitmap_part(const unsigned char *src, int src_x,
                                  int src_y, int stride, int x, int y,
                                  int width, int height);
/* The marks by theme: Classic's above, Neo's and Modern's from their mockups'
   export, Dieter's drawn by its script (dieter_glyphs.h, above), Playlists'
   Neo's */
#include "neo_glyphs.h"
#include "modern_glyphs.h"
struct glyph {
    const unsigned char *alpha;
    unsigned char w, h, frame; /* its frame of those one under another */
};
enum { GLYPH_CHEVRON, GLYPH_SPEAKER, GLYPH_PLAYLIST, GLYPH_FOLDER, GLYPH_SMART,
       GLYPH_SMALL_NOTE, GLYPH_DOT, GLYPH_HALF_DOT, GLYPH_COUNT };
static const struct glyph glyphs[UI_THEME_COUNT][GLYPH_COUNT] = {
    [UI_THEME_CLASSIC] = {
        [GLYPH_CHEVRON]    = { classic7g_chevron_alpha, CLASSIC7G_CHEVRON_W,
                               CLASSIC7G_CHEVRON_H, 0 },
        [GLYPH_SPEAKER]    = { speaker_alpha, 15, 12, 0 },
        [GLYPH_PLAYLIST]   = { playlist_alpha, 13, 11, 0 },
        [GLYPH_FOLDER]     = { folder_alpha, 13, 10, 0 },
        [GLYPH_SMART]      = { smart_gear_alpha, 11, 11, 0 },
        [GLYPH_SMALL_NOTE] = { small_note_alpha, 16, 19, 0 },
        [GLYPH_DOT]        = { dot_alpha, 7, 7, 0 },
        [GLYPH_HALF_DOT]   = { half_dot_alpha, 7, 7, 0 },
    },
#ifdef UI_THEME_HAS_CLASSIC_5G
    /* Classic's but the chevron */
    [UI_THEME_CLASSIC_5G] = {
        [GLYPH_CHEVRON]    = { classic5g_chevron_alpha, CLASSIC5G_CHEVRON_W,
                               CLASSIC5G_CHEVRON_H, 0 },
        [GLYPH_SPEAKER]    = { speaker_alpha, 15, 12, 0 },
        [GLYPH_PLAYLIST]   = { playlist_alpha, 13, 11, 0 },
        [GLYPH_FOLDER]     = { folder_alpha, 13, 10, 0 },
        [GLYPH_SMART]      = { smart_gear_alpha, 11, 11, 0 },
        [GLYPH_SMALL_NOTE] = { small_note_alpha, 16, 19, 0 },
        [GLYPH_DOT]        = { dot_alpha, 7, 7, 0 },
        [GLYPH_HALF_DOT]   = { half_dot_alpha, 7, 7, 0 },
    },
#endif
    [UI_THEME_MODERN] = {
        [GLYPH_CHEVRON]    = { modern_chevron_alpha, MODERN_CHEVRON_W, MODERN_CHEVRON_H, 0 },
        [GLYPH_SPEAKER]    = { modern_speaker_alpha, MODERN_SPEAKER_W, MODERN_SPEAKER_H, 0 },
        [GLYPH_PLAYLIST]   = { modern_catalogue_marks_alpha, MODERN_CATALOGUE_MARKS_W, MODERN_CATALOGUE_MARKS_H, 0 },
        [GLYPH_FOLDER]     = { modern_catalogue_marks_alpha, MODERN_CATALOGUE_MARKS_W, MODERN_CATALOGUE_MARKS_H, 1 },
        [GLYPH_SMART]      = { modern_smart_gear_alpha, MODERN_SMART_GEAR_W, MODERN_SMART_GEAR_H, 0 },
        [GLYPH_SMALL_NOTE] = { modern_note_small_alpha, MODERN_NOTE_SMALL_W, MODERN_NOTE_SMALL_H, 0 },
        [GLYPH_DOT]        = { modern_episode_dots_alpha, MODERN_EPISODE_DOTS_W, MODERN_EPISODE_DOTS_H, 0 },
        [GLYPH_HALF_DOT]   = { modern_episode_dots_alpha, MODERN_EPISODE_DOTS_W, MODERN_EPISODE_DOTS_H, 1 },
    },
    /* the owner's larger marks (2026-12-05), filling the marks' column */
    [UI_THEME_NEO] = {
        [GLYPH_CHEVRON]    = { neo_chevron_alpha, NEO_CHEVRON_W, NEO_CHEVRON_H, 0 },
        [GLYPH_SPEAKER]    = { neo_speaker_alpha, NEO_SPEAKER_W, NEO_SPEAKER_H, 0 },
        [GLYPH_PLAYLIST]   = { neo_playlist_marks_alpha, NEO_PLAYLIST_MARKS_W, NEO_PLAYLIST_MARKS_H, 0 },
        [GLYPH_FOLDER]     = { neo_playlist_marks_alpha, NEO_PLAYLIST_MARKS_W, NEO_PLAYLIST_MARKS_H, 1 },
        [GLYPH_SMART]      = { neo_gear_alpha, NEO_GEAR_W, NEO_GEAR_H, 0 },
        [GLYPH_SMALL_NOTE] = { neo_note_small_alpha, NEO_NOTE_SMALL_W, NEO_NOTE_SMALL_H, 0 },
        [GLYPH_DOT]        = { neo_episode_dots_alpha, NEO_EPISODE_DOTS_W, NEO_EPISODE_DOTS_H, 0 },
        [GLYPH_HALF_DOT]   = { neo_episode_dots_alpha, NEO_EPISODE_DOTS_W, NEO_EPISODE_DOTS_H, 1 },
    },
    /* Neo's first playlist marks and gear, which are Dieter's alone now */
    [UI_THEME_DIETER] = {
        [GLYPH_CHEVRON]    = { dieter_chevron_alpha, DIETER_CHEVRON_W, DIETER_CHEVRON_H, 0 },
        [GLYPH_SPEAKER]    = { dieter_speaker_alpha, DIETER_SPEAKER_W, DIETER_SPEAKER_H, 0 },
        [GLYPH_PLAYLIST]   = { neo_catalogue_marks_alpha, NEO_CATALOGUE_MARKS_W, NEO_CATALOGUE_MARKS_H, 0 },
        [GLYPH_FOLDER]     = { neo_catalogue_marks_alpha, NEO_CATALOGUE_MARKS_W, NEO_CATALOGUE_MARKS_H, 1 },
        [GLYPH_SMART]      = { neo_smart_gear_alpha, NEO_SMART_GEAR_W, NEO_SMART_GEAR_H, 0 },
        /* a row's tile: the grille of the pane, small and flat */
        [GLYPH_SMALL_NOTE] = { dieter_tile_alpha, DIETER_TILE_W, DIETER_TILE_H, 0 },
        /* an episode's marks, new and begun, in the marks' column */
        [GLYPH_DOT]        = { dieter_ring_alpha, DIETER_RING_W, DIETER_RING_H, 0 },
        [GLYPH_HALF_DOT]   = { dieter_ring_half_alpha, DIETER_RING_HALF_W, DIETER_RING_HALF_H, 0 },
    },
};

static const struct glyph *glyph(int which)
{
    const int theme = global_settings.ui_theme;
    return &glyphs[theme >= 0 && theme < UI_THEME_COUNT ? theme : UI_THEME_CLASSIC][which];
}

#define CHEVRON_W    (glyph(GLYPH_CHEVRON)->w)
#define CHEVRON_H    (glyph(GLYPH_CHEVRON)->h)
#define SPEAKER_W    (glyph(GLYPH_SPEAKER)->w)
#define SPEAKER_H    (glyph(GLYPH_SPEAKER)->h)
#define SMALL_NOTE_W (glyph(GLYPH_SMALL_NOTE)->w)
#define SMALL_NOTE_H (glyph(GLYPH_SMALL_NOTE)->h)
#define DOT_W        (glyph(GLYPH_DOT)->w)
#define DOT_H        (glyph(GLYPH_DOT)->h)

static void draw_glyph(int which, int x, int y)
{
    const struct glyph *const g = glyph(which);
    lcd_alpha_bitmap_part(g->alpha, 0, g->frame * g->h, g->w, x, y, g->w, g->h);
}

/* a decoration's colour on the selected row, and on another: the selection's
   text and the colour given, or the theme's own quiet ones where it lays the
   row's end out itself */
static unsigned on_selection(const struct line_desc *line)
{
    /* a row a list colours without selecting it: its own colour, not the
       selected row's */
    if (!(line->style & (STYLE_INVERT|STYLE_COLORBAR|STYLE_GRADIENT)))
        return (unsigned)line->text_color;
    if (ui_metric(UI_METRIC_ROW_RIGHT))
        return ui_colour(UI_COLOUR_VALUE_SELECTED);
    /* the name alone in the signal colour: the rest as on any band */
    return ui_metric(UI_METRIC_SELECTION_SIGNAL) ? (unsigned)global_settings.lst_color
                                                : (unsigned)line->text_color;
}

static unsigned off_selection(unsigned colour)
{
    return ui_metric(UI_METRIC_ROW_RIGHT) ? ui_colour(UI_COLOUR_QUIET) : colour;
}

/* whether the line is of one of these styles in the colours of its selection
   or its list for what is on it besides its text: not one whose selection is
   of its background and its text alone (STYLE_NAME_ONLY) */
static bool coloured(const struct line_desc *line, int styles)
{
    return (line->style & styles) && !(line->style & STYLE_NAME_ONLY);
}
#endif

/* CHEVRON_MARGIN at the row's right end: on the Shanling Q2's screen more
   where the row reaches its right edge (UI_END_MARGIN) */
static int end_margin(struct screen *display)
{
    (void)display;
    return UI_END_MARGIN(*display->current_viewport, CHEVRON_MARGIN);
}

/* how much nearer the row's end than its margin a theme has the chevron,
   and with it the value beside it and where a name stops before them */
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
static int chevron_shift(void)
{
    const int inset = ui_metric(UI_METRIC_CHEVRON_INSET);
    return inset ? CHEVRON_MARGIN - inset : 0;
}
#endif

static void draw_chevron(struct screen *display, int y, struct line_desc *line)
{
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    if (display->screen_type == SCREEN_MAIN)
    {
        int x = display->getwidth() - CHEVRON_W - end_margin(display) + chevron_shift();
        const bool selected = line->style & (STYLE_INVERT|STYLE_COLORBAR|STYLE_GRADIENT);
        const unsigned fg = display->get_foreground();
        /* on a row not selected, which only the theme with one on every
           row has, the list's ground is there already */
        if (selected || !ui_metric(UI_METRIC_CHEVRON_ALL))
        {
            int strip = x - (ui_metric(UI_METRIC_ROW_RIGHT) ?
                             ui_metric(UI_METRIC_ROW_RIGHT_GAP) - 2
                             : CHEVRON_MARGIN);
            /* never over the value, which is drawn first: the gap less two
               left of Modern's chevron would be two columns inside the
               value beside it */
            if (has_value(display, line))
                strip = MAX(strip, value_right(display, line));
            style_strip(display, strip, y, line);
        }
        if (ui_metric(UI_METRIC_ROW_RIGHT))
            display->set_foreground(coloured(line, STYLE_INVERT|STYLE_COLORBAR|STYLE_GRADIENT) ?
                                    on_selection(line) : ui_colour(UI_COLOUR_QUIET));
        else if (ui_metric(UI_METRIC_SELECTION_SIGNAL)
                 && coloured(line, STYLE_COLORBAR|STYLE_GRADIENT))
            display->set_foreground(on_selection(line)); /* not the name's signal */
        display->set_drawmode(DRMODE_FG);
        draw_glyph(GLYPH_CHEVRON, x, line_middle(display, y, line, CHEVRON_H));
        display->set_foreground(fg);
        return;
    }
#endif
    /* the font's single angle quotation mark elsewhere */
    static const unsigned char chevron[] = "\xe2\x80\xba"; /* U+203A */
    int w, h;
    display->getstringsize(chevron, &w, &h);
    int x = display->getwidth() - w - CHEVRON_MARGIN;

    style_strip(display, x - CHEVRON_MARGIN, y, line);
    display->set_drawmode((line->style & STYLE_INVERT) ?
                          DRMODE_SOLID|DRMODE_INVERSEVID : DRMODE_FG);
    display->putsxy(x, line_middle(display, y, line, display->getcharheight()),
                    chevron);
}

#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
/* how light a colour of the settings is, roughly */
static int colour_light(unsigned colour)
{
    return RGB_UNPACK_RED(colour) * 77 + RGB_UNPACK_GREEN(colour) * 150
           + RGB_UNPACK_BLUE(colour) * 29;
}

/* the blue of the selection's gradient that stands out more from the list:
   its dark end on a light one, its light start on the dark theme's */
static unsigned speaker_colour(void)
{
    const int bg = colour_light(global_settings.bg_color);
    const int end = colour_light(global_settings.lse_color);
    const int start = colour_light(global_settings.lss_color);
    return abs(end - bg) >= abs(start - bg) ? global_settings.lse_color
                                            : global_settings.lss_color;
}
#endif

/* the line has a value at its right end, drawn: not right to left */
static bool has_value(struct screen *display, const struct line_desc *line)
{
    return line->value[0] && display->screen_type == SCREEN_MAIN && !lang_is_rtl();
}

#if !defined(HAVE_LCD_COLOR) && LCD_DEPTH > 1
/* On a greyscale screen, the iPod 4G's, a text beside the name: on the
   selected row's inverted bar as the name is (put_text()), else in the
   grey given */
static unsigned grey_beside(struct screen *display, const struct line_desc *line,
                            unsigned grey)
{
    return line->style & (STYLE_INVERT|STYLE_COLORBAR|STYLE_GRADIENT) ?
           display->get_background() : grey;
}
#endif

#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
/* Where the theme lays the row's end out itself: the column a value ends
   before, right of the chevron's place if the row has one; or, past the
   value too, the one the speaker ends before */
static int row_right(struct screen *display, const struct line_desc *line,
                     bool past_value)
{
    const int gap = ui_metric(UI_METRIC_ROW_RIGHT_GAP);
    int right = display->getwidth() - ui_metric(UI_METRIC_ROW_RIGHT);
    if (line->style & STYLE_CHEVRON)
        right -= gap - chevron_shift();
    if (past_value && has_value(display, line))
        right -= line->value_width + gap;
    return right;
}
#endif

/* the column the value at the row's end ends before */
static int value_right(struct screen *display, const struct line_desc *line)
{
    int right = display->getwidth() - end_margin(display);
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    if (line->style & STYLE_CHEVRON)
        right -= CHEVRON_W + CHEVRON_MARGIN;
    if (ui_metric(UI_METRIC_ROW_RIGHT))
        right = row_right(display, line, false);
#else
    (void)line;
#endif
    return right;
}

/* The speaker of the song playing at the right end of its line, as on a stock
   iPod: in the blue of the selection's end on the list, and as the selection's
   text on it, on a strip of the line's own background, which goes on under
   what's right of it, drawn after it. Left of a value and a chevron if the
   line has them, and at the left end with right-to-left text. */
static void draw_speaker(struct screen *display, int y, struct line_desc *line)
{
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    if (display->screen_type != SCREEN_MAIN)
        return;
    int x;
    if (lang_is_rtl())
        x = CHEVRON_MARGIN + UI_CLASSIC_GLASS_INSET; /* where the text ends, without a strip */
    else
    {
        x = display->getwidth() - SPEAKER_W - end_margin(display);
        if (line->style & STYLE_CHEVRON)
            x -= CHEVRON_W + CHEVRON_MARGIN;
        if (has_value(display, line))
            x -= line->value_width + CHEVRON_MARGIN;
        if (ui_metric(UI_METRIC_ROW_RIGHT))
            x = row_right(display, line, true) - SPEAKER_W;
        style_strip(display, x - CHEVRON_MARGIN, y, line);
    }
    const bool selected = coloured(line, STYLE_INVERT|STYLE_COLORBAR|STYLE_GRADIENT);
    const unsigned fg = display->get_foreground();
    if (ui_metric(UI_METRIC_ACCENT_MARKS))
        display->set_foreground(selected && ui_metric(UI_METRIC_SELECTION_INK) ?
                                on_selection(line) : ui_colour(UI_COLOUR_ACCENT));
    else if (ui_metric(UI_METRIC_ROW_RIGHT))
        display->set_foreground(selected ? on_selection(line) : LIST_VALUE_COLOUR);
    else if (!selected)
        display->set_foreground(speaker_colour());
    display->set_drawmode(DRMODE_FG);
    draw_glyph(GLYPH_SPEAKER, x, line_middle(display, y, line, SPEAKER_H));
    display->set_foreground(fg);
#else
    (void)display; (void)y; (void)line;
#endif
}

/* The value at the right end, in its column, which the text never reaches:
   on what was drawn there, the line's background or the speaker's strip.
   Grey as a setting's value, and as the selection's text on it */
static void draw_value(struct screen *display, int y, struct line_desc *line)
{
    if (!has_value(display, line))
        return;
    const int right = value_right(display, line);
    const int height = line->height == -1 ? display->getcharheight() : line->height;
    struct viewport *vp = *display->current_viewport;
    const int name_font = vp->font;
    /* in line with the name, in a row of two parts too */
    /* but not with the theme's shift of a name in a row of one line, unless
       the theme has its values on the name's line */
    y += height/2 - display->getcharheight()/2 + line->text_dy + line->value_shift
         - (line->row_height <= 0 && !ui_metric(UI_METRIC_VALUES_WITH_NAME)
            ? ui_metric(UI_METRIC_ROW_TEXT_DY) : 0);
    int width;
    font_getstringsize(line->value, &width, NULL, line->value_font);
    const unsigned fg = display->get_foreground();
#ifdef HAVE_LCD_COLOR
    if (coloured(line, STYLE_COLORED|STYLE_COLORBAR|STYLE_GRADIENT))
        display->set_foreground(on_selection(line));
    else if (line->style & STYLE_INVERT)
        display->set_foreground(display->get_background());
    else
        display->set_foreground(LIST_VALUE_COLOUR);
#elif LCD_DEPTH > 1
    display->set_foreground(grey_beside(display, line, LIST_VALUE_COLOUR));
#endif
    display->set_drawmode(DRMODE_FG);
    vp->font = line->value_font;
    display->putsxy(right - width, y, line->value);
    vp->font = name_font;
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
}

#define MARK_COLUMN 13 /* the widest of them */
/* and the names close after it; 22 px from the mark's start to the name's
   where the theme has marks of its own */
#define MARK_GAP    (ui_metric(UI_METRIC_ACCENT_MARKS) ? 9 : 4)
int line_mark_width(struct screen *display)
{
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    if (display->screen_type == SCREEN_MAIN && !lang_is_rtl())
        return MARK_COLUMN + MARK_GAP;
#endif
    (void)display;
    return 0;
}

#define STATE_GAP 5 /* from an episode's mark to its name */
int line_mark_column(struct screen *display, int mark)
{
    if (mark < LINE_MARK_NEW)
        return line_mark_width(display);
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    if (display->screen_type == SCREEN_MAIN)
        return DOT_W + STATE_GAP;
#endif
    return 0;
}

#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
/* An episode's mark at the start of its column, the names' end of it right
   to left: in the speaker's colour, as the selection's text on it; in the
   middle of the name's capitals */
static void draw_state(struct screen *display, int x, int y,
                       const struct line_desc *line, int mark)
{
    if (mark == LINE_MARK_EMPTY || !line_mark_column(display, mark))
        return;
    const int height = line->height == -1 ? display->getcharheight() : line->height;
    const unsigned fg = display->get_foreground();
    if (coloured(line, STYLE_COLORBAR|STYLE_GRADIENT))
        display->set_foreground(on_selection(line));
    else if (line->style & STYLE_INVERT)
        display->set_foreground(display->get_background());
    else
        display->set_foreground(off_selection(speaker_colour()));
    display->set_drawmode(DRMODE_FG);
    draw_glyph(mark == LINE_MARK_NEW ? GLYPH_DOT : GLYPH_HALF_DOT,
               x + (lang_is_rtl() ? STATE_GAP : 0),
               y + (height - DOT_H) / 2 + line->text_dy);
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
}

#endif

/* in the middle of their column, in the colour of the names */
void line_draw_mark(struct screen *display, int x, int y,
                    const struct line_desc *line, int mark)
{
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    if (mark >= LINE_MARK_NEW)
    {
        draw_state(display, x, y, line, mark);
        return;
    }
    if (!line_mark_width(display))
        return;
    const int height = line->height == -1 ? display->getcharheight() : line->height;
    const unsigned fg = display->get_foreground();
    if (mark >= LINE_MARK_PLUS)
    {
        /* the theme's own, in its accent: Modern alone has them */
        const bool plus = mark == LINE_MARK_PLUS;
        const int w = plus ? MODERN_PLUS_W : MODERN_MUSIC_MARKS_W;
        const int h = plus ? MODERN_PLUS_H : MODERN_MUSIC_MARKS_H;
        if (mark == LINE_MARK_BLANK)
            return;
        display->set_foreground(ui_metric(UI_METRIC_SELECTION_INK)
                                && coloured(line, STYLE_COLORBAR|STYLE_GRADIENT) ?
                                on_selection(line) : ui_colour(UI_COLOUR_ACCENT));
        display->set_drawmode(DRMODE_FG);
        lcd_alpha_bitmap_part(plus ? modern_plus_alpha : modern_music_marks_alpha,
                              0, plus ? 0 : (mark - LINE_MARK_MENU) * h, w,
                              x + (MARK_COLUMN - w - (w > MARK_COLUMN)) / 2,
                              y + (height - h) / 2, w, h);
        display->set_foreground(fg);
        display->set_drawmode(DRMODE_SOLID);
        return;
    }
    int which;
    switch (mark)
    {
        case LINE_MARK_PLAYLIST:
            which = GLYPH_PLAYLIST;
            break;
        case LINE_MARK_FOLDER:
            which = GLYPH_FOLDER;
            break;
        case LINE_MARK_SMART:
            which = GLYPH_SMART;
            break;
        default:
            return;
    }
    const int w = glyph(which)->w, h = glyph(which)->h;
    if (coloured(line, STYLE_COLORED|STYLE_COLORBAR|STYLE_GRADIENT))
        display->set_foreground(on_selection(line));
    else if (line->style & STYLE_INVERT) /* as the text on the bar */
        display->set_foreground(display->get_background());
    else
        display->set_foreground(off_selection(fg));
    display->set_drawmode(DRMODE_FG);
    draw_glyph(which, x + (MARK_COLUMN - w) / 2, y + (height - h) / 2);
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
#else
    (void)display; (void)x; (void)y; (void)line; (void)mark;
#endif
}

#define LEAD_GAP ui_metric(UI_METRIC_LEAD_GAP) /* as a setting's value from its name */
int line_lead_width(struct screen *display, int font, int digits, int *digit)
{
    (void)display;
    int widest = 0;
    for (char d[2] = "0"; d[0] <= '9'; d[0]++)
    {
        int w;
        font_getstringsize(d, &w, NULL, font);
        widest = MAX(widest, w);
    }
    *digit = widest;
    /* at least the theme's column, in which a short one is centred */
    return MAX(digits * widest + LEAD_GAP, ui_metric(UI_METRIC_LEAD_COLUMN));
}

/* The rows of its line a glyph's ink takes, its pixels at least half drawn:
   false for a font without grey levels, whose bits are laid out otherwise,
   or a glyph without ink. A grey-level glyph is its rows one after another,
   a pixel a nibble, 0 drawn and 15 not (lcd-16bit-common.c) */
static bool glyph_ink_scan(int font, ucschar_t ch, int *top, int *bottom)
{
    struct font *pf = font_get(font);
    if (!pf->depth)
        return false;
    const int width = font_get_width(pf, ch);
    const unsigned char *bits = font_get_bits(pf, ch);
    *top = -1;
    for (int row = 0; row < (int)pf->height; row++)
    {
        for (int x = 0; x < width; x++)
        {
            const int p = row * width + x;
            if (((bits[p >> 1] >> ((p & 1) * 4)) & 0xf) < 8)
            {
                if (*top < 0)
                    *top = row;
                *bottom = row;
                break;
            }
        }
    }
    return *top >= 0;
}

/* glyph_ink_scan()'s answers for the few glyphs asked, kept while the fonts
   are as they were (font_serial()), the oldest made over first: a list's
   every line asks for its font's E, Now Playing's its H and 0 */
#define GLYPH_INK_KEPT 8
static struct glyph_ink_kept {
    unsigned int serial;
    int font;
    ucschar_t ch;
    bool ink;
    int top, bottom;
} glyph_ink_kept[GLYPH_INK_KEPT];
static int glyph_ink_count, glyph_ink_next;

static bool glyph_ink(int font, ucschar_t ch, int *top, int *bottom)
{
    /* as it is before the scan, which may read the font's file, and yield */
    const unsigned int serial = font_serial();
    for (int i = 0; i < glyph_ink_count; i++)
    {
        const struct glyph_ink_kept *k = &glyph_ink_kept[i];
        if (k->serial == serial && k->font == font && k->ch == ch)
        {
            if (!k->ink)
                return false;
            *top = k->top;
            *bottom = k->bottom;
            return true;
        }
    }
    struct glyph_ink_kept k = { serial, font, ch, false, -1, -1 };
    k.ink = glyph_ink_scan(font, ch, &k.top, &k.bottom);
    glyph_ink_kept[glyph_ink_next] = k;
    glyph_ink_next = (glyph_ink_next + 1) % GLYPH_INK_KEPT;
    glyph_ink_count = MAX(glyph_ink_count, glyph_ink_next == 0 ? GLYPH_INK_KEPT
                                                               : glyph_ink_next);
    if (!k.ink)
        return false;
    *top = k.top;
    *bottom = k.bottom;
    return true;
}

int line_ink_left(int font, const char *text)
{
    struct font *pf = font_get(font);
    ucschar_t ch;
    if (!text || !*text || !pf->depth)
        return 0;
    utf8decode((const unsigned char *)text, &ch);
    font_lock(font, true);
    const int width = font_get_width(pf, ch);
    const unsigned char *bits = font_get_bits(pf, ch);
    int left = 0;
    /* a letter the font hasn't is another font's glyph, of another height
       and depth: not read as this one's */
    if (ch != (ucschar_t)pf->defaultchar
        && bits == font_get_bits(pf, pf->defaultchar))
        bits = NULL;
    for (int x = 0; bits && x < width; x++)
    {
        bool ink = false;
        for (int row = 0; row < (int)pf->height && !ink; row++)
        {
            const int p = row * width + x;
            ink = ((bits[p >> 1] >> ((p & 1) * 4)) & 0xf) < 8;
        }
        if (ink)
        {
            left = x;
            break;
        }
    }
    font_lock(font, false);
    return left;
}

/* the columns of the last glyph of the text's first len bytes (all of it
   for (size_t)-1) after its ink, in that font: 0 for a glyph without ink,
   a font without grey levels, or a letter it hasn't */
static int ink_right_blank(int font, const char *text, size_t len)
{
    struct font *pf = font_get(font);
    if (!text || !*text || !len || !pf->depth)
        return 0;
    ucschar_t ch = 0;
    const unsigned char *next = (const unsigned char *)text;
    while (*next && (size_t)(next - (const unsigned char *)text) < len)
        next = utf8decode(next, &ch);
    font_lock(font, true);
    const int width = font_get_width(pf, ch);
    const unsigned char *bits = font_get_bits(pf, ch);
    if (ch != (ucschar_t)pf->defaultchar
        && bits == font_get_bits(pf, pf->defaultchar))
        bits = NULL;
    int blank = 0;
    for (int x = width - 1; bits && x >= 0; x--)
    {
        bool ink = false;
        for (int row = 0; row < (int)pf->height && !ink; row++)
        {
            const int p = row * width + x;
            ink = ((bits[p >> 1] >> ((p & 1) * 4)) & 0xf) < 8;
        }
        if (ink)
            break;
        blank++;
    }
    font_lock(font, false);
    return blank < width ? blank : 0;
}

/* the column after the ink of a text with the badge after it, in font:
   short of the spaces at its end, which MP4, Vorbis and APE tags keep, or
   the badge would stand off by them */
static int badge_text_ink(const char *text, int font)
{
    size_t len = strlen(text);
    while (len > 0 && text[len - 1] == ' ')
        len--;
    if (len == 0)
        return 0;
    return font_getstringnsize((const unsigned char *)text, len, NULL, NULL, font)
           - ink_right_blank(font, text, len);
}

#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
#include "explicit_badge.h"
/* the screen's one, in every theme, never scaled (make_explicit_badge.py) */
static const struct badge screen_badge =
#ifdef UI_220X176
    { explicit_cap9_alpha,  9,  EXPLICIT_CAP9_W,  EXPLICIT_CAP9_GAP };
#else
    { explicit_cap11_alpha, 11, EXPLICIT_CAP11_W, EXPLICIT_CAP11_GAP };
#endif
#endif

/* the badge for a text in that font, with Explicit Badge on, and the row of
   the font's cell its top goes on: its bottom on the baseline, so that it
   covers capitals as tall as it, and by capitals taller than it, as Classic
   (5G)'s, stands on the line with them rather than above it. NULL for none:
   another screen's text, a font without grey levels, or one of capitals
   shorter than it */
static const struct badge *badge_for(int screen, int font, int *cap_top)
{
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    int top, bottom;
    if (screen != SCREEN_MAIN || !global_settings.explicit_badge
        || !ui_metric(UI_METRIC_EXPLICIT_BADGE)
        || !glyph_ink(font, 'E', &top, &bottom)
        || bottom - top + 1 < screen_badge.cap)
        return NULL;
    *cap_top = bottom + 1 - screen_badge.cap;
    return &screen_badge;
#else
    (void)screen; (void)font; (void)cap_top;
    return NULL;
#endif
}

int line_badge_room(struct screen *display, const struct viewport *vp)
{
    int cap_top;
    const struct badge *badge = VP_IS_RTL(vp) ?
                                NULL : badge_for(display->screen_type, vp->font, &cap_top);
    return badge ? badge->gap + badge->w : 0;
}

/* The speaker after a title in that font, as Classic (5G)'s Smart Mixes
   page has it after the name of the mix playing (smart-mix-s4b's mockups):
   8 clear columns after the text's ink, 6 in the iPod photo's smaller
   title, the theme's glyph's ink starting at its first column; the row of
   the font's cell its top goes on: its rows' middle on the capitals', half
   a row under theirs where the two can't be the same, as the lower case is
   lower. NULL for none: another screen's text, or a font without grey
   levels */
#ifdef UI_220X176
#define SPEAKER_AFTER_GAP 6
#else
#define SPEAKER_AFTER_GAP 8
#endif
static const struct badge *speaker_badge(int screen, int font, int *cap_top)
{
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    static struct badge speaker;
    int top, bottom;
    if (screen != SCREEN_MAIN || !glyph_ink(font, 'E', &top, &bottom))
        return NULL;
    const struct glyph *g = glyph(GLYPH_SPEAKER);
    speaker.alpha = g->alpha;
    speaker.cap = g->h;
    speaker.w = g->w;
    speaker.gap = SPEAKER_AFTER_GAP;
    *cap_top = (top + bottom + 2 - g->h) / 2;
    return &speaker;
#else
    (void)screen; (void)font; (void)cap_top;
    return NULL;
#endif
}

int line_speaker_room(struct screen *display, const struct viewport *vp)
{
    int cap_top;
    const struct badge *speaker = VP_IS_RTL(vp) ?
                                  NULL : speaker_badge(display->screen_type, vp->font, &cap_top);
    return speaker ? speaker->gap + speaker->w : 0;
}

int line_speaker_after_room(int font)
{
    int cap_top;
    const struct badge *speaker = speaker_badge(SCREEN_MAIN, font, &cap_top);
    return speaker ? speaker->gap + speaker->w : 0;
}

void line_draw_speaker_after(int font, const char *text, int x, int y)
{
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    int cap_top;
    const struct badge *speaker = speaker_badge(SCREEN_MAIN, font, &cap_top);
    if (!speaker || !*text)
        return;
    lcd_set_drawmode(DRMODE_FG);
    lcd_alpha_bitmap_part(speaker->alpha, 0, 0, speaker->w,
                          x + badge_text_ink(text, font) + speaker->gap,
                          y + cap_top, speaker->w, speaker->cap);
    lcd_set_drawmode(DRMODE_SOLID);
#else
    (void)font; (void)text; (void)x; (void)y;
#endif
}

unsigned line_speaker_colour(void)
{
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    return speaker_colour();
#else
    return LCD_BLACK;
#endif
}

/* in the badge's grey, or the selection's text colour on it */
static void draw_badge(struct screen *display, const struct badge *badge,
                       int x, int y, const struct line_desc *line)
{
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    const unsigned fg = display->get_foreground();
    /* the theme's grey for it; on a selection the selection's text colour;
       with Now Playing filled with the cover's colour (Cover Colours >
       Fill) its line's text colour, which reads on that ground where the
       grey may not */
    unsigned colour = ui_colour(UI_COLOUR_BADGE);
    /* the speaker after a title in the lists' blue */
    if (line->speaker)
        colour = speaker_colour();
    else if (coloured(line, STYLE_INVERT|STYLE_COLORBAR|STYLE_GRADIENT))
        colour = on_selection(line);
#if defined(HAVE_ALBUMART) && (LCD_DEPTH >= 16)
    else if (cover_palette_filled())
        colour = fg;
#endif
    display->set_foreground(colour);
    display->set_drawmode(DRMODE_FG);
    lcd_alpha_bitmap_part(badge->alpha, 0, 0, badge->w, x, y, badge->w,
                          badge->cap);
    display->set_foreground(fg);
#else
    (void)display; (void)badge; (void)x; (void)y; (void)line;
#endif
}

int line_lead_shift(int name_font, int font)
{
    int name_top, name_bottom, top, bottom;
    if (glyph_ink(name_font, 'H', &name_top, &name_bottom)
        && glyph_ink(font, '0', &top, &bottom))
        return (name_top + name_bottom - top - bottom) / 2;
    return font_get(name_font)->ascent - font_get(font)->ascent;
}

int line_value_width(int font, const char *text)
{
    char widest = '0';
    int widest_w = 0;
    for (char d[2] = "0"; d[0] <= '9'; d[0]++)
    {
        int w;
        font_getstringsize(d, &w, NULL, font);
        if (w > widest_w)
        {
            widest = d[0];
            widest_w = w;
        }
    }
    char shape[sizeof(((struct line_desc *)0)->value)];
    strlcpy(shape, text, sizeof(shape));
    for (char *p = shape; *p; p++)
    {
        if (*p >= '0' && *p <= '9')
            *p = widest;
    }
    int width;
    font_getstringsize(shape, &width, NULL, font);
    return width;
}

/* right-aligned, 9 under 10, which right-to-left text mirrors to the name's
   side too: a number by its own width, so that its last digit ends the
   column in a font whose digits differ in width as in one whose digits are
   all as wide. The dash of an album without a year is not measured: it
   stands where a text of as many digits as it has bytes would start */
void line_draw_lead(struct screen *display, int font, int shift, int x, int y,
                    const struct line_desc *line, const char *text,
                    int width, int digit)
{
    int lead_w = digit * (int)strlen(text);
    const char *p = text;
    while (*p >= '0' && *p <= '9')
        p++;
    if (!*p)
        font_getstringsize(text, &lead_w, NULL, font);
    if (width == ui_metric(UI_METRIC_LEAD_COLUMN) && lead_w + LEAD_GAP <= width)
        x += (width - LEAD_GAP - lead_w) / 2; /* in the middle of its cell */
    else
        x += width - LEAD_GAP - lead_w;
    const int height = line->height == -1 ? display->getcharheight() : line->height;
    struct viewport *vp = *display->current_viewport;
    const int name_font = vp->font;
    /* by the name it's before; in the name's part of a row of two lines, as
       a song's number in Classic's All Songs, the name's text moved in it
       too (text_dy), which a row of one line leaves out, unless the theme
       has its values on the name's line */
    y += height/2 - display->getcharheight()/2 + shift
         + (line->row_height > 0 || ui_metric(UI_METRIC_VALUES_WITH_NAME)
            ? line->text_dy : 0);
    const unsigned fg = display->get_foreground();
#ifdef HAVE_LCD_COLOR
    if (coloured(line, STYLE_COLORED|STYLE_COLORBAR|STYLE_GRADIENT))
        display->set_foreground(on_selection(line));
    else if (line->style & STYLE_INVERT) /* as the text on the bar */
        display->set_foreground(display->get_background());
    else
        display->set_foreground(ui_colour(UI_COLOUR_LEAD));
#elif LCD_DEPTH > 1
    display->set_foreground(grey_beside(display, line, ui_colour(UI_COLOUR_LEAD)));
#endif
    display->set_drawmode(DRMODE_FG);
    vp->font = font;
    display->putsxy(x, y, text);
    vp->font = name_font;
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
}

const char *line_fit(const char *text, int font, int width, char *buf,
                     size_t size)
{
    static const char ellipsis[] = "\xe2\x80\xa6"; /* U+2026 */
    int w;
    font_getstringsize(text, &w, NULL, font);
    if (w <= width)
        return text;
    /* as many letters as fit with "…", whole ones, and no space before it */
    const int ellipsis_w = font_getstringsize(ellipsis, NULL, NULL, font);
    int n = MIN((int)strlen(text), (int)size - (int)sizeof(ellipsis));
    while (n > 0 && (text[n] & 0xc0) == 0x80)
        n--;
    if (n > 0)
        n = font_fitstring(text, n, width - ellipsis_w, 0, font);
    while (n > 0 && text[n - 1] == ' ')
        n--;
    if (n <= 0)
        return NULL;
    memcpy(buf, text, n);
    memcpy(buf + n, ellipsis, sizeof(ellipsis));
    return buf;
}

void line_draw_subline(struct screen *display, int font, int x, int y,
                       int top_dy, const struct line_desc *line,
                       const char *text, unsigned value_colour)
{
    struct viewport *vp = *display->current_viewport;
    char buf[MAX_PATH], accent[48];
    const int width = vp->width - x - decoration_width(display, line);
    /* cut short in the form of the whole, as when it isn't */
    const int form = font_text_form((const unsigned char *)text, -1);
    font_set_text_form(form);
    /* the accented start is a run of its own, placed as in the whole */
    const char *end = strchr(text, SUBLINE_ACCENT_END), *first = NULL;
    int first_w = 0, text_w = 0;
    if (end)
    {
        size_t n = MIN((size_t)(end - text), sizeof(accent) - 1);
        while (n > 0 && (text[n] & 0xc0) == 0x80) /* whole letters */
            n--;
        memcpy(accent, text, n);
        accent[n] = '\0';
        first = line_fit(accent, font, width, buf, sizeof(buf));
        text = first == accent ? end + 1 : NULL; /* nothing after a cut one */
        if (first)
            font_getstringsize(first, &first_w, NULL, font);
    }
    if (text)
        text = line_fit(text, font, width - first_w, buf, sizeof(buf));
    if (!text && !first)
    {
        font_set_text_form(-1);
        return;
    }
    if (text && first && VP_IS_RTL(vp))
        font_getstringsize(text, &text_w, NULL, font);
    const int name_font = vp->font;
    const unsigned fg = display->get_foreground();
#ifdef HAVE_LCD_COLOR
    unsigned colour = value_colour, accent_colour = LIST_VALUE_COLOUR;
#ifndef DISABLE_ALPHA_BITMAP
    accent_colour = speaker_colour();
#endif
    if (coloured(line, STYLE_COLORED|STYLE_COLORBAR|STYLE_GRADIENT))
    {
        colour = on_selection(line);
        accent_colour = ui_metric(UI_METRIC_SELECTION_SIGNAL)
                        && coloured(line, STYLE_COLORBAR|STYLE_GRADIENT) ?
                        (unsigned)global_settings.lst_color : line->text_color;
    }
    else if (line->style & STYLE_INVERT) /* as the text on the bar */
        colour = accent_colour = display->get_background();
    else if (ui_metric(UI_METRIC_ROW_RIGHT))
        /* the row's news, as its name; in a theme with a tone a tint of
           the user's colour, as the small text beside it is */
        accent_colour = ui_theme_current()->cover_tone ? ui_colour(UI_COLOUR_ACCENT)
                                                       : (unsigned)global_settings.fg_color;
    /* the playing song's, in the theme's accent where it isn't selected */
    if (ui_metric(UI_METRIC_PLAYING_SUBLINE) && (line->style & STYLE_PLAYING)
        && !coloured(line, STYLE_COLORBAR|STYLE_GRADIENT|STYLE_INVERT))
        colour = ui_colour(UI_COLOUR_ACCENT);
#elif LCD_DEPTH > 1
    /* the accented start in the name's own */
    const unsigned colour = grey_beside(display, line, value_colour),
                   accent_colour = grey_beside(display, line, fg);
#else
    (void)value_colour; /* in the line's own colour */
#endif
    display->set_drawmode(DRMODE_FG);
    vp->font = font;
    if (first)
    {
#if LCD_DEPTH > 1
        display->set_foreground(accent_colour);
#endif
        display->putsxy(x + text_w, y + top_dy, first);
    }
    if (text)
    {
#if LCD_DEPTH > 1
        display->set_foreground(colour);
#endif
        display->putsxy(x + (text_w ? 0 : first_w), y + top_dy, text);
    }
    /* the row's whose name scrolls, its cell in the name's part: kept for
       the scroller to draw again */
    struct part_subline *ps = &part_sublines[display->screen_type];
    const struct viewport *pv = &part_vps[display->screen_type];
    const int top = vp->y + y + top_dy;
    if (top_dy < 0 && ps->line && ps->line->used && ps->line->row_vp == vp
        && top < pv->y + pv->height && top + display->getcharheight() > pv->y)
    {
        int w = 0;
        if (text && (vp->flags & VP_FLAG_ALIGNMENT_MASK))
            font_getstringsize(text, &w, NULL, font);
        ps->font = font;
        /* forced only where a run's own would differ, as a Japanese name's
           in another language's menus: the scroll thread's setting it
           clears the UI thread's */
        ps->form = form == font_text_form((const unsigned char *)"", -1) ?
                   -1 : form;
        ps->first_x = text_left(vp, x + text_w, first_w);
        ps->text_x = text_left(vp, x + (text_w ? 0 : first_w), w);
        ps->y = top;
#if LCD_DEPTH > 1
        ps->first_colour = accent_colour;
        ps->text_colour = colour;
#endif
        strlcpy(ps->first, first ? first : "", sizeof(ps->first));
        strlcpy(ps->text, text ? text : "", sizeof(ps->text));
        ps->kept = true;
    }
    font_set_text_form(-1);
    vp->font = name_font;
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
}

/* the top corners, and the bottom ones too unless top_only */
static void round_corners(struct screen *display, int x, int y, int w, int h, int r,
                          bool top_only)
{
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    if (r <= 0 || r > 16 || display->screen_type != SCREEN_MAIN)
        return;
    const unsigned fg = display->get_foreground();
    display->set_foreground(display->get_background());
    display->set_drawmode(DRMODE_FG);
    for (int row = 0; row < r; row++)
    {
        /* the ground over each pixel by how much of it is outside the
           rounding: the left corner's row, and the right one's mirrored */
        unsigned char left[8] = { 0 }, right[8] = { 0 };
        for (int i = 0; i < r; i++)
        {
            const int cover = corner_cover(r, i, row);
            const unsigned a = cover > 8 ? cover - 1 : cover; /* 15 is none */
            left[i / 2] |= a << (i & 1 ? 4 : 0);
            right[(r - 1 - i) / 2] |= a << ((r - 1 - i) & 1 ? 4 : 0);
        }
        lcd_alpha_bitmap_part(left, 0, 0, r, x, y + row, r, 1);
        lcd_alpha_bitmap_part(right, 0, 0, r, x + w - r, y + row, r, 1);
        if (top_only)
            continue;
        lcd_alpha_bitmap_part(left, 0, 0, r, x, y + h - 1 - row, r, 1);
        lcd_alpha_bitmap_part(right, 0, 0, r, x + w - r, y + h - 1 - row, r, 1);
    }
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
#else
    (void)display; (void)x; (void)y; (void)w; (void)h; (void)r; (void)top_only;
#endif
}

void line_round_corners(struct screen *display, int x, int y, int w, int h, int r)
{
    round_corners(display, x, y, w, h, r, false);
}

void line_round_top_corners(struct screen *display, int x, int y, int w, int r)
{
    round_corners(display, x, y, w, r, r, true);
}

void line_fill_rounded_over(struct screen *display, int x, int y, int w, int h,
                            int r, unsigned colour)
{
    const unsigned fg = display->get_foreground();
    display->set_foreground(colour);
    display->set_drawmode(DRMODE_SOLID);
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    r = MIN(r, MIN(w, h) / 2);
    if (r <= 0 || r > 16 || display->screen_type != SCREEN_MAIN)
#else
    (void)r; /* square */
#endif
    {
        display->fillrect(x, y, w, h);
        display->set_foreground(fg);
        return;
    }
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    display->fillrect(x, y + r, w, h - 2 * r);
    display->fillrect(x + r, y, w - 2 * r, r);
    display->fillrect(x + r, y + h - r, w - 2 * r, r);
    display->set_drawmode(DRMODE_FG);
    for (int row = 0; row < r; row++)
    {
        /* the colour over each pixel by how much of it is inside the
           rounding: the left corner's row, and the right one's mirrored */
        unsigned char left[8] = { 0 }, right[8] = { 0 };
        for (int i = 0; i < r; i++)
        {
            const int cover = corner_cover(r, i, row);
            const unsigned a = 15 - cover * 15 / 16; /* 0 is all of it */
            left[i / 2] |= a << (i & 1 ? 4 : 0);
            right[(r - 1 - i) / 2] |= a << ((r - 1 - i) & 1 ? 4 : 0);
        }
        lcd_alpha_bitmap_part(left, 0, 0, r, x, y + row, r, 1);
        lcd_alpha_bitmap_part(right, 0, 0, r, x + w - r, y + row, r, 1);
        lcd_alpha_bitmap_part(left, 0, 0, r, x, y + h - 1 - row, r, 1);
        lcd_alpha_bitmap_part(right, 0, 0, r, x + w - r, y + h - 1 - row, r, 1);
    }
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
#endif
}

void line_draw_speaker_at(int x, int y)
{
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    lcd_set_drawmode(DRMODE_FG);
    draw_glyph(GLYPH_SPEAKER, x, y);
    lcd_set_drawmode(DRMODE_SOLID);
#else
    (void)x; (void)y;
#endif
}

void line_draw_note(const unsigned char *alpha, int w, int h, int x, int y)
{
    line_draw_note_rows(alpha, w, w, h, x, y);
}

void line_draw_note_rows(const unsigned char *alpha, int stride, int w, int h,
                         int x, int y)
{
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    const unsigned top = ui_colour(UI_COLOUR_NOTE_TOP);
    const unsigned foot = ui_colour(UI_COLOUR_NOTE_FOOT);
    lcd_set_drawmode(DRMODE_FG);
    if (top == foot || h < 2)
    {
        lcd_set_foreground(top);
        lcd_alpha_bitmap_part(alpha, 0, 0, stride, x, y, w, h);
        return;
    }
    for (int row = 0; row < h; row++)
    {
        lcd_set_foreground(mix_color(top, foot, row * 100 / (h - 1)));
        lcd_alpha_bitmap_part(alpha, 0, row, stride, x, y + row, w, 1);
    }
#else
    (void)alpha; (void)stride; (void)w; (void)h; (void)x; (void)y;
#endif
}

void line_draw_cover(struct screen *display, int x, int y, int h,
                     const fb_data *pixels)
{
    h = MIN(h, LINE_COVER_SIZE);
    if (pixels)
    {
        display->bitmap_part(pixels, 0, 0,
                             STRIDE(display->screen_type, LINE_COVER_SIZE,
                                    LINE_COVER_SIZE),
                             x, y, LINE_COVER_SIZE, h);
        return;
    }
    /* as an album's header has it in its cover's place, smaller */
    const unsigned fg = display->get_foreground();
    display->set_foreground(ui_colour(UI_COLOUR_COVER_TILE));
    display->set_drawmode(DRMODE_SOLID);
    display->fillrect(x, y, LINE_COVER_SIZE, h);
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    if (display->screen_type == SCREEN_MAIN)
    {
        const struct glyph *const g = glyph(GLYPH_SMALL_NOTE);
        line_draw_note(g->alpha, g->w, MIN(g->h, h), x + (LINE_COVER_SIZE - g->w) / 2,
                       y + MAX(h - g->h, 0) / 2);
    }
#endif
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
}

void line_draw_folder_tile(struct screen *display, int x, int y, int h)
{
    h = MIN(h, LINE_COVER_SIZE);
    const unsigned fg = display->get_foreground();
    display->set_foreground(ui_colour(UI_COLOUR_COVER_TILE));
    display->set_drawmode(DRMODE_SOLID);
    display->fillrect(x, y, LINE_COVER_SIZE, h);
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    if (display->screen_type == SCREEN_MAIN)
    {
        const struct glyph *const g = glyph(GLYPH_FOLDER);
        lcd_set_drawmode(DRMODE_FG);
        lcd_set_foreground(LIST_VALUE_COLOUR);
        lcd_alpha_bitmap_part(g->alpha, 0, g->frame * g->h, g->w,
                              x + (LINE_COVER_SIZE - g->w) / 2,
                              y + MAX(h - g->h, 0) / 2, g->w, MIN(g->h, h));
    }
#endif
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
}

/* Quick Scroll's box: the theme's height (UI_METRIC_INITIAL_HEIGHT), as
   wide or as its text and a margin each side, or the theme's width
   (UI_METRIC_INITIAL_WIDTH), its corners rounded */
#define INITIAL_HEIGHT ui_metric(UI_METRIC_INITIAL_HEIGHT)
#define INITIAL_WIDTH  ui_metric(UI_METRIC_INITIAL_WIDTH)
#define INITIAL_MARGIN ui_metric(UI_METRIC_INITIAL_MARGIN)
#define INITIAL_RADIUS_MAX 15  /* Classic (5G)'s, as 1.3's */
#define INITIAL_RADIUS_NONE 11 /* where the theme gives none */
#define INITIAL_CHARS  8   /* of its text, at most */

#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
/* the theme's radius, INITIAL_RADIUS_NONE for none */
static int initial_radius(void)
{
    const int r = ui_metric(UI_METRIC_INITIAL_RADIUS);
    return r > 0 ? MIN(r, INITIAL_RADIUS_MAX) : INITIAL_RADIUS_NONE;
}

/* corner_cover() of each pixel of a corner of that radius, made again when
   it changes: the top left one's, its rows from the top */
static uint8_t initial_corner[INITIAL_RADIUS_MAX][INITIAL_RADIUS_MAX];
static int initial_corner_r;

static void initial_corner_make(int r)
{
    for (int y = 0; y < r; y++)
        for (int x = 0; x < r; x++)
            initial_corner[y][x] = corner_cover(r, x, y);
    initial_corner_r = r;
}

/* The blitter's alpha for a pixel of so many sixteenths of the colour over
   what's there: 0 all of it, 15 none, which it takes as 16 */
static unsigned initial_alpha(int sixteenths)
{
    const int a = 16 - sixteenths;
    return a > 8 ? a - 1 : a;
}

static void set_nibble(unsigned char *mask, int i, unsigned a)
{
    mask[i / 2] = i & 1 ? (mask[i / 2] & 0x0f) | a << 4 : (mask[i / 2] & 0xf0) | a;
}

/* a row of the box's alpha, w wide, edge rows from its top or bottom: the
   middle ones all alike, those of the corners rounded */
static void initial_row(unsigned char *mask, int w, int opacity, int edge)
{
    const unsigned a = initial_alpha(opacity);
    memset(mask, a | a << 4, (w + 1) / 2);
    if (edge >= initial_corner_r)
        return;
    for (int i = 0; i < initial_corner_r; i++)
    {
        const unsigned c = initial_alpha(opacity * initial_corner[edge][i] / 16);
        set_nibble(mask, i, c);
        set_nibble(mask, w - 1 - i, c);
    }
}
#endif

bool line_font_has(int font, const char *text)
{
    struct font *pf = font_get(font);
    ucschar_t ch;
    for (const unsigned char *p = (const unsigned char *)text; *p; )
    {
        p = utf8decode(p, &ch);
        /* a letter it hasn't has its default one's glyph */
        if (ch != (ucschar_t)pf->defaultchar
            && font_get_bits(pf, ch) == font_get_bits(pf, pf->defaultchar))
            return false;
    }
    return true;
}

#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
/* the box: rows of its alpha, its corners rounded, a lighter top and a
   darker bottom, as the selection's bar has, unless the theme's is flat */
static void draw_initial_box(struct screen *display, int x, int y, int w, int h)
{
    const unsigned colour = LIST_INITIAL_COLOUR;
    const int opacity = LIST_INITIAL_OPACITY;
    const bool flat = ui_metric(UI_METRIC_INITIAL_FLAT);
    unsigned char middle[(LCD_WIDTH + 1) / 2], corner[(LCD_WIDTH + 1) / 2];
    initial_row(middle, w, opacity, INITIAL_RADIUS_MAX);
    display->set_drawmode(DRMODE_FG);
    for (int row = 0; row < h; row++)
    {
        const int edge = MIN(row, h - 1 - row);
        const unsigned char *mask = middle;
        if (edge < initial_corner_r)
        {
            initial_row(corner, w, opacity, edge);
            mask = corner;
        }
        display->set_foreground(flat ? colour
                                : row == 0 ? mix_color(colour, LCD_WHITE, 45)
                                : row == h - 1 ? mix_color(colour, LCD_BLACK, 35)
                                : colour);
        lcd_alpha_bitmap_part(mask, 0, 0, w, x, y + row, w, 1);
    }
}

void line_draw_switch(struct screen *display, int x, int y, bool on)
{
    if (display->screen_type != SCREEN_MAIN)
        return;
    const struct dieter_switch *k = &dieter_switch[(global_settings.dark_theme ? 2 : 0)
                                                   + (on ? 1 : 0)];
    struct bitmap bm = {
        .width = DIETER_SWITCH_W, .height = DIETER_SWITCH_H, .format = FORMAT_NATIVE,
        .data = (unsigned char *)k->pixels,
        .alpha_offset = offsetof(struct dieter_switch, alpha),
    };
    const unsigned fg = display->get_foreground();
    display->set_drawmode(DRMODE_FG);
    display->bmp_part(&bm, 0, 0, x, y, DIETER_SWITCH_W, DIETER_SWITCH_H);
    if (on)
    {
        const int stride = ALIGN_UP(DIETER_SWITCH_W, 2);
        display->set_foreground(ui_colour(UI_COLOUR_SIGNAL));
        lcd_alpha_bitmap_part(dieter_switch_glow_alpha, 0, 0, stride, x, y,
                              DIETER_SWITCH_W, DIETER_SWITCH_H);
        display->set_foreground(LCD_WHITE);
        lcd_alpha_bitmap_part(dieter_switch_core_alpha, 0, 0, stride, x, y,
                              DIETER_SWITCH_W, DIETER_SWITCH_H);
    }
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
}

int line_switch_w(void)
{
    return DIETER_SWITCH_W;
}

int line_switch_h(void)
{
    return DIETER_SWITCH_H;
}

/* A theme's key, a picture of its skin's (make_dieter_theme.py's): the key's
   middle on a pixel's corner half its width from its left and its top. Wider
   than it is high, a capsule: its halves apart, its middle column again
   between them */
static void draw_initial_key(struct screen *display, const struct bitmap *key,
                             int cx, int cy, int w, int h)
{
    const int c = key->width / 2;
    const int r = h / 2;
    const int left = cx - w / 2 + r, right = cx + w / 2 - r;
    display->set_drawmode(DRMODE_FG);
    display->bmp_part(key, 0, 0, left - c, cy - c, c, key->height);
    for (int x = left; x < right; x++)
        display->bmp_part(key, c, 0, x, cy - c, 1, key->height);
    display->bmp_part(key, c, 0, right, cy - c, key->width - c, key->height);
}

/* the capitals' middle in the box's, as the digits of a year have it too,
   rather than that of the glyphs' line, with room for accents */
static int initial_ink_middle(int font, struct font *pf)
{
    int top, bottom;
    return glyph_ink(font, 'H', &top, &bottom) ? (top + bottom + 1) / 2
                                                : (int)pf->height / 2;
}

static void draw_initial_glyphs(struct screen *display, struct font *pf, int font,
                                const ucschar_t *ucs, int n, int gx, int gy)
{
    font_lock(font, true);
    for (int i = 0; i < n; i++)
    {
        const int gw = font_get_width(pf, ucs[i]);
        const unsigned char *bits = font_get_bits(pf, ucs[i]);
        if (pf->depth)
            lcd_alpha_bitmap_part(bits, 0, 0, gw, gx, gy, gw, pf->height);
        else
            display->mono_bitmap_part(bits, 0, 0, gw, gx, gy, gw, pf->height);
        gx += gw;
    }
    font_lock(font, false);
}

/* The box of the ink of n glyphs drawn from pen 0 at their font's top: each
   from pf, or with others from the font its letter comes from
   (font_for_char()), its pixels at least half drawn. False for no ink, or a
   glyph of a font without grey levels, whose bits are laid out otherwise */
static bool glyphs_ink(struct font *pf, bool others, const ucschar_t *ucs, int n,
                       int form, int *left, int *right, int *top, int *bottom,
                       int *mass16)
{
    int pen = 0;
    int64_t weighed = 0, cover = 0;
    *left = *top = INT_MAX;
    *right = *bottom = INT_MIN;
    for (int i = 0; i < n; i++)
    {
        ucschar_t g = ucs[i];
        struct font *gf = others ? font_for_char(pf, ucs[i], form, &g) : pf;
        if (!gf->depth)
            return false;
        const int w = font_get_width(gf, g);
        const unsigned char *bits = font_get_bits(gf, g);
        for (int row = 0; row < (int)gf->height; row++)
            for (int x = 0; x < w; x++)
            {
                const int p = row * w + x;
                const int a = 15 - ((bits[p >> 1] >> ((p & 1) * 4)) & 0xf);
                if (mass16)
                {
                    weighed += (int64_t)a * (16 * (pen + x) + 8);
                    cover += a;
                }
                if (a > 7)
                {
                    *left = MIN(*left, pen + x);
                    *right = MAX(*right, pen + x);
                    *top = MIN(*top, row);
                    *bottom = MAX(*bottom, row);
                }
            }
        pen += w;
    }
    /* the ink's columns' middle by its cover, in sixteenths of a pixel */
    if (mass16)
        *mass16 = cover ? (int)(weighed / cover) : 16 * (*left + *right + 1) / 2;
    return *left <= *right;
}

/* the pen's place for glyphs whose ink is the box (left..right, top..bottom)
   to have that box's middle on the pixels' corner (cx, cy); half a pixel's
   difference up and left */
static void ink_centred(int cx, int cy, int left, int right, int top, int bottom,
                        int *gx, int *gy)
{
    *gx = cx - (left + right + 2) / 2;
    *gy = cy - (top + bottom + 2) / 2;
}

/* the letters cut into a key, three draws of them from (x, y): the lit lip
   of their lower right walls two pixels down and right, the shade of their
   top and left walls at their place, their floor between */
static void draw_initial_text(struct screen *display, struct font *pf, int font,
                              const ucschar_t *ucs, int n, int x, int y)
{
    display->set_drawmode(DRMODE_FG);
    display->set_foreground(ui_colour(UI_COLOUR_INITIAL_LIP));
    draw_initial_glyphs(display, pf, font, ucs, n, x + 2, y + 2);
    display->set_foreground(ui_colour(UI_COLOUR_INITIAL_SHADE));
    draw_initial_glyphs(display, pf, font, ucs, n, x, y);
    display->set_foreground(ui_colour(UI_COLOUR_INITIAL_TEXT));
    draw_initial_glyphs(display, pf, font, ucs, n, x + 1, y + 1);
}
#endif

#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
/* The text in a theme's key, the middle of its ink's box on the key's both
   ways, so that a letter's own shape and not its font's advance and line
   place it. In Quick Scroll's font cut into the key, the cut's edges a
   pixel either side of its floor; another alphabet's letters, from the
   list's font or the fallback, are too small for the cut and stand plain in
   its shade's tone */
static void initial_in_key(struct screen *display, struct font *pf, int font,
                           const ucschar_t *ucs, int n, const char *text, int text_font,
                           int cx, int cy)
{
    int left, right, top, bottom, gx, gy;
    if (pf)
    {
        if (!glyphs_ink(pf, false, ucs, n, 0, &left, &right, &top, &bottom, NULL))
            return;
        ink_centred(cx, cy, left, right, top, bottom, &gx, &gy);
        draw_initial_text(display, pf, font, ucs, n, gx - 1, gy - 1);
        return;
    }
    display->set_foreground(ui_colour(UI_COLOUR_INITIAL_SHADE));
    line_draw_ink_centred(display, text_font, text, cx, cy, false);
}

void line_draw_ink_centred(struct screen *display, int font, const char *text,
                           int cx, int cy, bool by_mass)
{
    int left, right, top, bottom, gx, gy, mass16;
    /* in the visual order and the joined forms the list draws them in */
    struct font *lf = font_get(font);
    const ucschar_t *v = bidi_l2v((const unsigned char *)text, 1);
    int m = 0;
    while (m < INITIAL_CHARS && v[m])
        m++;
    const int form = font_han_form(v);
    const unsigned locked = font_lock_all();
    if (!glyphs_ink(lf, true, v, m, form, &left, &right, &top, &bottom, &mass16))
    {
        /* a font without grey levels: by its advance and line */
        int width;
        font_getstringsize(text, &width, NULL, font);
        left = 0, right = width - 1, top = 0, bottom = lf->height - 1;
        by_mass = false;
    }
    ink_centred(cx, cy, left, right, top, bottom, &gx, &gy);
    /* a letter's column by its ink's weight, the pixel nearest: a light
       side, as F's or J's, otherwise pulls it off the middle */
    if (by_mass)
        gx = cx - (mass16 + 8) / 16;
    display->set_drawmode(DRMODE_FG);
    for (int i = 0; i < m; i++)
    {
        ucschar_t g;
        struct font *gf = font_for_char(lf, v[i], form, &g);
        const int w = font_get_width(gf, g);
        const unsigned char *bits = font_get_bits(gf, g);
        if (gf->depth)
            lcd_alpha_bitmap_part(bits, 0, 0, w, gx, gy, w, gf->height);
        else
            display->mono_bitmap_part(bits, 0, 0, w, gx, gy, w, gf->height);
        gx += w;
    }
    font_unlock_all(locked);
}
#endif

void line_draw_initial(struct screen *display, int cx, int cy, const char *text,
                       int font, int text_font)
{
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    if (display->screen_type != SCREEN_MAIN)
        return;
    /* in Quick Scroll's own font if it has each of the letters, or else in
       the list's, from which another alphabet's come from a fallback */
    struct font *pf = font >= 0 && line_font_has(font, text) ? font_get(font) : NULL;
    ucschar_t ucs[INITIAL_CHARS];
    int n = 0, width = 0;
    for (const unsigned char *p = (const unsigned char *)text;
         *p && n < INITIAL_CHARS; n++)
        p = utf8decode(p, &ucs[n]);
    for (int i = 0; pf && i < n; i++)
        width += font_get_width(pf, ucs[i]);
    if (!pf)
        font_getstringsize(text, &width, NULL, text_font);

    if (initial_corner_r != initial_radius())
        initial_corner_make(initial_radius());
    const int fixed = INITIAL_WIDTH;
    const int w = MIN(MAX(MAX(INITIAL_HEIGHT, fixed),
                          width + 2 * INITIAL_MARGIN), LCD_WIDTH);
    const int h = INITIAL_HEIGHT;
    const int x = fixed ? cx - (w + 1) / 2 : cx - w / 2, y = cy - h / 2;
    const unsigned fg = display->get_foreground();
    /* a theme's key in relief, its skin's picture, the letter cut into it */
    const struct bitmap *key = skin_image("qskey");
    if (key && key->width > h && key->height > h)
    {
        draw_initial_key(display, key, cx, cy, w, h);
        initial_in_key(display, pf, font, ucs, n, text, text_font, cx, cy);
        display->set_foreground(fg);
        display->set_drawmode(DRMODE_SOLID);
        return;
    }
    else
        draw_initial_box(display, x, y, w, h);
    display->set_foreground(ui_colour(UI_COLOUR_INITIAL_TEXT));
    int left, right, top, bottom;
    if (fixed && pf
        && glyphs_ink(pf, false, ucs, n, 0, &left, &right, &top, &bottom, NULL)
        && glyph_ink(font, 'H', &top, &bottom))
    {
        /* 1.3's: the ink's middle column on the box's, the capitals' on
           its middle row, the odd pixel of either to the left and up */
        draw_initial_glyphs(display, pf, font, ucs, n,
                            x + w / 2 - (right - left + 1) / 2 - left,
                            y + (h - 1) / 2 + (bottom - top + 1) / 2 - bottom);
    }
    else if (pf)
        draw_initial_glyphs(display, pf, font, ucs, n, cx - width / 2,
                            cy - initial_ink_middle(font, pf));
    else
        display->putsxy(cx - width / 2, cy - font_get(text_font)->height / 2,
                        text);
    display->set_foreground(fg);
    display->set_drawmode(DRMODE_SOLID);
#else
    (void)display; (void)cx; (void)cy; (void)text; (void)font; (void)text_font;
#endif
}

/* the width of the strip of a speaker, a value, a chevron, those the line has
   at its right end, which the text stops short of: 0 where they're drawn
   otherwise */
static int decoration_width(struct screen *display, const struct line_desc *line)
{
    if (display->screen_type != SCREEN_MAIN || lang_is_rtl())
        return 0;
    int width = has_value(display, line) ? line->value_width + CHEVRON_MARGIN : 0;
#if defined(HAVE_LCD_COLOR) && !defined(DISABLE_ALPHA_BITMAP)
    if (ui_metric(UI_METRIC_ROW_RIGHT))
    {
        /* from the leftmost of them, a gap before it, to the row's end */
        int left;
        if (line->style & STYLE_PLAYING)
            left = row_right(display, line, true) - SPEAKER_W;
        else if (has_value(display, line))
            left = row_right(display, line, false) - line->value_width;
        else if (line->style & STYLE_CHEVRON)
            return CHEVRON_W + CHEVRON_MARGIN + 4 - chevron_shift();
        else if (line->height <= 0) /* no list's row: a skin's line, a message's */
            return 0;
        else /* to two pixels inside the selection's end */
            return ui_metric(UI_METRIC_SELECTION_INSET_X) + 2;
        return display->getwidth() - left + ui_metric(UI_METRIC_ROW_RIGHT_GAP);
    }
    if (line->style & STYLE_PLAYING)
        width += SPEAKER_W + CHEVRON_MARGIN;
    if (line->style & STYLE_CHEVRON)
        width += CHEVRON_W + CHEVRON_MARGIN;
#endif
    return width ? width + end_margin(display) : 0;
}

void vput_line(struct screen *display,
              int x, int y, struct line_desc *line,
              const char *fmt, va_list ap)
{
#if (LCD_DEPTH > 1 || (defined(LCD_REMOTE_DEPTH) && LCD_REMOTE_DEPTH > 1))
    /* push and pop fg and bg colors as to not compromise unrelated lines */
    unsigned fg = 0, bg = 0; /* shut up gcc */
    if (display->depth > 1 && line->style > STYLE_INVERT)
    {
        fg = display->get_foreground();
        bg = display->get_background();
    }
#endif
    style_line(display, x, y, line);
    const bool badge = line->badge;
    print_line(display, x, y, line, fmt, ap);
    line->badge = badge;
    /* the speaker first: its strip goes to the right end */
    if (line->style & STYLE_PLAYING)
        draw_speaker(display, y, line);
    draw_value(display, y, line);
    if (line->style & STYLE_CHEVRON)
        draw_chevron(display, y, line);
    if (line->draw_end)
        line->draw_end(display, y, line);
#if (LCD_DEPTH > 1 || (defined(LCD_REMOTE_DEPTH) && LCD_REMOTE_DEPTH > 1))
    if (display->depth > 1 && line->style > STYLE_INVERT)
    {
         display->set_drawinfo(DRMODE_SOLID, fg, bg);
    }
    else
#endif
    display->set_drawmode(DRMODE_SOLID);
}

void put_line(struct screen *display,
              int x, int y, struct line_desc *line,
              const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vput_line(display, x, y, line, fmt, ap);
    va_end(ap);
}
