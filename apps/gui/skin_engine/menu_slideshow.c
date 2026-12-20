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
/* The Music pane's slideshow (menu_slideshow.h), as a stock iPod classic's
 * frames have it (firmware 2.0.1 and 2.0.5): each album's picture at its own
 * size behind the pane, 160 by 240 (the iPod photo's 110 by 176), moving in
 * legs of 99 steps of half a pixel, one every 70 ms by the clock, 49.5 px
 * each way it moves. A leg goes one of eight ways, drawn at random of those
 * the whole leg has room for: across, up or down, or between them at 45
 * degrees; a picture's first never the way of the last one seen moving,
 * the one it follows or, as that one stands still, the one before, so that
 * two motions seen in a row never go alike but where no other way fits
 * (leg_turn()); with room only across, they take turns.
 * It starts 5 px in from the sides it moves away from, in the middle of a
 * way it doesn't move. Then comes a cross-fade of 0.70 s, 10 frames on the
 * same clock, the old picture moving on and the new one held where it
 * starts. A leg that ends before the next picture is read is followed by
 * another from where it stands, a way drawn at random of those with room
 * for a whole leg from there, the same one too; back the way it came only
 * if no other has. So is a single album's picture at each leg's end.
 * Which picture: on the classic Finder's 1060 frame as it is stored, 320 px a
 * side, with room every way, as stock's; on the Video and the iPod photo the
 * larger frame of the album's cover (itunesdb_find_large_of()), Finder's or
 * Updating Library's, as high as the screen, 240 or 176 px, with room only
 * across; so is Updating Library's on the classic. Else the frame the menus
 * show, the Video's 200 px, the classic's 128 px or the photo's 140 px:
 * one with less room than a leg moves across all it has, one narrower than
 * the pane stands in its middle, between bands of the pane's ground.
 * The albums are listed at Updating Library (slideshow.idx). The pictures
 * are read, never decoded, by the album cover reader's thread into two (one
 * shown, the next), and only from flash or a disk that spins. Each frame is
 * mixed anew from its picture: each way the picture is larger than the pane,
 * each pixel 3 parts of one and 1 of its neighbour's or 1 and 3, as Moving
 * Cover's are, so that every frame is as soft as the others (9, 3, 3 and 1
 * of four where it is larger both ways). That is on the scroll thread while
 * the UI waits, a few rows at a time, given up as a key comes; the Video's
 * COP sends the frame as it sends Moving Cover's steps, the classic's one
 * core and the iPod photo's CPU send it at once. It moves only while the
 * screen is lit, and with nothing playing for a minute after the last key
 * or after the theme last drew the pane whole, as the main menu comes back
 * after USB or Updating Library with no key, or after its first picture
 * came; its clock stops meanwhile, and it goes on with the same picture
 * where it was, from the main menu to Music's and back too where Music's
 * menu has the pane (not the iPod photo's).
 * The Photos row's pane, where Photos is (HAVE_PHOTOS_SLIDES), is the same
 * of the photos: each one's full-screen frame as Finder stores it, black
 * bars and all (photos_panel.h), the screen's size behind the pane, with
 * room only across, in the same two pictures' memory, each slot as large
 * as the larger of an album's picture and a photo's. Its legs keep to its
 * picture, the bars found beside it in the frame (photo_bars()) never
 * moving under the pane, and its first is in the picture's middle, not 5 px
 * in from a side, which on a frame twice the pane's width shows mostly its
 * edge. One with less room than a leg in its picture, as every portrait
 * photo on the Video, stands in the middle; one narrower than the pane
 * stands there with its bars at its sides. As the row changes straight
 * from the other, the other row's picture stands until this row's is read,
 * for HOLD at most, its own first leg not that one's way; then, or at once
 * through another row, Photos' pane is black, a spinner turning on it once
 * it has been so for SPIN_DELAY while a photo is being read (not while the
 * disk sleeps), and Music's is its own pane without the slideshow. With no
 * photo to come (no memory, none listed, or reads that failed:
 * PHOTO_FAILS) Photos' is the theme's own too, its icon and count.
 * The picture of the row left is kept for a while, for a turn of the wheel
 * back to it; if it would go the way of the last motion seen, it goes
 * back where it stands, as far as it came, or with less of its leg gone
 * than BACK_FRAMES stands out its leg where the leg began and then leaves
 * that way out of the next it draws. As Updating Library makes the photos'
 * list anew, as after a sync, the photos read of the one before go, and its
 * order with them: one removed from the iPod isn't shown again, nor does a
 * single photo's list keep the new one's from coming (photos_follow()).
 * Beside Photos' own menu, where it has the pane (HAVE_PHOTOS_MENU_SLIDES),
 * the same of its row's photos, the plugin saying which as the row changes
 * (menu_slideshow_photos()): Photo Library's and Slideshow Settings' the
 * library's, the main menu's going on; an album's its own frames, from the
 * plugin's list of them, from its first in its order, as a stock iPod
 * classic's album row begins. An album without frames shows the theme's
 * icon and its count. */

#include "config.h"
#include <string.h>
#include <stdlib.h>
#include "string-extra.h"
#include "system.h"
#include "kernel.h"
#include "file.h"
#include "core_alloc.h"
#include "lcd.h"
#include "backlight.h"
#include "button.h"
#include "action.h"
#include "audio.h"
#include "settings.h"
#include "plugin.h"
#include "rbpaths.h"
#include "itunesdb.h"
#include "tagcache.h"
#include "album_years.h"
#include "album_header.h"
#include "health_log.h"
#include "transition.h"
#include "screen_access.h"
#include "menu.h"
#include "statusbar-skinned.h"
#include "gui/ui_theme.h"
#include "menu_cover.h"
#include "menu_slideshow.h"
#include "skin_display.h"

#ifdef HAVE_MENU_SLIDESHOW

/* the pane's size, 160 by 240 (the iPod photo's 110 by 176), and a
   picture's at most: the classic's 1060 frame unreduced, 320, as stored at
   four thirds of what the menus' pane takes (itunesdb.h); else the screen's
   height, 240 (the photo's 176) */
#define PANE_W      (LCD_WIDTH / 2)
#define PANE_H      LCD_HEIGHT
#ifdef ITUNESDB_LARGE_REDUCED
#define SIDE        (ITUNESDB_LARGE_SIDE * 4 / 3)
#else
#define SIDE        LCD_HEIGHT
#endif
/* a picture's slot: as large as an album's or a photo's frame, the
   screen's (the Video's 320 by 240 over its albums' 240 by 240, the iPod
   photo's 220 by 176 over 176 by 176; the classic's 320 px albums the
   larger); and the iPod photo's stage for its turned frames */
#ifdef HAVE_PHOTOS_SLIDES
#define SLOT_PIXELS MAX(SIDE * SIDE, PHOTOS_SLIDE_W * PHOTOS_SLIDE_H)
#ifdef PHOTOS_SLIDE_TURNED
#define STAGE_BYTES PHOTOS_SLIDE_STAGE_BYTES
#endif
#else
#define SLOT_PIXELS (SIDE * SIDE)
#endif
#ifndef STAGE_BYTES
#define STAGE_BYTES 0
#endif

#define FRAME_TICKS 7       /* a half pixel's step every 70 ms */
#define LEG_FRAMES  99      /* the steps of a leg */
#define FADE_FRAMES 10      /* the cross-fade's, 0.70 s */
#define MARGIN2     10      /* half pixels in from the side it starts at */
#define POLL        (HZ / 10) /* the longest sleep, and the clock's most at a look */
/* drawn and sent this ahead of being shown, by the display's tick: a
   cross-fade's frame is two pictures' mixed */
#define LATENCY     3
#define PART_ROWS   24      /* the rows a frame is mixed by, between keys */
/* with nothing playing it moves this long after the last key, as Moving
   Cover's song to resume, or after it was last drawn whole (came_tick): else
   for as long as the screen is lit */
#define REST        (60 * HZ)
#define AGAIN       (2 * HZ) /* a read given up or failed: not asked before */
/* As the row changes straight between Music and Photos, the pane drawn in
   the render before: the other's picture stands this long at most for
   this one's to be read. That is a single read of a frame, a photo's
   150 KiB (the iPod photo's 77 KiB) or the classic's album picture of
   200 KiB, estimated to fit from flash or from a disk that spins (not
   measured: the device sheet's step 2); one slower is not waited for
   longer with a picture of the wrong row. Through another row nothing
   stands. The spinner on Photos' black after SPIN_DELAY of it while a
   photo is being read (blank_tick()), so a quick read shows none, a
   petal's step every SPIN_TICKS, twelve petals a turn, about a turn a
   second; the row left's picture kept, to go back to at once, until the
   one shown has gone KEEP_FRAMES, half a leg, and the next is read in its
   place. PHOTO_FAILS photos' reads in a row that fail and there are none
   to show, the theme's icon and count in place of the black, until the
   list is made again or found current: a frames' file broken or missing,
   not one photo's, as each read is of another */
#define HOLD        (3 * HZ / 10)
#define SPIN_DELAY  (HZ / 2)
#define SPIN_TICKS  8
#define KEEP_FRAMES (LEG_FRAMES / 2)
#define PHOTO_FAILS 3
/* The row left's picture kept, shown again as it would go the way of the
   last motion seen (switch_to_wanted()): with as much of its leg gone as
   a cross-fade's frames at least, 0.7 s and 5 px, it goes back as far as it
   came; with less, a going back that would read as the other's way, it
   stands out its leg where the leg began, as it is shown in the other's
   place at once. Only one with whole legs: one with less room than a leg
   has no way drawn at its leg's end, only its way back, and goes back */
#define BACK_FRAMES FADE_FRAMES

/** The index: slideshow.idx, made at Updating Library **/

/* Its header, then each album's with a picture to show, in the order of
   the table of years, by its cover's song (album_header_cover_song()):
   made from memory, no picture looked at, as the rows' covers' first pass
   is; the picture's place found as it's read. An entry is read as a
   picture is: nothing of it kept in memory. Made whole beside it, put in
   its place; again as the database, its albums or their covers change
   (slideshow.todo) */
#define SLIDES_FILE    ROCKBOX_DIR "/slideshow.idx"
#define SLIDES_NEW     ROCKBOX_DIR "/slideshow.new"
#define SLIDES_TODO    ROCKBOX_DIR "/slideshow.todo"
#define SLIDES_MAGIC   0x53535752 /* "RWSS" */
#define SLIDES_VERSION 2

struct slides_header {
    uint32_t magic, version;
    int32_t commitid;   /* of the database it was made of */
    uint32_t albums;    /* album_years_count() then */
    uint32_t table;     /* album_years_hash() then */
    uint32_t compilations; /* album_years_compilations_hash() then */
    uint32_t count;     /* of entries, int32_t songs */
};

#define ENTRIES_AT ((off_t)sizeof(struct slides_header))

/** State **/

/* the two pictures' block, taken with the theme, only without music; and
   the reader's search for a song's file and its name, too large for its
   thread's stack; on the iPod photo the stage its photos are turned through */
static struct {
    int handle;
    fb_data *pixels[2];
    fb_data *stage;
    struct tagcache_search *tcs;
    char *song_path;
    bool refused;           /* no room: not again until music has played */
} mem;
#define MEM_BYTES (2 * SLOT_PIXELS * (int)sizeof(fb_data) + STAGE_BYTES \
                   + sizeof(struct tagcache_search) + 4 + MAX_PATH)

/* Where the pictures come from: the albums' (slideshow.idx) for Music's
   pane, the photos' (photos_panel.h) for the Photos row's, and an album's
   beside Photos' own menu, from the plugin's list (MENU) */
enum { ALBUMS, PHOTOS, MENU, SOURCES };

/* Photos' own menu's row, as the plugin last said (menu_slideshow_photos()):
   its library rows have PHOTOS, the main menu's, an album's MENU. The UI's
   thread sets it, and the reader takes an entry of list with no yield after
   it has looked at the key */
static struct {
    bool on;                /* the plugin's menu is open, with the pane */
    int key;                /* 0 the library's, else the album's */
    const struct photos_slide *list;
    int count;              /* list's frames */
} own;

/* a picture held, and where the pane shows it; each pair across, then down */
#define ACROSS 0
#define DOWN   1
static struct picture {
    bool has;
    bool drawn;             /* on the pane since it was read: where it
                               stands kept (switch_to_wanted()) */
    unsigned char source;   /* ALBUMS, PHOTOS or MENU */
    int key;                /* MENU's: the album's (own.key) */
    int index;              /* and the frame's in its list */
    unsigned made;          /* PHOTOS' and MENU's: the photos' list's making
                               it was read in (photos_slides_made()) */
    short width, height;
    short left, right;      /* its picture's columns, right's the first
                               past it: a photo's between its bars, else
                               0 and width */
    short room2[2];         /* half pixels it can move by: twice its size
                               less the pane's; <= 0 not larger, still in
                               the middle */
    short lo2[2], hi2[2];   /* where its legs keep pos2: 0 to room2, or 0
                               not larger; a photo's within its picture,
                               or its middle with less room there than a
                               leg */
    short pos2[2];          /* the pane's left and top in it, in half
                               pixels */
    signed char dir[2];     /* its leg's way: -1, 0 or 1 */
    short steps;            /* those it moves of its leg's LEG_FRAMES */
    short moved;            /* frames of its leg gone */
} pic[2];
static int cur;             /* the one shown; the other is the next, or the
                               other row's kept (KEEP_FRAMES) */
static int fade;            /* 0, or the cross-fade's frame shown, of
                               FADE_FRAMES */
static int want;            /* the row's: ALBUMS, or PHOTOS with Photos
                               selected in the main menu */
static long hold_until;     /* the other row's picture shown till then */
static long switched_frame; /* frames as the shown one came for the row */
static bool blank;          /* the pane drawn black last, not a picture */
static long blank_since;
static long spin_wait;      /* the black's last tick with no photo to be read */
static bool woke;           /* the skin asked to draw again, not drawn yet */
static bool drawn_before;   /* placed as the skin's render began (stop) */

/* where the skin drew it last: the screen's rectangle and its viewport,
   compared only */
static struct {
    bool placed;
    const struct viewport *vp;
    int x0, y0, x1, y1;
    int top;                /* the pane's row 0 on the screen */
    /* the screen's rectangles of the pictures of the frame last drawn
       (compose()), each its own and with its share of the mix: in a
       cross-fade the place's ground round the one may be in the other's
       rows or columns, mixed with it */
    struct menu_slideshow_rect picture[2];
    short pictures;
} place;

static long clock_ticks;    /* the slideshow's clock, running while it moves */
static long frames;         /* its frames gone by */
static long last_look;
static bool going;
static bool redraw;         /* a frame given up for a key, or the pane to be
                               drawn otherwise: drawn at the next look */
static long due_tick;       /* the tick the next frame is due */
/* The tick it was last drawn whole: the pane drawn where it wasn't
   placed (menu_slideshow_draw()), as the theme draws it whole, or a picture
   come onto Photos' black. Its REST is counted from then too, as from a key:
   after USB's screen and Updating Library the main menu comes back with no
   key, a minute or more after the last, and so does a first picture read as
   the database can be */
static long came_tick;

/* the reader's: one picture asked at a time, numbered, as a cancel leaves
   the one being read unshown */
static struct {
    volatile bool to_read, reading;
    volatile unsigned wanted;
    int slot;
    int source;
    int key, index;         /* MENU's album, and the frame of its list */
    long back_off;
    long asked;             /* the tick %?LP was last asked, as the pane shows
                               Music or Photos */
    bool asked_once;        /* asked since the boot: nothing read before, as
                               in the first second, which a tick of 0 would
                               have taken for an ask */
} job;

/* The order: a stride through the entries, a random start and a step
   prime to their count, so that each comes once before any comes again;
   then another, and anew of a list other than id. The reader's alone */
struct order {
    int32_t id;
    uint32_t count, at, stride, left, last;
};

/* each source's: */
static struct source {
    bool none;              /* the index has no picture to read, or none of
                               its pictures could be: not asked again until
                               it's made again, the source's id (the
                               database's commit id, the photos' list's) is
                               another than none_id, or Updating Library
                               finds it current (none_clear()) */
    int32_t none_id;
    int failed;             /* reads in a row that failed */
    bool emptied;           /* PHOTOS': the list had none to read
                               (PHOTOS_SLIDE_NONE), so none of the photos
                               held are of it: let go at the next look */
    struct order order;
} src[SOURCES];

/* not rand(), whose sequence a playlist's shuffle goes by */
static uint32_t random_next(void)
{
    static uint32_t x;
    if (!x)
        x = 2463534242u ^ ((uint32_t)current_tick * 2654435761u);
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

static uint32_t gcd(uint32_t a, uint32_t b)
{
    while (b)
    {
        const uint32_t t = a % b;
        a = b;
        b = t;
    }
    return a;
}

static uint32_t order_next(struct order *o, int32_t id, uint32_t n)
{
    if (o->id != id || o->count != n || o->left == 0)
    {
        o->id = id;
        o->count = n;
        o->left = n;
        o->at = random_next() % n;
        /* far from 1 and from n - 1, which go through the list's own order */
        o->stride = 1;
        if (n > 2)
        {
            o->stride = n > 8 ? n / 4 + random_next() % (n / 2)
                              : 1 + random_next() % (n - 1);
            while (gcd(o->stride, n) != 1)
                o->stride = o->stride % (n - 1) + 1;
        }
        /* not the one just shown first again */
        if (n > 1 && o->at == o->last)
            o->at = (o->at + o->stride) % n;
    }
    const uint32_t i = o->at;
    o->at = (o->at + o->stride) % o->count;
    o->left--;
    o->last = i;
    return i;
}

/* a photo read of a list made before the photos' list of now, as before a
   sync: it may be gone from the iPod, and isn't shown */
static bool photo_stale(const struct picture *p)
{
#ifdef HAVE_PHOTOS_SLIDES
    return p->source != ALBUMS && p->made != photos_slides_made();
#else
    (void)p;
    return false;
#endif
}

/* a picture of the source s, MENU's of the album of now, a photo of the
   photos' list of now */
static bool of_source(const struct picture *p, int s)
{
    return p->source == s && (s != MENU || p->key == own.key)
           && !photo_stale(p);
}

/** The legs **/

/* The eight ways a leg goes, of the pane over the picture, across and down
   (1 rightwards or downwards: the picture moves left or up on the screen).
   A picture with room only across (the Video's) has the first two alone to
   draw from, so that one's first leg goes the other side of the way left
   out (leg_begin()) */
#define WAYS 8
static const signed char ways[WAYS][2] = {
    { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 },
    { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 },
};

/* where a whole leg starts, on a way with room2 for one: MARGIN2 in from the
   side it moves from, or as near that as the room has it */
static int leg_margin(int room2)
{
    return MIN(MARGIN2, (room2 - LEG_FRAMES) / 2);
}

/* whether the picture has room for a whole leg the way w, within the room
   its legs keep to (lo2 to hi2): from the sides it moves from (from_side),
   else from where it stands, ending no nearer an edge than a leg starts.
   From the sides each way's room alone counts, so a way that fits has the
   one back fit too */
static bool leg_fits(const struct picture *p, const signed char *w,
                     bool from_side)
{
    for (int a = ACROSS; a <= DOWN; a++)
    {
        if (!w[a])
            continue;
        const int room2 = p->hi2[a] - p->lo2[a];
        if (room2 < LEG_FRAMES)
            return false;
        if (from_side)
            continue;
        const int margin = leg_margin(room2);
        const int end = p->pos2[a] + w[a] * LEG_FRAMES;
        if (end < p->lo2[a] + margin || end > p->hi2[a] - margin)
            return false;
    }
    return true;
}

/* one of the ways that fit, at random, but the one not wanted (NULL for
   none); -1 if none fits */
static int leg_draw(const struct picture *p, bool from_side,
                    const signed char *except)
{
    int fit[WAYS], n = 0;
    for (int k = 0; k < WAYS; k++)
        if ((!except || ways[k][ACROSS] != except[ACROSS]
             || ways[k][DOWN] != except[DOWN])
            && leg_fits(p, ways[k], from_side))
            fit[n++] = k;
    return n ? fit[random_next() % n] : -1;
}

/* The room its legs keep to: all the frame has over the pane each way, but
   a photo's within its picture across, the black bars beside it never
   moving under the pane (picture_row() ends at its last column as at the
   frame's); one with less room than a leg in it still, in the picture's
   middle, with its bars at its sides if it is narrower than the pane */
static void leg_room(struct picture *p)
{
    p->room2[ACROSS] = 2 * (p->width - PANE_W);
    p->room2[DOWN] = 2 * (p->height - PANE_H);
    for (int a = ACROSS; a <= DOWN; a++)
    {
        p->lo2[a] = 0;
        p->hi2[a] = MAX(p->room2[a], 0);
    }
    if (p->left <= 0 && p->right >= p->width)
        return;
    const int lo2 = 2 * p->left;
    const int hi2 = 2 * (p->right - PANE_W);
    if (hi2 - lo2 >= LEG_FRAMES)
    {
        p->lo2[ACROSS] = lo2;
        p->hi2[ACROSS] = hi2;
    }
    else
        p->lo2[ACROSS] = p->hi2[ACROSS]
            = MAX(0, MIN(p->hi2[ACROSS], p->left + p->right - PANE_W));
}

/* Where a picture just read starts, and its first leg's way, of those it has
   room for a whole leg, but the way left out (except, NULL for none:
   way_after()), which leaves the one back of that at least: MARGIN2 in from
   the sides it moves from, in the middle of a way it doesn't move. With
   room for none: across all the room it has the way it has more, from a
   side at random, the other one of except's where that goes that way too;
   with none, as narrower than the pane both ways, or a photo with less
   room in its picture than a leg, it stands in the middle. A photo's
   (centred) in the middle of its picture each way it moves, half the leg
   either side. The reader's */
static void leg_begin(struct picture *p, bool centred,
                      const signed char *except)
{
    leg_room(p);
    for (int a = ACROSS; a <= DOWN; a++)
    {
        p->pos2[a] = (p->lo2[a] + p->hi2[a]) / 2;
        p->dir[a] = 0;
    }
    p->moved = 0;
    p->steps = 0;
    const int k = leg_draw(p, true, except);
    if (k >= 0)
    {
        p->steps = LEG_FRAMES;
        for (int a = ACROSS; a <= DOWN; a++)
        {
            p->dir[a] = ways[k][a];
            const int room2 = p->hi2[a] - p->lo2[a];
            if (p->dir[a] && centred)
                p->pos2[a] = p->lo2[a]
                             + (room2 - p->dir[a] * LEG_FRAMES) / 2;
            else if (p->dir[a])
            {
                const int margin = leg_margin(room2);
                p->pos2[a] = p->dir[a] > 0 ? p->lo2[a] + margin
                                           : p->hi2[a] - margin;
            }
        }
        return;
    }
    const int across = p->hi2[ACROSS] - p->lo2[ACROSS];
    const int down = p->hi2[DOWN] - p->lo2[DOWN];
    const int a = down > across ? DOWN : ACROSS;
    if (MAX(across, down) <= 0)
        return;
    p->steps = MAX(across, down);
    p->dir[a] = except && except[a] ? -except[a]
              : (random_next() & 1) ? 1 : -1;
    p->pos2[a] = p->dir[a] > 0 ? p->lo2[a] : p->hi2[a];
}

/* The last motion seen on the pane, so that two in a row never go alike:
   its way, and the slot of the picture that made it, -1 once its slot is
   read into again (its way kept). Noted as the picture shown steps
   (frame_advance(), whose clock runs only as the pane is seen), so that one
   standing still, or one let go before it moved, as at a row's change,
   passes on the way seen before it */
static signed char moving_way[2];
static signed char moving_of = -1;

/* the picture shown a step on, seen */
static void seen_moving(void)
{
    const struct picture *p = &pic[cur];
    if (!p->dir[ACROSS] && !p->dir[DOWN])
        return;
    moving_way[ACROSS] = p->dir[ACROSS];
    moving_way[DOWN] = p->dir[DOWN];
    moving_of = cur;
}

/* The way the first leg of a picture read into slot leaves out (NULL for
   none), following the one shown: that one's as it has steps of its leg to
   go, which it shows before the next fades in (frame_advance()), or as it
   is held at a row's change until switch_to_wanted() looks again; else,
   standing still or at rest at its room's end, the last seen moving. The
   slot's picture before, let go, is no longer the one whose motion was seen
   last. The reader's, as it stores the picture, with no yield in between */
static const signed char *way_after(int slot)
{
    if (moving_of == slot)
        moving_of = -1;
    if (slot == cur || !pic[cur].has)
        return NULL;
    const struct picture *shown = &pic[cur];
    return shown->moved < shown->steps
           && (shown->dir[ACROSS] || shown->dir[DOWN])
           ? shown->dir : moving_way;
}

/* A leg's end with no next picture to fade to: another leg from where it
   stands, a way that fits drawn at random, but back the way it came only if
   none other fits; a picture with room for less than a leg goes back across
   it. One that stood out its leg at the leg's start (BACK_FRAMES) leaves
   out the way of the last one seen moving instead, but goes that way if
   none other fits, so as never to stand for good: from there the way it
   had before it stood fits. The scroll thread's, or the UI's:
   random_next() is the reader's too, all of them on one core and none with
   a yield in it */
static void leg_turn(struct picture *p)
{
    p->moved = 0;
    const signed char back[2] = { -p->dir[ACROSS], -p->dir[DOWN] };
    const bool stood = !back[ACROSS] && !back[DOWN];
    int k = -1;
    if (p->steps == LEG_FRAMES)
    {
        k = leg_draw(p, false, stood ? moving_way : back);
        if (k < 0 && stood)
            k = leg_draw(p, false, NULL);
    }
    for (int a = ACROSS; a <= DOWN; a++)
        p->dir[a] = k >= 0 ? ways[k][a] : back[a];
}

/** Reading the pictures, on the album cover reader's thread **/

static bool read_at(int fd, off_t at, void *buf, size_t size)
{
    return lseek(fd, at, SEEK_SET) == at && read(fd, buf, size) == (ssize_t)size;
}

static bool head_ok(const struct slides_header *h)
{
    return h->magic == SLIDES_MAGIC && h->version == SLIDES_VERSION;
}

/* the album's picture: Finder's larger frame, the classic's as it is stored
   (320 px), the Video's and the iPod photo's as high as the screen (240 and
   176 px), or the one made of the song's own picture at that size; else the
   frame the menus show alone; false for none */
static bool picture_load(int32_t song, fb_data *pixels, int *width,
                         int *height)
{
    struct itunesdb_art art;
    if (album_header_find_art(song, &art) <= 0)
        return false;
    char *path = mem.song_path;
    if (!tagcache_search(mem.tcs, tag_title))
        return false;
    const bool named = tagcache_retrieve(mem.tcs, song, tag_filename, path,
                                         MAX_PATH);
    tagcache_search_finish(mem.tcs);
    if (!named)
        return false;
    struct itunesdb_large_art large;
    const bool found = itunesdb_find_large_of(path, &art, &large);
#ifdef ITUNESDB_LARGE_REDUCED
    /* loaded unreduced, its stored size four thirds of the one find() gives,
       and its stored rows told noise as the Video's frames are */
    if (found && large.reduced)
    {
        large.reduced = false;
        large.width = large.width / 3 * 4;
        large.height = large.height / 3 * 4;
    }
#endif
    if (found && large.width > 0 && large.height > 0
        && large.width <= SIDE && large.height <= SIDE
        && (!large.turned || large.width == large.height))
    {
        *width = large.width;
        *height = large.height;
        return itunesdb_load_large_art(&large, pixels) > 0;
    }
    if (art.width <= 0 || art.height <= 0
        || art.width > SIDE || art.height > SIDE)
        return false;
    *width = art.width;
    *height = art.height;
    return itunesdb_load_art_rows(&art, 0, art.height, pixels) > 0;
}

/* the next picture of the order into the slot's pixels; false if it
   couldn't be, none if the index has none, or is of another database, as
   before Updating Library after USB; later if the database isn't there to
   tell: until its header is read, as in a boot's first seconds, its
   commit id reads 0, and every index would be another's */
static bool picture_read(int slot, struct picture *p, bool *none,
                         bool *later)
{
    *none = false;
    *later = !tagcache_is_usable();
    if (*later)
        return false;
    const int fd = open(SLIDES_FILE, O_RDONLY);
    if (fd < 0)
    {
        *none = true;
        return false;
    }
    struct slides_header h;
    int32_t song = -1;
    bool ok = read_at(fd, 0, &h, sizeof(h)) && head_ok(&h)
              && h.count > 0 && h.commitid == tagcache_get_commitid();
    if (!ok)
        *none = true;
    else
    {
        const uint32_t i = order_next(&src[ALBUMS].order, h.commitid,
                                      h.count);
        ok = read_at(fd, ENTRIES_AT + (off_t)i * sizeof(song), &song,
                     sizeof(song)) && song >= 0;
    }
    close(fd);
    int width, height;
    if (!ok || !picture_load(song, mem.pixels[slot], &width, &height))
        return false;
    p->width = width;
    p->height = height;
    /* Finder's bars left out as it's loaded */
    p->left = 0;
    p->right = width;
    return true;
}

#ifdef HAVE_PHOTOS_SLIDES
static unsigned photo_wanted;

static uint32_t photo_pick(uint32_t count, unsigned id)
{
    return order_next(&src[PHOTOS].order, (int32_t)id, count);
}

/* between a frame's parts: the other threads let run, and on unless a
   cancel or the row's change has the read given up */
static bool photo_go_on(void)
{
    yield();
    return photo_wanted == job.wanted;
}

/* A photo's frame just read into pixels, its picture fitted between black
   bars as Finder stores it: the picture's columns, those dark from top to
   bottom either side left out, which Finder writes 0; a photo's own black
   edges with them, so that it moves less. Dark: red and blue at most 1/31
   of their most, green 3/63. None lit at all: the whole frame. Row by row,
   each only as far in as the bars found so far: after the first row, about
   its bars' pixels a row, none of a frame without bars, every pixel of one
   all black (76,800 on the Video, the most). False if go_on() says no
   between its parts */
#define DARK_BITS 0xf79eu   /* RGB565's bits but red's and blue's lowest
                               and green's lowest two */
#define BARS_ROWS 48        /* the rows looked at between go_on()'s */
static bool photo_bars(const fb_data *pixels, struct picture *p,
                       bool (*go_on)(void))
{
    int left = PHOTOS_SLIDE_W, right = 0;
    for (int y = 0; y < PHOTOS_SLIDE_H; y++)
    {
        if (y && y % BARS_ROWS == 0 && !go_on())
            return false;
        const fb_data *row = pixels + y * PHOTOS_SLIDE_W;
        int x = 0;
        while (x < left && !(row[x] & DARK_BITS))
            x++;
        if (x < left)
            left = x;
        /* none lit before x: the row's last lit at x or past it */
        const int from = MAX(right, x);
        int r = PHOTOS_SLIDE_W - 1;
        while (r >= from && !(row[r] & DARK_BITS))
            r--;
        if (r >= from)
            right = r + 1;
    }
    p->width = PHOTOS_SLIDE_W;
    p->height = PHOTOS_SLIDE_H;
    p->left = left < right ? left : 0;
    p->right = left < right ? right : PHOTOS_SLIDE_W;
    return true;
}

/* the next photo of the order, as picture_read() */
static bool photo_read(int slot, struct picture *p, bool *none,
                       unsigned wanted)
{
    photo_wanted = wanted;
    const int got = photos_slide_read(photo_pick, mem.pixels[slot],
                                      mem.stage, photo_go_on);
    *none = got == PHOTOS_SLIDE_NONE;
    return got == PHOTOS_SLIDE_READ
           && photo_bars(mem.pixels[slot], p, photo_go_on);
}

#ifdef HAVE_PHOTOS_MENU_SLIDES
/* the album's frame asked, from the plugin's list: its entry taken before
   anything is read, if the album is still the one asked for (no yield in
   between), else none read */
static bool own_read(int slot, struct picture *p, bool *none,
                     unsigned wanted, int key, int index)
{
    *none = false;
    if (!own.on || own.key != key || index >= own.count)
        return false;
    const struct photos_slide slide = own.list[index];
    photo_wanted = wanted;
    return photos_slide_read_at(&slide, mem.pixels[slot], photo_go_on)
           == PHOTOS_SLIDE_READ
           && photo_bars(mem.pixels[slot], p, photo_go_on);
}
#endif
#endif

/* a source's list's identity, which its none and its order are of */
static int32_t source_id(int s)
{
#ifdef HAVE_PHOTOS_SLIDES
    if (s == PHOTOS)
        return (int32_t)photos_slides_id();
    if (s == MENU)
        return own.key;
#endif
    (void)s;
    return tagcache_get_commitid();
}

bool menu_slideshow_to_read(void)
{
    return job.to_read;
}

/* none, as the source's id has it now */
static void none_set(int s)
{
    src[s].none_id = source_id(s);
    src[s].none = true;
}

/* asked again: only with no read asked or running, whose end may set it */
static void none_clear(int s)
{
    if (job.to_read || job.reading)
        return;
    src[s].none = false;
    src[s].failed = 0;
}

/* none as another list had it, as before a commit, USB or Updating
   Library: asked again */
static bool none_now(int s)
{
    if (src[s].none && source_id(s) != src[s].none_id)
        none_clear(s);
    return src[s].none;
}

void menu_slideshow_read(void)
{
    const unsigned wanted = job.wanted;
    const int slot = job.slot, s = job.source;
    const int key = job.key, index = job.index;
    job.to_read = false;
    /* not into one let go, nor one that has its picture */
    if (!mem.pixels[slot] || pic[slot].has)
        return;
#ifdef HAVE_PHOTOS_SLIDES
    /* before the list is read: a photo read as it's made anew goes as one
       of the list before (photos_follow()), never one of the list before
       as of the new one */
    const unsigned made = photos_slides_made();
#else
    const unsigned made = 0;
#endif
    /* a disk that has stopped since the ask isn't woken */
    if (!menu_cover_disk_free())
    {
        job.back_off = current_tick + AGAIN;
        return;
    }
    /* the block is let go only once this is false */
    job.reading = true;
    struct picture p;
    memset(&p, 0, sizeof(p));
    bool none, later = false;
#ifdef HAVE_PHOTOS_MENU_SLIDES
    const bool ok = s == PHOTOS ? photo_read(slot, &p, &none, wanted)
                  : s == MENU ? own_read(slot, &p, &none, wanted, key, index)
                  : picture_read(slot, &p, &none, &later);
#elif defined(HAVE_PHOTOS_SLIDES)
    (void)key;
    (void)index;
    const bool ok = s == PHOTOS ? photo_read(slot, &p, &none, wanted)
                  : picture_read(slot, &p, &none, &later);
#else
    (void)key;
    (void)index;
    const bool ok = picture_read(slot, &p, &none, &later);
#endif
    job.reading = false;
    if (wanted != job.wanted)
        return;
    /* the database's header not read yet: neither none nor a failure */
    if (later)
    {
        job.back_off = current_tick + AGAIN;
        return;
    }
    if (none)
    {
        none_set(s);
        if (s == PHOTOS)
            src[s].emptied = true;
        return;
    }
    if (!ok)
    {
        health_tally(s != ALBUMS ? "slideshow photos not read"
                                 : "slideshow pictures not read");
        job.back_off = current_tick + AGAIN;
        /* every album's tried and none read, or PHOTO_FAILS photos in a
           row: not again until it's made again, or the database or
           Updating Library has it asked again; an album's of Photos' own
           menu until another album's row */
        if (++src[s].failed >= (s != ALBUMS ? PHOTO_FAILS
                                : (int)MAX(src[s].order.count, 4u) + 1))
            none_set(s);
        return;
    }
    src[s].failed = 0;
    /* Its first leg not the way of the picture shown, which it follows, or
       as that one stands still or is at rest the last one's seen moving
       (way_after()): the way that one has as they cross-fade, as none of
       its legs ends now but into the fade (frame_advance()), or as it is
       held at a row's change. Between here and the picture held no yield */
    leg_begin(&p, s != ALBUMS, way_after(slot));
    p.has = true;
    p.source = s;
    p.key = s == MENU ? key : 0;
    p.index = s == MENU ? index : 0;
    p.made = made;
    pic[slot] = p;
}

void menu_slideshow_read_cancel(void)
{
    if (job.to_read || job.reading)
        job.back_off = current_tick + AGAIN;
    job.to_read = false;
    job.wanted++;
}

/* whether a picture of the source may be read now, as look() asks for it:
   not before the database's header is, for the albums', which the index's
   commit id is compared with (picture_read()); not by tagcache_get_stat(),
   whose dircache info waits for the file system's lock, which a read
   spinning the disk up holds. Not while a plugin runs but beside Photos'
   own menu, nor for an album there without frames */
static bool coming(int s)
{
    if (!mem.handle || (plugin_is_running() && !own.on)
        || !menu_cover_disk_free())
        return false;
    if (s == ALBUMS && !tagcache_is_usable())
        return false;
    if (s == MENU && own.count <= 0)
        return false;
    return !none_now(s);
}

/* the other row's picture still shown, its own on the way */
static bool holding(void)
{
    return TIME_BEFORE(current_tick, hold_until)
           && !TIME_BEFORE(current_tick, job.back_off) && coming(want);
}

/* what the pane shows: the picture of the slot shown, or none, Photos'
   black; the other row's held too, but not a photo of the photos' list
   before */
static bool shows_picture(void)
{
    return mem.handle && pic[cur].has && !photo_stale(&pic[cur])
           && (of_source(&pic[cur], want) || holding());
}

/* What %?LP answers (menu_slideshow.h): the slideshow's pane, with a
   picture, or Photos' black while one is to come; else the theme's own,
   Music's without the slideshow, Photos' with its icon and count, none to
   come (no memory, or none in the list or none of them read, or an album
   of Photos' own menu without frames); Photos' own too beside a plugin
   other than Photos' menu. As last answered */
static int last_answer;

static int answer(void)
{
    if (want == PHOTOS || want == MENU)
    {
        if ((plugin_is_running() && !own.on)
            || (want == MENU && own.count <= 0))
            return MENU_SLIDESHOW_OWN;
        return shows_picture() || (mem.handle && !none_now(want))
               ? MENU_SLIDESHOW_SHOWN : MENU_SLIDESHOW_OWN;
    }
    return shows_picture() ? MENU_SLIDESHOW_SHOWN : MENU_SLIDESHOW_OWN;
}

/* The row's picture read, the other row's shown: shown in its place, at
   once, the other kept where it stands (KEEP_FRAMES). Its way not the last
   seen moving (moving_way), another picture's: the other's, which a leg of
   it may have turned to since the read (leg_turn()), or the one's before
   it, as it stood or was let go before it moved. One not drawn yet has its
   first leg drawn again. One kept since it was shown goes back where it
   stands, as far as it came, or with less of its leg gone than BACK_FRAMES
   stands out its leg where the leg began; as the last motion seen is its
   own, the other not having moved, it goes on in it. The UI's or the
   scroll thread's, neither yielding in it */
static bool switch_to_wanted(void)
{
    if (fade || !pic[cur ^ 1].has || !of_source(&pic[cur ^ 1], want)
        || (pic[cur].has && of_source(&pic[cur], want)))
        return false;
    cur ^= 1;
    struct picture *p = &pic[cur];
    if (moving_of != cur && (p->dir[ACROSS] || p->dir[DOWN])
        && p->dir[ACROSS] == moving_way[ACROSS]
        && p->dir[DOWN] == moving_way[DOWN])
    {
        if (!p->drawn)
            leg_begin(p, p->source != ALBUMS, moving_way);
        else
        {
            const int gone = MIN(p->moved, p->steps);
            const bool stands = p->steps == LEG_FRAMES && gone < BACK_FRAMES;
            for (int a = ACROSS; a <= DOWN; a++)
            {
                /* a step each frame of the leg gone: at its start again */
                if (stands)
                    p->pos2[a] -= p->dir[a] * gone;
                p->dir[a] = stands ? 0 : -p->dir[a];
            }
            if (!stands)
                p->moved = p->steps - gone;
        }
    }
    switched_frame = frames;
    redraw = true;
    return true;
}

/* As %?LP is asked of the other row: its reads given up, not backed off, a
   cross-fade ended where it went, and what the pane shows held till its
   picture comes, if the pane was drawn in the render before */
static void want_set(int s)
{
    want = s;
    if (job.to_read || job.reading)
    {
        job.to_read = false;
        job.wanted++;
    }
    job.back_off = current_tick;
    if (fade)
    {
        pic[cur].has = false;
        cur ^= 1;
        fade = 0;
        pic[cur].moved = 0;
    }
    /* only the picture the render before showed: none from a row the
       way went through, whose pane isn't this one */
    hold_until = drawn_before ? current_tick + HOLD : current_tick;
    blank = false;
    switch_to_wanted();
}

#ifdef HAVE_PHOTOS_SLIDES
/* As Updating Library makes the photos' list anew (photos_slides_made()),
   as after a sync, or a read finds it has none (emptied): the photos held
   that aren't of it let go, a cross-fade between them ended, the other
   shown if it is of it; for a new list its order, none and failed reads
   begun again, so that the count of the list before, a single photo's,
   doesn't keep the next from being asked (look()). The scroll thread's,
   with no read asked or running: one read of the list before goes at the
   look after it */
static unsigned photos_made;

static void photos_follow(void)
{
    const bool emptied = src[PHOTOS].emptied;
    src[PHOTOS].emptied = false;
    for (int i = 0; i < 2; i++)
    {
        const struct picture *p = &pic[i];
        if (!p->has || p->source == ALBUMS
            || !(photo_stale(p) || (emptied && p->source == PHOTOS)))
            continue;
        pic[i].has = false;
        if (fade)
        {
            fade = 0;
            if (i == cur && pic[cur ^ 1].has)
            {
                cur ^= 1;
                pic[cur].moved = 0;
            }
        }
        redraw = true;
    }
    const unsigned made = photos_slides_made();
    if (made == photos_made)
        return;
    photos_made = made;
    src[PHOTOS].order.count = 0;
    src[PHOTOS].none = false;
    src[PHOTOS].failed = 0;
}
#endif

/* On the scroll thread: the reader asked for the picture shown if there's
   none, else for the next, as the pane shows Music or Photos or did a
   moment ago; the row's own read first as the other's picture shows, into
   the other slot, with what's there; the other row's kept there till the
   one shown has gone KEEP_FRAMES */
static void look(void)
{
    const int s = want;
    if (job.to_read || job.reading)
        return;
#ifdef HAVE_PHOTOS_SLIDES
    photos_follow();
#endif
    if (TIME_BEFORE(current_tick, job.back_off) || !coming(s))
        return;
    if (!place.placed
        && (!job.asked_once || !TIME_BEFORE(current_tick, job.asked + HZ)))
        return;
    /* with a single picture no next: a new leg at each end (leg_turn()); the
       photos' count that of the list of now, 0 till one of it is read
       (photos_follow()) */
    const uint32_t count = s == MENU ? (uint32_t)own.count
                                     : src[s].order.count;
    int slot = -1;
    if (!pic[cur].has)
        slot = cur;
    else if (!of_source(&pic[cur], s) && !fade)
        slot = cur ^ 1;
    else if (!fade && count != 1
             && (!pic[cur ^ 1].has
                 || (!of_source(&pic[cur ^ 1], s)
                     && frames - switched_frame >= KEEP_FRAMES)))
        slot = cur ^ 1;
    if (slot < 0 || (pic[slot].has && of_source(&pic[slot], s)))
        return;
    if (!menu_cover_reader_slot())
    {
        job.back_off = current_tick + AGAIN;
        return;
    }
    pic[slot].has = false;
    job.slot = slot;
    job.source = s;
    /* an album's next after the one shown, as the wheel came back to it
       too; its first after another row's */
    job.key = s == MENU ? own.key : 0;
    job.index = s == MENU && pic[cur].has && of_source(&pic[cur], MENU)
                ? (pic[cur].index + 1) % own.count : 0;
    job.to_read = true;
    if (!album_header_reader_start_beside())
    {
        job.to_read = false;
        job.back_off = current_tick + AGAIN;
    }
}

/** The frames **/

#if LCD_PIXELFORMAT == RGB565 && defined(ROCKBOX_LITTLE_ENDIAN)
/* the three colours at once, apart in a word with room over each for a sum
   of four or a product by 32, as menu_cover.c's */
#define MIX_APART 0x07e0f81fu
#define MIX_ROUND 0x00401002u   /* 2 in each, to round a sum of 4 */
#define MIX_ROUND16 0x01004008u /* 8 in each, a sum of 16 */
static inline uint32_t apart(fb_data pixel)
{
    return (pixel | (uint32_t)pixel << 16) & MIX_APART;
}

static inline fb_data packed(uint32_t c)
{
    c &= MIX_APART;
    return c | c >> 16;
}

static inline fb_data quarter(fb_data a, fb_data b)
{
    return packed((3 * apart(a) + apart(b) + MIX_ROUND) >> 2);
}

/* a quarter of a pixel on from a each way, b across and c down from it, d
   both: 9 parts of a, 3 of b and of c, 1 of d */
static inline fb_data quarter2(fb_data a, fb_data b, fb_data c, fb_data d)
{
    return packed((9 * apart(a) + 3 * (apart(b) + apart(c)) + apart(d)
                   + MIX_ROUND16) >> 4);
}

/* b's share k of 32 */
static inline fb_data mixed(fb_data a, fb_data b, unsigned k)
{
    return packed((apart(a) * (32 - k) + apart(b) * k) >> 5);
}
#else
static fb_data mix_by(fb_data a, fb_data b, unsigned k, unsigned of)
{
    const unsigned ca = FB_UNPACK_SCALAR_LCD(a), cb = FB_UNPACK_SCALAR_LCD(b);
    return FB_SCALARPACK_LCD(LCD_RGBPACK_LCD(
        (RGB_UNPACK_RED_LCD(ca) * (of - k) + RGB_UNPACK_RED_LCD(cb) * k + of / 2) / of,
        (RGB_UNPACK_GREEN_LCD(ca) * (of - k) + RGB_UNPACK_GREEN_LCD(cb) * k + of / 2) / of,
        (RGB_UNPACK_BLUE_LCD(ca) * (of - k) + RGB_UNPACK_BLUE_LCD(cb) * k + of / 2) / of));
}

static inline fb_data quarter(fb_data a, fb_data b)
{
    return mix_by(a, b, 1, 4);
}

static fb_data quarter2(fb_data a, fb_data b, fb_data c, fb_data d)
{
    const unsigned ca = FB_UNPACK_SCALAR_LCD(a), cb = FB_UNPACK_SCALAR_LCD(b),
                   cc = FB_UNPACK_SCALAR_LCD(c), cd = FB_UNPACK_SCALAR_LCD(d);
#define MIX4(part) ((9 * part(ca) + 3 * (part(cb) + part(cc)) + part(cd) + 8) / 16)
    return FB_SCALARPACK_LCD(LCD_RGBPACK_LCD(MIX4(RGB_UNPACK_RED_LCD),
                                             MIX4(RGB_UNPACK_GREEN_LCD),
                                             MIX4(RGB_UNPACK_BLUE_LCD)));
#undef MIX4
}

static inline fb_data mixed(fb_data a, fb_data b, unsigned k)
{
    return mix_by(a, b, k, 32);
}
#endif

/* The pane's row r of a picture where it shows it, n pixels into dst: each
   way the picture is larger than the pane, a quarter of a pixel on from the
   half pixel the pane's left or top is at (3 parts of the pixel there and
   1 of the next, or, at the half between two pixels, 1 of the first and 3
   of the second); the other way in its middle; the ground's pixels where
   the picture isn't */
static void picture_row(fb_data *dst, const struct picture *p,
                        const fb_data *pixels, int r, int n,
                        const fb_data *ground)
{
    const int w = p->width;
    /* the row of 3 parts, and of 1 where it's taller than the pane: the
       picture's last row, where the pane ends at it, its own */
    const fb_data *row, *other = NULL;
    if (p->room2[DOWN] > 0)
    {
        const int y = p->pos2[DOWN] / 2 + r;
        const int next = y + 1 < p->height ? y + 1 : y;
        const bool odd = p->pos2[DOWN] & 1;
        row = pixels + (odd ? next : y) * w;
        other = pixels + (odd ? y : next) * w;
    }
    else
    {
        const int y = r - (PANE_H - p->height) / 2;
        if (y < 0 || y >= p->height)
        {
            if (ground)
                memcpy(dst, ground, n * sizeof(fb_data));
            else
                memset(dst, 0, n * sizeof(fb_data));
            return;
        }
        row = pixels + y * w;
    }
    if (p->room2[ACROSS] <= 0)
    {
        /* in the middle, still, the ground either side */
        const int left = (PANE_W - w) / 2;
        for (int i = 0; i < n; i++)
        {
            const int x = i - left;
            dst[i] = x < 0 || x >= w ? (ground ? ground[i] : 0)
                   : other ? quarter(row[x], other[x]) : row[x];
        }
        return;
    }
    const int at = p->pos2[ACROSS] / 2;
    const fb_data *src = row + at;
    /* the picture's last column, where the pane ends at it, its own: the
       frame's, or a photo's before its bar, which a portrait exactly the
       pane's width ends at (leg_room()) */
    const int whole = at + n >= p->right ? n - 1 : n;
    if (other)
    {
        const fb_data *src2 = other + at;
        if (p->pos2[ACROSS] & 1)
        {
            for (int i = 0; i < whole; i++)
                dst[i] = quarter2(src[i + 1], src[i], src2[i + 1], src2[i]);
        }
        else
        {
            for (int i = 0; i < whole; i++)
                dst[i] = quarter2(src[i], src[i + 1], src2[i], src2[i + 1]);
        }
        if (whole < n)
            dst[n - 1] = quarter(src[n - 1], src2[n - 1]);
        return;
    }
    if (p->pos2[ACROSS] & 1)
    {
        for (int i = 0; i < whole; i++)
            dst[i] = quarter(src[i + 1], src[i]);
    }
    else
    {
        for (int i = 0; i < whole; i++)
            dst[i] = quarter(src[i], src[i + 1]);
    }
    if (whole < n)
        dst[n - 1] = src[n - 1];
}

/* p's part of the place's rectangle as picture_row() draws it, n columns
   from the place's left: between the bands of the pane's ground, and all n
   columns but for a picture narrower than the pane, in its middle; its
   share of 32 in the frame's mix */
static void picture_rect(const struct picture *p, int n, int share,
                         struct menu_slideshow_rect *rect)
{
    rect->share = share;
    const int top = place.top + (PANE_H - p->height) / 2;
    const int left = p->room2[ACROSS] <= 0
                     ? place.x0 + (PANE_W - p->width) / 2 : place.x0;
    const int right = p->room2[ACROSS] <= 0 ? left + p->width
                                            : place.x0 + n;
    rect->x0 = MAX(left, place.x0);
    rect->x1 = MIN(right, place.x0 + n);
    rect->y0 = MAX(top, place.y0);
    rect->y1 = MIN(top + p->height, place.y1);
}

/** Photos' black, and its spinner **/

/* A square of SPIN px in the pane's middle, its PETALS bars round it each
   from SPIN_IN to SPIN_OUT from the middle, in eighths of a pixel, with
   round ends SPIN_HALF wide each side: grey on the black, the brightest
   stepping round clockwise, those behind it ever darker */
#if LCD_HEIGHT >= 240
#define SPIN      22
#define SPIN_IN   44
#define SPIN_OUT  74
#define SPIN_HALF 10
#else
#define SPIN      16
#define SPIN_IN   32
#define SPIN_OUT  52
#define SPIN_HALF 7
#endif
#define PETALS    12

/* each pixel of the square: its petal (the high four bits) and how much of
   the pixel it covers, of 15, by 4 by 4 points of it (spin_make()); the
   square as the black was drawn, under it; whether it's drawn, its
   brightest petal and the tick of its next step */
static unsigned char spin_mask[SPIN * SPIN];
static fb_data spin_ground[SPIN * SPIN];
static struct {
    bool made, on;
    int head;
    long due;
} spin;

/* the petals' ways from the middle, clockwise from the top, in 16384ths:
   the sine; the cosine three on */
static const short spin_sin[PETALS] = {
    0, 8192, 14189, 16384, 14189, 8192, 0, -8192, -14189, -16384, -14189, -8192
};

static void spin_make(void)
{
    for (int y = 0; y < SPIN; y++)
        for (int x = 0; x < SPIN; x++)
        {
            unsigned char count[PETALS];
            memset(count, 0, sizeof(count));
            for (int j = 0; j < 4; j++)
                for (int i = 0; i < 4; i++)
                {
                    /* the point from the middle, in eighths */
                    const int px = 8 * x + 2 * i + 1 - 4 * SPIN;
                    const int py = 8 * y + 2 * j + 1 - 4 * SPIN;
                    /* the petal whose way it's nearest, and how far along
                       and across that way it is */
                    int k = 0, along = -0x7fffffff;
                    for (int w = 0; w < PETALS; w++)
                    {
                        const int at = (px * spin_sin[w]
                                        - py * spin_sin[(w + 3) % PETALS]) >> 14;
                        if (at > along)
                        {
                            along = at;
                            k = w;
                        }
                    }
                    const int across = (px * spin_sin[(k + 3) % PETALS]
                                        + py * spin_sin[k]) >> 14;
                    const int off = along < SPIN_IN ? SPIN_IN - along
                                  : along > SPIN_OUT ? along - SPIN_OUT : 0;
                    if (off * off + across * across <= SPIN_HALF * SPIN_HALF)
                        count[k]++;
                }
            int k = 0;
            for (int w = 1; w < PETALS; w++)
                if (count[w] > count[k])
                    k = w;
            spin_mask[y * SPIN + x] = k << 4 | (count[k] * 15 + 8) / 16;
        }
    spin.made = true;
}

/* where the square is on the screen: false if the place hasn't room */
static bool spin_square(int *x, int *y)
{
    *x = place.x0 + (MIN(place.x1 - place.x0, PANE_W) - SPIN) / 2;
    *y = place.top + (PANE_H - SPIN) / 2;
    return *x >= place.x0 && *x + SPIN <= place.x1
           && *y >= place.y0 && *y + SPIN <= place.y1;
}

/* the square into the framebuffer at x, y: its black, the spinner over it
   if it's on, each petal's grey 255 at the brightest, 64 the darkest */
static void spin_draw(int x, int y)
{
    extern struct frame_buffer_t lcd_framebuffer_default;
    fb_data *const fb = lcd_framebuffer_default.fb_ptr;
    for (int r = 0; r < SPIN; r++)
    {
        fb_data *dst = fb + (y + r) * LCD_FBWIDTH + x;
        const fb_data *ground = spin_ground + r * SPIN;
        const unsigned char *mask = spin_mask + r * SPIN;
        for (int i = 0; i < SPIN; i++)
        {
            const unsigned cover = mask[i] & 15;
            if (!spin.on || !cover)
            {
                dst[i] = ground[i];
                continue;
            }
            const int behind = (spin.head - (mask[i] >> 4) + PETALS) % PETALS;
            const int grey = 255 - behind * (255 - 64) / (PETALS - 1);
            const unsigned c = FB_UNPACK_SCALAR_LCD(ground[i]);
            const int red = RGB_UNPACK_RED(c), green = RGB_UNPACK_GREEN(c),
                      blue = RGB_UNPACK_BLUE(c);
            dst[i] = FB_SCALARPACK_LCD(LCD_RGBPACK(
                red + (grey - red) * (int)cover / 15,
                green + (grey - green) * (int)cover / 15,
                blue + (grey - blue) * (int)cover / 15));
        }
    }
}

/* Photos' pane black where it's placed, as a frame's bars, the pane's
   wall's shadow and its glass over it as over a picture; the spinner's
   square kept as that, and the spinner over it if it's on */
static void compose_blank(void)
{
    extern struct frame_buffer_t lcd_framebuffer_default;
    fb_data *const fb = lcd_framebuffer_default.fb_ptr;
    const int n = MIN(place.x1 - place.x0, PANE_W);
    for (int y = place.y0; y < place.y1; y++)
        memset(fb + y * LCD_FBWIDTH + place.x0, 0, n * sizeof(fb_data));
    place.pictures = 0;
    menu_cover_shade(place.x0, place.y0, place.y1);
    cover_glass(place.x0, place.y0, place.x1 - place.x0, place.y1 - place.y0, 0);
    if (!blank)
    {
        blank = true;
        blank_since = current_tick;
        spin.on = false;
    }
    int x, y;
    if (!spin_square(&x, &y))
        return;
    for (int r = 0; r < SPIN; r++)
        memcpy(spin_ground + r * SPIN, fb + (y + r) * LCD_FBWIDTH + x,
               SPIN * sizeof(fb_data));
    if (spin.on)
        spin_draw(x, y);
}

/* The frame of now into the framebuffer where it's placed, PART_ROWS at a
   time; with keys, given up as one comes: false then, the rows drawn as the
   whole frame has them, the pane's wall's shadow, its glass and the list's
   shadow over them, which a slide may take as they are (transition_begin(),
   Cover Flow's start) before the frame is drawn whole. Photos' black with
   no picture to show */
static bool compose(bool keys)
{
    if (!shows_picture())
    {
        compose_blank();
        return true;
    }
    /* its picture come onto the black */
    if (blank)
        came_tick = current_tick;
    blank = false;
    spin.on = false;
    pic[cur].drawn = true;
    if (fade)
        pic[cur ^ 1].drawn = true;
    static fb_data next_row[PANE_W];
    extern struct frame_buffer_t lcd_framebuffer_default;
    fb_data *const fb = lcd_framebuffer_default.fb_ptr;
    const int n = MIN(place.x1 - place.x0, PANE_W);
    const fb_data *backdrop = lcd_get_backdrop();
    const struct picture *a = &pic[cur], *b = &pic[cur ^ 1];
    const unsigned k = (32 * fade + FADE_FRAMES / 2) / FADE_FRAMES;
    /* the pictures it has, as below, each in its own rectangle with its
       share of the mix, b's k: for the list's shadow, which darkens their
       part of each pixel, the backdrop's colour too, and none of the
       ground's, round them or mixed with the other (menu_cover.c) */
    int pictures = 0;
    if (!(fade && k >= 32))
        picture_rect(a, n, fade ? 32 - k : 32, &place.picture[pictures++]);
    if (fade && k > 0)
        picture_rect(b, n, k, &place.picture[pictures++]);
    place.pictures = pictures;
    for (int y = place.y0; y < place.y1; y++)
    {
        if (keys && (y - place.y0) % PART_ROWS == 0 && y > place.y0
            && !button_queue_empty())
        {
            menu_cover_shade(place.x0, place.y0, y);
            cover_glass_part(place.x0, place.y0, place.x1 - place.x0,
                             place.y1 - place.y0, 0, y);
            menu_cover_shadow_rows(place.x0, place.y0, place.x1, y);
            return false;
        }
        fb_data *dst = fb + y * LCD_FBWIDTH + place.x0;
        const fb_data *ground = backdrop ? backdrop + y * LCD_FBWIDTH + place.x0
                                         : NULL;
        const int r = y - place.top;
        if (fade && k >= 32)
            picture_row(dst, b, mem.pixels[cur ^ 1], r, n, ground);
        else
            picture_row(dst, a, mem.pixels[cur], r, n, ground);
        if (fade && k > 0 && k < 32)
        {
            picture_row(next_row, b, mem.pixels[cur ^ 1], r, n, ground);
            for (int i = 0; i < n; i++)
                dst[i] = mixed(dst[i], next_row[i], k);
        }
    }
    /* the pane's wall's shadow and its glass over the frame, where the
       theme's pane is a recess behind glass (Dieter's), as over the song's
       cover there (menu_cover_shade(), cover_glass()); none in the others */
    menu_cover_shade(place.x0, place.y0, place.y1);
    cover_glass(place.x0, place.y0, place.x1 - place.x0, place.y1 - place.y0, 0);
    return true;
}

/* A frame of the clock: the picture shown a step on; at its leg's end the
   cross-fade to the next, or, without it yet, another leg (leg_turn()); the
   cross-fade a frame on, the old picture moving on as far as the room its
   legs keep to goes, and at its end the next shown, the old one's slot to
   be read into. Each step the last motion seen (seen_moving()) */
static void frame_advance(void)
{
    struct picture *p = &pic[cur];
    if (fade)
    {
        if (p->steps > 0)
        {
            const short was[2] = { p->pos2[ACROSS], p->pos2[DOWN] };
            for (int a = ACROSS; a <= DOWN; a++)
                if (p->dir[a])
                    p->pos2[a] = MAX(p->lo2[a], MIN(p->hi2[a],
                                                    p->pos2[a] + p->dir[a]));
            /* not at its room's end, as one with less room than a leg is */
            if (p->pos2[ACROSS] != was[ACROSS] || p->pos2[DOWN] != was[DOWN])
                seen_moving();
        }
        if (++fade > FADE_FRAMES)
        {
            p->has = false;
            cur ^= 1;
            fade = 0;
            pic[cur].moved = 0;
        }
        return;
    }
    if (p->moved < p->steps)
    {
        for (int a = ACROSS; a <= DOWN; a++)
            p->pos2[a] += p->dir[a];
        seen_moving();
    }
    if (++p->moved < LEG_FRAMES)
        return;
    /* to the next of the same row's, not of one left */
    if (pic[cur ^ 1].has && of_source(&pic[cur ^ 1], want)
        && of_source(p, want))
        fade = 1;
    else
        leg_turn(p);
}

/* the pane on the screen as placed, lit, nothing over it or sliding, and
   its frames not held for a screen of the whole display */
static bool visible(void)
{
    return place.placed && mem.handle && menu_cover_pane_sends()
        && !transition_active() && (!plugin_is_running() || own.on)
#if defined(HAVE_LCD_ENABLE) || defined(HAVE_LCD_SLEEP)
        && lcd_active()
#endif
#ifdef HAVE_BACKLIGHT
        && is_backlight_on(true)
#endif
        ;
}

/* and its picture moving: with nothing playing, for REST after the last key
   or after it was last drawn whole, whichever is later */
static bool live(void)
{
    const long key = action_last_tick();
    const long from = TIME_AFTER(came_tick, key) ? came_tick : key;
    return visible() && shows_picture()
        && ((audio_status() & AUDIO_STATUS_PLAY)
            || !TIME_AFTER(current_tick, from + REST));
}

/* the skin to draw the pane again at once, as for an event
   (do_sbs_update_callback()), and so %?LP asked anew: once till it is */
static void wake(void)
{
    if (woke)
        return;
    woke = true;
    sb_skin_force_next_update();
    button_queue_post(BUTTON_NONE, 0);
}

/* As the row changes, or its picture comes or can't: the skin woken to
   choose again where %?LP would answer otherwise now, as the pane shows
   it or did a moment ago (Music's picture come, or the other row's held
   no more; Photos' none to come, or to come again); else the slideshow's
   pane drawn anew where it shows other than it should, the picture come
   onto Photos' black, or the black after the other row's */
static void settle(void)
{
    switch_to_wanted();
    /* beside Photos' own menu as long as it's placed: its theme isn't drawn
       again by its rows, as the main menu's is between Music and Photos */
    if (((own.on && place.placed)
         || (job.asked_once && TIME_BEFORE(current_tick, job.asked + HZ)))
        && answer() != last_answer)
        wake();
    else if (place.placed && shows_picture() == blank)
        redraw = true;
}

/* The black's spinner, with no picture to show: on once the black has shown
   SPIN_DELAY lit with a photo's read asked or running, counted from the
   last time there was none (spin_wait): a disk that wakes after a long
   black has its read's time to show the photo before the spinner does, and
   the wait after a read that failed (AGAIN) shows none; a step every
   SPIN_TICKS; off as none is read, the black drawn over it. Only its
   square drawn and sent, as a frame is, the UI first; the ticks until the
   next look */
static long blank_tick(long now)
{
    int x, y;
    const bool fits = spin_square(&x, &y);
    const bool can = fits && (want == PHOTOS || want == MENU) && coming(want)
                     && (job.to_read || job.reading) && job.source == want;
    if (!can)
        spin_wait = now;
    const long from = TIME_AFTER(spin_wait, blank_since) ? spin_wait
                                                         : blank_since;
    const bool on = can && !TIME_BEFORE(now, from + SPIN_DELAY);
    if (!on && !spin.on)
        return POLL;
    if (on && spin.on && TIME_BEFORE(now, spin.due))
        return MIN(spin.due - now, POLL);
    if (!action_waiting() || !button_queue_empty())
        return 2;
    if (!menu_cover_send_free())
        return 1;
    if (on)
    {
        if (!spin.made)
            spin_make();
        /* evenly, unless it was held up */
        spin.head = spin.on ? (spin.head + 1) % PETALS : 0;
        spin.due = spin.on && !TIME_AFTER(now, spin.due + SPIN_TICKS)
                   ? spin.due + SPIN_TICKS : now + SPIN_TICKS;
    }
    spin.on = on;
    if (fits)
    {
        spin_draw(x, y);
        menu_cover_send_pane(x, y, x + SPIN, y + SPIN, now);
    }
    return on ? MIN(spin.due - now, POLL) : POLL;
}

/* The frames due by its clock gone by, and the frame of now drawn and sent,
   unless a key comes first: false if it isn't sent */
static bool step(long now)
{
    const long due = clock_ticks / FRAME_TICKS;
    if (due == frames && !redraw)
        return true;
    if (!menu_cover_send_free())
        return false;
    if (due < frames)
        frames = due;
    while (frames < due)
    {
        frame_advance();
        frames++;
    }
    if (!compose(true))
    {
        redraw = true;
        return false;
    }
    redraw = false;
    /* shown LATENCY after it was due, not as the thread woke or the frame
       was ready: the steps go evenly */
    const bool on_time = !TIME_AFTER(due_tick, now)
                         && !TIME_AFTER(now, due_tick + LATENCY);
    menu_cover_send_pane(place.x0, place.y0, place.x1, place.y1,
                         (on_time ? due_tick : now) + LATENCY);
    return true;
}

long menu_slideshow_tick(void)
{
    look();
    settle();
    const long now = current_tick;
    const bool on = live();
    if (on && going)
        clock_ticks += MIN(now - last_look, POLL);
    last_look = now;
    going = on;
    if (!on)
    {
        menu_cover_boost(false);
        if (!visible())
        {
            /* the spinner's wait counted only while it could be seen */
            spin_wait = now;
            return POLL;
        }
        /* a still frame: the picture come onto the black, or the black,
           at rest; else the spinner's steps */
        if (redraw)
        {
            if (!action_waiting() || !button_queue_empty())
                return 2;
            return step(now) ? POLL : 1;
        }
        return blank ? blank_tick(now) : POLL;
    }
    /* boosted while it moves, as Moving Cover is for its steps: a frame
       every 70 ms, of two pictures mixed in a cross-fade, beside the
       decoder (its cost is for the device's RAM marks to tell) */
    menu_cover_boost(true);
    const long until = FRAME_TICKS - clock_ticks % FRAME_TICKS;
    /* the UI first: between the wheel's steps, with nothing in its queue */
    if (!action_waiting() || !button_queue_empty())
        return 2;
    if (!step(now))
        return 1;
    due_tick = now + until;
    return MIN(until, POLL);
}

/* A list's frame drawn, the UI busy with the wheel: the frame due with it,
   as Moving Cover's step (menu_cover_frame_step()), rather than standing
   through the turns and then jumping */
void menu_slideshow_frame_step(void)
{
    if (!going || action_waiting() || !live())
        return;
    const long now = current_tick;
    if (step(now))
        due_tick = now + FRAME_TICKS - clock_ticks % FRAME_TICKS;
}

/** The skin's part **/

int menu_slideshow_shows(void)
{
    job.asked = current_tick;
    job.asked_once = true;
    woke = false;
#ifdef HAVE_PHOTOS_SLIDES
    int s = menu_selected_panel() == MENU_PANEL_PHOTOS ? PHOTOS : ALBUMS;
    /* an album's row in Photos' own menu */
    if (s == PHOTOS && own.on && own.key > 0)
        s = MENU;
#else
    const int s = ALBUMS;
#endif
    if (s != want)
        want_set(s);
    else
        switch_to_wanted();
    last_answer = answer();
    return last_answer;
}

#ifdef HAVE_PHOTOS_MENU_SLIDES
/* The UI's thread, the plugin's, which sets the list before: the reader
   takes an entry of it with no yield after it has looked at the key
   (own_read()), so one changed here is never read. The other row's picture
   held as the main menu's rows hold it (want_set()), if the pane is on the
   screen now: no render comes between. At the end the plugin's list let go
   and a read of an album's given up and waited for; its pictures go on as
   the library's, which they are of, as the main menu's Photos row shows
   them next. */
bool menu_slideshow_photos(int key, const struct photos_slide *list,
                           int count, bool caption)
{
    if (key < 0)
    {
        if (!own.on)
            return false;
        own.on = false;
        own.key = 0;
        own.list = NULL;
        own.count = 0;
        for (int i = 0; i < 2; i++)
            if (pic[i].source == MENU)
                pic[i].source = PHOTOS;
        if (want == MENU)
            want = PHOTOS;
        while (job.source == MENU && (job.to_read || job.reading))
        {
            menu_slideshow_read_cancel();
            sleep(1);
        }
        src[MENU].none = false;
        src[MENU].failed = 0;
        return false;
    }
    if (!own.on)
    {
        own.on = true;
        src[MENU].none = false;
        src[MENU].failed = 0;
    }
    const int s = key > 0 ? MENU : PHOTOS;
    const bool changed = s != want || (s == MENU && own.key != key);
    own.key = key;
    own.list = key > 0 ? list : NULL;
    own.count = own.list ? MAX(count, 0) : 0;
    if (changed)
    {
        /* each album counts its own failed reads: the one before's
           aren't its */
        if (s == MENU)
            src[MENU].failed = 0;
        drawn_before = place.placed;
        want_set(s);
    }
    const int now = answer();
    return now != last_answer || (caption && now != MENU_SLIDESHOW_SHOWN);
}
#endif

void menu_slideshow_draw(struct screen *display, const struct viewport *vp,
                         const char *label)
{
    if (strcmp(label, "slideshow") || display->screen_type != SCREEN_MAIN)
        return;
    const bool picture = shows_picture();
    if (!picture && want != PHOTOS && want != MENU)
        return;
    place.vp = vp;
    place.x0 = MAX(vp->x, 0);
    place.x1 = MIN(MIN(vp->x + vp->width, vp->x + PANE_W), LCD_WIDTH);
    place.y0 = MAX(vp->y, 0);
    place.y1 = MIN(vp->y + vp->height, LCD_HEIGHT);
    place.top = vp->y;
    if (place.x1 <= place.x0 || place.y1 <= place.y0)
        return;
    /* the frame of now, at once, with the rest of the screen */
    struct viewport *last = display->set_viewport(NULL);
    compose(false);
    display->set_viewport(last);
    menu_cover_pane_anew(place.x0, place.y0, place.x1, place.y1);
    /* drawn whole (came_tick): each time the theme is drawn whole, which
       unplaces it first (skin_update()'s menu_cover_stop()), as the main
       menu comes back after a screen of the whole display, or its viewport
       shown anew as Music's first picture replaces the theme's own pane */
    if (!place.placed)
        came_tick = current_tick;
    place.placed = true;
    /* the black sent by the scroll thread too: an update of the skin that
       shows it newly may leave the pane out (skin_pixels()) */
    redraw = !picture;
}

void menu_slideshow_stop(void)
{
    drawn_before = place.placed;
    place.placed = false;
}

bool menu_slideshow_hidden(const struct viewport *vp)
{
    return place.placed && vp == place.vp;
}

bool menu_slideshow_area(int *x0, int *y0, int *x1, int *y1)
{
    if (!place.placed)
        return false;
    *x0 = place.x0;
    *y0 = place.y0;
    *x1 = place.x1;
    *y1 = place.y1;
    return true;
}

int menu_slideshow_pictures(struct menu_slideshow_rect rect[2])
{
    if (!place.placed)
        return 0;
    for (int i = 0; i < place.pictures; i++)
        rect[i] = place.picture[i];
    return place.pictures;
}

/** Memory **/

bool menu_slideshow_held(void)
{
    return mem.handle > 0;
}

/* As the theme and Album Art have it, and on the iPod photo Cover Beside
   Menu, without which its main menu has no pane: let go with any off; taken
   with all on, only without music, which would stop for it. Without it the
   Photos row's pane is the theme's own, its icon and count, as Music's */
void menu_slideshow_memory(void)
{
    const bool wanted = ui_theme_slideshow()
                        && global_settings.album_art != AA_OFF
#ifdef UI_MAIN_MENU_PANE
                        && global_settings.menu_pane
#endif
                        ;
    if (!wanted)
    {
        mem.refused = false;
        if (!mem.handle)
            return;
        place.placed = false;
        menu_cover_boost(false);
        /* nothing asked or running as this ends */
        for (;;)
        {
            menu_slideshow_read_cancel();
            if (!job.reading)
                break;
            sleep(1);
        }
        pic[0].has = pic[1].has = false;
        fade = 0;
        blank = spin.on = false;
        mem.pixels[0] = mem.pixels[1] = NULL;
        mem.stage = NULL;
        mem.tcs = NULL;
        mem.song_path = NULL;
        mem.handle = core_free(mem.handle);
        health_note("slideshow: its pictures' memory let go");
        return;
    }
    /* a refusal is forgotten as music plays: each stop of it tries once */
    if (audio_status())
        mem.refused = false;
    if (mem.handle || mem.refused || audio_status())
        return;
    const int handle = core_alloc_ex(MEM_BYTES, &buflib_ops_locked);
    if (handle > 0)
    {
        mem.handle = handle;
        mem.pixels[0] = core_get_data(handle);
        mem.pixels[1] = mem.pixels[0] + SLOT_PIXELS;
        mem.stage = mem.pixels[1] + SLOT_PIXELS;
        mem.tcs = (void *)ALIGN_UP((uintptr_t)((char *)mem.stage
                                               + STAGE_BYTES), 4);
        mem.song_path = (char *)(mem.tcs + 1);
        for (int s = 0; s < SOURCES; s++)
        {
            src[s].none = false;
            src[s].failed = 0;
        }
        health_note("slideshow: its pictures' memory taken, %d bytes",
                    (int)MEM_BYTES);
    }
    else
    {
        mem.refused = true;
        health_note("slideshow: no room for its pictures");
    }
}

/** Making the index, at Updating Library **/

void menu_slideshow_forget(void)
{
    close(open(SLIDES_TODO, O_WRONLY | O_CREAT | O_TRUNC, 0666));
}

bool menu_slideshow_stale(void)
{
    /* none without the database in memory to make it from */
    const struct tagcache_stat *tc = tagcache_get_stat();
    if (!tc->ready || !tc->ramcache)
        return false;
    if (file_exists(SLIDES_TODO))
        return true;
    struct slides_header h;
    const int fd = open(SLIDES_FILE, O_RDONLY);
    bool made = fd >= 0 && read(fd, &h, sizeof(h)) == sizeof(h) && head_ok(&h)
                && h.commitid == tagcache_get_commitid();
    if (fd >= 0)
        close(fd);
    /* and of the table of years as made now, whose albums' numbers move
       without the database changing, as list_covers_stale() has it */
    if (made && album_years_ready())
        made = h.albums == (uint32_t)album_years_count()
               && h.table == album_years_hash()
               && h.compilations == album_years_compilations_hash()
               && album_header_cover_table_current();
    /* current, so not made again, whose end would have it asked again: a
       none set meanwhile, as by reads that all failed, is asked again here */
    if (made && src[ALBUMS].none)
        none_clear(ALBUMS);
    return !made;
}

#define WRITE_ENTRIES 64
void menu_slideshow_make(void (*progress)(int done, int total),
                         bool (*go_on)(void))
{
    /* nothing read from the old one meanwhile */
    album_header_reader_wait();
    const long started = current_tick;
    const int count = MAX(album_years_count(), 0);
    const int fd = open(SLIDES_NEW, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        return;
    struct slides_header h = {
        .magic = SLIDES_MAGIC, .version = SLIDES_VERSION,
        .commitid = tagcache_get_commitid(),
        .albums = count, .table = album_years_hash(),
        .compilations = album_years_compilations_hash(),
    };
    bool ok = write(fd, &h, sizeof(h)) == sizeof(h);
    /* the other threads let run every 16 albums; a search a song, the
       whole of it of one database or not kept */
    int32_t songs[WRITE_ENTRIES];
    int n = 0;
    bool stopped = false;
    cpu_boost(true);
    for (int no = 0; ok && no < count && !stopped; no++)
    {
        if ((no & 15) == 0)
        {
            progress(no, count);
            stopped = !go_on();
            yield();
        }
        /* a name's merged compilations are one album, with the first's
           cover */
        const int compilations = album_years_compilation_first(no);
        if (compilations >= 0 && compilations != no)
            continue;
        const int32_t song = album_header_cover_song(no);
        if (song < 0 || album_header_song_cover(song) <= 0)
            continue;
        songs[n++] = song;
        h.count++;
        if (n == WRITE_ENTRIES)
        {
            ok = write(fd, songs, sizeof(songs)) == sizeof(songs);
            n = 0;
        }
    }
    cpu_boost(false);
    if (ok && n > 0)
        ok = write(fd, songs, n * sizeof(*songs))
             == (ssize_t)(n * sizeof(*songs));
    ok = ok && !stopped && h.commitid == tagcache_get_commitid()
         && lseek(fd, 0, SEEK_SET) == 0
         && write(fd, &h, sizeof(h)) == sizeof(h);
    close(fd);
    if (!ok)
    {
        remove(SLIDES_NEW);
        return;
    }
    remove(SLIDES_FILE);
    if (rename(SLIDES_NEW, SLIDES_FILE) < 0)
    {
        remove(SLIDES_NEW);
        return;
    }
    remove(SLIDES_TODO);
    /* read from the new one's pictures from here, its order new. The
       reader ended as this began (album_header_reader_wait()); a read asked
       since, at a yield, was of the one before, or of none between the
       remove and the rename: given up, so that its end, which may come
       after this, sets neither none nor a failure (menu_slideshow_read()),
       and asked again */
    menu_slideshow_read_cancel();
    src[ALBUMS].none = false;
    src[ALBUMS].failed = 0;
    src[ALBUMS].order.count = 0;
    health_note("slideshow: %lu albums' pictures of %d, in %ld ms",
                (unsigned long)h.count, count,
                (current_tick - started) * 1000 / HZ);
}

#endif /* HAVE_MENU_SLIDESHOW */
