/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * The shape of the library a car is sent (tracks by key, playlists as lists
 * of keys, the keys played back) follows PodBox's apps-ipod/iap/
 * iap-library.c (GPLv2+); this is written for RockWheel's database.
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

/* iAP2's memory, its library on the database, and the player as a car
 * drives it.
 *
 * The memory is two blocks, held while Settings > Car is iPhone Mode
 * (iAP 2) and given back when it is not, or as a car's session that holds
 * them ends; nothing is allocated as a car connects, which it may do while
 * music plays:
 * - one of a fixed size, the link's buffers, a car's cover's room and the
 *   playlists, taken as the mode is chosen and at boot while it is on;
 * - the table of songs, 12 bytes a database entry, taken as the mode is
 *   chosen and at Updating Library, music stopped, when the database has
 *   outgrown it.
 * The audio buffer gives way to either: a playing track starts again where
 * it was.
 *
 * The table is made at Updating Library (iap2_library_update()) and as the
 * mode is chosen, never as a car connects: every song of music by
 * its database entry, with its key.
 * A key is what the car keeps a track by, across connections and boots:
 * - for a song Finder synced, iTunesDB's dbid, from the ids the import
 *   keeps (itunesdb_ids.dat): it stays the same when a sync writes the song
 *   again under another path, as Finder does a few hundred times a week;
 * - for any other song, the hash of its path that the database and iTunesDB
 *   match songs by (itunesdb_path_hash()): stable for as long as the file
 *   stays where it is, which outside Finder's folder is the user's doing.
 * A car holds the library under a revision, which changes with the
 * database's commits and the ids, so a key that does change comes with a
 * new revision, and the car takes the library again.
 *
 * The playlists are those of Music > Playlists' folder, its files and
 * those one folder down, flat, each with up to the pool's room of songs, as
 * their indexes (library_playlists.h) have them at Updating Library. */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include "config.h"
#include "system.h"
#include "kernel.h"
#include "core_alloc.h"
#include "dir.h"
#include "file.h"
#include "audio.h"
#include "button.h"
#include "metadata.h"
#include "playback.h"
#include "playlist.h"
#include "powermgmt.h"
#include "settings.h"
#include "tagcache.h"
#include "itunesdb.h"
#include "library_playlists.h"
#include "playlist_catalog.h"
#include "plugin.h"
#include "misc.h"
#include "storage.h"
#include "string-extra.h"
#include "logf.h"

#include "usb_iap2.h"
#include "iap2.h"

/* the playlists' songs, by their database entries */
#define POOL_MAX   4096
/* the keys of one PlayMediaLibraryItems: a message of 8 KB holds 1000 */
#define JOB_MAX    1024

/* the block of a fixed size, taken as Car's iPhone Mode is chosen */
struct block
{
    struct iap2_link_mem link;
    uint8_t report[IAP2_REPORT_MAX + 32];
    /* a car's cover's room, and the covers' reader's copy of the playing
     * track's tags (artwork.c) */
    struct iap2_cover_mem cover;
    struct mp3entry reader_id3;
    struct iap2_list lists[IAP2_LISTS_MAX];
    uint32_t list_first[IAP2_LISTS_MAX];   /* its first song in pool */
    uint32_t pool[POOL_MAX];
    uint32_t job[JOB_MAX];
    /* the worker's: a track's names as the car is sent them, and the
     * search and the path a job plays the car's songs by */
    char names[6][128];
    struct tagcache_search tcs;
    char path[MAX_PATH];
};

static struct mutex lock;
static bool lock_ready;
static int handle, table_handle;
static struct block *blk;
/* the table, a block of its own sized by the database: a key by entry,
 * then the songs' entries sorted by key */
static uint64_t *keys;
static uint32_t *order;
static int capacity;            /* entries the table has room for */
static bool session;            /* a car's connection holds the memory */
static bool free_at_end;        /* switched off during it */
static bool wanted;             /* the setting is on */
/* An allocation was refused: not tried again at every settings_apply(),
 * as a theme or a colour calls it with music playing, but only at the
 * switch, or at Updating Library with the music stopped (as Last.fm's) */
static bool refused;

/* the table as made */
static volatile bool ready;
static int entries;             /* keys[] in use: the database's entries */
static int live;                /* of them, songs: order[] in use */
static uint32_t revision;
static int lists_n = -1;

/* ---- the memory --------------------------------------------------------- */

static size_t table_size(int cap)
{
    return 8 + (size_t)cap * (sizeof(uint64_t) + sizeof(uint32_t));
}

static void take_lock(void)
{
    mutex_lock(&lock);
}

static void give_lock(void)
{
    mutex_unlock(&lock);
}

static void free_table(void)
{
    take_lock();
    ready = false;
    if (table_handle > 0)
        core_free(table_handle);
    table_handle = 0;
    keys = NULL;
    order = NULL;
    capacity = 0;
    give_lock();
}

static void free_blocks(void)
{
    free_table();
    /* the covers' reader out of its step (artwork.c), which may wait for
     * the disk and reads or writes the block's cover room and tags: it
     * takes the block again at each step, and finds none once it's gone */
    while (iap2_cover_reading())
        sleep(1);
    take_lock();
    if (handle > 0)
        core_free(handle);
    handle = 0;
    blk = NULL;
    lists_n = -1;
    give_lock();
}

/* Never moved, as the USB controller reads the report from the block and
 * the worker reads both without the allocator's lock. The audio buffer
 * gives way, which starts a playing track again where it was but leaves a
 * paused one stopped: that one is put back, paused. */
static int alloc_locked(size_t size)
{
    const bool paused = audio_status() & AUDIO_STATUS_PAUSE;
    unsigned long elapsed = 0, offset = 0;
    if (paused)
    {
        const struct mp3entry *id3 = audio_current_track();
        elapsed = id3 ? id3->elapsed : 0;
        offset = id3 ? id3->offset : 0;
    }
    const int h = core_alloc_ex(size, &buflib_ops_locked);
    if (paused && !(audio_status() & AUDIO_STATUS_PLAY))
    {
        audio_play(elapsed, offset);
        audio_pause();
    }
    return h > 0 ? h : 0;
}

static bool take_block(void)
{
    const int h = alloc_locked(sizeof(struct block));
    if (!h)
        return false;
    take_lock();
    handle = h;
    blk = core_get_data(h);
    memset(blk, 0, sizeof(*blk));
    lists_n = -1;
    give_lock();
    /* the report is written through the uncached view: nothing of it may
     * wait in the cache to be written over it */
    commit_discard_dcache();
    return true;
}

/* room for the database's n entries, and a few more */
static bool take_table(int n)
{
    const int cap = n + n / 16 + 64;
    if (keys && capacity >= n)
        return true;
    free_table();
    const int h = alloc_locked(table_size(cap));
    if (!h)
        return false;
    take_lock();
    table_handle = h;
    keys = (uint64_t *)ALIGN_UP((uintptr_t)core_get_data(h), 8);
    order = (uint32_t *)(keys + cap);
    capacity = cap;
    give_lock();
    return true;
}

static void init_lock(void)
{
    if (!lock_ready)
    {
        mutex_init(&lock);
        lock_ready = true;
    }
}

/* switched off during a car's session: given back now it is over, on the UI
 * thread (iap2_session_ended()) */
static void free_if_off(void)
{
    if (free_at_end && !session)
    {
        free_at_end = false;
        free_blocks();
    }
}

/* At boot and as a .cfg is loaded, the block; the table follows at
 * Updating Library */
void iap2_apply(bool on)
{
    init_lock();
    wanted = on;
    if (!on)
    {
        take_lock();
        free_at_end = true;
        give_lock();
        free_if_off();
        return;
    }
    free_at_end = false;
    if (!blk && !refused && !take_block())
    {
        refused = true;
        logf("iap2: no memory for its block");
    }
}

static void library_update(bool (*go_on)(void), bool at_switch);

/* Switched on in Settings: the block and the table at once, the library
 * read as at Updating Library, for a car connected before the next. A
 * refusal before is tried again here. */
void iap2_setting(bool on)
{
    refused = false;
    iap2_apply(on);
    if (on && blk)
        library_update(NULL, true);
}

bool iap2_library_due(void)
{
    return wanted;
}

void iap2_library_update(bool (*go_on)(void))
{
    library_update(go_on, false);
}

bool usb_iap2_enabled(void)
{
    return blk != NULL && wanted && !free_at_end;
}

struct iap2_link_mem *iap2_link_mem(void)
{
    return blk ? &blk->link : NULL;
}

uint8_t *iap2_report_buf(void)
{
    if (!blk)
        return NULL;
    uint8_t *p = (uint8_t *)ALIGN_UP((uintptr_t)blk->report, 32);
    return UNCACHED_ADDR(p);
}

struct mp3entry *iap2_reader_id3(void)
{
    return blk ? &blk->reader_id3 : NULL;
}

struct iap2_cover_mem *iap2_cover_mem(void)
{
    return blk ? &blk->cover : NULL;
}

/* A car's session holds the memory for its length: switched off meanwhile,
 * it is given back once the session ends, on the UI thread, which the
 * end asks with SYS_IAP2_FREE (iap2_session_ended()); a plugin that keeps
 * that event leaves it to the next settings_apply() */
bool iap2_session_begin(void)
{
    init_lock();
    take_lock();
    session = usb_iap2_enabled();
    give_lock();
    return session;
}

void iap2_session_end(void)
{
    take_lock();
    session = false;
    const bool owed = free_at_end;
    give_lock();
    /* kept in the UI's queue whatever else waits there, one of it */
    if (owed)
        button_queue_post_remove_head(SYS_IAP2_FREE, 0);
}

void iap2_session_ended(void)
{
    init_lock();
    free_if_off();
}

/* ---- the table, at Updating Library ------------------------------------- */

static uint64_t key_of_path(const char *path)
{
    const uint64_t h = itunesdb_path_hash(path);
    return h ? h : 1;
}

static void note_entry(int idx, const char *filename,
                       const struct tagcache_numbers *n, void *data)
{
    (void)data;
    if (idx < 0 || idx >= entries || !filename || n->kind != 0)
        return;
    keys[idx] = key_of_path(filename);
    order[live++] = idx;
}

static int cmp_order(const void *a, const void *b)
{
    const uint64_t x = keys[*(const uint32_t *)a];
    const uint64_t y = keys[*(const uint32_t *)b];
    return x < y ? -1 : x > y;
}

/* order[]'s place of the entry with this key, or -1 */
static int find_key(uint64_t key)
{
    int lo = 0, hi = live - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        const uint64_t k = keys[order[mid]];
        if (k == key)
            return mid;
        if (k < key)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

/* Finder's songs keyed by their dbids. The ids are sorted by dbid, the
 * table by path hash: each id's place is found first, into the plugin
 * buffer, and the keys changed after, then sorted again. Without the
 * buffer, the paths' hashes stay the keys. */
static uint32_t take_dbids(void)
{
    size_t size = 0;
    uint64_t *found = plugin_is_running() ? NULL : plugin_get_buffer(&size);
    if (!found || size < (size_t)live * sizeof(uint64_t) + 1024 + 8)
        return 0;
    found = (uint64_t *)ALIGN_UP((uintptr_t)found, 8);
    memset(found, 0, (size_t)live * sizeof(uint64_t));
    struct itunesdb_id_pair *pairs = (struct itunesdb_id_pair *)(found + live);
    const size_t room = 1024 / sizeof(*pairs);
    uint32_t head[2], n = 0;
    const int fd = open(ITUNESDB_IDS_FILE, O_RDONLY);
    if (fd < 0)
        return 0;
    if (read(fd, head, sizeof(head)) == sizeof(head)
        && head[0] == ITUNESDB_IDS_MAGIC)
    {
        ssize_t got;
        while ((got = read(fd, pairs, room * sizeof(*pairs))) > 0)
        {
            for (int i = 0; i < got / (ssize_t)sizeof(*pairs); i++)
            {
                const int at = find_key(pairs[i].hash ? pairs[i].hash : 1);
                if (at >= 0 && pairs[i].dbid)
                {
                    found[at] = pairs[i].dbid;
                    n++;
                }
            }
            yield();
        }
    }
    close(fd);
    for (int i = 0; i < live; i++)
        if (found[i])
            keys[order[i]] = found[i];
    if (n)
        qsort(order, live, sizeof(*order), cmp_order);
    /* Two songs of one key, as a dbid equal to another song's path hash
     * would make, one in 2^64: the second is left out, so a key names one */
    int w = 0;
    for (int i = 0; i < live; i++)
    {
        if (w && keys[order[i]] == keys[order[w - 1]])
            keys[order[i]] = 0;
        else
            order[w++] = order[i];
    }
    live = w;
    return n;
}

static void list_name(struct iap2_list *l, const char *file)
{
    strmemccpy(l->name, file, sizeof(l->name));
    char *dot = strrchr(l->name, '.');
    if (dot && dot != l->name)
        *dot = '\0';
    /* a character cut short */
    size_t n = strlen(l->name), i = n;
    while (i && ((unsigned char)l->name[i - 1] & 0xC0) == 0x80)
        i--;
    if (i && (unsigned char)l->name[i - 1] >= 0xC0)
    {
        const unsigned char lead = l->name[i - 1];
        const size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
        if (n - (i - 1) < need)
            l->name[i - 1] = '\0';
    }
}

static bool is_playlist(const char *name)
{
    const char *dot = strrchr(name, '.');
    return name[0] != '.' && dot
           && (!strcasecmp(dot, ".m3u") || !strcasecmp(dot, ".m3u8"));
}

/* One playlist's songs from its index into the pool, as many as there is
 * room for. The songs are read into the plugin buffer first. */
static void read_playlist(const char *path, const char *name, uint32_t *used)
{
    size_t size = 0;
    struct lp_song *songs = plugin_is_running() ? NULL
                                                : plugin_get_buffer(&size);
    if (!songs || lists_n >= IAP2_LISTS_MAX || *used >= POOL_MAX)
        return;
    const int max = MIN(size / sizeof(*songs), POOL_MAX - *used);
    struct lp_state state;
    const int n = lp_index_read(path, songs, max, &state);
    if (n <= 0)
        return;
    struct iap2_list *l = &blk->lists[lists_n];
    uint32_t count = 0;
    for (int i = 0; i < n; i++)
    {
        const uint32_t idx = songs[i].idx;
        if (idx < (uint32_t)entries && keys[idx])
            blk->pool[*used + count++] = idx;
    }
    if (!count)
        return;
    memset(l, 0, sizeof(*l));
    list_name(l, name);
    l->id = key_of_path(path) ^ 0x504C000000000000ull;
    l->count = count;
    blk->list_first[lists_n] = *used;
    *used += count;
    lists_n++;
}

static void read_playlists(const char *dir, int depth, uint32_t *used,
                           bool (*go_on)(void))
{
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    char path[MAX_PATH];
    while ((e = readdir(d)) && (!go_on || go_on()))
    {
        if (e->d_name[0] == '.')
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        const struct dirinfo info = dir_get_info(d, e);
        if (info.attribute & ATTR_DIRECTORY)
        {
            if (depth == 0)
                read_playlists(path, 1, used, go_on);
        }
        else if (is_playlist(e->d_name))
            read_playlist(path, e->d_name, used);
    }
    closedir(d);
}

/* At Updating Library, and as Car's iPhone Mode is chosen: the table taken
 * for the database as it is now, if it outgrew the last, and made again.
 * Memory is taken with music playing only at the switch; Updating
 * Library's music is stopped, and a refused block is tried again there. */
static void library_update(bool (*go_on)(void), bool at_switch)
{
    free_if_off();
    if (!wanted)
        return;
    const bool may_alloc = at_switch || !(audio_status() & AUDIO_STATUS_PLAY);
    if (!blk && may_alloc)
    {
        refused = !take_block();
        if (refused)
            logf("iap2: no memory for its block");
    }
    if (!blk)
        return;
    if (!tagcache_is_in_ram())
    {
        /* the last table may be of an older database: none, until the
         * database is in memory again */
        take_lock();
        ready = false;
        give_lock();
        return;
    }
    const int n = tagcache_entry_count();
    if ((!keys || capacity < n) && (!may_alloc || !take_table(n)))
    {
        logf("iap2 table refused: %d entries", n);
        take_lock();
        ready = false;
        give_lock();
        return;
    }
    take_lock();
    ready = false;
    give_lock();
    entries = MIN(n, capacity);
    live = 0;
    memset(keys, 0, (size_t)entries * sizeof(uint64_t));
    if (!tagcache_read_entries(note_entry, NULL, true))
    {
        logf("iap2 table: no database");
        return;     /* ready stays false */
    }
    qsort(order, live, sizeof(*order), cmp_order);
    const uint32_t dbids = take_dbids();

    /* the revision: the database's commit, its songs and how many have
     * dbids; 0 and 1 are the car's for a partial library and the playing
     * track alone */
    uint32_t rev = (uint32_t)tagcache_get_commitid() * 2654435761u
                   ^ (uint32_t)live << 8 ^ dbids * 40503u;
    revision = rev > 1 ? rev : 2;

    uint32_t used = 0;
    char dir[MAX_PATH];
    lists_n = 0;
    if (catalog_directory_name(dir, sizeof(dir)))
        read_playlists(dir, 0, &used, go_on);

    take_lock();
    ready = true;
    give_lock();
    /* not a car's doing: logf, not the accessory log; its time is in
     * health.log's Updating Library line, as "newer cars" */
    logf("iap2 table: %d songs, %lu by dbid, %d playlists",
         live, (unsigned long)dbids, lists_n);
}

/* ---- the library, for the control session ------------------------------- */

int iap2_lib_slots(void)
{
    return ready ? live : 0;
}

uint32_t iap2_lib_revision(void)
{
    return ready && live ? revision : 0;
}

static uint64_t name_id(int kind, const char *name, const char *also)
{
    uint64_t h = 0xcbf29ce484222325ull ^ (uint64_t)kind << 56;
    for (const char *s = name; *s; s++)
        h = (h ^ (uint8_t)*s) * 1099511628211ull;
    if (also)
        for (const char *s = also; *s; s++)
            h = (h ^ (uint8_t)*s) * 1099511628211ull;
    return h ? h : 1;
}

bool iap2_lib_track(int n, struct iap2_track *t)
{
    static const int tags[6] = {
        tag_title, tag_album, tag_artist, tag_albumartist, tag_genre,
        tag_composer,
    };
    const char **out[6] = {
        &t->title, &t->album, &t->artist, &t->albumartist, &t->genre,
        &t->composer,
    };
    memset(t, 0, sizeof(*t));
    take_lock();
    if (!ready || n < 0 || n >= live)
    {
        give_lock();
        return false;
    }
    const int idx = order[n];
    t->key = keys[idx];
    for (int i = 0; i < 6; i++)
        if (tagcache_get_string(idx, tags[i], blk->names[i],
                                sizeof(blk->names[i])))
            *out[i] = blk->names[i];
    struct tagcache_numbers num;
    if (tagcache_get_numbers(idx, &num) && num.length > 0)
        t->length = num.length;
    long v = tagcache_get_numeric_ram(idx, tag_tracknumber);
    t->tracknum = v > 0 ? v : 0;
    v = tagcache_get_numeric_ram(idx, tag_discnumber);
    t->discnum = v > 0 ? v : 0;
    give_lock();

    if (t->album)
        t->album_id = name_id(1, t->album,
                              t->albumartist ? t->albumartist : t->artist);
    if (t->artist)
        t->artist_id = name_id(2, t->artist, NULL);
    if (t->albumartist)
        t->albumartist_id = name_id(2, t->albumartist, NULL);
    if (t->genre)
        t->genre_id = name_id(3, t->genre, NULL);
    if (t->composer)
        t->composer_id = name_id(4, t->composer, NULL);
    return true;
}

int iap2_lib_playlists(const struct iap2_list **all)
{
    if (!ready || lists_n < 0)
        return -1;
    if (all)
        *all = blk->lists;
    return lists_n;
}

uint64_t iap2_lib_list_key(const struct iap2_list *l, uint32_t i)
{
    uint64_t key = 0;
    take_lock();
    if (ready && l >= blk->lists && l < blk->lists + lists_n && i < l->count)
    {
        const uint32_t idx = blk->pool[blk->list_first[l - blk->lists] + i];
        key = idx < (uint32_t)entries ? keys[idx] : 0;
    }
    give_lock();
    return key;
}

/* the key of the playing track: its entry's, else its path's */
static uint64_t key_of(const struct mp3entry *id3)
{
    uint64_t key = 0;
    take_lock();
    if (ready && id3->tagcache_idx > 0 && id3->tagcache_idx <= entries)
        key = keys[id3->tagcache_idx - 1];
    give_lock();
    return key ? key : key_of_path(id3->path);
}

/* ---- jobs --------------------------------------------------------------- */

/* The work that waits for playback and the disk, done on the worker after
 * the reports and the tick are answered, as usbiap's iAP1 jobs are: the
 * playlist's lock makes it wait for a list the iPod itself is building,
 * which it would run inside on the UI thread, nested in that build's
 * passing of events (action_userabort()). Meanwhile the car's reports wait
 * in usb_iap.c's ring; one it drops, if the job outlasts the ring, costs a
 * message, not the link (link.c takes a gap from a car that never sends a
 * packet again). Each does nothing for a car that has gone since it asked
 * (usbiap's session count). Set by the protocol and run by iap2_run_jobs()
 * on the same thread, nothing waits for an event that could be lost. */
enum { JOB_PLAY = 1, JOB_SHUFFLE = 2, JOB_REPEAT = 4 };
static unsigned jobs;
static unsigned int job_gen;        /* the session that asked */
static int job_count, job_first;

void iap2_jobs_reset(void)
{
    jobs = 0;
}

/* run at the next tick, which comes at once */
static void post_job(unsigned job)
{
    job_gen = iap2_port_session();
    jobs |= job;
    iap2_port_tick_soon(1);
}

bool iap2_lib_play_keys(const uint8_t *keys, size_t n, uint32_t start)
{
    if (!blk || (jobs & JOB_PLAY))
        return false;
    int count = 0, first = 0;
    take_lock();
    for (size_t i = 0; ready && i < n && count < JOB_MAX; i++)
    {
        uint64_t key = 0;
        for (int b = 0; b < 8; b++)
            key = key << 8 | keys[i * 8 + b];
        const int at = find_key(key);
        if (at < 0)
            continue;
        if (i <= start)
            first = count;
        blk->job[count++] = order[at];
    }
    give_lock();
    if (!count)
        return false;
    job_count = count;
    job_first = first;
    iap2_log("iap2 play %d of %u keys from %d", count, (unsigned)n, first);
    post_job(JOB_PLAY);
    return true;
}

/* The car's songs as the queue, from the one it chose, in two passes as
 * usbiap's queue_new(): the songs read through first, the user's queue left
 * as it is, so that a list none of whose songs can be had, or a car gone
 * meanwhile, changes nothing; then the queue replaced, the inserts stopped
 * if the car goes. There is no copy of the old queue to put back then. */
static void play_job(unsigned int gen)
{
    struct tagcache_search *tcs = &blk->tcs;
    char *path = blk->path;
    struct playlist_insert_context c;

    /* not to wait for a commit, as after a sync at Updating Library: the car's
       reports wait meanwhile */
    if (tagcache_search_would_wait() || !tagcache_search(tcs, tag_filename))
    {
        iap2_log("iap2 play refused: the database is busy");
        return;
    }
    int songs = 0, start = 0;
    for (int i = 0; i < job_count; i++)
    {
        if (tagcache_retrieve(tcs, blk->job[i], tag_filename, path,
                              sizeof(blk->path)) && path[0])
        {
            if (i < job_first)
                start++;
            songs++;
        }
        if (!(i & 63) && !iap2_port_live(gen))
            break;
    }
    if (!songs || !iap2_port_live(gen)
        || playlist_create(NULL, NULL) == -1)
    {
        tagcache_search_finish(tcs);
        return;
    }
    int inserted = 0;
    if (playlist_insert_context_create(NULL, &c, PLAYLIST_INSERT_LAST, false,
                                       false) >= 0)
    {
        for (int i = 0; i < job_count && iap2_port_live(gen); i++)
        {
            if (tagcache_retrieve(tcs, blk->job[i], tag_filename, path,
                                  sizeof(blk->path)) && path[0]
                && playlist_insert_context_add(&c, path) >= 0)
                inserted++;
        }
    }
    playlist_insert_context_release(&c);
    tagcache_search_finish(tcs);
    if (!inserted)
        return;
    playlist_sync(NULL);
    if (!iap2_port_live(gen))
        return;
    if (start >= inserted)
        start = 0;
    /* shuffled from the chosen song with Shuffle on, as a selection plays
     * from an iAP1 car and on the iPod */
    if (global_settings.playlist_shuffle)
        start = playlist_shuffle(current_tick, start);
    playlist_start(start, 0, 0);
}

/* on the worker, from usb_iap2_tick() */
void iap2_run_jobs(void)
{
    const unsigned now = jobs;
    const unsigned int gen = job_gen;
    if (!now)
        return;
    if (!blk || !iap2_port_live(gen))
    {
        jobs &= ~now;
        return;
    }
    if (now & JOB_PLAY)
        play_job(gen);
    if ((now & JOB_SHUFFLE) && iap2_port_live(gen))
    {
        global_settings.playlist_shuffle =
            global_settings.playlist_shuffle ? SHUFFLE_OFF : SHUFFLE_SONGS;
        settings_save();
        if (audio_status() & AUDIO_STATUS_PLAY)
            playlist_reorder(global_settings.playlist_shuffle);
    }
    if ((now & JOB_REPEAT) && iap2_port_live(gen))
    {
        /* off, all, one, off: as the car's button turns */
        global_settings.repeat_mode =
            global_settings.repeat_mode == REPEAT_OFF ? REPEAT_ALL :
            global_settings.repeat_mode == REPEAT_ALL ? REPEAT_ONE :
            REPEAT_OFF;
        settings_save();
        if (audio_status() & AUDIO_STATUS_PLAY)
            audio_flush_and_reload_tracks();
    }
    jobs &= ~now;
}

/* ---- the player --------------------------------------------------------- */

static uint32_t path_hash32(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s)
        h = (h ^ (uint8_t)*s++) * 16777619u;
    return h;
}

bool iap2_player_now(struct iap2_now *np)
{
    memset(np, 0, sizeof(*np));
    if (!(audio_status() & AUDIO_STATUS_PLAY))
        return false;
    const struct mp3entry *id3 = audio_current_track();
    if (!id3 || !id3->path[0])
        return false;
    np->key = key_of(id3);
    np->hash = path_hash32(id3->path);
    np->title = id3->title;
    if (!np->title || !*np->title)
    {
        const char *slash = strrchr(id3->path, '/');
        np->title = slash ? slash + 1 : id3->path;
    }
    np->album = id3->album;
    np->artist = id3->artist;
    np->albumartist = id3->albumartist;
    np->length = id3->length;
    np->elapsed = id3->elapsed;
    np->tracknum = id3->tracknum;
    return true;
}

int iap2_player_state(void)
{
    const int status = audio_status();
    return status & AUDIO_STATUS_PAUSE ? 2 : status & AUDIO_STATUS_PLAY ? 1 : 0;
}

int iap2_player_queue_index(void)
{
    return MAX(0, playlist_get_display_index() - 1);
}

int iap2_player_queue_count(void)
{
    return MAX(0, playlist_amount());
}

bool iap2_player_shuffle(void)
{
    return global_settings.playlist_shuffle != SHUFFLE_OFF;
}

int iap2_player_repeat(void)
{
    return global_settings.repeat_mode == REPEAT_ONE ? 1 :
           global_settings.repeat_mode == REPEAT_ALL ? 2 : 0;
}

bool iap2_player_next_follows(void)
{
    const int amount = playlist_amount();
    switch (global_settings.repeat_mode)
    {
    case REPEAT_ALL:
    case REPEAT_SHUFFLE:    /* the playlist reshuffled at its end */
        return amount > 1;
    case REPEAT_OFF:
        return playlist_get_display_index() < amount
               || (global_settings.next_folder
                   && playlist_allow_dirplay(NULL));
    default:                /* one, A-B: the same track again */
        return false;
    }
}

uint32_t iap2_player_change_lead(void)
{
#ifdef HAVE_CROSSFADE
    /* as pcmbuf.c decides for a change by itself, and marks it its fade-out
     * before the end (crossfade_start()) */
    bool fades;
    switch (global_settings.crossfade)
    {
    case CROSSFADE_ENABLE_AUTOSKIP:
    case CROSSFADE_ENABLE_ALWAYS:
        fades = true;
        break;
    case CROSSFADE_ENABLE_SHUFFLE:
    case CROSSFADE_ENABLE_SHUFFLE_OR_MANSKIP:
        fades = global_settings.playlist_shuffle == SHUFFLE_SONGS;
        break;
    default:
        fades = false;
        break;
    }
    if (fades)
        return (global_settings.crossfade_fade_out_delay
                + global_settings.crossfade_fade_out_duration) * 1000u;
#endif
    return 0;
}

int iap2_player_wake_disk(void)
{
    if (disk_is_flash())
        return 0;
    const bool on = storage_disk_is_active();
    storage_wake_disk();
    return on ? 2 : 1;
}

void iap2_player_press(uint16_t usage)
{
    long button = BUTTON_NONE;
    const int state = iap2_player_state();
    switch (usage)
    {
    /* Play while stopped resumes in place, quietly, as an iAP1 car's */
    case 0xCD:
        if (state == 0)
            iap2_player_resume();
        else
            button = BUTTON_MULTIMEDIA_PLAYPAUSE;
        break;
    case 0xB0: if (state != 1) iap2_player_resume(); break;
    case 0xB1: if (state == 1) button = BUTTON_MULTIMEDIA_PLAYPAUSE; break;
    case 0xB5: button = BUTTON_MULTIMEDIA_NEXT; break;
    case 0xB6: button = BUTTON_MULTIMEDIA_PREV; break;
    case 0xB7: button = BUTTON_MULTIMEDIA_STOP; break;
    case 0xB3: button = BUTTON_MULTIMEDIA_FFWD; break;
    case 0xB4: button = BUTTON_MULTIMEDIA_REW; break;
    case 0xE9: button = BUTTON_MULTIMEDIA_VOLUME_UP; break;
    case 0xEA: button = BUTTON_MULTIMEDIA_VOLUME_DOWN; break;
    case 0xB9:              /* Random Play: saves the settings, reorders */
        post_job(JOB_SHUFFLE);
        break;
    case 0xBC:              /* Repeat */
        post_job(JOB_REPEAT);
        break;
    }
    if (button != BUTTON_NONE)
        button_queue_try_post(button, 0);
    iap2_log("iap2 button %04x", usage);
}

void iap2_player_seek(uint32_t ms)
{
    if (audio_status() & AUDIO_STATUS_PLAY)
        audio_ff_rewind(ms);
}

void iap2_player_name(char *buf, size_t size)
{
    strmemccpy(buf, itunesdb_device_name(), size);
}

int iap2_player_charging(void)
{
#if CONFIG_CHARGING >= CHARGING_MONITOR
    if (charge_state == CHARGING || charge_state == TOPOFF
        || charge_state == TRICKLE)
        return 1;
#endif
    return 2;
}

int iap2_player_battery(void)
{
    return battery_level();
}
