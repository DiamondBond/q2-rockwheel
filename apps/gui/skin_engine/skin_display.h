/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002-2007 Björn Stenberg
 * Copyright (C) 2007-2008 Nicolas Pennequin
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
#include "wps_internals.h"
#include "skin_engine.h"
#include "statusbar-skinned.h"

#ifndef _SKIN_DISPLAY_H_
#define _SKIN_DISPLAY_H_


void draw_format_bitrate(struct gui_wps *gwps, struct skin_viewport *skin_viewport);
/* in the middle of the viewport, in its colours: the disk's use as a ring,
   the used part in the foreground over a track in the theme's ground */
void draw_disk_ring(struct gui_wps *gwps);
/* %nK: the volume as Dieter's knob, in the middle of the current viewport */
void draw_volume_knob(struct gui_wps *gwps);
/* %kK: the speed view's value as the knob, a dot at Normal, the pictures at
   its scale's ends */
struct speed_knob;
void draw_speed_view_knob(struct gui_wps *gwps, const struct speed_knob *sk);
/* %nL: the right speaker's picture, or the lock's at a volume limit */
struct volume_lock;
void draw_volume_lock(struct gui_wps *gwps, const struct volume_lock *vl);
/* A theme's glass over a cover drawn in the screen's rect (UI_METRIC_COVER_
   GLASS): the window's top wall's shade on it, and with GLASS_WINDOW its left
   wall's and a rim round it, then a soft glare from the top left */
#define GLASS_WINDOW 0x1
void cover_glass(int x, int y, int w, int h, unsigned flags);
/* the same on the screen's rows above y_end only: a frame drawn that far */
void cover_glass_part(int x, int y, int w, int h, unsigned flags, int y_end);
void draw_progressbar(struct gui_wps *gwps, struct skin_viewport* skin_viewport,
                      int line, struct progressbar *pb);
void draw_playlist_viewer_list(struct gui_wps *gwps, struct playlistviewer *viewer);
/* clears the area where the image was shown */
void clear_image_pos(struct gui_wps *gwps, struct gui_img *img);
void wps_display_images(struct gui_wps *gwps, struct viewport* vp);


void skin_render_viewport(struct skin_element* viewport, struct gui_wps *gwps,
                        struct skin_viewport* skin_viewport, unsigned long refresh_type);


/* Evaluate the conditional that is at *token_index and return whether a skip
   has ocurred. *token_index is updated with the new position.
*/
int evaluate_conditional(struct gui_wps *gwps, int offset,
                         struct conditional *conditional, int num_options);
/* Display a line appropriately according to its alignment format.
   format_align contains the text, separated between left, center and right.
   line is the index of the line on the screen.
   scroll indicates whether the line is a scrolling one or not.
*/
void write_line(struct screen *display, struct align_pos *format_align,
                int line, bool scroll, bool cut, struct line_desc *line_desc);
/* the title's lines (%nw) are worked out anew: a skin is loaded, and a font
   may be another in the same slot */
void skin_title_wrap_reset(void);
/* text of len bytes in buf of size bytes: letters off its end, and the spaces
   before them, until it fits width in font with an ellipsis after it */
void skin_fit_with_ellipsis(char *buf, size_t len, size_t size, int font, int width);
void draw_peakmeters(struct gui_wps *gwps, int line_number,
                     struct viewport *viewport);
#ifdef HAVE_ALBUMART
/* Draw the album art bitmap from the given handle ID onto the given Skin.
   Call with clear = true to clear the bitmap instead of drawing it. */
void draw_album_art(struct gui_wps *gwps, struct skin_albumart *aa,
                    int handle_id, bool clear);
/* %nc's viewport vp: true if it is Now Playing's and of the size of a cover
   drawn with its reflection (%Cr), the placeholder for that cover. Drawn
   whole, it is drawn as the cover after the viewport's images; at an update
   (not whole) its images are left as they are. Its corners are the cover's */
bool skin_cover_placeholder(struct gui_wps *gwps, const struct viewport *vp,
                            bool whole);
/* the viewport vp hidden: if Now Playing's cover with a reflection drawn into
   the backdrop under the other viewports (%Cr's fade) was in it, the
   backdrop's ground again there, so that the view in its place shows none */
void skin_cover_hidden(struct gui_wps *gwps, const struct viewport *vp);
/* Now Playing's skin's own backdrop as it was loaded: where such a reflection
   was drawn into it, its ground again, as the cover's colours read it to make
   theirs (cover_palette.c) */
void skin_cover_strips_clean(void);
#endif

#endif
