/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2026 Sergei Sarkisian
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
#ifndef _LYRICS_H_
#define _LYRICS_H_

#include <stdbool.h>
#include "metadata.h"
#include "screen_access.h"

/* The lyrics view of the WPS: lyrics embedded in the track, wrapped to a
   viewport of the skin and scrolled with the wheel; and Album Notes, the
   same view of another text of the track's */

/* what the view shows: the track's lyrics, or with Album Notes on the
   song's Comments in iTunesDB, whole from the song's file where Finder
   kept only their start, or for a song outside Finder's folder an
   info.txt, else an album.txt, in its folder. A plain text longer than the
   view reads (8 KB) ends in an ellipsis; synced lyrics have no mark */
enum lyrics_page
{
    LYRICS_PAGE_LYRICS = 0,
    LYRICS_PAGE_NOTES,
};

/* read the page's text of id3 and wrap it to fit vp, false if there is
   none; for the page and track it is of already, it stays as it is. The
   two pages share the view's buffer: after the other one, a page with
   text is read again and shown where it was left; one without is not
   looked for again for the track. head: the pixels a theme's header takes
   above the text, scrolling with it, in whole lines; 0 for none */
bool lyrics_load(const struct mp3entry *id3, struct viewport *vp, int head,
                 enum lyrics_page page);

/* looked for again the next time, for the same track too: after USB, which
   may have brought an .lrc or an info.txt for the track playing */
void lyrics_forget(void);

/* synced lyrics: the line sung at elapsed ms, or about to be, becomes the
   current one and the view follows it, unless the wheel moved it a moment
   ago; true when they should be drawn again. A line with words' times is
   current a moment before it is first heard, to be read in time, once the
   line before has ended; its words lit at their own times */
bool lyrics_follow(unsigned long elapsed);

/* the lines in view, in vp, cleared; first head_draw, if given, for the
   header while some of it is in view, y the header's top in vp, 0 or less
   (above vp's top once scrolled), the display's viewport vp and its drawmode
   free */
void lyrics_draw(struct screen *display, struct viewport *vp,
                 void (*head_draw)(struct screen *display, int y));

/* the lines, the header's among them, and the first and the one after the
   last of them drawn, for a scrollbar: false when they all fit */
bool lyrics_shown(int *count, int *first, int *last);

/* move the first line shown by delta lines, false if it did not move; in
   the large view by delta timed lines */
bool lyrics_scroll(int delta);
/* whether lyrics_scroll(delta) would move them now; nothing changed, the
   time they are held from following the song neither */
bool lyrics_can_scroll(int delta);

/* Large Lyrics, the large view of synced lyrics: lit word by word as they
   are sung, the line sung now at the top in a font far larger than the
   lists', at a long pause three dots in its place that count down to the
   next line, as Apple Music's. Plain lyrics, and those with letters of an
   alphabet the font lacks or more letters than its cache holds, stay as
   they are. */

/* the ticks from elapsed ms to the large view's next step: the next word's
   start, the current line's own time, the next line's coming, a long
   pause's next dot lit, or while a word is sung its sweep's next frame; -1
   for none, in any other view and while paused */
int lyrics_next_step(unsigned long elapsed);

/* the large view's rows of the line sung now drawn again where the sweep
   moved since, each alone, or a long pause's dots alone as more of them are
   lit; after lyrics_follow() found nothing else to draw. Nothing in any
   other view */
void lyrics_sweep_draw(struct screen *display, struct viewport *vp);

/* Its font, loaded for good while the setting is on, which it is at first,
   and only with playback stopped, so that the audio buffer giving way to it
   stops nothing: by skins_reload() with the music stopped, after the lists'
   fonts, at boot, as a theme is loaded and after Reset Settings, which
   calls no setting's callback; and by the setting's callback at once, in a
   reload of its own as music plays or is paused (audio_reload_begin()):
   the music stops, and goes on from its place, paused if it was. Turned on
   from a thread other than the skins', or while recording, it waits for
   playback.c's audio_play() or audio_play_paused() to find playback
   stopped on the skins' thread, before the start is sent
   (lyrics_large_start()). Refused, or its file missing, the setting goes
   off again. Switched off, it goes at once, and so it does when
   skins_reload() finds the setting off. */
void lyrics_large_apply(void);
void lyrics_large_changed(bool on);
void lyrics_large_start(void);

#endif /* _LYRICS_H_ */
