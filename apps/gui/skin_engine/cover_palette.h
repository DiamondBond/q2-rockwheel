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
#ifndef _COVER_PALETTE_H_
#define _COVER_PALETTE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "config.h"
#include "lcd.h"

/* global_settings.cover_colours */
enum { COVER_COLOURS_OFF = 0, COVER_COLOURS_TEXT, COVER_COLOURS_SCREEN,
       COVER_COLOURS_FILL };

/* global_settings.status_icons: what of the status bar takes the cover's colours
   on the whole screen. Their own: each icon as the theme has it, and the clock
   and title, where they read on the status bar so */
enum { STATUS_ICONS_COVER = 0, STATUS_ICONS_BATTERY, STATUS_ICONS_OWN };

/* A cover's colour is 0xRRGGBB, with this if it's a shade of grey, or else unknown */
#define COVER_COLOUR_GREY    0x01000000u
#define COVER_COLOUR_UNKNOWN 0xffffffffu

/* How long a cover that has gone stays on Now Playing, and its colours with
   it, for the next one to come */
#define COVER_KEPT_TIME (HZ * 3 / 4)

#define COVER_PALETTE_STAR_LEVELS 64
#define COVER_PALETTE_STAR_FADE   48 /* where it starts to fade to grey */
#define COVER_PALETTE_STAR_KEPT   60 /* from here on a shade is left as it is */

/* What Now Playing is drawn in when it takes its colours from the cover */
struct cover_palette
{
    bool whole_screen;
    unsigned background;
    unsigned ink, secondary, muted;
    /* a shade of grey in the theme's stars, by its 6 bits of green */
    fb_data star[COVER_PALETTE_STAR_KEPT];
};

#if defined(HAVE_ALBUMART) && LCD_DEPTH >= 16
/* The colour of a cover */
uint32_t cover_palette_colour(const fb_data *pixels, int width, int height);
/* A flat surface of a theme in a tone: the hue at a saturation and a
   lightness, both out of 1000, in the screen's 16 bits; lighter (in a dark
   look darker) by 5 of the 1000 at a time until text reads on it at 4.5 to 1.
   The lightness it came to goes to shown_lightness, if given */
unsigned cover_palette_surface(int hue, int saturation, int lightness, bool dark,
                               unsigned text, int *shown_lightness);
/* A mark of a theme (a missing cover's note) in a tone: its own lightness at
   the hue and saturation, in the screen's 16 bits. Nothing is read on it, so
   it is not moved for any text */
unsigned cover_palette_toned(unsigned colour, int hue, int saturation);
/* The same for an outline of a pixel on that ground: darker (in a dark look
   lighter) by 5 of the 1000 at a time until it stands 2 to 1 on it, which
   the yellows and greens don't at a middle lightness on a light ground */
unsigned cover_palette_outline(unsigned colour, int hue, int saturation, bool dark,
                               unsigned ground);
/* the hue from a lightness on, darker until white text reads on it, 4.5 to 1:
   the selected row of a theme with a tone */
unsigned cover_palette_under_white(int hue, int saturation, int lightness);
/* A text in a tone on a surface of it: the hue at a saturation, from a
   lightness on darker (in a dark look lighter) the same way until it reads
   on the surface at 4.5 to 1 */
unsigned cover_palette_text_tint(int hue, int saturation, int lightness, bool dark,
                                 unsigned ground);
/* For a new value of the setting, or the first at boot: gets or frees the memory of
   the whole screen */
void cover_palette_set_mode(int mode);
/* Called as Now Playing is drawn, with the handle of the cover or a negative one, and
   its colour if that's known. True if the colours have changed, and all of it has to
   be drawn again. */
bool cover_palette_update(int art_handle, uint32_t colour);
/* For it, a cover that isn't in the buffer, known by its colour */
#define COVER_ART_BY_COLOUR (-1000)
/* Before the theme changes: what's worked out from its images goes */
void cover_palette_theme_changed(void);
/* Now Playing is left, or a screen comes over it that isn't its own: a
   theme's tone goes back to its user's colour before that screen is drawn,
   and Now Playing takes the cover's again when it is next drawn */
void cover_palette_leave(void);
/* A page of a screen under the lists' status line in a colour of its own
   (History's Highlights): the status line on its ground, its hairline in
   rule, its texts in ink and its glyphs in glyph. In a theme with a tone by
   the tone's Fill; in Modern and Dieter, which have none, flat: the status
   line's viewports on the ground and its one-row hairline in rule
   (cover_palette_status_surface()), what is between them drawn so before
   them (cover_palette_status_flat()) with the backdrop off, as Dieter's
   paper would show there. True if that changed them, and the status line is
   to be drawn again whole with what's round it cleared; false in the Classic
   family, whose status line stays its own. It goes as the tone does
   (cover_palette_leave(), cover_palette_theme_changed()) */
bool cover_palette_status_fill(unsigned ground, unsigned rule, unsigned ink,
                               unsigned glyph);
/* whether the status line has a page's colour now */
bool cover_palette_status_filled(void);
/* whether it has it flat, in a theme without a tone, and then its ground
   and its hairline's colour in *ground and *rule, if given */
bool cover_palette_status_flat(unsigned *ground, unsigned *rule);
struct viewport;
/* a text's colour in a viewport of the lists' status line: the page's ink
   while it has a page's colour, else colour */
unsigned cover_palette_status_text(unsigned colour, const struct viewport *vp);
/* a viewport's ground in the lists' status line: while it has a page's
   colour flat, the page's ground, or rule for a row at its foot, a hairline
   of its own (Modern's); else colour */
unsigned cover_palette_status_surface(unsigned colour, const struct viewport *vp);
/* NULL if Now Playing has its usual colours */
const struct cover_palette *cover_palette_get(void);
/* The colour for a grey the theme's text is in */
unsigned cover_palette_text_colour(unsigned colour);
/* The colour for a pixel of a picture of a theme with a tone, whose shape is
   in its alpha: the outline of a small star not set in the theme's colour for
   it, or with Text and Stars the cover's muted one. With Text and Stars, of a picture marked to
   take the cover's colour, the text's greys in the text's and a paler mark as
   it is; with Fill every grey of any picture in the colour of its part, on
   the status line (status) as it reads there. On a page's status line
   (cover_palette_status_fill()), in any theme but the Classic family, its
   glyphs' colour */
unsigned cover_palette_mark_colour(unsigned colour, bool status);
/* Whether a theme with a tone has Now Playing filled with the cover's colour,
   and then the colour of the bar's fill in *bar, if given */
bool cover_palette_tone_filled(unsigned *bar);
/* Whether Now Playing is on the screen filled with the cover's colour (Fill),
   in any theme: its text in the cover's colours on a plain ground of it */
bool cover_palette_filled(void);
struct viewport;
/* cover_palette_text_colour() for the text of a viewport: in the status bar
   it may keep its colour (Classic's Status Icons), or under a tone's Fill
   takes the one that reads on the status line's shade. In the status bar of
   a theme without a tone, the title and the clock: the theme's own
   (ui_theme_skin_text()) under Text and Stars, the cover's tint under Whole
   Screen */
unsigned cover_palette_text_colour_in(unsigned colour, const struct viewport *vp);
/* Whether Now Playing's progress bars take the cover's colour where they
   have one, their fill and knob, a line at a time (cover_palette_bar_line()):
   under Text and Stars in a theme without a tone. Whole Screen and Fill
   tint the whole picture: the fill by cover_palette_bar(), the knob by
   cover_palette_tint_line() as any picture of Now Playing */
bool cover_palette_bar_tinted(void);
/* A line of such a picture: what has colour in the cover's hue as Whole
   Screen gives it, its greys and whites as they are */
void cover_palette_bar_line(const fb_data *src, fb_data *dst, int count);
/* the lines of the lyrics not sung now, dim, from the half way colour: clear
   enough of the ground to read, 3 to 1, and still apart from the ink */
unsigned cover_palette_dimmed(unsigned ink, unsigned dim, unsigned ground);
/* whether row y of the screen is in the status bar */
bool cover_palette_in_status_bar(int y);
/* Of a line of an image at (x, y) of the screen: the most contrast any of its
   pixels has with the status bar under it, in hundredths, at least *most. An
   icon reads by its main colour, at 3.5 or more as the icons' own are made to:
   the edges smoothed into the background have less. */
void cover_palette_status_bar_contrast(const fb_data *src, int count, int x, int y,
                                       int *most);
#define COVER_PALETTE_ICON_CONTRAST 350
/* after cover_palette_tint_line(), an icon's ink back as the theme has it, its
   edges between that and the tint, and the light it stands on left tinted */
void cover_palette_keep_ink(const fb_data *src, fb_data *dst, int count);
/* A line of a bitmap of the theme in the colours of the whole screen, for this line
   of the screen */
void cover_palette_tint_line(const fb_data *src, fb_data *dst, int count, int y);
/* after it, the pixels of src with a colour of their own back in dst, as the
   battery's charge: its colour says something */
void cover_palette_keep_colours(const fb_data *src, fb_data *dst, int count);
/* The fill of a progress bar in those colours, or NULL if it's too large */
struct bitmap;
void *cover_palette_bar(const struct bitmap *bm);
/* Under Fill, a line of a bar's own track picture (%pb's backdrop), row y of
   it from src_x, as Classic's trough is made there: count pixels into dst */
void cover_palette_track_line(const struct bitmap *bm, int src_x, int y,
                              fb_data *dst, int count);
/* The pixel the backdrop in the cover's colours was made with at (x, y) of
   the screen, in *ground, where a reflection may be drawn into it over the
   skin's ground: false without that backdrop, and in its status bar and
   Fill's trough, which keep their own */
bool cover_palette_backdrop_ground(int x, int y, fb_data *ground);
/* The same along row y of the screen for the count pixels from x on, at
   those whose bits are set in mask (bit 0 of mask[0] for x, as a reflection
   strip's): the bits of those without a ground cleared, and each other's
   ground written into dst[i] if dst isn't NULL */
void cover_palette_backdrop_grounds(int x, int y, int count, unsigned char *mask,
                                    fb_data *dst);
/* Clears the viewport to the plain background of the whole screen, if it's on */
struct screen;
bool cover_palette_clear(struct screen *display, const struct viewport *vp);
/* A rectangle of the skin in the viewport set, as the backdrop has its colour in
   the cover's: tinted and dithered under Screen, the plain ground under Fill,
   which has no frames or shadows. False and nothing drawn if they aren't on the
   whole screen */
bool cover_palette_fill_rect(struct screen *display, int x, int y, int width,
                             int height, unsigned colour);
/* What's drawn in the viewport set, in those colours, if they're on */
void cover_palette_tint_viewport(struct screen *display);
/* What to show instead of this backdrop, or NULL for the backdrop itself */
fb_data *cover_palette_backdrop(int backdrop_id);
#else
/* A screen of fewer colours, the iPod 4G's greyscale one, has no cover's
   colours (SOURCES): Now Playing in its usual ones, the status line in its
   own */
struct viewport;
static inline const struct cover_palette *cover_palette_get(void) { return NULL; }
static inline bool cover_palette_update(int art_handle, uint32_t colour)
{
    (void)art_handle;
    (void)colour;
    return false;
}
static inline void cover_palette_theme_changed(void) {}
static inline unsigned cover_palette_text_colour_in(unsigned colour,
                                                    const struct viewport *vp)
{
    (void)vp;
    return colour;
}
static inline unsigned cover_palette_status_text(unsigned colour,
                                                 const struct viewport *vp)
{
    (void)vp;
    return colour;
}
#endif

#endif /* _COVER_PALETTE_H_ */
